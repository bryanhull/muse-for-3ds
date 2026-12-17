// net.c - 3DS SOC socket helpers.

#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <errno.h>
#include <fcntl.h>
#include <malloc.h>

#include <sys/types.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <poll.h>
#include <unistd.h>

#include <3ds.h>

#include "net.h"

#ifndef SOC_ALIGN
#define SOC_ALIGN 0x1000
#endif
#ifndef SOC_BUFFERSIZE
#define SOC_BUFFERSIZE 0x100000
#endif

static u32 *s_soc_buffer = NULL;
static int s_soc_ready = 0;
static char s_conn_err[160] = "";

const char *net_last_connect_error(void)
{
    return s_conn_err;
}

int net_init(void)
{
    if (s_soc_ready)
        return 0;
    s_soc_buffer = (u32 *)memalign(SOC_ALIGN, SOC_BUFFERSIZE);
    if (!s_soc_buffer)
        return -1;
    if (R_FAILED(socInit(s_soc_buffer, SOC_BUFFERSIZE))) {
        free(s_soc_buffer);
        s_soc_buffer = NULL;
        return -2;
    }
    s_soc_ready = 1;
    return 0;
}

void net_exit(void)
{
    if (s_soc_ready) {
        socExit();
        s_soc_ready = 0;
        free(s_soc_buffer);
        s_soc_buffer = NULL;
    }
}

int net_resolve(const char *host, char *ip_out, size_t cap)
{
    struct addrinfo hints;
    struct addrinfo *res = NULL;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    int rc = getaddrinfo(host, NULL, &hints, &res);
    if (rc != 0 || !res)
        return -1;
    struct sockaddr_in *sin = (struct sockaddr_in *)res->ai_addr;
    const char *s = inet_ntoa(sin->sin_addr);
    if (!s) {
        freeaddrinfo(res);
        return -1;
    }
    snprintf(ip_out, cap, "%s", s);
    freeaddrinfo(res);
    return 0;
}

uint32_t net_now_ms(void)
{
    return osGetTime() & 0xFFFFFFFFu;
}

int net_tcp_connect(const char *host, int port, int timeout_ms)
{
    s_conn_err[0] = '\0';
    char ip[64];
    if (net_resolve(host, ip, sizeof(ip)) != 0) {
        snprintf(s_conn_err, sizeof(s_conn_err), "DNS resolve failed for %s", host);
        return -1;
    }

    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
        snprintf(s_conn_err, sizeof(s_conn_err), "%s: socket() failed errno=%d", ip, errno);
        return -1;
    }

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons((u16)port);
    addr.sin_addr.s_addr = inet_addr(ip);

    int flags = fcntl(fd, F_GETFL, 0);
    if (flags >= 0)
        fcntl(fd, F_SETFL, flags | O_NONBLOCK);

    int rc = connect(fd, (struct sockaddr *)&addr, sizeof(addr));
    if (rc != 0) {
        int ce = errno;
        if (ce != EINPROGRESS && ce != EWOULDBLOCK) {
            snprintf(s_conn_err, sizeof(s_conn_err), "%s:%d connect() failed errno=%d", ip, port, ce);
            close(fd);
            return -1;
        }
        // On the 3DS's lwIP SOC service, poll(POLLOUT) can report a
        // connecting socket as writable before the handshake has finished,
        // and getsockopt(SO_ERROR) then still reports -26 (EINPROGRESS)
        // instead of 0 (RetroArch hits the same thing; see libretro issue
        // #14381). So treat SO_ERROR as advisory and ask the socket itself
        // with getpeername() until the connect really completes or the
        // timeout runs out.
        uint32_t start = net_now_ms();
        for (;;) {
            int32_t elapsed = (int32_t)(net_now_ms() - start);
            int left = timeout_ms - elapsed;
            if (left <= 0) {
                snprintf(s_conn_err, sizeof(s_conn_err), "%s:%d connect timed out after %d ms", ip, port,
                         timeout_ms);
                close(fd);
                return -1;
            }
            struct pollfd pfd;
            pfd.fd = fd;
            pfd.events = POLLOUT;
            pfd.revents = 0;
            int pr = poll(&pfd, 1, left > 100 ? 100 : left);
            if (pr < 0) {
                snprintf(s_conn_err, sizeof(s_conn_err), "%s:%d poll() failed errno=%d", ip, port, errno);
                close(fd);
                return -1;
            }

            struct sockaddr_in peer;
            socklen_t plen = sizeof(peer);
            if (getpeername(fd, (struct sockaddr *)&peer, &plen) == 0)
                break;

            int soerr = 0;
            socklen_t slen = sizeof(soerr);
            int gsr = getsockopt(fd, SOL_SOCKET, SO_ERROR, &soerr, &slen);
            // -26 is the SOC service's negated EINPROGRESS code; EINPROGRESS
            // covers stacks that return a plain errno. Anything else non-zero
            // is a real connect failure.
            if (gsr == 0 && soerr != 0 && soerr != -26 && soerr != EINPROGRESS) {
                snprintf(s_conn_err, sizeof(s_conn_err), "%s:%d connect error=%d (revents=0x%x)", ip, port,
                         soerr, (unsigned)pfd.revents);
                close(fd);
                return -1;
            }
            if (gsr == 0 && (pfd.revents & (POLLERR | POLLHUP)) && soerr == 0) {
                snprintf(s_conn_err, sizeof(s_conn_err), "%s:%d connect failed (revents=0x%x)", ip, port,
                         (unsigned)pfd.revents);
                close(fd);
                return -1;
            }
            // Still in progress: give the Wi-Fi stack a tick before asking
            // again (poll may keep returning POLLOUT immediately).
            svcSleepThread(10000000LL); // 10 ms
        }
    }

    if (flags >= 0)
        fcntl(fd, F_SETFL, flags);

    int one = 1;
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
    return fd;
}

void net_close(int fd)
{
    if (fd >= 0)
        close(fd);
}

int net_write_all(int fd, const void *buf, size_t len, int timeout_ms)
{
    const unsigned char *p = (const unsigned char *)buf;
    size_t sent = 0;
    uint32_t start = net_now_ms();
    while (sent < len) {
        struct pollfd pfd;
        pfd.fd = fd;
        pfd.events = POLLOUT;
        pfd.revents = 0;
        int pr = poll(&pfd, 1, timeout_ms);
        if (pr <= 0)
            return -1;
        int n = send(fd, p + sent, len - sent, 0);
        if (n <= 0) {
            if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
                continue;
            return -1;
        }
        sent += (size_t)n;
        if ((int32_t)(net_now_ms() - start) > timeout_ms)
            return -1;
    }
    return (int)sent;
}

int net_read_some(int fd, void *buf, size_t len, int timeout_ms)
{
    struct pollfd pfd;
    pfd.fd = fd;
    pfd.events = POLLIN;
    pfd.revents = 0;
    int pr = poll(&pfd, 1, timeout_ms);
    if (pr == 0)
        return 0;
    if (pr < 0)
        return -1;
    int n = recv(fd, buf, len, 0);
    if (n <= 0) {
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
            return 0;
        return -1;
    }
    return n;
}

int net_local_ip(char *out, size_t cap)
{
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0)
        return -1;
    struct sockaddr_in dst;
    memset(&dst, 0, sizeof(dst));
    dst.sin_family = AF_INET;
    dst.sin_port = htons(80);
    dst.sin_addr.s_addr = inet_addr("8.8.8.8");
    if (connect(fd, (struct sockaddr *)&dst, sizeof(dst)) != 0) {
        close(fd);
        return -1;
    }
    struct sockaddr_in local;
    socklen_t slen = sizeof(local);
    if (getsockname(fd, (struct sockaddr *)&local, &slen) != 0) {
        close(fd);
        return -1;
    }
    close(fd);
    const char *s = inet_ntoa(local.sin_addr);
    if (!s)
        return -1;
    snprintf(out, cap, "%s", s);
    return 0;
}
