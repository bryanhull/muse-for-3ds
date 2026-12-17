#ifndef MUSE_WS_H
#define MUSE_WS_H

#include <stddef.h>
#include <stdint.h>

#include "tls.h"

#define WS_RX_CAP (160 * 1024)

typedef struct {
    tls_t *tls;
    uint8_t *rx;      // buffered raw bytes from the TLS stream
    size_t rx_len;
    int closed;
    int close_code;        // WebSocket close status code (0 if none received)
    char close_reason[124]; // close reason text (printable, NUL-terminated)
    uint8_t *frag;         // fragmented data message being assembled
    size_t frag_len;
    size_t frag_cap;
    int in_frag;
} ws_t;

// Perform the WebSocket upgrade on an open TLS connection.
// path must already include the query string. extra_headers may be NULL or a
// CRLF-terminated string appended to the request headers.
// Returns 0 on 101 Switching Protocols, the HTTP status code if the server
// answered something else, or -1 on transport/protocol failure.
int ws_connect(ws_t *ws, tls_t *tls, const char *host, const char *path,
               const char *extra_headers, int timeout_ms);

// One-line summary of the last ws_connect() response head (status line and
// x-hatch-resolution-status header when present), for error messages.
const char *ws_last_response(void);

void ws_free(ws_t *ws);

// Send one masked binary frame.
int ws_send_binary(ws_t *ws, const uint8_t *data, size_t len);

// Send a masked ping (empty payload).
int ws_send_ping(ws_t *ws);

// Receive one complete data message (reassembling continuation frames).
// Returns >0 payload length copied into buf, 0 on timeout (any partially
// received frame stays buffered and is resumed on the next call), -1 on
// close/error, -3 if the message does not fit in cap.
int ws_recv(ws_t *ws, uint8_t *buf, size_t cap, int timeout_ms);

#endif
