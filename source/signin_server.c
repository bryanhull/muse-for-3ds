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

static int g_listen_fd = -1;

static const char PAGE_FORM[] =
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
    ".foot{color:#88898b;font-size:13px;text-align:center;margin:16px 0 0;line-height:1.45}"
    "</style></head><body><main>"
    "<h1>Muse on your 3DS</h1>"
    "<p class=sub>Paste your muse.ai session cookie to sign the console in.</p>"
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

static int send_all(int fd, const char *data, size_t len)
{
    size_t off = 0;
    while (off < len) {
        int n = send(fd, data + off, len - off, 0);
        if (n <= 0)
            return -1;
        off += (size_t)n;
    }
    return 0;
}

static void send_response(int fd, const char *status, const char *ctype, const char *body, size_t len)
{
    char head[256];
    int hl = snprintf(head, sizeof(head),
                      "HTTP/1.1 %s\r\nContent-Type: %s\r\nContent-Length: %u\r\n"
                      "Cache-Control: no-store\r\nConnection: close\r\n\r\n",
                      status, ctype, (unsigned)len);
    if (send_all(fd, head, (size_t)hl) == 0)
        send_all(fd, body, len);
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
            } else if (strncmp(req, "GET ", 4) == 0) {
                send_response(cfd, "200 OK", "text/html; charset=utf-8", PAGE_FORM, sizeof(PAGE_FORM) - 1);
            } else {
                send_response(cfd, "404 Not Found", "text/plain", "not found", 9);
            }
        }
        close(cfd);
        if (got_cookie)
            break;
    }
    return got_cookie;
}
