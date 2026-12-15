// http.c - minimal HTTPS/1.1 client over tls.c (one request per connection).

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>

#include "http.h"
#include "net.h"
#include "tls.h"

#define HTTP_MAX_RESPONSE (256 * 1024)
#define HTTP_IDLE_TIMEOUT_MS 8000

int http_url_encode(const char *value, char *out, size_t cap)
{
    static const char hex[] = "0123456789ABCDEF";
    if (!value || !out || cap == 0)
        return -1;
    size_t w = 0;
    for (const unsigned char *p = (const unsigned char *)value; *p; p++) {
        unsigned char c = *p;
        int unreserved = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                         (c >= '0' && c <= '9') ||
                         strchr("-_.!~*'()", (int)c) != NULL;
        if (unreserved) {
            if (w + 1 >= cap)
                return -1;
            out[w++] = (char)c;
        } else {
            if (w + 3 >= cap)
                return -1;
            out[w++] = '%';
            out[w++] = hex[c >> 4];
            out[w++] = hex[c & 0x0F];
        }
    }
    out[w] = '\0';
    return (int)w;
}

// Case-insensitive substring search (newlib has no strcasestr guarantee).
static char *ci_strstr(const char *hay, const char *needle)
{
    size_t nl = strlen(needle);
    if (nl == 0)
        return (char *)hay;
    for (const char *p = hay; *p; p++) {
        size_t i = 0;
        while (i < nl && p[i] &&
               tolower((unsigned char)p[i]) == tolower((unsigned char)needle[i]))
            i++;
        if (i == nl)
            return (char *)p;
    }
    return NULL;
}

void http_response_free(http_response_t *resp)
{
    if (!resp)
        return;
    free(resp->body);
    resp->body = NULL;
    resp->body_len = 0;
    resp->status = 0;
}

// Decode a chunked transfer-encoded body in place. Returns new length, or -1.
static int decode_chunked(char *body, size_t len)
{
    size_t r = 0, w = 0;
    while (r < len) {
        // chunk size line
        size_t line_start = r;
        while (r + 1 < len && !(body[r] == '\r' && body[r + 1] == '\n'))
            r++;
        if (r + 1 >= len)
            return -1;
        char sizebuf[32];
        size_t sl = r - line_start;
        if (sl == 0 || sl >= sizeof(sizebuf))
            return -1;
        memcpy(sizebuf, body + line_start, sl);
        sizebuf[sl] = '\0';
        char *semi = strchr(sizebuf, ';');
        if (semi)
            *semi = '\0';
        unsigned long chunk = strtoul(sizebuf, NULL, 16);
        r += 2; // skip CRLF
        if (chunk == 0)
            break;
        if (r + chunk > len)
            return -1;
        memmove(body + w, body + r, chunk);
        w += chunk;
        r += chunk;
        if (r + 1 < len && body[r] == '\r' && body[r + 1] == '\n')
            r += 2;
    }
    return (int)w;
}

int https_request(const char *host, const char *method, const char *path,
                  const char *const *headers, const char *body, size_t body_len,
                  http_response_t *resp)
{
    memset(resp, 0, sizeof(*resp));

    char ip[64];
    if (net_resolve(host, ip, sizeof(ip)) != 0)
        return -1;

    int fd = net_tcp_connect(host, 443, 15000);
    if (fd < 0)
        return -2;

    tls_t tls;
    if (tls_connect(&tls, fd, host) != 0) {
        net_close(fd);
        return -3;
    }

    // Build request head.
    size_t head_cap = 2048;
    if (headers) {
        for (int i = 0; headers[i]; i++)
            head_cap += strlen(headers[i]) + 2;
    }
    head_cap += strlen(path) + strlen(host) + 256;
    char *head = (char *)malloc(head_cap);
    if (!head) {
        tls_close(&tls);
        net_close(fd);
        return -4;
    }
    size_t off = 0;
    off += snprintf(head + off, head_cap - off, "%s %s HTTP/1.1\r\n", method, path);
    off += snprintf(head + off, head_cap - off, "Host: %s\r\n", host);
    off += snprintf(head + off, head_cap - off, "User-Agent: muse3ds/0.1\r\n");
    off += snprintf(head + off, head_cap - off, "Accept: */*\r\n");
    off += snprintf(head + off, head_cap - off, "Connection: close\r\n");
    if (headers) {
        for (int i = 0; headers[i] && off + 2 < head_cap; i++)
            off += snprintf(head + off, head_cap - off, "%s\r\n", headers[i]);
    }
    if (body) {
        off += snprintf(head + off, head_cap - off, "Content-Length: %u\r\n",
                        (unsigned)body_len);
    }
    off += snprintf(head + off, head_cap - off, "\r\n");

    int ok = tls_write_all(&tls, head, off, 15000) >= 0;
    free(head);
    if (ok && body && body_len > 0)
        ok = tls_write_all(&tls, body, body_len, 15000) >= 0;

    char *buf = NULL;
    size_t len = 0, cap = 0;
    if (ok) {
        cap = 8192;
        buf = (char *)malloc(cap);
        if (!buf)
            ok = 0;
    }

    int header_end = -1;
    while (ok) {
        if (len + 4096 + 1 > cap) {
            if (cap >= HTTP_MAX_RESPONSE)
                break;
            size_t ncap = cap * 2;
            if (ncap > HTTP_MAX_RESPONSE)
                ncap = HTTP_MAX_RESPONSE;
            char *nb = (char *)realloc(buf, ncap);
            if (!nb) {
                ok = 0;
                break;
            }
            buf = nb;
            cap = ncap;
        }
        int n = tls_read_some(&tls, buf + len, cap - len - 1, HTTP_IDLE_TIMEOUT_MS);
        if (n > 0) {
            len += (size_t)n;
            buf[len] = '\0';
            if (header_end < 0) {
                char *p = strstr(buf, "\r\n\r\n");
                if (p) {
                    header_end = (int)(p - buf);
                    // If no body is expected, stop right here.
                    char *cl = ci_strstr(buf, "\r\nContent-Length:");
                    if (!cl || cl > p) {
                        // Either no Content-Length or chunked; keep reading
                        // until close unless the header says Content-Length: 0.
                        if (!cl) {
                            // keep reading; connection close will end it
                        }
                    }
                }
            }
            if (header_end >= 0) {
                char *cl = ci_strstr(buf, "\r\nContent-Length:");
                if (cl && cl < buf + header_end) {
                    long want = strtol(cl + 17, NULL, 10);
                    if (want >= 0 && len >= (size_t)(header_end + 4) + (size_t)want)
                        break;
                } else if (!ci_strstr(buf, "\r\nTransfer-Encoding:")) {
                    // close-delimited; keep reading until EOF
                }
            }
            continue;
        }
        // n == 0 timeout, n == -1 close, n == -2 error
        break;
    }

    tls_close(&tls);
    net_close(fd);

    if (!ok || !buf) {
        free(buf);
        return -5;
    }
    if (header_end < 0) {
        free(buf);
        return -6;
    }

    // Status line: "HTTP/1.1 200 OK"
    buf[header_end] = '\0';
    if (strncmp(buf, "HTTP/", 5) != 0) {
        free(buf);
        return -7;
    }
    char *sp = strchr(buf, ' ');
    if (!sp) {
        free(buf);
        return -7;
    }
    resp->status = atoi(sp + 1);

    // Body.
    size_t body_start = (size_t)header_end + 4;
    size_t blen = len - body_start;
    int chunked = 0;
    {
        char *te = ci_strstr(buf, "\r\nTransfer-Encoding:");
        if (te && te < buf + header_end && ci_strstr(te, "chunked") &&
            ci_strstr(te, "chunked") < buf + header_end)
            chunked = 1;
    }
    char *out = (char *)malloc(blen + 1);
    if (!out) {
        free(buf);
        return -5;
    }
    memcpy(out, buf + body_start, blen);
    out[blen] = '\0';
    free(buf);

    if (chunked) {
        int dlen = decode_chunked(out, blen);
        if (dlen < 0) {
            free(out);
            return -8;
        }
        blen = (size_t)dlen;
        out[blen] = '\0';
    }

    resp->body = out;
    resp->body_len = blen;
    return 0;
}
