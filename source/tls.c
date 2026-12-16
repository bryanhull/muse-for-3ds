// tls.c - mbedTLS client wrapper for the 3DS.

#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <errno.h>

#include "mbedtls/ssl.h"
#include "mbedtls/x509_crt.h"
#include "mbedtls/ctr_drbg.h"
#include "mbedtls/entropy.h"
#include "mbedtls/error.h"
#include "mbedtls/net_sockets.h"

#include "tls.h"
#include "net.h"
#include "ca_certs.h"

static char s_last_error[160] = "";

void tls_set_error(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(s_last_error, sizeof(s_last_error), fmt, ap);
    va_end(ap);
}

const char *tls_last_error(void)
{
    return s_last_error;
}

static void format_mbed_error(const char *what, int rc)
{
    char buf[96];
    mbedtls_strerror(rc, buf, sizeof(buf));
    snprintf(s_last_error, sizeof(s_last_error), "%s: -0x%04X %s", what, (unsigned)(-rc), buf);
}

static int bio_send(void *ctx, const unsigned char *buf, size_t len)
{
    tls_t *t = (tls_t *)ctx;
    int n = net_write_all(t->fd, buf, len, 15000);
    if (n < 0)
        return MBEDTLS_ERR_SSL_WANT_WRITE;
    return n;
}

static int bio_recv(void *ctx, unsigned char *buf, size_t len)
{
    tls_t *t = (tls_t *)ctx;
    // Wait at most read_timeout_ms: tls_read_some() lowers it to the caller's
    // budget so a poll-driven read never stalls the UI loop for 15 seconds.
    int n = net_read_some(t->fd, buf, len, t->read_timeout_ms);
    if (n == 0)
        return MBEDTLS_ERR_SSL_WANT_READ;
    if (n < 0)
        return 0; // orderly close / error
    return n;
}

int tls_connect(tls_t *t, int fd, const char *hostname)
{
    int rc;

    memset(t, 0, sizeof(*t));
    t->fd = fd;
    t->read_timeout_ms = 15000; // handshake / blocking reads before the poll loop
    mbedtls_ssl_init(&t->ssl);
    mbedtls_ssl_config_init(&t->conf);
    mbedtls_x509_crt_init(&t->ca);
    mbedtls_ctr_drbg_init(&t->drbg);
    mbedtls_entropy_init(&t->entropy);
    t->started = 1;

    rc = mbedtls_x509_crt_parse(&t->ca, ca_digicert_global_root_g2, sizeof(ca_digicert_global_root_g2));
    if (rc != 0) {
        format_mbed_error("parse DigiCert G2", rc);
        goto fail;
    }
    rc = mbedtls_x509_crt_parse(&t->ca, ca_gts_root_r4, sizeof(ca_gts_root_r4));
    if (rc != 0) {
        format_mbed_error("parse GTS R4", rc);
        goto fail;
    }
    t->have_ca = 1;

    static const char *pers = "muse3ds";
    rc = mbedtls_ctr_drbg_seed(&t->drbg, mbedtls_entropy_func, &t->entropy,
                               (const unsigned char *)pers, strlen(pers));
    if (rc != 0) {
        format_mbed_error("drbg seed", rc);
        goto fail;
    }
    t->have_drbg = 1;

    rc = mbedtls_ssl_config_defaults(&t->conf, MBEDTLS_SSL_IS_CLIENT,
                                     MBEDTLS_SSL_TRANSPORT_STREAM,
                                     MBEDTLS_SSL_PRESET_DEFAULT);
    if (rc != 0) {
        format_mbed_error("config defaults", rc);
        goto fail;
    }
    mbedtls_ssl_conf_authmode(&t->conf, MBEDTLS_SSL_VERIFY_REQUIRED);
    mbedtls_ssl_conf_ca_chain(&t->conf, &t->ca, NULL);
    mbedtls_ssl_conf_rng(&t->conf, mbedtls_ctr_drbg_random, &t->drbg);

    rc = mbedtls_ssl_setup(&t->ssl, &t->conf);
    if (rc != 0) {
        format_mbed_error("ssl setup", rc);
        goto fail;
    }
    rc = mbedtls_ssl_set_hostname(&t->ssl, hostname);
    if (rc != 0) {
        format_mbed_error("set hostname", rc);
        goto fail;
    }
    mbedtls_ssl_set_bio(&t->ssl, t, bio_send, bio_recv, NULL);

    uint32_t start = net_now_ms();
    while ((rc = mbedtls_ssl_handshake(&t->ssl)) != 0) {
        if (rc == MBEDTLS_ERR_SSL_WANT_READ || rc == MBEDTLS_ERR_SSL_WANT_WRITE) {
            if ((int32_t)(net_now_ms() - start) > 30000) {
                tls_set_error("handshake timeout");
                goto fail;
            }
            continue;
        }
        format_mbed_error("handshake", rc);
        goto fail;
    }
    return 0;

fail:
    return -1;
}

int tls_write_all(tls_t *t, const void *buf, size_t len, int timeout_ms)
{
    const unsigned char *p = (const unsigned char *)buf;
    size_t sent = 0;
    uint32_t start = net_now_ms();
    while (sent < len) {
        int rc = mbedtls_ssl_write(&t->ssl, p + sent, len - sent);
        if (rc > 0) {
            sent += (size_t)rc;
            continue;
        }
        if (rc == MBEDTLS_ERR_SSL_WANT_READ || rc == MBEDTLS_ERR_SSL_WANT_WRITE) {
            if ((int32_t)(net_now_ms() - start) > timeout_ms) {
                tls_set_error("write timeout");
                return -1;
            }
            continue;
        }
        format_mbed_error("write", rc);
        return -1;
    }
    return (int)sent;
}

int tls_read_some(tls_t *t, void *buf, size_t len, int timeout_ms)
{
    uint32_t start = net_now_ms();
    if (timeout_ms < 0)
        timeout_ms = 0;
    for (;;) {
        // Give the socket read only what is left of the caller's budget, so
        // e.g. ws_recv(..., 16) returns within ~16 ms when no data arrives.
        int elapsed = (int)(net_now_ms() - start);
        int remaining = timeout_ms - elapsed;
        t->read_timeout_ms = remaining > 1 ? remaining : 1;
        int rc = mbedtls_ssl_read(&t->ssl, (unsigned char *)buf, len);
        if (rc > 0)
            return rc;
        if (rc == 0)
            return -1;
        if (rc == MBEDTLS_ERR_SSL_WANT_READ || rc == MBEDTLS_ERR_SSL_WANT_WRITE) {
            if ((int)(net_now_ms() - start) >= timeout_ms)
                return 0;
            continue;
        }
        if (rc == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY)
            return -1;
        format_mbed_error("read", rc);
        return -2;
    }
}

void tls_close(tls_t *t)
{
    if (!t->started)
        return;
    mbedtls_ssl_close_notify(&t->ssl);
    mbedtls_ssl_free(&t->ssl);
    mbedtls_ssl_config_free(&t->conf);
    if (t->have_ca)
        mbedtls_x509_crt_free(&t->ca);
    if (t->have_drbg) {
        mbedtls_ctr_drbg_free(&t->drbg);
        mbedtls_entropy_free(&t->entropy);
    }
    t->started = 0;
}
