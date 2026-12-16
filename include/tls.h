#ifndef MUSE_TLS_H
#define MUSE_TLS_H

#include <stddef.h>
#include <stdint.h>

#include "mbedtls/ssl.h"
#include "mbedtls/x509_crt.h"
#include "mbedtls/ctr_drbg.h"
#include "mbedtls/entropy.h"

typedef struct {
    mbedtls_ssl_context ssl;
    mbedtls_ssl_config conf;
    mbedtls_x509_crt ca;
    mbedtls_ctr_drbg_context drbg;
    mbedtls_entropy_context entropy;
    int fd;
    int started;
    int have_ca;
    int have_drbg;
    int read_timeout_ms; // how long a single socket read may wait (see tls_read_some)
} tls_t;

// Set up a TLS client connection over an already-connected TCP socket.
// hostname is used for SNI and certificate verification.
// Returns 0 on success, negative mbedtls error (or -1) on failure.
int tls_connect(tls_t *t, int fd, const char *hostname);

// Write all bytes. Returns bytes written or -1.
int tls_write_all(tls_t *t, const void *buf, size_t len, int timeout_ms);

// Read up to len bytes.
// Returns >0 bytes read, 0 on timeout (no data yet), -1 on orderly close, -2 on error.
int tls_read_some(tls_t *t, void *buf, size_t len, int timeout_ms);

// Tear down the TLS state (does not close the socket).
void tls_close(tls_t *t);

// Human-readable description of the last TLS error.
const char *tls_last_error(void);
void tls_set_error(const char *fmt, ...);

#endif
