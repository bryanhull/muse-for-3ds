// muse-for-3ds - Meta Muse chat client + gadget for the Nintendo 3DS.
//
// Flow:
//   sign in    -> gadget, encrypted LAN or SD credential, verified HTTPS, gateway and subscription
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
#include "speech.h"
#include "ui.h"
#include "voice.h"

#include <errno.h>

static ui_state_t g_ui;
static FILE *g_logfile = NULL;

// Battery indicator (PTMU charge bars 0..5 + charging flag), refreshed every
// few seconds and shown at the top-right of the top screen.
static int g_ptmu_ok = 0;
static int g_ptmu_failed = 0;
static unsigned g_batt_poll_ms = 0;

// Sleeping Muse VM: the gateway answers 502/503/504 while the VM is
// suspended. Ask Muse to wake it and retry the connect from the main loop,
// showing progress on screen, until it is up (up to WAKE_MAX_MS).
#define WAKE_MAX_MS (150 * 1000)
#define WAKE_RETRY_MS 3000
static int g_waking = 0;
static unsigned g_wake_started_ms = 0;
static unsigned g_wake_next_ms = 0;
static int g_wake_attempts = 0;

// Screen rotation settings (sdmc:/muse/rotation.txt holds the manual
// orientation, autorotate.txt the motion-sensor toggle).
static int g_autorotate = 0;
static const char *AUTOROT_FILE = "sdmc:/muse/autorotate.txt";

// Push-to-talk state (hold L or R while connected to record a voice note).
static int g_ptt_recording = 0; // mic is sampling this press
static int g_ptt_latched = 0;   // auto-finished at max length; wait for release
static int g_voice_turn = 0;    // a voice note is awaiting transcript/reply
static int g_delivery_warn = 0; // "check delivery" warning deferred past the sheet
static char draft[1024], owner[160], resume_id[64], resume_title[96];
static int resume_side, retry_count, sleeping, wake_pending;
static int connecting;
static int prev_touch_talk; // touch "L/R talk" chip was held last frame
static unsigned next_retry;
static aptHookCookie hook;
static void lifecycle(APT_HookType type, void *unused)
{
    (void)unused;
    if (type == APTHOOK_ONSUSPEND || type == APTHOOK_ONSLEEP) sleeping = 1;
    if (type == APTHOOK_ONRESTORE || type == APTHOOK_ONWAKEUP) wake_pending = 1;
}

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
    if (full && full[0]) ui_history_push(1, full);
    memset(draft,0,sizeof(draft));
    ui_stream_reset();
}

// Transcript of the voice note: replace the "Voice note" placeholder bubble.
static void on_heard(const char *text)
{
    filelog("transcript received");
    ui_history_update_last(0, text);
    if (g_side_new && text && text[0]) {
        // First turn of a new side chat: title it from the transcript.
        g_side_new = 0;
        char t[96];
        snprintf(t, sizeof(t), "%.95s", text);
        for (char *p = t; *p; p++)
            if (*p == '\n' || *p == '\r')
                *p = ' ';
        ui_chat_set_active(muse_active_chat_id(), t, 1, 0);
    }
}

static void on_chat_changed(const char *session_id, const char *title, int is_side)
{
    // An established side chat can disappear during resubscription.
    // Never offer its draft to the main chat. The initial main-chat callback
    // from muse_connect runs before connected is set and must preserve it.
    if (!is_side && g_ui.connected && resume_side) {
        speech_stop();
        memset(draft,0,sizeof draft);
        resume_side = 0;
        ui_history_clear();
        ui_stream_reset();
        ui_toast("Chat unavailable. Back to main.",net_now_ms());
    }
    if (!is_side) g_side_new = 0;
    ui_chat_set_active(session_id, title, is_side, is_side && g_side_new);
    filelog("chat changed");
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

// Manual orientation change (SELECT cycles it, the settings sheet picks it):
// a manual rotation turns auto-rotate off, like switching rotation lock on.
static void apply_manual_rotation(int rot, unsigned now_ms)
{
    if (g_autorotate) {
        g_autorotate = 0;
        g_ui.autorotate = 0;
        save_autorotate();
        motion_shutdown();
        filelog("auto-rotate off (manual)");
        ui_toast("Auto-rotate off", now_ms);
    }
    ui_set_rotation(rot);
    ui_save_rotation();
}

static void rotation_step(u32 down)
{
    unsigned now = net_now_ms();
    if (down & KEY_ZL)
        set_autorotate(!g_autorotate, now);
    if (down & KEY_SELECT)
        apply_manual_rotation((ui_get_rotation() + 1) % 3, now);
    if (g_autorotate) {
        int nr = motion_poll(now, ui_get_rotation());
        if (nr >= 0) {
            ui_set_rotation(nr);
            filelog("auto-rotate -> %d", nr);
        }
    }
}

// Pump the link outside the chat branch (settings sheet open): poll the
// socket, remember the active chat for reconnect and refresh the avatar
// every 10 minutes. Returns -1 when the link dropped; the caller decides
// whether to toast and reconnect.
static unsigned g_avatar_fetch_ms = 0;

static int link_housekeeping(unsigned now)
{
    if (muse_poll(3) < 0)
        return -1;
    if (muse_can_send()) {
        retry_count = 0;
        resume_side = muse_active_is_side();
        snprintf(resume_id, sizeof(resume_id), "%s", muse_active_chat_id());
        snprintf(resume_title, sizeof(resume_title), "%s", muse_active_chat_title());
    }
    // Pick up an avatar changed on the phone while we stayed connected.
    if (g_ui.connected && (int32_t)(now - g_avatar_fetch_ms) >= 10 * 60 * 1000) {
        g_avatar_fetch_ms = now;
        muse_fetch_avatar();
    }
    return 0;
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
    char tmp[1024];
    if (*draft) swkbdSetInitialText(&swkbd,draft);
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
    speech_stop();
    if (!muse_can_send() || !ask_input(text, sizeof(text)))
        return;
    snprintf(draft,sizeof(draft),"%s",text);
    if (sleeping || wake_pending) return;
    if (muse_send_chat(text) != 0) {
        ui_stream_reset();
        ui_history_push(1, "Couldn't send that - try reconnecting with X.");
        return;
    }
    ui_history_push(0, text);
    ui_stream_begin();
    if (g_side_new) {
        // First message creates the side chat; title it locally.
        g_side_new = 0;
        char t[96];
        snprintf(t, sizeof(t), "%.95s", text);
        for (char *p = t; *p; p++)
            if (*p == '\n' || *p == '\r')
                *p = ' ';
        ui_chat_set_active(muse_active_chat_id(), t, 1, 0);
    }
}

static void clear_account_ui(void)
{
    ptt_abort();
    speech_stop();
    memset(draft,0,sizeof(draft));
    memset(owner,0,sizeof(owner));
    memset(resume_id,0,sizeof(resume_id));
    memset(resume_title,0,sizeof(resume_title));
    resume_side = g_side_new = g_chat_n = retry_count = 0;
    connecting = 0;
    g_waking = 0;
    memset(g_chat_items,0,sizeof(g_chat_items));
    ui_forget();
    g_ui.connected = g_ui.have_cookie = 0;
    g_ui.status = MUSE_STATUS_IDLE;
    memset(g_ui.error,0,sizeof(g_ui.error));
    memset(g_ui.detail,0,sizeof(g_ui.detail));
    memset(g_ui.last_log,0,sizeof(g_ui.last_log));
}

static void forget_account(void)
{
    setup_stop(&g_ui.setup);
    clear_account_ui();
    int failed = muse_forget();
    if (avatar_forget()) failed = 1;
    if (g_logfile) { fclose(g_logfile); g_logfile = NULL; }
    if (remove("sdmc:/muse/app.log") && errno != ENOENT) failed = 1;
    g_ui.signin_active = 1;
    if (failed) snprintf(g_ui.error,sizeof(g_ui.error),"SD erase failed. Remove files manually.");
}

static void on_failure(const char *reason)
{
    g_voice_turn = 0;
    ui_stream_reset();
    ui_toast(reason, net_now_ms());
}

static void reconnect_later(void)
{
    ptt_abort();
    ui_stream_reset();
    ui_chat_picker_close();
    g_ui.connected = 0;
    g_ui.status = MUSE_STATUS_ERROR;
    if (!retry_count) retry_count = 1;
    next_retry = net_now_ms() + (1000u << retry_count);
    snprintf(g_ui.error,sizeof(g_ui.error), retry_count >= 4 ?
        "Offline. X retries." : "Offline. Retrying... X retries now.");
}

static void wake_failed(const char *msg)
{
    g_waking = 0;
    retry_count = 4; // stop the automatic retry timer; X still retries now
    g_ui.status = MUSE_STATUS_ERROR;
    snprintf(g_ui.error, sizeof(g_ui.error), "%s", msg);
    filelog("vm wake failed: %s", msg);
    on_log("wake failed");
}

// Ask Muse to start the VM. Returns 1 when the request was accepted or only
// failed at transport level (keep waiting), 0 when refused (wake_failed set).
static int wake_request(int retry_count)
{
    char werr[96] = "";
    int wrc = muse_wake_vm(retry_count, werr, sizeof(werr));
    if (wrc == 0)
        return 1;
    if (wrc == -1) {
        char msg[140];
        snprintf(msg, sizeof(msg), "Muse VM is asleep and Muse refused to wake it (%.80s)", werr);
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
    connecting = rc == MUSE_CONNECT_PENDING;
    if (connecting) return;
    if (!rc) {
        g_waking = 0;
        if (*owner && strcmp(owner,muse_vm_id())) {
            clear_account_ui();
            avatar_forget();
        }
        snprintf(owner,sizeof(owner),"%s",muse_vm_id());
        g_ui.signin_active = 0;
        g_ui.have_cookie = 1;
        if (resume_side && muse_switch_chat(resume_id,resume_title)) {
            muse_disconnect();
            reconnect_later();
            return;
        }
        g_ui.connected = 1;
        g_ui.error[0] = '\0';
        // Refresh the current Muse avatar from the VM's Gadget API.
        avatar_on_connected(muse_vm_id());
        muse_fetch_avatar();
        g_avatar_fetch_ms = net_now_ms();
    } else if (rc == MUSE_CONNECT_ASLEEP) {
        unsigned now = net_now_ms();
        if (!g_waking) {
            g_waking = 1;
            g_wake_started_ms = now;
            g_wake_attempts = 0;
            g_ui.error[0] = '\0';
            g_ui.status = MUSE_STATUS_CONNECTING;
            snprintf(g_ui.detail, sizeof(g_ui.detail), "Waking Muse VM...");
            filelog("vm asleep (%s): asking Muse to wake it", err);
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
            snprintf(g_ui.detail, sizeof(g_ui.detail), "Waking Muse VM... %u s",
                     (unsigned)((net_now_ms() - g_wake_started_ms) / 1000));
        }
    } else {
        g_waking = 0;
        if (rc == MUSE_AUTH_REJECTED) {
            forget_account();
            if (!g_ui.error[0]) snprintf(g_ui.error,sizeof(g_ui.error),"Access expired. Sign in again.");
            return;
        }
        reconnect_later();
        snprintf(g_ui.error, sizeof(g_ui.error), "%s / X retries", err[0] ? err : "connection failed");
        filelog("connect failed: %s", g_ui.error);
        on_log("connect failed");
    }
}

static void setup_input(u32 down, uint32_t now)
{
    setup_view *v=&g_ui.setup;
    if (down & KEY_B) {
        setup_stop(v);
        g_ui.error[0]=0;
        return;
    }
    int event=setup_poll(v,now);
    if (event) {
        if (event<0) snprintf(g_ui.error,sizeof g_ui.error,"Setup expired. Try again.");
        return; // A held during receipt cannot authorize the new packet.
    }
    if (down & KEY_TOUCH) {
        touchPosition tp;
        hidTouchRead(&tp);
        int tap=ui_setup_tap(v,tp.px,tp.py);
        if (tap==3) { setup_stop(v); g_ui.error[0]=0; return; }
        if (tap==4) down|=KEY_A;
        if (tap==5) down|=KEY_X;
        if (tap>=0 && tap<3) { v->option=tap; down|=KEY_A; }
    }
    if (v->screen==SETUP_MENU) {
        if (down & (KEY_DOWN|KEY_CPAD_DOWN)) v->option=(v->option+1)%3;
        if (down & (KEY_UP|KEY_CPAD_UP)) v->option=(v->option+2)%3;
        if (!(down&KEY_A)) return;
        g_ui.error[0]=0;
        if (v->option==SETUP_SD) v->screen=SETUP_CARD;
        else if (setup_start(v,now))
            snprintf(g_ui.error,sizeof g_ui.error,"Setup failed. Check private Wi-Fi.");
        return;
    }
    if (v->screen==SETUP_WAIT || !(down&(KEY_A|KEY_X))) return;
    if (v->screen==SETUP_CONFIRM) {
        if (v->option!=SETUP_LAN && !(down&KEY_A)) return;
        if (setup_accept(v,!!(down&KEY_X))) {
            snprintf(g_ui.error,sizeof g_ui.error,"Setup failed. Check data and SD card.");
            return;
        }
    } else if (muse_has_credentials()!=1) {
        snprintf(g_ui.error,sizeof g_ui.error,"No valid session file found.");
        return;
    }
    setup_stop(v);
    retry_count=0;
    g_ui.signin_active=0;
    try_connect();
}

// ---------------------------------------------------------------------------
// main
// ---------------------------------------------------------------------------

int main(int argc, char **argv)
{
    (void)argc;
    (void)argv;

    gfxInitDefault();
    if (!ui_init()) { gfxExit(); return 1; }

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
                            on_chat_changed, on_avatar, on_failure, ui_revision};
    muse_link_set_callbacks(&cbs);

    if (net_init() != 0) {
        snprintf(g_ui.error, sizeof(g_ui.error), "Wi-Fi failed to start");
        g_ui.status = MUSE_STATUS_ERROR;
        while (aptMainLoop()) {
            hidScanInput();
            u32 kd = hidKeysDown();
            if (kd & KEY_START)
                break;
            rotation_step(kd);
            ui_draw(&g_ui, net_now_ms());
        }
        goto cleanup;
    }

    aptHook(&hook,lifecycle,NULL);
    g_ui.have_cookie = muse_has_credentials();
    if (g_ui.have_cookie==1) try_connect();
    else {
        if (g_ui.have_cookie<0)
            snprintf(g_ui.error,sizeof g_ui.error,"Bad pairing file. Y forgets it.");
        g_ui.have_cookie=0;
        g_ui.signin_active=1;
    }

    while (aptMainLoop()) {
        hidScanInput();
        u32 down = hidKeysDown();
        u32 held = hidKeysHeld();
        u32 released = hidKeysUp();

        if (down & KEY_START)
            break;
        if (sleeping || wake_pending) {
            sleeping = wake_pending = 0;
            setup_stop(&g_ui.setup);
            ui_settings_close();
            speech_stop();
            if (g_ui.connected || connecting || g_waking) {
                connecting = 0;
                g_waking = 0;
                muse_disconnect();
                reconnect_later();
            }
            continue;
        }
        speech_pump();
        if ((down & KEY_Y) && !ui_settings_is_open()) { forget_account(); ui_draw(&g_ui,net_now_ms()); continue; }
        battery_poll(net_now_ms(), 0);
        if (connecting) {
            try_connect();
            ui_draw(&g_ui,net_now_ms());
            continue;
        }
        // Sleeping Muse VM: retry the gateway every few seconds, tick the
        // on-screen wake timer, and let X retry right away.
        if (g_waking) {
            unsigned now = net_now_ms();
            if ((int32_t)(now - g_wake_started_ms) >= WAKE_MAX_MS) {
                char msg[160];
                snprintf(msg, sizeof(msg),
                         "Muse VM did not wake in %u s - open muse.ai to wake it, then press X",
                         (unsigned)(WAKE_MAX_MS / 1000));
                wake_failed(msg);
            } else if (down & KEY_X) {
                try_connect();
                down &= ~KEY_X; // consumed: do not trigger a reconnect again below
            } else if ((int32_t)(now - g_wake_next_ms) >= 0) {
                try_connect();
            } else {
                snprintf(g_ui.detail, sizeof(g_ui.detail), "Waking Muse VM... %u s",
                         (unsigned)((now - g_wake_started_ms) / 1000));
            }
            if (connecting) {
                ui_draw(&g_ui, net_now_ms());
                continue;
            }
        }
        if (g_ptt_recording && (down & (KEY_B|KEY_X))) {
            ptt_abort();
            g_ptt_latched = 1;
            ui_toast("Cancelled",net_now_ms());
            down &= ~KEY_B;
        }

        // SELECT cycles the screen orientation (upright -> 90 deg clockwise
        // -> 90 deg counter-clockwise -> upright); ZL toggles accelerometer
        // auto-rotate. Holding the console sideways puts L/R under the thumbs
        // for push-to-talk.
        rotation_step(down);

        // Settings sheet (ZR): device-local options, available in every steady
        // state (sign-in, offline, connected). While it is open the link keeps
        // pumping so the chat does not time out behind the sheet.
        if ((down & KEY_ZR) && !g_ptt_recording && !g_ptt_latched) {
            if (ui_settings_is_open()) {
                ui_settings_close();
            } else {
                ui_chat_picker_close();
                ui_settings_open();
                filelog("ui: settings open");
            }
        }
        if (ui_settings_is_open()) {
            unsigned s_now = net_now_ms();
            // Route touch to the sheet as well: taps activate a row, drags
            // scroll. The final continue keeps it away from chat actions.
            {
                touchPosition tp;
                hidTouchRead(&tp);
                int t_down = (down & KEY_TOUCH) != 0;
                int t_held = (held & KEY_TOUCH) != 0 && !t_down;
                int t_up = (released & KEY_TOUCH) != 0;
                if (t_down || t_held || t_up)
                    ui_handle_touch(t_down, t_held, t_up, (int)tp.px, (int)tp.py);
            }
            ui_settings_input(down, held, s_now);
            ui_settings_event_t ev;
            while (ui_settings_take(&ev)) {
                switch (ev.type) {
                case UI_SET_EV_AUTOROTATE:
                    set_autorotate(ev.value, s_now);
                    filelog("settings: auto-rotate %d", ev.value);
                    break;
                case UI_SET_EV_ROTATION:
                    apply_manual_rotation(ev.value, s_now);
                    filelog("settings: rotation %d", ev.value);
                    break;
                case UI_SET_EV_FORGET:
                    filelog("settings: forget pairing");
                    ui_settings_close();
                    forget_account();
                    break;
                }
            }
            // Let setup keep enforcing its listening/approval deadlines while
            // the sheet hides the sign-in screen.
            if (g_ui.signin_active &&
                setup_poll(&g_ui.setup, s_now) < 0)
                snprintf(g_ui.error, sizeof(g_ui.error), "Setup expired. Try again.");
            if (g_ui.connected) {
                int waiting = muse_busy();
                if (link_housekeeping(s_now) < 0) {
                    // The sheet bypasses draw_toast(), so remember the warning
                    // and show it once the sheet is closed.
                    if (waiting) g_delivery_warn = 1;
                    reconnect_later();
                }
            }
            ui_draw(&g_ui, net_now_ms());
            continue;
        }
        if (g_delivery_warn) {
            g_delivery_warn = 0;
            ui_toast("Check delivery before retry", net_now_ms());
        }
        if (g_ui.signin_active) {
            setup_input(down,net_now_ms());
            ui_draw(&g_ui,net_now_ms());
            continue;
        }


        // Chat scrolling: D-pad / Circle Pad / C-Stick (holding repeats) and
        // drag or tap the "Newest" chip on the touch screen. While the chat
        // picker sheet is open its keys take over instead.
        unsigned now = net_now_ms();
        int picker_open = ui_chat_picker_is_open();
        if (picker_open) {
            ui_chat_picker_input(down, held, now);
            down &= ~(KEY_UP | KEY_DOWN | KEY_RIGHT | KEY_CSTICK_UP | KEY_CSTICK_DOWN |
                      KEY_CSTICK_RIGHT | KEY_A | KEY_B);
        } else if (!g_ptt_recording && ui_handle_input(down, held, now)) {
            if ((down & KEY_B) && !g_ptt_recording) speech_stop();
            down &= ~(KEY_UP | KEY_DOWN | KEY_RIGHT | KEY_CSTICK_UP | KEY_CSTICK_DOWN |
                      KEY_CSTICK_RIGHT | KEY_B);
        }
        {
            touchPosition tp;
            hidTouchRead(&tp);
            int t_down = (down & KEY_TOUCH) != 0;
            int t_held = (held & KEY_TOUCH) != 0 && !t_down;
            int t_up = (released & KEY_TOUCH) != 0;
            // Keep delivering touch events while recording from the touch
            // "L/R talk" chip, otherwise its release would never be seen.
            if ((t_down || t_held || t_up) &&
                (!g_ptt_recording || ui_touch_talk_held()))
                ui_handle_touch(t_down, t_held, t_up, (int)tp.px, (int)tp.py);
        }
        // A tap on the input pill ("A Message") opens the composer, just like A.
        int tap_input = ui_take_input_tap();
        int tap_chats = ui_take_chats_tap();
        int touch_talk = ui_touch_talk_held();
        int touch_talk_new = touch_talk && !prev_touch_talk;
        prev_touch_talk = touch_talk;

        // A chat picked in the sheet: switch to it, or start a new side chat.
        {
            ui_chat_item_t chosen;
            if (ui_chat_picker_take(&chosen)) {
                ptt_abort();
                speech_stop();
                memset(draft,0,sizeof(draft));
                resume_side = 0;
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
                        filelog("chat switched");
                    } else {
                        ui_chat_set_loading(0);
                        ui_history_push(1, "Couldn't switch chats - try reconnecting with X.");
                    }
                }
            }
        }

        if (!g_ui.connected) {
            if (!g_waking && ((down & (KEY_A|KEY_X)) || tap_input ||
                (retry_count && retry_count < 4 && (int32_t)(now-next_retry)>=0))) {
                if (muse_has_credentials()!=1) {
                    g_ui.signin_active = 1;
                    retry_count = 0;
                    snprintf(g_ui.error,sizeof(g_ui.error),"Check credentials. Y forgets pairing.");
                } else {
                    g_ui.signin_active = 0;
                    if ((down & (KEY_A|KEY_X)) || tap_input) retry_count = 0;
                    retry_count++;
                    try_connect();
                }
            }
        } else {
            // While the chat picker sheet is open the link still pumps, but
            // chat actions (PTT, type, reconnect, sign out) wait for it to close.
            int sheet = ui_chat_picker_is_open();
            // Push-to-talk: hold L or R (or the touch "L/R talk" chip) to
            // record the microphone, release to send the take as a voice note.
            int ptt_held = (hidKeysHeld() & (KEY_L | KEY_R)) != 0 || touch_talk;
            int ptt_press = (down & (KEY_L | KEY_R)) != 0 || touch_talk_new;
            if (!sheet && !g_ptt_recording && !g_ptt_latched && ptt_press &&
                muse_can_send()) {
                speech_stop();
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
                        memset(draft,0,sizeof(draft));
                        g_ui.status = MUSE_STATUS_THINKING;
                        snprintf(g_ui.detail, sizeof(g_ui.detail), "sending voice note...");
                        ui_draw(&g_ui, net_now_ms());
                        if (muse_send_voice(pcm, samples) != 0) {
                            g_voice_turn = 0;
                            g_ui.status = MUSE_STATUS_READY;
                            ui_stream_reset();
                            ui_history_push(1, "Couldn't send that voice note - try reconnecting with X.");
                        }
                    }
                }
            }
            if (!ptt_held)
                g_ptt_latched = 0;

            int waiting = muse_busy();
            if (link_housekeeping(now) < 0) {
                if (waiting) ui_toast("Check delivery before retry",now);
                reconnect_later();
                continue;
            }
            if ((down & KEY_B || tap_chats) && !sheet && !g_ptt_recording && !g_ptt_latched) {
                ui_chat_picker_open();
                refresh_chat_list();
                filelog("ui: chat picker open");
            }
            if (ui_take_speech() && !g_ptt_recording && speech_toggle(ui_reader_text())<0)
                ui_toast("Audio unavailable",now);
            int choice = ui_take_choice();
            if (choice >= 0 && !g_ptt_recording && muse_can_send() &&
                ui_choice_current(muse_choices())) {
                char label[96];
                memset(draft,0,sizeof draft);
                if (!muse_select(choice,label,sizeof(label))) {
                    ui_history_push(0,label);
                    ui_stream_begin();
                }
            } else if (((down & KEY_A) || (tap_input && !sheet)) && !g_ptt_recording && muse_can_send())
                compose_and_send();
            if (down & KEY_X) {
                speech_stop();
                ptt_abort();
                muse_disconnect();
                g_ui.connected = 0;
                ui_chat_picker_close();
                try_connect();
            }
        }
        ui_choices(g_ptt_recording ? NULL : muse_choices());
        ui_draw(&g_ui, net_now_ms());
    }

    aptUnhook(&hook);
cleanup:
    setup_stop(&g_ui.setup);
    speech_stop();
    muse_forget_memory();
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
