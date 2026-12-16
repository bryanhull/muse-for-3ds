#ifndef MUSE_UI_H
#define MUSE_UI_H

#include <stddef.h>

typedef struct {
    int status;             // muse_status_t
    char detail[96];
    int connected;
    int signin_active;
    int have_cookie;
    char error[200];
    char last_log[96];
    char signin_url[80];    // e.g. "http://192.168.86.15:8080/"
    int recording;          // 1 while L/R is held and the mic is sampling
    float record_level;     // 0..1 recent mic level (for the meter)
    unsigned record_ms;     // how long the current recording has run
    int autorotate;         // 1 when the motion sensor drives the rotation
} ui_state_t;

void ui_init(void);
void ui_shutdown(void);

// Draw both screens for the current state. now_ms drives animations.
void ui_draw(const ui_state_t *st, unsigned now_ms);

// Chat history owned by the UI.
void ui_history_push(int role, const char *text); // role 0 = user, 1 = Muse
// Replace the text of the newest bubble if its role matches (used when a
// voice note's transcript replaces the "Voice note" placeholder), else push.
void ui_history_update_last(int role, const char *text);
void ui_stream_begin(void);
void ui_stream_append(const char *text);
void ui_stream_reset(void);
void ui_history_clear(void);

// Returns 1 if the key was consumed (chat scrolling). Up/down scroll the chat
// (D-pad, Circle Pad or C-Stick; holding repeats) and right jumps back to the
// newest message.
int ui_handle_input(unsigned keys_down, unsigned keys_held, unsigned now_ms);

// Touch-screen input on the bottom screen, in physical screen pixels
// (px 0..319, py 0..239); down/held/up mirror the KEY_TOUCH edges. Dragging
// scrolls the chat; tapping the "Newest" chip jumps back to the latest message.
void ui_handle_touch(int down, int held, int up, int px, int py);

// Screen rotation for holding the console sideways (L/R under the thumbs):
// 0 = upright, 1 = rotated 90 deg clockwise (console turned clockwise, top
// screen on the right), 2 = rotated 90 deg counter-clockwise. Both screens
// turn together. ui_cycle_rotation() steps 0 -> 1 -> 2 -> 0 and remembers
// the choice in sdmc:/muse/rotation.txt.
void ui_set_rotation(int rot);
int ui_get_rotation(void);
void ui_cycle_rotation(void);

// Transient snackbar above the input bar (e.g. "Auto-rotate on  •  ZL toggles").
// Visible for a couple of seconds from now_ms, then fades out.
void ui_toast(const char *text, unsigned now_ms);

#endif
