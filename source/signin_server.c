// signin_server.c - one-page LAN form for pasting the Muse web session cookie.

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <3ds.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <fcntl.h>
#include <unistd.h>
#include <poll.h>

#include "signin_server.h"
#include "muse_link.h"
#include "net.h"
#include "version.h"
#if defined(__has_include)
# if __has_include("muse_version.h")
#  include "muse_version.h"
# endif
#endif
#ifndef MUSE_BUILD_VERSION
#define MUSE_BUILD_VERSION "dev"
#endif

#define DIAG_LOG_TAIL 12000

static int g_listen_fd = -1;
static char g_last_error[256] = "";

void signin_server_set_error(const char *msg)
{
    if (!msg)
        msg = "";
    snprintf(g_last_error, sizeof(g_last_error), "%s", msg);
}

// First half of the sign-in page (up to the subtitle); the error card is
// spliced in between this and PAGE_FORM_B so the page always shows why the
// last connection attempt failed.
static const char PAGE_FORM_A[] =
    "<!doctype html><html><head><meta charset=utf-8>"
    "<meta name=viewport content=\"width=device-width,initial-scale=1\">"
    "<title>Muse for 3DS - sign in</title>"
    "<style>"
    "body{font-family:system-ui,-apple-system,sans-serif;margin:0;padding:24px;background:#fafafa;color:#0e0f11}"
    "main{max-width:520px;margin:0 auto}"
    "h1{font-size:24px;margin:0 0 6px;letter-spacing:-.01em}"
    ".sub{color:#6b6e73;margin:0 0 18px;font-size:15px;line-height:1.45}"
    ".card{background:#fff;border-radius:20px;padding:18px 20px;margin:0 0 14px;"
    "box-shadow:0 6px 24px rgba(0,0,0,.06),0 1px 3px rgba(0,0,0,.05)}"
    "ol{padding-left:20px;line-height:1.6;font-size:15px;margin:0}"
    "li{margin:4px 0}"
    "textarea{width:100%;box-sizing:border-box;height:104px;font-size:15px;padding:12px;"
    "border-radius:14px;border:1px solid #e4e4e7;background:#fafafa;color:#0e0f11;"
    "font-family:ui-monospace,Menlo,Consolas,monospace;outline:none;resize:vertical}"
    "textarea:focus{border-color:#4b93ff;background:#fff}"
    "button{margin-top:12px;width:100%;padding:14px;font-size:17px;border:0;border-radius:14px;"
    "background:#0064d4;color:#fff;font-weight:600;cursor:pointer}"
    "button:active{background:#0040dc}"
    "code{background:#f0f0f2;padding:2px 6px;border-radius:6px;word-break:break-all;font-size:13px}"
    ".err{background:#fff1f2;border:1px solid #fecdd3;border-radius:16px;padding:14px 16px;"
    "margin:0 0 14px;font-size:14px;line-height:1.45;color:#b4232f;word-break:break-word;"
    "font-family:ui-monospace,Menlo,Consolas,monospace}"
    ".err b{display:block;font-family:system-ui,-apple-system,sans-serif;font-size:12px;"
    "text-transform:uppercase;letter-spacing:.04em;margin-bottom:4px;color:#d22f3c}"
    ".foot{color:#88898b;font-size:13px;text-align:center;margin:16px 0 0;line-height:1.45}"
    "</style></head><body><main>"
    "<h1>Muse on your 3DS</h1>"
    "<p class=sub>Paste your muse.ai session cookie to sign the console in.</p>";

static const char PAGE_FORM_B[] =
    "<div class=card><ol>"
    "<li>On a computer, open <b>muse.ai</b> and sign in.</li>"
    "<li>Open the browser developer tools (F12) &rarr; <b>Application</b> &rarr; <b>Cookies</b> &rarr; <b>https://muse.ai</b>.</li>"
    "<li>Copy the value of <code>hatch_sess</code> and paste it below.</li></ol></div>"
    "<div class=card><form method=post action=/save>"
    "<textarea name=cookie placeholder=\"hatch_sess value...\" autofocus></textarea>"
    "<button type=submit>Send to 3DS</button></form></div>"
    "<p class=foot>Your cookie goes straight to the console over your local network and is stored only on its SD card.</p>"
    "</main></body></html>";

static const char PAGE_OK[] =
    "<!doctype html><html><head><meta charset=utf-8>"
    "<meta name=viewport content=\"width=device-width,initial-scale=1\">"
    "<title>Muse for 3DS</title></head><body style=\"font-family:system-ui,-apple-system,sans-serif;"
    "padding:32px 24px;background:#fafafa;color:#0e0f11\">"
    "<div style=\"max-width:520px;margin:0 auto;background:#fff;border-radius:20px;padding:24px;"
    "box-shadow:0 6px 24px rgba(0,0,0,.06)\"><h1 style=\"font-size:24px;margin:0 0 8px\">Saved</h1>"
    "<p style=\"color:#6b6e73;line-height:1.45;margin:0\">Your 3DS is signing in to Muse now. "
    "You can close this page.</p></div></body></html>";

static const char PAGE_BAD[] =
    "<!doctype html><html><head><meta charset=utf-8>"
    "<meta name=viewport content=\"width=device-width,initial-scale=1\">"
    "<title>Muse for 3DS</title></head><body style=\"font-family:system-ui,-apple-system,sans-serif;"
    "padding:32px 24px;background:#fafafa;color:#0e0f11\">"
    "<div style=\"max-width:520px;margin:0 auto;background:#fff;border-radius:20px;padding:24px;"
    "box-shadow:0 6px 24px rgba(0,0,0,.06)\"><h1 style=\"font-size:24px;margin:0 0 8px\">"
    "That doesn't look like a cookie</h1>"
    "<p style=\"color:#6b6e73;line-height:1.45;margin:0\">Go back and paste only the value of "
    "<code style=\"background:#f0f0f2;padding:2px 6px;border-radius:6px\">hatch_sess</code>.</p></div></body></html>";

// Send a complete HTTP response. Accepted sockets on the 3DS are non-blocking
// and lwIP's send buffer is only about one segment, so a bare send() loop
// returns a short count / EAGAIN on pages like PAGE_FORM; net_write_all waits
// for POLLOUT and retries until every byte is queued.
static void send_response(int fd, const char *status, const char *ctype, const char *body, size_t len)
{
    char head[256];
    int hl = snprintf(head, sizeof(head),
                      "HTTP/1.1 %s\r\nContent-Type: %s\r\nContent-Length: %u\r\n"
                      "Cache-Control: no-store\r\nConnection: close\r\n\r\n",
                      status, ctype, (unsigned)len);
    if (net_write_all(fd, head, (size_t)hl, 2000) < 0)
        return;
    net_write_all(fd, body, len, 2000);
}

// Half-close and wait (briefly) for the peer to close its side before the fd
// is released, so lwIP flushes the queued response instead of resetting the
// connection on close().
static void finish_response(int fd)
{
    shutdown(fd, SHUT_WR);
    uint32_t deadline = net_now_ms() + 500;
    for (;;) {
        int left = (int32_t)(deadline - net_now_ms());
        if (left <= 0)
            break;
        struct pollfd pfd;
        pfd.fd = fd;
        pfd.events = POLLIN;
        pfd.revents = 0;
        if (poll(&pfd, 1, left) <= 0)
            break;
        char sink[128];
        if (recv(fd, sink, sizeof(sink), 0) <= 0)
            break;
    }
}

// Escape text for HTML body content (the error string is device/network data).
static void html_escape(const char *in, char *out, size_t cap)
{
    size_t w = 0;
    for (const char *p = in; *p && w + 7 < cap; p++) {
        const char *rep = NULL;
        switch (*p) {
        case '&': rep = "&amp;"; break;
        case '<': rep = "&lt;"; break;
        case '>': rep = "&gt;"; break;
        case '"': rep = "&quot;"; break;
        case '\'': rep = "&#39;"; break;
        default: break;
        }
        if (rep) {
            size_t n = strlen(rep);
            memcpy(out + w, rep, n);
            w += n;
        } else {
            out[w++] = *p;
        }
    }
    out[w] = '\0';
}

// GET / - the sign-in form, with the last connection error shown above it so
// a failed sign-in attempt can be diagnosed from a browser.
static void send_form_page(int fd)
{
    char esc[1600];
    html_escape(g_last_error, esc, sizeof(esc));
    char errcard[1792];
    errcard[0] = '\0';
    if (esc[0])
        snprintf(errcard, sizeof(errcard),
                 "<div class=err><b>Last connection error</b>%s</div>", esc);
    size_t cap = strlen(PAGE_FORM_A) + strlen(errcard) + strlen(PAGE_FORM_B) + 1;
    char *page = (char *)malloc(cap);
    if (!page)
        return;
    int n = snprintf(page, cap, "%s%s%s", PAGE_FORM_A, errcard, PAGE_FORM_B);
    if (n > 0)
        send_response(fd, "200 OK", "text/html; charset=utf-8", page, (size_t)n);
    free(page);
}

// GET /diag - plain-text diagnostics for remote triage: build id, the last
// connection error, and the tail of sdmc:/muse/app.log.
static void send_diag(int fd)
{
    const size_t cap = DIAG_LOG_TAIL + 512;
    char *buf = (char *)malloc(cap);
    if (!buf)
        return;
    int n = snprintf(buf, cap, "version: v" MUSE_APP_VERSION " %s\nerror: %s\n--- app.log (tail) ---\n",
                     MUSE_BUILD_VERSION, g_last_error[0] ? g_last_error : "(none)");
    if (n < 0)
        n = 0;
    FILE *f = fopen("sdmc:/muse/app.log", "rb");
    if (f) {
        if (fseek(f, 0, SEEK_END) == 0) {
            long sz = ftell(f);
            long start = sz > DIAG_LOG_TAIL ? sz - DIAG_LOG_TAIL : 0;
            if (sz > 0 && fseek(f, start, SEEK_SET) == 0) {
                size_t got = fread(buf + n, 1, DIAG_LOG_TAIL, f);
                n += (int)got;
            }
        }
        fclose(f);
    } else {
        int m = snprintf(buf + n, cap - (size_t)n, "(no sdmc:/muse/app.log)\n");
        if (m > 0)
            n += m;
    }
    if ((size_t)n > cap)
        n = (int)cap;
    send_response(fd, "200 OK", "text/plain; charset=utf-8", buf, (size_t)n);
    free(buf);
}

static int hexval(int c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    return -1;
}

// Extract "cookie=" value from an application/x-www-form-urlencoded body.
static void form_decode_cookie(const char *body, size_t len, char *out, size_t cap)
{
    out[0] = '\0';
    size_t i = 0;
    while (i < len) {
        // find next pair
        size_t start = i;
        while (i < len && body[i] != '&')
            i++;
        size_t end = i;
        if (i < len)
            i++;
        if (end - start > 7 && strncmp(body + start, "cookie=", 7) == 0) {
            size_t w = 0;
            for (size_t k = start + 7; k < end && w + 1 < cap; k++) {
                char c = body[k];
                if (c == '+') {
                    out[w++] = ' ';
                } else if (c == '%' && k + 2 < end) {
                    int hi = hexval((unsigned char)body[k + 1]);
                    int lo = hexval((unsigned char)body[k + 2]);
                    if (hi >= 0 && lo >= 0) {
                        out[w++] = (char)((hi << 4) | lo);
                        k += 2;
                    } else {
                        out[w++] = c;
                    }
                } else {
                    out[w++] = c;
                }
            }
            out[w] = '\0';
            return;
        }
    }
}

int signin_server_start(int port)
{
    if (g_listen_fd >= 0)
        return 0;
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0)
        return -1;
    int yes = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons((unsigned short)port);
    addr.sin_addr.s_addr = INADDR_ANY;
    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        close(fd);
        return -2;
    }
    if (listen(fd, 4) != 0) {
        close(fd);
        return -3;
    }
    int flags = fcntl(fd, F_GETFL, 0);
    fcntl(fd, F_SETFL, flags | O_NONBLOCK);
    g_listen_fd = fd;
    return 0;
}

void signin_server_stop(void)
{
    if (g_listen_fd >= 0) {
        close(g_listen_fd);
        g_listen_fd = -1;
    }
}

int signin_server_poll(void)
{
    if (g_listen_fd < 0)
        return 0;
    int got_cookie = 0;
    for (;;) {
        struct sockaddr_in peer;
        socklen_t plen = sizeof(peer);
        int cfd = accept(g_listen_fd, (struct sockaddr *)&peer, &plen);
        if (cfd < 0)
            break;

        // Read the request (small; wait up to ~1.5 s for it to complete).
        char req[16384];
        size_t have = 0;
        int content_len = 0;
        int header_done = -1;
        uint32_t deadline = net_now_ms() + 1500;
        while (have + 1 < sizeof(req)) {
            if ((int32_t)(deadline - net_now_ms()) <= 0)
                break;
            struct pollfd pfd;
            pfd.fd = cfd;
            pfd.events = POLLIN;
            pfd.revents = 0;
            if (poll(&pfd, 1, 100) <= 0)
                continue;
            int n = recv(cfd, req + have, sizeof(req) - 1 - have, 0);
            if (n <= 0)
                break;
            have += (size_t)n;
            req[have] = '\0';
            if (header_done < 0) {
                char *p = strstr(req, "\r\n\r\n");
                if (p) {
                    header_done = (int)(p - req) + 4;
                    char *cl = NULL;
                    // case-insensitive search for Content-Length
                    for (char *q = req; q < p; q++) {
                        if ((q == req || q[-1] == '\n') &&
                            (q[0] == 'C' || q[0] == 'c') &&
                            strncasecmp(q, "content-length:", 15) == 0) {
                            cl = q + 15;
                            break;
                        }
                    }
                    if (cl)
                        content_len = atoi(cl);
                }
            }
            if (header_done >= 0 && have >= (size_t)header_done + (size_t)content_len)
                break;
        }
        req[have] = '\0';

        if (header_done > 0) {
            int is_post = strncmp(req, "POST ", 5) == 0;
            char *body = req + header_done;
            size_t body_have = have > (size_t)header_done ? have - (size_t)header_done : 0;
            if (is_post && strstr(req, "/save")) {
                char cookie[MUSE_COOKIE_MAX];
                form_decode_cookie(body, body_have, cookie, sizeof(cookie));
                if (muse_cookie_valid(cookie) && muse_cookie_save(cookie) == 0) {
                    send_response(cfd, "200 OK", "text/html; charset=utf-8", PAGE_OK, sizeof(PAGE_OK) - 1);
                    got_cookie = 1;
                } else {
                    send_response(cfd, "400 Bad Request", "text/html; charset=utf-8", PAGE_BAD, sizeof(PAGE_BAD) - 1);
                }
            } else if (strncmp(req, "GET /diag", 9) == 0) {
                send_diag(cfd);
            } else if (strncmp(req, "GET ", 4) == 0) {
                send_form_page(cfd);
            } else {
                send_response(cfd, "404 Not Found", "text/plain", "not found", 9);
            }
        }
        if (header_done > 0)
            finish_response(cfd);
        close(cfd);
        if (got_cookie)
            break;
    }
    return got_cookie;
}
