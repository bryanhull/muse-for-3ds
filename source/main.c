// muse-for-3ds - Meta Muse chat client + gadget for the Nintendo 3DS.
//
// Flow:
//   first run  -> a LAN page (QR on the top screen) asks for the hatch_sess
//                 cookie from muse.ai
//   every run  -> web chain (muse.ai) -> hatch.metaaivm.com /v1/noise
//                 WebSocket + Noise XX -> link.register -> /chat/subscribe
//   chat       -> A opens the software keyboard, /chat/stream sends the text,
//                 replies stream back over /chat/subscribe
//   voice      -> hold L or R to record the mic, release to send a voice note
//                 (base64 WAV on /chat/stream); the transcript arrives as a
//                 message.user row on /chat/subscribe

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <sys/stat.h>

#include <3ds.h>

#include "avatar.h"
#include "muse_link.h"
#include "motion.h"
#include "net.h"
#include "platform.h"
#include "signin_server.h"
#include "ui.h"
#include "voice.h"

#define SIGNIN_PORT 8080

static ui_state_t g_ui;
static FILE *g_logfile = NULL;

// Battery indicator (PTMU charge bars 0..5 + charging flag), refreshed every
// few seconds and shown at the top-right of the top screen.
static int g_ptmu_ok = 0;
static int g_ptmu_failed = 0;
static unsigned g_batt_poll_ms = 0;

// Screen rotation settings (sdmc:/muse/rotation.txt holds the manual
// orientation, autorotate.txt the motion-sensor toggle).
static int g_autorotate = 0;
static const char *AUTOROT_FILE = "sdmc:/muse/autorotate.txt";

// Push-to-talk state (hold L or R while connected to record a voice note).
static int g_ptt_recording = 0; // mic is sampling this press
static int g_ptt_latched = 0;   // auto-finished at max length; wait for release
static int g_voice_turn = 0;    // a voice note is awaiting transcript/reply
static unsigned g_voice_sent_ms = 0;

// Side chats: cached picker rows and the "brand-new side chat" flag (its first
// message creates it on the server, until then it has no history).
static ui_chat_item_t g_chat_items[UI_MAX_CHATS];
static int g_chat_n = 0;
static int g_side_new = 0;

static void filelog(const char *fmt, ...)
{
    if (!g_logfile)
        return;
    va_list ap;
    va_start(ap, fmt);
    vfprintf(g_logfile, fmt, ap);
    va_end(ap);
    fputc('\n', g_logfile);
    fflush(g_logfile);
}

static void battery_poll(unsigned now_ms, int force)
{
    if (!g_ptmu_ok) {
        if (g_ptmu_failed)
            return;
        if (R_FAILED(ptmuInit())) {
            g_ptmu_failed = 1;
            filelog("battery: ptmu unavailable");
            return;
        }
        g_ptmu_ok = 1;
    }
    if (!force && (int32_t)(now_ms - g_batt_poll_ms) < 5000)
        return;
    g_batt_poll_ms = now_ms;
    u8 lvl = 0, chg = 0;
    if (R_SUCCEEDED(PTMU_GetBatteryLevel(&lvl)) && lvl <= 5)
        g_ui.battery_level = (int)lvl;
    if (R_SUCCEEDED(PTMU_GetBatteryChargeState(&chg)))
        g_ui.battery_charging = chg ? 1 : 0;
}

static void update_signin_url(void)
{
    char ip[64] = "127.0.0.1";
    net_local_ip(ip, sizeof(ip));
    snprintf(g_ui.signin_url, sizeof(g_ui.signin_url), "http://%s:%d/", ip, SIGNIN_PORT);
}

// ---------------------------------------------------------------------------
// link callbacks
// ---------------------------------------------------------------------------

static void on_log(const char *line)
{
    snprintf(g_ui.last_log, sizeof(g_ui.last_log), "%s", line);
    filelog("log: %s", line);
}

static void on_status(int status, const char *detail)
{
    g_ui.status = status;
    snprintf(g_ui.detail, sizeof(g_ui.detail), "%s", detail ? detail : "");
    filelog("status %d: %s", status, detail ? detail : "");
    // Refresh the top screen while the blocking connect steps run.
    ui_draw(&g_ui, net_now_ms());
}

static void on_delta(const char *text)
{
    ui_stream_append(text);
}

static void on_done(const char *full)
{
    g_voice_turn = 0;
    ui_history_push(1, (full && full[0]) ? full : "");
    ui_stream_reset();
}

// Transcript of the voice note: replace the "Voice note" placeholder bubble.
static void on_heard(const char *text)
{
    filelog("heard: %s", text);
    ui_history_update_last(0, text);
    if (g_side_new && text && text[0]) {
        // First turn of a new side chat: title it from the transcript.
        g_side_new = 0;
        char t[96];
        snprintf(t, sizeof(t), "%s", text);
        for (char *p = t; *p; p++)
            if (*p == '\n' || *p == '\r')
                *p = ' ';
        ui_chat_set_active(muse_active_chat_id(), t, 1, 0);
    }
}

static void on_chat_changed(const char *session_id, const char *title, int is_side)
{
    if (!is_side)
        g_side_new = 0;
    ui_chat_set_active(session_id, title, is_side, is_side && g_side_new);
    filelog("active chat: %s (%.40s)%s", is_side ? "side" : "main",
            title ? title : "", g_side_new ? " [new]" : "");
}

// Current Muse avatar arrived (JPEG from the VM Gadget API): decode, show, cache.
static void on_avatar(const uint8_t *jpeg, size_t len, int64_t updated_ms)
{
    avatar_on_fetched(jpeg, len, updated_ms);
}

static void on_history_begin(void)
{
    ui_history_clear();
    ui_stream_reset();
    ui_chat_set_loading(1);
}

static void on_history_msg(int role, const char *text)
{
    ui_history_push(role ? 1 : 0, text ? text : "");
}

static void on_history_end(int count)
{
    ui_chat_set_loading(0);
    filelog("history: %d messages", count);
}

static void on_chats(const muse_chat_info_t *chats, int count, int ok)
{
    memset(g_chat_items, 0, sizeof(g_chat_items));
    g_chat_n = 0;
    if (!ok) {
        ui_chats_set(NULL, 0, 0, 0);
        filelog("chat list failed");
        return;
    }

    // Row 0: "New side chat" action.
    ui_chat_item_t *it = &g_chat_items[g_chat_n++];
    it->is_new = 1;
    snprintf(it->title, sizeof(it->title), "New side chat");

    const char *active_id = muse_active_chat_id();
    int active_side = muse_active_is_side();
    int have_main = 0;

    // Main chat first (the link puts it first, but don't rely on it).
    for (int i = 0; i < count && g_chat_n < UI_MAX_CHATS; i++) {
        const muse_chat_info_t *c = &chats[i];
        if (!c->is_main)
            continue;
        have_main = 1;
        it = &g_chat_items[g_chat_n++];
        snprintf(it->id, sizeof(it->id), "%s", c->id);
        snprintf(it->title, sizeof(it->title), "%s", c->title[0] ? c->title : "Main chat");
        it->is_main = 1;
        it->unread = c->unread;
        it->pinned = c->pinned;
        it->is_current = !active_side;
    }
    if (!have_main && g_chat_n < UI_MAX_CHATS) {
        // No main entry in the list: still offer a way back to it.
        it = &g_chat_items[g_chat_n++];
        it->is_main = 1;
        snprintf(it->title, sizeof(it->title), "Main chat");
        it->is_current = !active_side;
    }

    // Side chats in the order the link sorted them.
    for (int i = 0; i < count && g_chat_n < UI_MAX_CHATS; i++) {
        const muse_chat_info_t *c = &chats[i];
        if (c->is_main)
            continue;
        it = &g_chat_items[g_chat_n++];
        snprintf(it->id, sizeof(it->id), "%s", c->id);
        snprintf(it->title, sizeof(it->title), "%s", c->title[0] ? c->title : "Side chat");
        it->unread = c->unread;
        it->pinned = c->pinned;
        int is_active = active_side && strcmp(c->id, active_id) == 0;
        it->is_current = is_active;
        if (is_active) {
            // Adopt the server's title for the active side chat (also turns a
            // just-created "New side chat" into its real title).
            if (g_side_new) {
                g_side_new = 0;
                ui_chat_set_loading(0);
            }
            if (c->title[0])
                ui_chat_set_active(c->id, c->title, 1, 0);
        }
    }

    ui_chats_set(g_chat_items, g_chat_n, 0, 1);
    filelog("chat list: %d rows", g_chat_n);
}

// Open the picker and ask the gateway for a fresh list.
static void refresh_chat_list(void)
{
    if (muse_list_chats() == 0)
        ui_chats_set(g_chat_items, g_chat_n, 1, 1);
    else
        ui_chats_set(g_chat_items, g_chat_n, 0, 0);
}

static void ptt_abort(void)
{
    if (g_ptt_recording) {
        size_t dropped = 0;
        voice_record_stop(&dropped);
        g_ptt_recording = 0;
        g_ui.recording = 0;
        g_ui.record_level = 0.0f;
        g_ui.record_ms = 0;
    }
    g_ptt_latched = 0;
    g_voice_turn = 0;
}

// ---------------------------------------------------------------------------
// screen rotation: SELECT cycles the manual orientation, ZL toggles
// auto-rotate, and while it is on the accelerometer picks the orientation
// from how the console is held (upright / turned clockwise / counter-clockwise).
// ---------------------------------------------------------------------------

static void save_autorotate(void)
{
    FILE *f = fopen(AUTOROT_FILE, "w");
    if (f) {
        fprintf(f, "%d\n", g_autorotate);
        fclose(f);
    }
}

static void set_autorotate(int on, unsigned now_ms)
{
    g_autorotate = on ? 1 : 0;
    g_ui.autorotate = g_autorotate;
    save_autorotate();
    if (g_autorotate) {
        if (motion_init() != 0)
            filelog("motion: accelerometer unavailable");
        filelog("auto-rotate on");
        ui_toast("Auto-rotate on  \xE2\x80\xA2  ZL toggles", now_ms);
    } else {
        motion_shutdown();
        filelog("auto-rotate off");
        ui_toast("Auto-rotate off", now_ms);
    }
}

static void rotation_step(u32 down)
{
    unsigned now = net_now_ms();
    if (down & KEY_ZL)
        set_autorotate(!g_autorotate, now);
    if (down & KEY_SELECT) {
        // Manual rotation overrides auto-rotate (like turning rotation lock on).
        if (g_autorotate) {
            g_autorotate = 0;
            g_ui.autorotate = 0;
            save_autorotate();
            motion_shutdown();
            filelog("auto-rotate off (manual SELECT)");
            ui_toast("Auto-rotate off", now);
        }
        ui_cycle_rotation();
    }
    if (g_autorotate) {
        int nr = motion_poll(now, ui_get_rotation());
        if (nr >= 0) {
            ui_set_rotation(nr);
            filelog("auto-rotate -> %d", nr);
        }
    }
}

// ---------------------------------------------------------------------------
// actions
// ---------------------------------------------------------------------------

static int ask_input(char *out, size_t cap)
{
    SwkbdState swkbd;
    swkbdInit(&swkbd, SWKBD_TYPE_NORMAL, 2, (int)cap - 1);
    swkbdSetHintText(&swkbd, "Message Muse");
    swkbdSetValidation(&swkbd, SWKBD_NOTEMPTY_NOTBLANK, 0, 0);
    swkbdSetButton(&swkbd, SWKBD_BUTTON_LEFT, "Cancel", false);
    swkbdSetButton(&swkbd, SWKBD_BUTTON_RIGHT, "Send", true);
    static char tmp[1024];
    SwkbdButton b = swkbdInputText(&swkbd, tmp, sizeof(tmp));
    if (b != SWKBD_BUTTON_RIGHT)
        return 0;
    snprintf(out, cap, "%s", tmp);
    return 1;
}

// Open the software keyboard and send whatever the player typed. Shared by the
// A button and a tap on the bottom-screen input pill.
static void compose_and_send(void)
{
    char text[1024];
    if (!ask_input(text, sizeof(text)))
        return;
    ui_history_push(0, text);
    ui_stream_begin();
    if (muse_send_chat(text) != 0) {
        ui_stream_reset();
        ui_history_push(1, "Couldn't send that - try reconnecting with X.");
    } else if (g_side_new) {
        // First message creates the side chat; title it locally.
        g_side_new = 0;
        char t[96];
        snprintf(t, sizeof(t), "%s", text);
        for (char *p = t; *p; p++)
            if (*p == '\n' || *p == '\r')
                *p = ' ';
        ui_chat_set_active(muse_active_chat_id(), t, 1, 0);
    }
}

static void start_signin(void)
{
    if (signin_server_start(SIGNIN_PORT) == 0) {
        g_ui.signin_active = 1;
        on_log("sign-in page ready");
    } else {
        snprintf(g_ui.error, sizeof(g_ui.error), "could not start the sign-in server");
    }
}

static unsigned g_avatar_fetch_ms = 0;

// --- sleeping Muse VM ------------------------------------------------------
// When the gateway answers 502/503/504 the VM is suspended. Ask muse.ai to
// start it (POST /api/hatch/vm/wake, the call the web client makes before it
// dials the gateway) and keep retrying the upgrade from the main loop, showing
// progress on screen, until the VM is up (up to WAKE_MAX_MS).
#define WAKE_MAX_MS (150 * 1000)
#define WAKE_RETRY_MS 3000
static int g_waking = 0;
static unsigned g_wake_started_ms = 0;
static unsigned g_wake_next_ms = 0;
static int g_wake_attempts = 0;

static void wake_failed(const char *msg)
{
    g_waking = 0;
    g_ui.status = MUSE_STATUS_ERROR;
    snprintf(g_ui.error, sizeof(g_ui.error), "%s", msg);
    signin_server_set_error(g_ui.error);
    filelog("vm wake failed: %s", msg);
    on_log("wake failed");
}

// Ask muse.ai to start the VM. Returns 1 when the request was accepted or only
// failed at transport level (keep waiting), 0 when refused (wake_failed set).
static int wake_request(int retry_count)
{
    char werr[96] = "";
    int wrc = muse_wake_vm(retry_count, werr, sizeof(werr));
    if (wrc == 0) {
        signin_server_set_error("");
        return 1;
    }
    if (wrc == -1) {
        char msg[140];
        snprintf(msg, sizeof(msg), "Muse VM is asleep and muse.ai refused to wake it (%.80s)", werr);
        wake_failed(msg);
        return 0;
    }
    filelog("vm wake request failed: %s", werr);
    return 1;
}

static void try_connect(void)
{
    char err[200] = "";
    if (!g_waking) {
        g_ui.error[0] = '\0';
        g_ui.status = MUSE_STATUS_CONNECTING;
        snprintf(g_ui.detail, sizeof(g_ui.detail), "connecting...");
    }
    int rc = muse_connect(err, sizeof(err));
    if (rc == 0) {
        g_waking = 0;
        g_ui.connected = 1;
        g_ui.error[0] = '\0';
        signin_server_set_error("");
        // Refresh the current Muse avatar from the VM's Gadget API.
        avatar_on_connected(muse_vm_id());
        muse_fetch_avatar();
        g_avatar_fetch_ms = net_now_ms();
        return;
    }
    g_ui.connected = 0;
    if (rc == MUSE_CONNECT_ASLEEP) {
        unsigned now = net_now_ms();
        if (!g_waking) {
            g_waking = 1;
            g_wake_started_ms = now;
            g_wake_attempts = 0;
            g_ui.error[0] = '\0';
            g_ui.status = MUSE_STATUS_CONNECTING;
            snprintf(g_ui.detail, sizeof(g_ui.detail), "Waking Muse VM...");
            filelog("vm asleep (%s): asking muse.ai to wake it", err);
            if (wake_request(0))
                g_wake_attempts = 1;
        } else {
            // Still asleep: nudge the wake again with the next retry count.
            filelog("vm still asleep: %s", err);
            if (wake_request(g_wake_attempts))
                g_wake_attempts++;
        }
        if (g_waking) {
            g_wake_next_ms = net_now_ms() + WAKE_RETRY_MS;
            snprintf(g_ui.detail, sizeof(g_ui.detail), "Waking Muse VM...");
        }
    } else {
        g_waking = 0;
        snprintf(g_ui.error, sizeof(g_ui.error), "%s", err[0] ? err : "connection failed");
        signin_server_set_error(g_ui.error);
        filelog("connect failed: %s", g_ui.error);
        on_log("connect failed");
    }
}

// ---------------------------------------------------------------------------
// main
// ---------------------------------------------------------------------------

int main(int argc, char **argv)
{
    (void)argc;
    (void)argv;

    gfxInitDefault();
    ui_init();

    mkdir("sdmc:/muse", 0777);
    g_logfile = fopen("sdmc:/muse/app.log", "w");
    avatar_init(); // cached avatar from the last run (falls back to Jolly)

    platform_init();

    memset(&g_ui, 0, sizeof(g_ui));
    g_ui.status = MUSE_STATUS_IDLE;
    g_ui.battery_level = -1; // hidden until the first PTMU read succeeds
    snprintf(g_ui.detail, sizeof(g_ui.detail), "starting...");

    if (voice_init() != 0)
        filelog("voice: microphone unavailable");

    {
        FILE *af = fopen(AUTOROT_FILE, "r");
        if (af) {
            int v = 0;
            if (fscanf(af, "%d", &v) == 1 && v != 0)
                g_autorotate = 1;
            fclose(af);
        }
    }
    g_ui.autorotate = g_autorotate;
    if (g_autorotate && motion_init() != 0)
        filelog("motion: accelerometer unavailable");
    battery_poll(net_now_ms(), 1);

    muse_callbacks_t cbs = {on_status, on_delta, on_done, on_log, on_heard,
                            on_chats, on_history_begin, on_history_msg, on_history_end,
                            on_chat_changed, on_avatar};
    muse_link_set_callbacks(&cbs);

    if (net_init() != 0) {
        snprintf(g_ui.error, sizeof(g_ui.error), "Wi-Fi failed to start");
        g_ui.status = MUSE_STATUS_ERROR;
        for (;;) {
            hidScanInput();
            u32 kd = hidKeysDown();
            if (kd & KEY_START)
                break;
            rotation_step(kd);
            ui_draw(&g_ui, net_now_ms());
        }
        ui_shutdown();
        gfxExit();
        return 0;
    }

    update_signin_url();

    char cookie[MUSE_COOKIE_MAX];
    g_ui.have_cookie = muse_cookie_load(cookie, sizeof(cookie));
    if (g_ui.have_cookie) {
        ui_draw(&g_ui, net_now_ms());
        try_connect();
        if (!g_ui.connected && !g_waking) {
            if (strstr(g_ui.error, "cookie rejected"))
                remove("sdmc:/muse/cookie.txt");
            g_ui.have_cookie = 0;
        }
    }
    if (!g_ui.connected && !g_ui.signin_active && !g_waking)
        start_signin();

    while (aptMainLoop()) {
        hidScanInput();
        u32 down = hidKeysDown();
        u32 held = hidKeysHeld();
        u32 released = hidKeysUp();

        if (down & KEY_START)
            break;

        // SELECT cycles the screen orientation (upright -> 90 deg clockwise
        // -> 90 deg counter-clockwise -> upright); ZL toggles accelerometer
        // auto-rotate. Holding the console sideways puts L/R under the thumbs
        // for push-to-talk.
        rotation_step(down);

        // Chat scrolling: D-pad / Circle Pad / C-Stick (holding repeats) and
        // drag or tap the "Newest" chip on the touch screen. While the chat
        // picker sheet is open its keys take over instead.
        unsigned now = net_now_ms();
        battery_poll(now, 0);

        // Sleeping Muse VM: retry the gateway every few seconds, tick the
        // on-screen wake timer, and let X retry right away. If the VM does not
        // come up in time, fall back to the sign-in page with the error card.
        if (g_waking) {
            if ((int32_t)(now - g_wake_started_ms) >= WAKE_MAX_MS) {
                char msg[160];
                snprintf(msg, sizeof(msg),
                         "Muse VM did not wake in %u s - open muse.ai to wake it, then press X",
                         (unsigned)(WAKE_MAX_MS / 1000));
                wake_failed(msg);
                if (!g_ui.signin_active)
                    start_signin();
            } else if ((down & KEY_X) || (int32_t)(now - g_wake_next_ms) >= 0) {
                try_connect();
                down &= ~KEY_X; // consumed: do not trigger a reconnect again below
            } else {
                snprintf(g_ui.detail, sizeof(g_ui.detail), "Waking Muse VM... %u s",
                         (unsigned)((now - g_wake_started_ms) / 1000));
            }
        }
        int picker_open = ui_chat_picker_is_open();
        if (picker_open) {
            ui_chat_picker_input(down, held, now);
            down &= ~(KEY_UP | KEY_DOWN | KEY_RIGHT | KEY_CSTICK_UP | KEY_CSTICK_DOWN |
                      KEY_CSTICK_RIGHT | KEY_A | KEY_B);
        } else if (ui_handle_input(down, held, now)) {
            down &= ~(KEY_UP | KEY_DOWN | KEY_RIGHT | KEY_CSTICK_UP | KEY_CSTICK_DOWN |
                      KEY_CSTICK_RIGHT);
        }
        {
            touchPosition tp;
            hidTouchRead(&tp);
            int t_down = (down & KEY_TOUCH) != 0;
            int t_held = (held & KEY_TOUCH) != 0 && !t_down;
            int t_up = (released & KEY_TOUCH) != 0;
            if (t_down || t_held || t_up)
                ui_handle_touch(t_down, t_held, t_up, (int)tp.px, (int)tp.py);
        }
        // A tap on the input pill ("A Message") opens the composer, just like A.
        int tap_input = ui_take_input_tap();

        // A chat picked in the sheet: switch to it, or start a new side chat.
        {
            ui_chat_item_t chosen;
            if (ui_chat_picker_take(&chosen)) {
                ptt_abort();
                if (chosen.is_new) {
                    g_side_new = 1;
                    ui_history_clear();
                    ui_stream_reset();
                    ui_chat_set_loading(0);
                    if (muse_new_side_chat() != 0) {
                        g_side_new = 0;
                        ui_history_push(1, "Couldn't start a side chat - try reconnecting with X.");
                    } else {
                        filelog("ui: new side chat");
                    }
                } else {
                    g_side_new = 0;
                    ui_history_clear();
                    ui_stream_reset();
                    if (muse_switch_chat(chosen.is_main ? NULL : chosen.id,
                                         chosen.is_main ? NULL : chosen.title) == 0) {
                        ui_chat_set_loading(1);
                        filelog("ui: switch to %s", chosen.is_main ? "main" : chosen.id);
                    } else {
                        ui_chat_set_loading(0);
                        ui_history_push(1, "Couldn't switch chats - try reconnecting with X.");
                    }
                }
            }
        }

        if (g_waking) {
            // Waking the VM: the retry/timer logic above owns this state.
        } else if (g_ui.signin_active) {
            if (signin_server_poll()) {
                signin_server_stop();
                g_ui.signin_active = 0;
                g_ui.have_cookie = 1;
                g_ui.error[0] = '\0';
                on_log("cookie received");
                try_connect();
                if (!g_ui.connected && strstr(g_ui.error, "cookie rejected")) {
                    // The cookie was rejected: forget it and reopen sign-in so
                    // the user can paste a fresh one.
                    remove("sdmc:/muse/cookie.txt");
                    g_ui.have_cookie = 0;
                    g_ui.signin_active = 0;
                    start_signin();
                }
            } else if (down & KEY_B) {
                signin_server_stop();
                g_ui.signin_active = 0;
            }
        } else if (g_ui.connected) {
            // While the chat picker sheet is open the link still pumps, but
            // chat actions (PTT, type, reconnect, sign out) wait for it to close.
            int sheet = ui_chat_picker_is_open();
            // Push-to-talk: hold L or R to record the microphone, release to
            // send the take as a Muse voice note.
            int ptt_held = !sheet && (hidKeysHeld() & (KEY_L | KEY_R)) != 0;
            if (!sheet && !g_ptt_recording && !g_ptt_latched && (down & (KEY_L | KEY_R)) &&
                g_ui.status != MUSE_STATUS_THINKING) {
                if (voice_record_start() == 0) {
                    g_ptt_recording = 1;
                    g_ui.recording = 1;
                    g_ui.record_level = 0.0f;
                    g_ui.record_ms = 0;
                    filelog("ptt: recording");
                } else {
                    filelog("ptt: microphone start failed");
                }
            }
            if (g_ptt_recording) {
                float lvl = 0.0f;
                unsigned ms = 0;
                int more = voice_record_pump(&lvl, &ms);
                g_ui.record_level = lvl;
                g_ui.record_ms = ms;
                if (!ptt_held || !more) {
                    g_ptt_recording = 0;
                    g_ui.recording = 0;
                    g_ui.record_level = 0.0f;
                    g_ui.record_ms = 0;
                    size_t samples = 0;
                    const int16_t *pcm = voice_record_stop(&samples);
                    if (!more)
                        g_ptt_latched = 1; // max length: send, ignore until release
                    if (!pcm || samples == 0) {
                        filelog("ptt: cancelled (too short, %u ms)", ms);
                    } else if (!g_ui.connected) {
                        filelog("ptt: dropped (disconnected)");
                    } else {
                        filelog("ptt: captured %.2fs (%u samples)",
                                (double)samples / (double)VOICE_RATE, (unsigned)samples);
                        ui_history_push(0, "Voice note");
                        ui_stream_begin();
                        if (g_side_new) {
                            // First turn of a new side chat: it now exists.
                            g_side_new = 0;
                            ui_chat_set_active(muse_active_chat_id(), "Voice note", 1, 0);
                        }
                        g_voice_turn = 1;
                        g_voice_sent_ms = net_now_ms();
                        g_ui.status = MUSE_STATUS_THINKING;
                        snprintf(g_ui.detail, sizeof(g_ui.detail), "sending voice note...");
                        ui_draw(&g_ui, net_now_ms());
                        if (muse_send_voice(pcm, samples) != 0) {
                            g_voice_turn = 0;
                            ui_stream_reset();
                            ui_history_push(1, "Couldn't send that voice note - try reconnecting with X.");
                        }
                    }
                }
            }
            if (!ptt_held)
                g_ptt_latched = 0;

            if (muse_poll(16) < 0) {
                g_ui.connected = 0;
                ptt_abort();
                ui_chat_picker_close();
                if (g_ui.error[0] == '\0')
                    snprintf(g_ui.error, sizeof(g_ui.error), "connection lost - press X to retry");
            }
            // Pick up an avatar changed on the phone while we stayed connected.
            if (g_ui.connected && (int32_t)(now - g_avatar_fetch_ms) >= 10 * 60 * 1000) {
                g_avatar_fetch_ms = now;
                muse_fetch_avatar();
            }
            // Give up on a voice note that never gets a reply.
            if (g_voice_turn && g_ui.status == MUSE_STATUS_THINKING &&
                (int32_t)(net_now_ms() - g_voice_sent_ms) > 60000) {
                g_voice_turn = 0;
                muse_cancel_turn();
                ui_stream_reset();
                ui_history_push(1, "No reply from Muse - try again.");
            }
            if (down & KEY_B) {
                ui_chat_picker_open();
                refresh_chat_list();
                filelog("ui: chat picker open");
            }
            if (((down & KEY_A) || (tap_input && !sheet)) && !g_ptt_recording)
                compose_and_send();
            if (down & KEY_X) {
                ptt_abort();
                muse_disconnect();
                g_ui.connected = 0;
                ui_chat_picker_close();
                try_connect();
            }
            if (down & KEY_Y) {
                ptt_abort();
                muse_disconnect();
                g_ui.connected = 0;
                ui_chat_picker_close();
                remove("sdmc:/muse/cookie.txt");
                g_ui.have_cookie = 0;
                start_signin();
            }
        } else {
            if ((down & KEY_A) || tap_input) {
                start_signin();
            } else if (down & KEY_X) {
                try_connect();
            } else if (down & KEY_Y) {
                remove("sdmc:/muse/cookie.txt");
                g_ui.have_cookie = 0;
                start_signin();
            }
        }

        update_signin_url();
        ui_draw(&g_ui, net_now_ms());
    }

    muse_disconnect();
    signin_server_stop();
    net_exit();
    voice_shutdown();
    motion_shutdown();
    if (g_ptmu_ok)
        ptmuExit();
    ui_shutdown();
    if (g_logfile)
        fclose(g_logfile);
    gfxExit();
    return 0;
}
