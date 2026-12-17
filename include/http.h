#ifndef MUSE_HTTP_H
#define MUSE_HTTP_H

#include <stddef.h>

typedef struct {
    int status;        // HTTP status code, 0 if transport failed
    char *body;        // malloc'd, NUL terminated (may be NULL when empty)
    size_t body_len;
} http_response_t;

// Performs one HTTPS request over a fresh connection (Connection: close).
// headers is an array of "Key: Value" strings, NULL-terminated (may be NULL).
// body/body_len may be NULL/0 for GET.
// Returns 0 when a full HTTP response was received (resp->status set),
// negative on transport/TLS failure.
int https_request(const char *host, const char *method, const char *path,
                  const char *const *headers, const char *body, size_t body_len,
                  http_response_t *resp);

void http_response_free(http_response_t *resp);

// Human-readable detail for the most recent https_request() transport failure.
const char *http_last_error(void);

// Percent-encode value into out (encodeURIComponent set: A-Z a-z 0-9 - _ . ! ~ * ' ( )).
// Returns length written or -1 if it does not fit (including NUL).
int http_url_encode(const char *value, char *out, size_t cap);

#endif
