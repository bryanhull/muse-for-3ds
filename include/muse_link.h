#ifndef MUSE_LINK_H
#define MUSE_LINK_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    MUSE_STATUS_IDLE = 0,
    MUSE_STATUS_SIGNING_IN,
    MUSE_STATUS_CONNECTING,
    MUSE_STATUS_READY,
    MUSE_STATUS_THINKING,
    MUSE_STATUS_ERROR,
} muse_status_t;

typedef struct {
    void (*on_status)(int status, const char *detail);
    void (*on_reply_delta)(const char *text);       // assistant text chunk
    void (*on_reply_done)(const char *full_text);   // one assistant message finished
    void (*on_log)(const char *line);               // diagnostic line
    void (*on_heard)(const char *text);             // voice-note transcript
} muse_callbacks_t;

void muse_link_set_callbacks(const muse_callbacks_t *cbs);

// --- cookie storage (sdmc:/muse/cookie.txt) ---
// hatch_sess values are long opaque tokens (observed ~920 chars, URL-encoded
// ":" included), so allow plenty of headroom everywhere a cookie is buffered.
#define MUSE_COOKIE_MAX 2048
int muse_cookie_valid(const char *cookie);
int muse_cookie_load(char *out, size_t cap);   // 1 found, 0 missing
int muse_cookie_save(const char *cookie);      // 0 ok, <0 error

// Web chain (blocking): GET /api/session + POST /api/hatch/token.
// Returns 0 ok; -1 auth rejected (401/403); -2 network/protocol error.
int muse_web_signin(const char *cookie, char *err, size_t err_cap);

// Full session connect (blocking): TLS -> WS upgrade -> Noise XX ->
// POST /link-control -> link.register -> POST /chat/subscribe.
// Returns 0 ok, -1 failure (err filled).
int muse_connect(char *err, size_t err_cap);
void muse_disconnect(void);

// Pump inbound traffic for up to timeout_ms.
// Returns 0 ok (including timeout), -1 connection lost.
int muse_poll(int timeout_ms);

// Send a chat message on /chat/stream. Returns 0 ok, -1 failure.
int muse_send_chat(const char *text);

// Send a voice note: mono 16-bit PCM recorded at MUSE_VOICE_RATE Hz.
// Posts the WAV as an audio/wav item on /chat/stream; the transcript and the
// reply arrive on the existing /chat/subscribe stream (on_heard / on_reply_*).
// Returns 0 ok, -1 failure.
#define MUSE_VOICE_RATE 16364
int muse_send_voice(const int16_t *pcm, size_t samples);

// Locally abandon the active turn (e.g. after a reply timeout).
void muse_cancel_turn(void);

int muse_is_connected(void);

#ifdef __cplusplus
}
#endif

#endif
