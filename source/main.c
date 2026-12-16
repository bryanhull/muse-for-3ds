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

// Screen rotation settings (sdmc:/muse/rotation.txt holds the manual
// orientation, autorotate.txt the motion-sensor toggle).
static int g_autorotate = 0;
static const char *AUTOROT_FILE = "sdmc:/muse/autorotate.txt";

// Push-to-talk state (hold L or R while connected to record a voice note).
static int g_ptt_recording = 0; // mic is sampling this press
static int g_ptt_latched = 0;   // auto-finished at max length; wait for release
static int g_voice_turn = 0;    // a voice note is awaiting transcript/reply
static unsigned g_voice_sent_ms = 0;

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

static void start_signin(void)
{
    if (signin_server_start(SIGNIN_PORT) == 0) {
        g_ui.signin_active = 1;
        on_log("sign-in page ready");
    } else {
        snprintf(g_ui.error, sizeof(g_ui.error), "could not start the sign-in server");
    }
}

static void try_connect(void)
{
    char err[200] = "";
    g_ui.error[0] = '\0';
    g_ui.status = MUSE_STATUS_CONNECTING;
    snprintf(g_ui.detail, sizeof(g_ui.detail), "connecting...");
    if (muse_connect(err, sizeof(err)) == 0) {
        g_ui.connected = 1;
        g_ui.error[0] = '\0';
    } else {
        g_ui.connected = 0;
        snprintf(g_ui.error, sizeof(g_ui.error), "%s", err[0] ? err : "connection failed");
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

    platform_init();

    memset(&g_ui, 0, sizeof(g_ui));
    g_ui.status = MUSE_STATUS_IDLE;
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

    muse_callbacks_t cbs = {on_status, on_delta, on_done, on_log, on_heard};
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
        if (!g_ui.connected) {
            if (strstr(g_ui.error, "cookie rejected"))
                remove("sdmc:/muse/cookie.txt");
            g_ui.have_cookie = 0;
        }
    }
    if (!g_ui.connected && !g_ui.signin_active)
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
        // drag or tap the "Newest" chip on the touch screen.
        if (ui_handle_input(down, held, net_now_ms()))
            down &= ~(KEY_UP | KEY_DOWN | KEY_RIGHT | KEY_CSTICK_UP | KEY_CSTICK_DOWN |
                      KEY_CSTICK_RIGHT);
        {
            touchPosition tp;
            hidTouchRead(&tp);
            int t_down = (down & KEY_TOUCH) != 0;
            int t_held = (held & KEY_TOUCH) != 0 && !t_down;
            int t_up = (released & KEY_TOUCH) != 0;
            if (t_down || t_held || t_up)
                ui_handle_touch(t_down, t_held, t_up, (int)tp.px, (int)tp.py);
        }

        if (g_ui.signin_active) {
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
            // Push-to-talk: hold L or R to record the microphone, release to
            // send the take as a Muse voice note.
            int ptt_held = (hidKeysHeld() & (KEY_L | KEY_R)) != 0;
            if (!g_ptt_recording && !g_ptt_latched && (down & (KEY_L | KEY_R)) &&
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
                if (g_ui.error[0] == '\0')
                    snprintf(g_ui.error, sizeof(g_ui.error), "connection lost - press X to retry");
            }
            // Give up on a voice note that never gets a reply.
            if (g_voice_turn && g_ui.status == MUSE_STATUS_THINKING &&
                (int32_t)(net_now_ms() - g_voice_sent_ms) > 60000) {
                g_voice_turn = 0;
                muse_cancel_turn();
                ui_stream_reset();
                ui_history_push(1, "No reply from Muse - try again.");
            }
            if ((down & KEY_A) && !g_ptt_recording) {
                char text[1024];
                if (ask_input(text, sizeof(text))) {
                    ui_history_push(0, text);
                    ui_stream_begin();
                    if (muse_send_chat(text) != 0) {
                        ui_stream_reset();
                        ui_history_push(1, "Couldn't send that - try reconnecting with X.");
                    }
                }
            }
            if (down & KEY_X) {
                ptt_abort();
                muse_disconnect();
                g_ui.connected = 0;
                try_connect();
            }
            if (down & KEY_Y) {
                ptt_abort();
                muse_disconnect();
                g_ui.connected = 0;
                remove("sdmc:/muse/cookie.txt");
                g_ui.have_cookie = 0;
                start_signin();
            }
        } else {
            if (down & KEY_A) {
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
    ui_shutdown();
    if (g_logfile)
        fclose(g_logfile);
    gfxExit();
    return 0;
}
