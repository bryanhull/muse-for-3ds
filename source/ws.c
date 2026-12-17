// ws.c - RFC 6455 WebSocket client over tls.c (binary frames, masking, ping/pong).

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "ws.h"
#include "net.h"
#include "platform.h"

static int ws_send_frame(ws_t *ws, uint8_t opcode, const uint8_t *data, size_t len);

static char s_ws_resp[256] = "";

// One-line summary of the last upgrade response head (status line plus any
// x-hatch-resolution-status header), for error messages.
const char *ws_last_response(void)
{
    return s_ws_resp;
}

static uint32_t ws_rand32(void)
{
    unsigned char b[4] = {0};
    size_t olen = 0;
    if (mbedtls_hardware_poll(NULL, b, sizeof(b), &olen) != 0 || olen != 4)
        return (uint32_t)net_now_ms() * 2654435761u;
    return (uint32_t)b[0] | ((uint32_t)b[1] << 8) | ((uint32_t)b[2] << 16) | ((uint32_t)b[3] << 24);
}

void ws_free(ws_t *ws)
{
    free(ws->rx);
    ws->rx = NULL;
    ws->rx_len = 0;
    free(ws->frag);
    ws->frag = NULL;
    ws->frag_len = 0;
    ws->frag_cap = 0;
    ws->in_frag = 0;
}

int ws_connect(ws_t *ws, tls_t *tls, const char *host, const char *path,
               const char *extra_headers, int timeout_ms)
{
    memset(ws, 0, sizeof(*ws));
    ws->tls = tls;
    ws->rx = (uint8_t *)malloc(WS_RX_CAP);
    if (!ws->rx)
        return -1;

    char req[2048];
    int n = snprintf(req, sizeof(req),
                     "GET %s HTTP/1.1\r\n"
                     "Host: %s\r\n"
                     "Upgrade: websocket\r\n"
                     "Connection: Upgrade\r\n"
                     "Sec-WebSocket-Version: 13\r\n"
                     "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n"
                     "%s"
                     "\r\n",
                     path, host, extra_headers ? extra_headers : "");
    if (n <= 0 || (size_t)n >= sizeof(req))
        return -1;

    if (tls_write_all(tls, req, (size_t)n, timeout_ms) < 0)
        return -1;

    // Read the response head.
    uint32_t deadline = net_now_ms() + (uint32_t)timeout_ms;
    size_t head_end = 0;
    for (;;) {
        if (ws->rx_len >= 4) {
            for (size_t i = 0; i + 3 < ws->rx_len; i++) {
                if (ws->rx[i] == '\r' && ws->rx[i + 1] == '\n' &&
                    ws->rx[i + 2] == '\r' && ws->rx[i + 3] == '\n') {
                    head_end = i + 4;
                    break;
                }
            }
            if (head_end)
                break;
        }
        if ((int32_t)(deadline - net_now_ms()) <= 0)
            return -1;
        if (ws->rx_len >= WS_RX_CAP)
            return -1;
        int r = tls_read_some(tls, ws->rx + ws->rx_len, WS_RX_CAP - ws->rx_len, 2000);
        if (r > 0) {
            ws->rx_len += (size_t)r;
            continue;
        }
        if (r == -1 || r == -2)
            return -1;
    }

    ws->rx[head_end < WS_RX_CAP ? head_end : WS_RX_CAP - 1] = 0;
    int status = 0;
    if (strncmp((const char *)ws->rx, "HTTP/", 5) == 0) {
        const char *sp = strchr((const char *)ws->rx, ' ');
        if (sp)
            status = atoi(sp + 1);
    }

    // Summarise the response head (status line + x-hatch-resolution-status)
    // so a refused upgrade can be diagnosed from the error text / app.log.
    s_ws_resp[0] = '\0';
    if (head_end > 0) {
        size_t w = 0;
        int first_line = 1;
        const char *p = (const char *)ws->rx;
        const char *end = p + head_end;
        while (p < end && w + 2 < sizeof(s_ws_resp)) {
            const char *nl = p;
            while (nl + 1 < end && !(nl[0] == '\r' && nl[1] == '\n'))
                nl++;
            size_t ll = (size_t)(nl - p);
            int keep = first_line || (ll >= 27 && strncasecmp(p, "x-hatch-resolution-status:", 26) == 0);
            if (keep && ll > 0) {
                if (w)
                    s_ws_resp[w++] = ' ';
                size_t copy = ll;
                if (copy > sizeof(s_ws_resp) - 1 - w)
                    copy = sizeof(s_ws_resp) - 1 - w;
                for (size_t i = 0; i < copy; i++) {
                    char c = p[i];
                    s_ws_resp[w++] = (c >= 0x20 && c < 0x7F) ? c : ' ';
                }
            }
            first_line = 0;
            p = nl + 2;
            if (p >= end)
                break;
        }
        s_ws_resp[w] = '\0';
    }

    // Shift any leftover bytes (an early server frame) to the front.
    if (head_end < ws->rx_len) {
        memmove(ws->rx, ws->rx + head_end, ws->rx_len - head_end);
        ws->rx_len -= head_end;
    } else {
        ws->rx_len = 0;
    }
    if (status != 101)
        return status > 0 ? status : -1;
    return 0;
}

int ws_send_binary(ws_t *ws, const uint8_t *data, size_t len)
{
    return ws_send_frame(ws, 0x2, data, len);
}

static int ws_send_frame(ws_t *ws, uint8_t opcode, const uint8_t *data, size_t len)
{
    uint8_t hdr[14];
    size_t hlen = 0;
    hdr[0] = (uint8_t)(0x80 | (opcode & 0x0F));
    if (len < 126) {
        hdr[1] = (uint8_t)(0x80 | len);
        hlen = 2;
    } else if (len <= 0xFFFF) {
        hdr[1] = 0x80 | 126;
        hdr[2] = (uint8_t)(len >> 8);
        hdr[3] = (uint8_t)(len & 0xFF);
        hlen = 4;
    } else {
        hdr[1] = 0x80 | 127;
        for (int i = 0; i < 8; i++)
            hdr[2 + i] = (uint8_t)((uint64_t)len >> (56 - 8 * i));
        hlen = 10;
    }
    uint32_t mask = ws_rand32();
    memcpy(hdr + hlen, &mask, 4);
    hlen += 4;

    size_t total = hlen + len;
    uint8_t *frame = (uint8_t *)malloc(total);
    if (!frame)
        return -1;
    memcpy(frame, hdr, hlen);
    const uint8_t *mk = (const uint8_t *)&mask;
    for (size_t i = 0; i < len; i++)
        frame[hlen + i] = data[i] ^ mk[i & 3];
    int rc = tls_write_all(ws->tls, frame, total, 15000) < 0 ? -1 : 0;
    free(frame);
    return rc;
}

int ws_send_ping(ws_t *ws)
{
    return ws_send_frame(ws, 0x9, NULL, 0);
}

// Make sure at least `need` bytes are buffered in ws->rx. Returns 1 when
// available, 0 on timeout, -1 on close/error.
static int ws_ensure(ws_t *ws, size_t need, uint32_t deadline)
{
    while (ws->rx_len < need) {
        int remaining = (int)(deadline - net_now_ms());
        if (remaining <= 0)
            return 0;
        int wait = remaining > 2000 ? 2000 : remaining;
        if (ws->rx_len >= WS_RX_CAP)
            return -1;
        int r = tls_read_some(ws->tls, ws->rx + ws->rx_len, WS_RX_CAP - ws->rx_len, wait);
        if (r > 0) {
            ws->rx_len += (size_t)r;
            continue;
        }
        if (r == -1 || r == -2)
            return -1;
    }
    return 1;
}

static void ws_consume(ws_t *ws, size_t n)
{
    if (n >= ws->rx_len) {
        ws->rx_len = 0;
    } else {
        memmove(ws->rx, ws->rx + n, ws->rx_len - n);
        ws->rx_len -= n;
    }
}

// Append bytes to the fragmented-message assembly buffer.
static int ws_frag_append(ws_t *ws, const uint8_t *data, size_t len)
{
    if (ws->frag_len + len > ws->frag_cap) {
        size_t want = ws->frag_cap ? ws->frag_cap : 4096;
        while (want < ws->frag_len + len)
            want *= 2;
        if (want > WS_RX_CAP)
            return -1;
        uint8_t *p = (uint8_t *)realloc(ws->frag, want);
        if (!p)
            return -1;
        ws->frag = p;
        ws->frag_cap = want;
    }
    memcpy(ws->frag + ws->frag_len, data, len);
    ws->frag_len += len;
    return 0;
}

int ws_recv(ws_t *ws, uint8_t *buf, size_t cap, int timeout_ms)
{
    uint32_t deadline = net_now_ms() + (uint32_t)(timeout_ms < 0 ? 0 : timeout_ms);

    for (;;) {
        int r = ws_ensure(ws, 2, deadline);
        if (r == 0)
            return 0;   // timeout: buffered bytes stay put for the next call
        if (r < 0)
            return -1;
        uint8_t b0 = ws->rx[0];
        uint8_t b1 = ws->rx[1];
        int fin = (b0 & 0x80) != 0;
        uint8_t opcode = b0 & 0x0F;
        int masked = (b1 & 0x80) != 0;
        uint64_t plen = b1 & 0x7F;
        size_t hlen = 2;
        if (plen == 126 || plen == 127) {
            size_t need = plen == 126 ? 4 : 10;
            r = ws_ensure(ws, need, deadline);
            if (r == 0)
                return 0;
            if (r < 0)
                return -1;
            if (plen == 126) {
                plen = ((uint64_t)ws->rx[2] << 8) | ws->rx[3];
            } else {
                plen = 0;
                for (int i = 0; i < 8; i++)
                    plen = (plen << 8) | ws->rx[2 + i];
            }
            hlen = need;
        }
        if (masked)
            hlen += 4;
        // A single frame must fit the receive buffer; the gateway chunks its
        // events well below this (16 KiB body chunks).
        if (plen > WS_RX_CAP - hlen)
            return -1;
        r = ws_ensure(ws, hlen + (size_t)plen, deadline);
        if (r == 0)
            return 0;   // partial frame: keep it buffered and resume next call
        if (r < 0)
            return -1;

        uint8_t mask[4] = {0, 0, 0, 0};
        if (masked)
            memcpy(mask, ws->rx + hlen - 4, 4);
        uint8_t *payload = ws->rx + hlen;
        if (masked) {
            for (size_t i = 0; i < (size_t)plen; i++)
                payload[i] ^= mask[i & 3];
        }

        if (opcode == 0x9) {
            // ping -> pong
            ws_send_frame(ws, 0xA, payload, (size_t)plen);
            ws_consume(ws, hlen + (size_t)plen);
            continue;
        }
        if (opcode == 0xA) {
            ws_consume(ws, hlen + (size_t)plen);
            continue;
        }
        if (opcode == 0x8) {
            // close: remember status code + reason for diagnostics
            ws->closed = 1;
            ws->close_code = 0;
            ws->close_reason[0] = '\0';
            if (plen >= 2) {
                ws->close_code = ((int)payload[0] << 8) | payload[1];
                size_t rn = (size_t)plen - 2;
                if (rn > sizeof(ws->close_reason) - 1)
                    rn = sizeof(ws->close_reason) - 1;
                for (size_t i = 0; i < rn; i++) {
                    uint8_t c = payload[2 + i];
                    ws->close_reason[i] = (c >= 0x20 && c < 0x7F) ? (char)c : '?';
                }
                ws->close_reason[rn] = '\0';
            }
            ws_consume(ws, hlen + (size_t)plen);
            return -1;
        }
        if (opcode == 0x2 || opcode == 0x1) {
            if (ws->in_frag) {
                // New data frame while a fragmented message was open: drop it.
                ws->in_frag = 0;
                ws->frag_len = 0;
            }
            if (fin) {
                if (plen > cap) {
                    ws_consume(ws, hlen + (size_t)plen);
                    return -3;
                }
                memcpy(buf, payload, (size_t)plen);
                ws_consume(ws, hlen + (size_t)plen);
                return (int)plen;
            }
            if (ws_frag_append(ws, payload, (size_t)plen) != 0) {
                ws_consume(ws, hlen + (size_t)plen);
                return -1;
            }
            ws->in_frag = 1;
            ws_consume(ws, hlen + (size_t)plen);
            continue;
        } else if (opcode == 0x0) {
            if (!ws->in_frag) {
                ws_consume(ws, hlen + (size_t)plen);
                return -1;
            }
            if (ws_frag_append(ws, payload, (size_t)plen) != 0) {
                ws_consume(ws, hlen + (size_t)plen);
                ws->in_frag = 0;
                ws->frag_len = 0;
                return -1;
            }
            ws_consume(ws, hlen + (size_t)plen);
            if (!fin)
                continue;
            size_t n = ws->frag_len;
            ws->in_frag = 0;
            ws->frag_len = 0;
            if (n > cap)
                return -3;
            memcpy(buf, ws->frag, n);
            return (int)n;
        } else {
            ws_consume(ws, hlen + (size_t)plen);
            continue;
        }
    }
}
