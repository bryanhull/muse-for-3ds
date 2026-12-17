// muse_link.cpp - Muse web-session link for the 3DS.
//
// Layers, bottom to top:
//   net.c / tls.c  : SOC socket + mbedTLS (TLS 1.2/1.3, cert verified)
//   http.c / ws.c  : HTTPS requests (muse.ai API) and RFC 6455 WebSocket
//   noise_core     : Noise_XX_25519_AESGCM_SHA256 + transport framing +
//                    ServiceFrame/ServiceRequest protobuf envelopes
//   this file      : web sign-in chain, /v1/noise dial, link-control JSON
//                    (link.register / link.invoke / link.result) and the chat
//                    streams (/chat/subscribe events, /chat/stream posts)
//
// All calls are cooperative: muse_connect() blocks through the handshake and
// muse_poll() drains inbound frames from the UI loop.

#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include <xplat/noise/core/ClientSession.h>
#include <xplat/noise/core/MbedtlsCryptoBackend.h>
#include <xplat/noise/core/ServiceCodec.h>

extern "C" {
#include <3ds.h>
#include "cJSON.h"
#include "http.h"
#include "muse_link.h"
#include "net.h"
#include "platform.h"
#include "tls.h"
#include "version.h"
#include "ws.h"
}

using namespace musegadgets::noise::core;

#define GATEWAY_HOST "hatch.metaaivm.com"
#define GATEWAY_PORT 443
#define NOISE_PATH "/v1/noise"
#define WEB_APP_ID "hatch-web"
#define COOKIE_PATH "sdmc:/muse/cookie.txt"
#define NODEID_PATH "sdmc:/muse/node_id.txt"

#define WS_OUT_CAP 66048
#define SCRATCH_CAP (96 * 1024)
#define MAX_STREAMS 12

enum { SK_NONE = 0, SK_CTRL, SK_SUB, SK_CHAT, SK_LIST, SK_HIST, SK_AVATAR_ID, SK_AVATAR_IMG };

struct Stream {
    int64_t id = 0;
    int kind = SK_NONE;
    int status = 0;
    bool overflow = false;      // avatar image exceeded its size cap
    std::vector<uint8_t> buf;   // ctrl: u32-LE framed JSON; sub/chat: NDJSON; list/hist: full JSON body
};

struct Link {
    // --- credentials ---
    char cookie[MUSE_COOKIE_MAX] = {0};
    char vm_id[160] = {0};
    char endpoint[300] = {0};
    char token[1280] = {0};
    char notary[800] = {0};
    char node_id[64] = {0};
    char display_name[48] = "Muse 3DS";

    // --- transport ---
    int fd = -1;
    tls_t tls;
    bool tls_up = false;
    ws_t ws;
    bool ws_up = false;

    MbedtlsCryptoBackend crypto;
    ClientSession *session = nullptr;

    std::vector<uint8_t> wsOut, svcScratch, envScratch, tfScratch, srScratch, wsRx;
    std::vector<HeaderView> hdrStorage;

    bool connected = false;
    bool registered = false;
    char register_id[48] = {0};
    int64_t next_stream_id = 1;
    int64_t ctrl_stream = 0;
    int64_t sub_stream = 0;
    int64_t hist_stream = 0;
    int64_t list_stream = 0;
    uint32_t last_ping_ms = 0;

    // --- active chat (main chat when chat_id is empty) ---
    char chat_id[MUSE_CHAT_ID_MAX] = {0};
    char chat_title[96] = "Main chat";
    bool chat_is_side = false;
    bool chat_pending_new = false; // new side chat not created on the server yet
    int want_history_limit = 0;    // fetch history once the next subscribe is accepted

    // --- current Muse avatar (Gadget API) ---
    int64_t avatar_id_stream = 0;
    int64_t avatar_img_stream = 0;
    int64_t avatar_updated_ms = 0;  // revision of the avatar we already have
    int64_t avatar_pending_ms = 0;  // revision of the image being downloaded
    bool avatar_have = false;

    Stream streams[MAX_STREAMS];

    // --- chat turn ---
    bool turn_active = false;
    bool turn_have_msg = false;
    bool turn_voice = false;   // the active turn is a voice note
    bool turn_heard = false;   // its transcript has been surfaced
    char turn_msg_id[96] = {0};
    std::string turn_text;

    int status = MUSE_STATUS_IDLE;
};

static Link *g_link = nullptr;
static muse_callbacks_t g_cb = {};

// ---------------------------------------------------------------------------
// small helpers
// ---------------------------------------------------------------------------

static void cb_log(const char *fmt, ...)
{
    if (!g_cb.on_log)
        return;
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    g_cb.on_log(buf);
}

static void set_status(Link *l, int status, const char *detail)
{
    if (l)
        l->status = status;
    if (g_cb.on_status)
        g_cb.on_status(status, detail ? detail : "");
}

static void fill_random(uint8_t *out, size_t len)
{
    size_t got = 0;
    if (mbedtls_hardware_poll(NULL, out, len, &got) != 0 || got != len) {
        for (size_t i = 0; i < len; i++)
            out[i] = (uint8_t)(net_now_ms() >> (i & 7));
    }
}

static void make_uuid(char *out, size_t cap)
{
    uint8_t b[16];
    fill_random(b, sizeof(b));
    b[6] = (uint8_t)((b[6] & 0x0F) | 0x40);
    b[8] = (uint8_t)((b[8] & 0x3F) | 0x80);
    snprintf(out, cap,
             "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",
             b[0], b[1], b[2], b[3], b[4], b[5], b[6], b[7], b[8], b[9], b[10], b[11],
             b[12], b[13], b[14], b[15]);
}

static const char *jstr(const cJSON *o, const char *key)
{
    if (!o)
        return NULL;
    const cJSON *it = cJSON_GetObjectItemCaseSensitive(o, key);
    return (it && cJSON_IsString(it)) ? it->valuestring : NULL;
}

// ---------------------------------------------------------------------------
// cookie + node id persistence
// ---------------------------------------------------------------------------

extern "C" int muse_cookie_valid(const char *cookie)
{
    if (!cookie)
        return 0;
    size_t len = strlen(cookie);
    if (len < 16 || len > MUSE_COOKIE_MAX - 1)
        return 0;
    for (const char *c = cookie; *c; c++) {
        unsigned char ch = (unsigned char)*c;
        int ok = (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') ||
                 (ch >= '0' && ch <= '9') || strchr("_-.~%=+/", ch) != NULL;
        if (!ok)
            return 0;
    }
    return 1;
}

// Trim whitespace and accept "hatch_sess=..." or "hatch_sess=...; other=..."
// Returns 0 when the token does not fit in out (never silently truncates).
static int sanitize_cookie(const char *in, char *out, size_t cap)
{
    if (!out || cap == 0)
        return 0;
    out[0] = '\0';
    if (!in)
        return 0;
    while (*in == ' ' || *in == '\t' || *in == '\r' || *in == '\n')
        in++;
    if (strncmp(in, "hatch_sess=", 11) == 0)
        in += 11;
    size_t n = 0;
    while (in[n] && in[n] != ';' && in[n] != '\r' && in[n] != '\n' && in[n] != ' ' &&
           in[n] != '\t') {
        if (n + 1 >= cap) {
            out[0] = '\0';
            return 0;
        }
        out[n] = in[n];
        n++;
    }
    out[n] = '\0';
    return 1;
}

extern "C" int muse_cookie_load(char *out, size_t cap)
{
    FILE *f = fopen(COOKIE_PATH, "rb");
    if (!f)
        return 0;
    // Room for surrounding whitespace / "hatch_sess=" so trimming happens
    // before the token length limit is applied. Anything larger is rejected
    // instead of being silently truncated into a seemingly valid credential.
    char raw[MUSE_COOKIE_MAX + 256];
    size_t n = fread(raw, 1, sizeof(raw) - 1, f);
    int bad = ferror(f) != 0;
    if (!bad && !feof(f)) {
        if (fgetc(f) != EOF || ferror(f))
            bad = 1;
    }
    fclose(f);
    if (bad)
        return 0;
    raw[n] = '\0';
    if (!sanitize_cookie(raw, out, cap))
        return 0;
    return muse_cookie_valid(out) ? 1 : 0;
}

extern "C" int muse_cookie_save(const char *cookie)
{
    char clean[MUSE_COOKIE_MAX];
    if (!sanitize_cookie(cookie, clean, sizeof(clean)) || !muse_cookie_valid(clean))
        return -1;
    FILE *f = fopen(COOKIE_PATH, "wb");
    if (!f)
        return -2;
    fwrite(clean, 1, strlen(clean), f);
    fclose(f);
    return 0;
}

static void load_node_id(Link *l)
{
    FILE *f = fopen(NODEID_PATH, "rb");
    if (f) {
        char raw[80];
        size_t n = fread(raw, 1, sizeof(raw) - 1, f);
        fclose(f);
        raw[n] = '\0';
        char *e = strpbrk(raw, "\r\n ");
        if (e)
            *e = '\0';
        if (strlen(raw) >= 8) {
            snprintf(l->node_id, sizeof(l->node_id), "%.63s", raw);
            return;
        }
    }
    make_uuid(l->node_id, sizeof(l->node_id));
    f = fopen(NODEID_PATH, "wb");
    if (f) {
        fwrite(l->node_id, 1, strlen(l->node_id), f);
        fclose(f);
    }
}

// ---------------------------------------------------------------------------
// web sign-in chain
// ---------------------------------------------------------------------------

extern "C" int muse_web_signin(const char *cookie_in, char *err, size_t err_cap)
{
    char cookie[MUSE_COOKIE_MAX];
    if (!sanitize_cookie(cookie_in, cookie, sizeof(cookie)) || !muse_cookie_valid(cookie)) {
        snprintf(err, err_cap, "cookie has a bad shape");
        return -2;
    }
    char cookie_hdr[MUSE_COOKIE_MAX + 64];
    snprintf(cookie_hdr, sizeof(cookie_hdr), "Cookie: hatch_sess=%s", cookie);

    // 1. GET /api/session
    {
        const char *hdrs[] = {cookie_hdr, "Accept: */*", NULL};
        http_response_t resp;
        int rc = https_request("muse.ai", "GET", "/api/session", hdrs, NULL, 0, &resp);
        if (rc != 0) {
            snprintf(err, err_cap, "muse.ai unreachable (%d: %.120s)", rc, http_last_error());
            return -2;
        }
        if (resp.status == 401 || resp.status == 403) {
            int st = resp.status;
            http_response_free(&resp);
            snprintf(err, err_cap, "cookie rejected (HTTP %d) - sign in again", st);
            return -1;
        }
        if (resp.status < 200 || resp.status >= 300) {
            snprintf(err, err_cap, "/api/session HTTP %d", resp.status);
            http_response_free(&resp);
            return -2;
        }
        cJSON *root = cJSON_ParseWithLength(resp.body ? resp.body : "", resp.body_len);
        const char *vm = jstr(root, "vm_id");
        const char *ep = jstr(root, "endpoint_url");
        if (!vm || !ep || !vm[0] || !ep[0]) {
            cJSON_Delete(root);
            http_response_free(&resp);
            snprintf(err, err_cap, "/api/session: no vm_id/endpoint_url");
            return -2;
        }
        if (!g_link)
            g_link = new Link();
        snprintf(g_link->vm_id, sizeof(g_link->vm_id), "%s", vm);
        snprintf(g_link->endpoint, sizeof(g_link->endpoint), "%s", ep);
        snprintf(g_link->cookie, sizeof(g_link->cookie), "%s", cookie);
        cJSON_Delete(root);
        http_response_free(&resp);
    }

    // 2. POST /api/hatch/token
    {
        cJSON *body = cJSON_CreateObject();
        cJSON_AddStringToObject(body, "vmAddress", g_link->endpoint);
        cJSON_AddStringToObject(body, "vmName", g_link->vm_id);
        char *json = cJSON_PrintUnformatted(body);
        cJSON_Delete(body);
        if (!json) {
            snprintf(err, err_cap, "out of memory");
            return -2;
        }
        const char *hdrs[] = {
            cookie_hdr,
            "Accept: */*",
            "Origin: https://muse.ai",
            "Referer: https://muse.ai/",
            "Sec-Fetch-Site: same-origin",
            "Sec-Fetch-Mode: cors",
            "Sec-Fetch-Dest: empty",
            "Content-Type: application/json",
            NULL,
        };
        http_response_t resp;
        int rc = https_request("muse.ai", "POST", "/api/hatch/token", hdrs, json, strlen(json), &resp);
        cJSON_free(json);
        if (rc != 0) {
            snprintf(err, err_cap, "muse.ai unreachable (%d: %.120s)", rc, http_last_error());
            return -2;
        }
        if (resp.status == 401 || resp.status == 403) {
            int st = resp.status;
            http_response_free(&resp);
            snprintf(err, err_cap, "token request refused (HTTP %d)", st);
            return -1;
        }
        if (resp.status < 200 || resp.status >= 300) {
            snprintf(err, err_cap, "/api/hatch/token HTTP %d", resp.status);
            http_response_free(&resp);
            return -2;
        }
        cJSON *root = cJSON_ParseWithLength(resp.body ? resp.body : "", resp.body_len);
        const char *tok = jstr(root, "token");
        const char *notary = jstr(root, "notary_token");
        if (!tok || !notary || !tok[0] || !notary[0]) {
            cJSON_Delete(root);
            http_response_free(&resp);
            snprintf(err, err_cap, "/api/hatch/token: no token/notary_token");
            return -2;
        }
        if (strlen(tok) >= sizeof(g_link->token) || strlen(notary) >= sizeof(g_link->notary)) {
            cJSON_Delete(root);
            http_response_free(&resp);
            snprintf(err, err_cap, "token too long");
            return -2;
        }
        snprintf(g_link->token, sizeof(g_link->token), "%s", tok);
        snprintf(g_link->notary, sizeof(g_link->notary), "%s", notary);
        cJSON_Delete(root);
        http_response_free(&resp);
    }
    cb_log("web chain ok: vm %.36s, token %u chars, notary %u chars", g_link->vm_id,
           (unsigned)strlen(g_link->token), (unsigned)strlen(g_link->notary));
    return 0;
}

// Ask muse.ai to start the user's VM. This is the web client's
// POST /api/hatch/vm/wake (cookie auth, body {"vm_id","retry_count"}); the
// route is CSRF-guarded by the browser Sec-Fetch-* fetch headers and answers
// 200 {"status":"wake_requested"} even when the VM is already up.
extern "C" int muse_wake_vm(int retry_count, char *err, size_t err_cap)
{
    if (err && err_cap)
        err[0] = '\0';
    if (!g_link)
        g_link = new Link();
    Link *l = g_link;
    if (!l->vm_id[0] || !l->cookie[0]) {
        snprintf(err, err_cap, "no session to wake");
        return -1;
    }

    char cookie_hdr[MUSE_COOKIE_MAX + 64];
    snprintf(cookie_hdr, sizeof(cookie_hdr), "Cookie: hatch_sess=%s", l->cookie);
    cJSON *body = cJSON_CreateObject();
    cJSON_AddStringToObject(body, "vm_id", l->vm_id);
    cJSON_AddNumberToObject(body, "retry_count", retry_count);
    char *json = cJSON_PrintUnformatted(body);
    cJSON_Delete(body);
    if (!json) {
        snprintf(err, err_cap, "out of memory");
        return -2;
    }
    const char *hdrs[] = {
        cookie_hdr,
        "Accept: */*",
        "Origin: https://muse.ai",
        "Referer: https://muse.ai/",
        "Sec-Fetch-Site: same-origin",
        "Sec-Fetch-Mode: cors",
        "Sec-Fetch-Dest: empty",
        "Content-Type: application/json",
        NULL,
    };
    http_response_t resp;
    int rc = https_request("muse.ai", "POST", "/api/hatch/vm/wake", hdrs, json,
                           strlen(json), &resp);
    cJSON_free(json);
    if (rc != 0) {
        snprintf(err, err_cap, "wake unreachable (%d: %.100s)", rc, http_last_error());
        return -2;
    }
    int st = resp.status;
    char snip[80] = "";
    if (resp.body && resp.body_len) {
        size_t n = resp.body_len < sizeof(snip) - 1 ? resp.body_len : sizeof(snip) - 1;
        memcpy(snip, resp.body, n);
        snip[n] = '\0';
        for (char *p = snip; *p; p++)
            if (*p == '\n' || *p == '\r' || *p == '\t')
                *p = ' ';
    }
    http_response_free(&resp);
    if (st == 200) {
        cb_log("vm wake accepted (retry %d): %.70s", retry_count, snip);
        return 0;
    }
    if (st == 401 || st == 403) {
        snprintf(err, err_cap, "wake refused (HTTP %d)", st);
        return -1;
    }
    snprintf(err, err_cap, "wake HTTP %d %.50s", st, snip);
    return -2;
}

// ---------------------------------------------------------------------------
// outbound helpers (noise_core)
// ---------------------------------------------------------------------------

static Stream *find_stream(Link *l, int64_t id)
{
    for (int i = 0; i < MAX_STREAMS; i++) {
        if (l->streams[i].kind != SK_NONE && l->streams[i].id == id)
            return &l->streams[i];
    }
    return nullptr;
}

static Stream *alloc_stream(Link *l, int64_t id, int kind)
{
    for (int i = 0; i < MAX_STREAMS; i++) {
        if (l->streams[i].kind == SK_NONE) {
            Stream &s = l->streams[i];
            s.id = id;
            s.kind = kind;
            s.status = 0;
            s.overflow = false;
            s.buf.clear();
            return &s;
        }
    }
    return nullptr;
}

static void free_stream(Link *l, int64_t id)
{
    for (int i = 0; i < MAX_STREAMS; i++) {
        if (l->streams[i].kind != SK_NONE && l->streams[i].id == id) {
            l->streams[i].kind = SK_NONE;
            l->streams[i].id = 0;
            l->streams[i].buf.clear();
            l->streams[i].buf.shrink_to_fit();
        }
    }
}

static bool flush_outbound(Link *l)
{
    while (l->session && l->session->HasOutboundWebSocketPayload()) {
        StatusWithSize r = l->session->WriteNextOutboundWebSocketPayload(
            ByteSpan(l->wsOut.data(), l->wsOut.size()));
        if (!r.ok()) {
            cb_log("encode outbound failed: %s", r.status().str());
            return false;
        }
        if (ws_send_binary(&l->ws, l->wsOut.data(), r.size()) != 0) {
            cb_log("ws send failed");
            return false;
        }
    }
    return true;
}

static int64_t open_stream_svc(Link *l, int kind, ServiceType svc, const char *verb,
                               const char *path, const HeaderView *hdrs, size_t nh,
                               const char *body, size_t body_len, bool end_body)
{
    int64_t id = l->next_stream_id++;
    if (!alloc_stream(l, id, kind)) {
        cb_log("no free stream slot");
        return 0;
    }
    ApplicationRequestView req;
    req.verb = StringView(verb);
    req.path = StringView(path);
    req.headers = Span<const HeaderView>(hdrs, nh);
    req.body = ConstByteSpan(reinterpret_cast<const uint8_t *>(body), body ? body_len : 0);
    req.end_body = end_body;
    StatusWithSize r = l->session->StartOutboundApplicationRequest(
        svc, id, req, ByteSpan(l->svcScratch.data(), l->svcScratch.size()),
        ByteSpan(l->envScratch.data(), l->envScratch.size()));
    if (!r.ok()) {
        cb_log("%s %s encode failed: %s", verb, path, r.status().str());
        free_stream(l, id);
        return 0;
    }
    if (!flush_outbound(l)) {
        free_stream(l, id);
        return 0;
    }
    return id;
}

static int64_t open_stream(Link *l, int kind, const char *verb, const char *path,
                           const HeaderView *hdrs, size_t nh, const char *body,
                           size_t body_len, bool end_body)
{
    return open_stream_svc(l, kind, ServiceType::Daemon, verb, path, hdrs, nh, body, body_len, end_body);
}

static bool send_body_chunk(Link *l, int64_t id, const uint8_t *data, size_t len, bool end_body)
{
    BodyChunkView chunk;
    chunk.data = ConstByteSpan(data, len);
    chunk.end_body = end_body;
    StatusWithSize r = l->session->StartOutboundBodyChunk(
        ServiceType::Daemon, id, chunk, ByteSpan(l->svcScratch.data(), l->svcScratch.size()),
        ByteSpan(l->envScratch.data(), l->envScratch.size()));
    if (!r.ok()) {
        cb_log("body chunk failed: %s", r.status().str());
        return false;
    }
    return flush_outbound(l);
}

// Tell the gateway we are done with a stream (cancels the old chat
// subscription before opening the next one).
static bool reset_stream(Link *l, int64_t id, const char *reason)
{
    if (!l || !l->session || !id)
        return false;
    ResetView rv;
    rv.code = ResetCode::Cancelled;
    rv.reason = StringView(reason ? reason : "cancelled");
    StatusWithSize r = l->session->StartOutboundReset(
        ServiceType::Daemon, id, rv, ByteSpan(l->svcScratch.data(), l->svcScratch.size()),
        ByteSpan(l->envScratch.data(), l->envScratch.size()));
    if (!r.ok()) {
        cb_log("reset stream %lld failed: %s", (long long)id, r.status().str());
        return false;
    }
    return flush_outbound(l);
}

static void notify_chat_changed(Link *l)
{
    if (g_cb.on_chat_changed)
        g_cb.on_chat_changed(l->chat_id, l->chat_title, l->chat_is_side ? 1 : 0);
}

// Open POST /chat/subscribe for the active chat (main chat when chat_id is
// empty, otherwise that side chat). want_history asks for the history replay
// once the gateway accepts the subscription.
static int open_subscribe(Link *l, bool want_history, int hist_limit)
{
    char req_id[48];
    snprintf(req_id, sizeof(req_id), "muse-%08x", (unsigned)net_now_ms());
    HeaderView hdrs[4];
    size_t nh = 0;
    hdrs[nh++] = {StringView("x-request-id"), StringView(req_id)};
    hdrs[nh++] = {StringView("x-app-id"), StringView(WEB_APP_ID)};
    hdrs[nh++] = {StringView("Content-Type"), StringView("application/json")};
    hdrs[nh++] = {StringView("accept"), StringView("application/x-ndjson")};
    char body[128];
    if (l->chat_id[0])
        snprintf(body, sizeof(body), "{\"session_id\":\"%s\"}", l->chat_id);
    else
        snprintf(body, sizeof(body), "{}");
    l->want_history_limit = want_history ? hist_limit : 0;
    l->sub_stream = open_stream(l, SK_SUB, "POST", "/chat/subscribe", hdrs, nh, body,
                                strlen(body), true);
    if (!l->sub_stream) {
        l->want_history_limit = 0;
        return -1;
    }
    return 0;
}

static bool ctrl_send_json(Link *l, const char *json)
{
    if (!l->ctrl_stream)
        return false;
    size_t n = strlen(json);
    std::vector<uint8_t> buf(4 + n);
    buf[0] = (uint8_t)(n & 0xFF);
    buf[1] = (uint8_t)((n >> 8) & 0xFF);
    buf[2] = (uint8_t)((n >> 16) & 0xFF);
    buf[3] = (uint8_t)((n >> 24) & 0xFF);
    memcpy(buf.data() + 4, json, n);
    return send_body_chunk(l, l->ctrl_stream, buf.data(), buf.size(), false);
}

// ---------------------------------------------------------------------------
// inbound: control channel JSON (link.register ack, link.invoke)
// ---------------------------------------------------------------------------

static void ctrl_send_result(Link *l, const char *id, bool ok, const char *payload_json,
                             const char *err_msg)
{
    cJSON *root = cJSON_CreateObject();
    cJSON_AddStringToObject(root, "method", "link.result");
    cJSON_AddStringToObject(root, "id", id ? id : "");
    cJSON_AddBoolToObject(root, "ok", ok);
    if (payload_json) {
        cJSON *p = cJSON_Parse(payload_json);
        if (p)
            cJSON_AddItemToObject(root, "payload", p);
    }
    if (err_msg)
        cJSON_AddStringToObject(root, "error", err_msg);
    char *json = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    if (json) {
        ctrl_send_json(l, json);
        cJSON_free(json);
    }
}

static void handle_invoke(Link *l, const cJSON *root)
{
    const char *id = jstr(root, "id");
    const char *command = jstr(root, "command");
    if (!command)
        command = "";
    cb_log("invoke: %s", command);
    if (!id)
        return;
    if (strcmp(command, "device.health") == 0) {
        char payload[256];
        snprintf(payload, sizeof(payload),
                 "{\"overall\":\"ok\",\"levels\":{},\"critical\":[],\"warnings\":[],"
                 "\"metrics\":{\"platform\":\"nintendo-3ds\",\"firmware\":\"muse3ds "
                 MUSE_APP_VERSION "\"}}");
        ctrl_send_result(l, id, true, payload, NULL);
    } else {
        char msg[160];
        snprintf(msg, sizeof(msg), "unsupported command: %s", command);
        ctrl_send_result(l, id, false, NULL, msg);
    }
}

static void handle_ctrl_json(Link *l, const char *json, size_t len)
{
    cJSON *root = cJSON_ParseWithLength(json, len);
    if (!root) {
        cb_log("ctrl: bad JSON (%u bytes)", (unsigned)len);
        return;
    }
    const char *method = jstr(root, "method");
    const char *id = jstr(root, "id");
    if (method && strcmp(method, "link.invoke") == 0) {
        handle_invoke(l, root);
    } else if (id && l->register_id[0] && strcmp(id, l->register_id) == 0) {
        const cJSON *failure = cJSON_GetObjectItemCaseSensitive(root, "error");
        if (failure && !cJSON_IsNull(failure) && !cJSON_IsFalse(failure)) {
            const char *reason = cJSON_IsString(failure) ? failure->valuestring
                                 : (cJSON_IsObject(failure) ? jstr(failure, "message") : NULL);
            cb_log("link.register rejected: %s", reason ? reason : "no reason");
        } else {
            l->registered = true;
            cb_log("link.register acked");
        }
    } else if (method) {
        cb_log("ctrl: %s", method);
    }
    cJSON_Delete(root);
}

static void drain_ctrl(Link *l, Stream *s)
{
    size_t off = 0;
    while (s->buf.size() - off >= 4) {
        const uint8_t *p = s->buf.data() + off;
        uint32_t n = (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
        if (s->buf.size() - off < 4 + (size_t)n)
            break;
        handle_ctrl_json(l, (const char *)(p + 4), n);
        off += 4 + n;
    }
    if (off > 0) {
        s->buf.erase(s->buf.begin(), s->buf.begin() + off);
    }
    if (s->buf.size() > 512 * 1024)
        s->buf.clear();
}

// ---------------------------------------------------------------------------
// inbound: chat subscribe events
// ---------------------------------------------------------------------------

static void finish_message(Link *l, const char *final_text)
{
    std::string full;
    if (final_text && final_text[0]) {
        full = final_text;
        if (l->turn_text.empty() && g_cb.on_reply_delta)
            g_cb.on_reply_delta(final_text);
    } else {
        full = l->turn_text;
    }
    l->turn_active = false;
    l->turn_have_msg = false;
    l->turn_voice = false;
    l->turn_heard = false;
    l->turn_msg_id[0] = 0;
    l->turn_text.clear();
    set_status(l, MUSE_STATUS_READY, "online");
    if (g_cb.on_reply_done)
        g_cb.on_reply_done(full.c_str());
}

static void handle_event_line(Link *l, const char *line, size_t len)
{
    cJSON *root = cJSON_ParseWithLength(line, len);
    if (!root)
        return;
    const char *type = jstr(root, "type");
    if (!type || strcmp(type, "event") != 0) {
        cJSON_Delete(root);
        return;
    }
    const char *event = jstr(root, "event");
    if (!event)
        event = "";
    const cJSON *payload = cJSON_GetObjectItemCaseSensitive(root, "payload");

    if (strcmp(event, "agent.status") == 0 || strcmp(event, "task.status") == 0) {
        const char *code = jstr(payload, "activity_code");
        const char *st = jstr(payload, "status");
        bool busy = false;
        if (code)
            busy = code[0] && strcmp(code, "online") != 0 && strcmp(code, "idle") != 0;
        else if (st)
            busy = st[0] && strcmp(st, "completed") != 0 && strcmp(st, "failed") != 0;
        if (l->turn_active)
            set_status(l, busy ? MUSE_STATUS_THINKING : MUSE_STATUS_THINKING, busy ? "working..." : "thinking...");
        cJSON_Delete(root);
        return;
    }

    if (strcmp(event, "message.user") == 0) {
        // A voice note's transcript arrives as a message.user row: either
        // "[Voice note]" before transcription or
        // "<transcript>\n[file:audio/wav ...]" once it's ready.
        if (l->turn_active && l->turn_voice && !l->turn_heard) {
            const char *text = jstr(payload, "display_text");
            if (!text || !text[0])
                text = jstr(payload, "content");
            if (!text || !text[0])
                text = jstr(payload, "text");
            if (text && text[0]) {
                std::string heard(text);
                size_t cut = heard.find("\n[file:");
                if (cut != std::string::npos)
                    heard.resize(cut);
                size_t b = 0;
                while (b < heard.size() &&
                       (heard[b] == '\n' || heard[b] == '\r' || heard[b] == ' ' || heard[b] == '\t'))
                    b++;
                heard.erase(0, b);
                while (!heard.empty() && (heard.back() == '\n' || heard.back() == '\r' ||
                                          heard.back() == ' ' || heard.back() == '\t'))
                    heard.pop_back();
                if (!heard.empty() && heard != "[Voice note]") {
                    l->turn_heard = true;
                    cb_log("heard: %.160s", heard.c_str());
                    if (g_cb.on_heard)
                        g_cb.on_heard(heard.c_str());
                }
            }
        }
        cJSON_Delete(root);
        return;
    }

    bool start = strcmp(event, "delta.message_start") == 0;
    bool append = strcmp(event, "delta.text_append") == 0;
    bool done = strcmp(event, "delta.message_done") == 0;
    bool fullmsg = strcmp(event, "message.assistant") == 0;
    if (!start && !append && !done && !fullmsg) {
        cJSON_Delete(root);
        return;
    }

    const char *id = jstr(payload, "message_id");
    if (!id || !id[0])
        id = jstr(root, "message_id");
    if (!id || !id[0])
        id = jstr(payload, "id");
    if (!id || !id[0]) {
        cJSON_Delete(root);
        return;
    }

    if (start) {
        if (l->turn_have_msg && strcmp(l->turn_msg_id, id) != 0 && !l->turn_text.empty()) {
            // A new message started before the previous one reported done.
            finish_message(l, NULL);
            l->turn_active = true;
        }
        if (!l->turn_have_msg || strcmp(l->turn_msg_id, id) != 0) {
            snprintf(l->turn_msg_id, sizeof(l->turn_msg_id), "%s", id);
            l->turn_have_msg = true;
            l->turn_text.clear();
        }
    } else if (append) {
        const char *text = jstr(payload, "text");
        if (text && text[0]) {
            if (!l->turn_have_msg) {
                snprintf(l->turn_msg_id, sizeof(l->turn_msg_id), "%s", id);
                l->turn_have_msg = true;
                l->turn_text.clear();
            }
            l->turn_text += text;
            if (g_cb.on_reply_delta)
                g_cb.on_reply_delta(text);
        }
    } else if (done) {
        const char *final_text = jstr(payload, "display_text");
        if (!final_text)
            final_text = jstr(payload, "content");
        finish_message(l, final_text);
    } else if (fullmsg) {
        const cJSON *ready = cJSON_GetObjectItemCaseSensitive(payload, "display_text_ready");
        if (!(ready && cJSON_IsFalse(ready))) {
            const char *final_text = jstr(payload, "display_text");
            if (!final_text)
                final_text = jstr(payload, "content");
            finish_message(l, final_text);
        }
    }
    cJSON_Delete(root);
}

static void handle_chat_ack(Link *l, const char *line, size_t len)
{
    cJSON *root = cJSON_ParseWithLength(line, len);
    if (!root)
        return;
    const cJSON *result = cJSON_GetObjectItemCaseSensitive(root, "result");
    const cJSON *obj = cJSON_IsObject(result) ? result : root;
    const char *mid = jstr(obj, "message_id");
    if (mid)
        cb_log("chat accepted (msg %s)", mid);
    // A brand-new side chat is created by its first message; follow it now.
    const char *sid = jstr(obj, "session_id");
    if (l->chat_pending_new && l->chat_is_side && sid && sid[0]) {
        l->chat_pending_new = false;
        if (strcmp(sid, l->chat_id) != 0) {
            snprintf(l->chat_id, sizeof(l->chat_id), "%s", sid);
            notify_chat_changed(l);
        }
        if (!l->sub_stream) {
            cb_log("side chat created (%.36s), subscribing", sid);
            open_subscribe(l, false, 0);
        }
    }
    cJSON_Delete(root);
}

static void drain_lines(Link *l, Stream *s)
{
    for (;;) {
        size_t nl = 0;
        bool found = false;
        for (size_t i = 0; i < s->buf.size(); i++) {
            if (s->buf[i] == '\n') {
                nl = i;
                found = true;
                break;
            }
        }
        if (!found) {
            if (s->buf.size() > 256 * 1024)
                s->buf.clear();
            return;
        }
        size_t len = nl;
        if (len > 0 && s->buf[len - 1] == '\r')
            len--;
        if (len > 0) {
            if (s->kind == SK_SUB)
                handle_event_line(l, (const char *)s->buf.data(), len);
            else if (s->kind == SK_CHAT)
                handle_chat_ack(l, (const char *)s->buf.data(), len);
        }
        s->buf.erase(s->buf.begin(), s->buf.begin() + nl + 1);
    }
}

static void stream_feed(Link *l, Stream *s, const uint8_t *data, size_t len)
{
    if (!s || len == 0)
        return;
    if (s->kind == SK_AVATAR_IMG && s->buf.size() + len > 512 * 1024) {
        if (!s->overflow)
            cb_log("avatar: image exceeds 512 KiB, dropped");
        s->overflow = true;
        s->buf.clear();
        return;
    }
    s->buf.insert(s->buf.end(), data, data + len);
    if (s->kind == SK_CTRL)
        drain_ctrl(l, s);
    else if (s->kind == SK_SUB || s->kind == SK_CHAT)
        drain_lines(l, s);
}

// ---------------------------------------------------------------------------
// inbound: chat list + history
// ---------------------------------------------------------------------------

// Drop "[image:...]" / "[file:...]" attachment placeholders and tidy the
// whitespace left behind.
static std::string clean_history_text(const char *in)
{
    std::string out;
    if (!in)
        return out;
    for (const char *p = in; *p;) {
        if (*p == '[' && (strncmp(p, "[image:", 7) == 0 || strncmp(p, "[file:", 6) == 0)) {
            const char *end = strchr(p, ']');
            if (!end)
                break;
            p = end + 1;
            continue;
        }
        out.push_back(*p++);
    }
    size_t b = 0, e = out.size();
    while (b < e && (out[b] == '\n' || out[b] == '\r' || out[b] == ' ' || out[b] == '\t'))
        b++;
    while (e > b && (out[e - 1] == '\n' || out[e - 1] == '\r' || out[e - 1] == ' ' || out[e - 1] == '\t'))
        e--;
    std::string res;
    res.reserve(e - b);
    int nl = 0;
    for (size_t i = b; i < e; i++) {
        char c = out[i];
        if (c == '\r')
            continue;
        if (c == '\n') {
            if (++nl > 2)
                continue;
        } else {
            nl = 0;
        }
        res.push_back(c);
    }
    return res;
}

static void parse_chat_list(Link *l, const std::vector<uint8_t> &buf)
{
    (void)l;
    cJSON *root = cJSON_ParseWithLength((const char *)buf.data(), buf.size());
    const cJSON *res = root ? cJSON_GetObjectItemCaseSensitive(root, "result") : NULL;
    const cJSON *arr = res ? cJSON_GetObjectItemCaseSensitive(res, "sessions") : NULL;
    if (!arr || !cJSON_IsArray(arr)) {
        cb_log("chat list: unexpected reply (%u bytes)", (unsigned)buf.size());
        cJSON_Delete(root);
        if (g_cb.on_chats)
            g_cb.on_chats(NULL, 0, 0);
        return;
    }
    std::vector<muse_chat_info_t> chats;
    const cJSON *it = NULL;
    cJSON_ArrayForEach(it, arr) {
        if ((int)chats.size() >= MUSE_MAX_CHATS)
            break;
        const cJSON *arch = cJSON_GetObjectItemCaseSensitive(it, "archived");
        if (arch && cJSON_IsTrue(arch))
            continue;
        const cJSON *peer = cJSON_GetObjectItemCaseSensitive(it, "peer_sidechat");
        if (peer && cJSON_IsTrue(peer))
            continue;
        const char *id = jstr(it, "session_id");
        if (!id || !id[0])
            continue;
        muse_chat_info_t c;
        memset(&c, 0, sizeof(c));
        snprintf(c.id, sizeof(c.id), "%s", id);
        const char *title = jstr(it, "title");
        snprintf(c.title, sizeof(c.title), "%s", (title && title[0]) ? title : "Side chat");
        const cJSON *prim = cJSON_GetObjectItemCaseSensitive(it, "is_primary");
        c.is_main = (prim && cJSON_IsTrue(prim)) ? 1 : 0;
        const cJSON *unread = cJSON_GetObjectItemCaseSensitive(it, "unread_count");
        c.unread = (unread && cJSON_IsNumber(unread)) ? unread->valueint : 0;
        const cJSON *pin = cJSON_GetObjectItemCaseSensitive(it, "pinned");
        c.pinned = (pin && cJSON_IsTrue(pin)) ? 1 : 0;
        const cJSON *upd = cJSON_GetObjectItemCaseSensitive(it, "updated_at_ms");
        c.updated_at_ms = (upd && cJSON_IsNumber(upd)) ? (int64_t)upd->valuedouble : 0;
        chats.push_back(c);
    }
    cJSON_Delete(root);
    // Main chat first, then pinned side chats, then most recently updated.
    std::sort(chats.begin(), chats.end(), [](const muse_chat_info_t &a, const muse_chat_info_t &b) {
        if (a.is_main != b.is_main)
            return a.is_main > b.is_main;
        if (a.pinned != b.pinned)
            return a.pinned > b.pinned;
        return a.updated_at_ms > b.updated_at_ms;
    });
    cb_log("chat list: %d chats", (int)chats.size());
    if (g_cb.on_chats)
        g_cb.on_chats(chats.empty() ? NULL : chats.data(), (int)chats.size(), 1);
}

static void parse_history(Link *l, const std::vector<uint8_t> &buf)
{
    (void)l;
    std::vector<std::pair<int, std::string>> msgs;
    cJSON *root = cJSON_ParseWithLength((const char *)buf.data(), buf.size());
    const cJSON *res = root ? cJSON_GetObjectItemCaseSensitive(root, "result") : NULL;
    const cJSON *arr = res ? cJSON_GetObjectItemCaseSensitive(res, "chat_events") : NULL;
    if (arr && cJSON_IsArray(arr)) {
        const cJSON *it = NULL;
        cJSON_ArrayForEach(it, arr) {
            const char *ev = jstr(it, "event_name");
            if (!ev)
                continue;
            int who;
            if (strcmp(ev, "message.user") == 0)
                who = 0;
            else if (strcmp(ev, "message.assistant") == 0 || strcmp(ev, "delta.message_done") == 0)
                who = 1;
            else
                continue; // widgets, status rows, deltas
            const char *text = jstr(it, "display_text");
            if (!text || !text[0])
                text = jstr(it, "content");
            if (!text || !text[0])
                text = jstr(it, "text");
            std::string clean = clean_history_text(text);
            if (clean.empty())
                continue;
            msgs.emplace_back(who, clean);
        }
    } else {
        cb_log("history: unexpected reply (%u bytes)", (unsigned)buf.size());
    }
    cJSON_Delete(root);
    cb_log("history: %d messages", (int)msgs.size());
    if (g_cb.on_history_begin)
        g_cb.on_history_begin();
    for (size_t i = 0; i < msgs.size(); i++) {
        if (g_cb.on_history_msg)
            g_cb.on_history_msg(msgs[i].first, msgs[i].second.c_str());
    }
    if (g_cb.on_history_end)
        g_cb.on_history_end((int)msgs.size());
}

// ---------------------------------------------------------------------------
// current Muse avatar (VM Gadget API)
// ---------------------------------------------------------------------------

static bool avatar_url_ok(const char *url)
{
    static const char prefix[] = "/api/gadget/identity/avatar?";
    if (!url || strncmp(url, prefix, sizeof(prefix) - 1) != 0)
        return false;
    size_t n = strlen(url);
    if (n >= 480)
        return false;
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)url[i];
        if (c <= ' ' || c >= 0x7f || c == '"' || c == '\\')
            return false;
    }
    return true;
}

static void avatar_request_image(Link *l, const cJSON *avatar, const cJSON *image,
                                 int64_t updated_ms)
{
    const char *url = jstr(image, "light");
    if (!url || !url[0])
        url = jstr(image, "dark");
    if (!avatar_url_ok(url)) {
        cb_log("avatar: identity has no usable image URL");
        return;
    }
    if (l->avatar_have && updated_ms > 0 && updated_ms == l->avatar_updated_ms) {
        cb_log("avatar unchanged (revision %lld)", (long long)updated_ms);
        return;
    }
    char path[512];
    size_t n = strlen(url);
    if (n >= sizeof(path))
        return;
    memcpy(path, url, n + 1);
    // Prefer the smallest 256+ px JPEG rendition when the identity lists one.
    const cJSON *rend = cJSON_GetObjectItemCaseSensitive(avatar, "still_renditions");
    const cJSON *sizes = cJSON_GetObjectItemCaseSensitive(rend, "sizes");
    const cJSON *formats = cJSON_GetObjectItemCaseSensitive(rend, "formats");
    bool has_jpeg = false;
    if (cJSON_IsArray(formats)) {
        const cJSON *f;
        cJSON_ArrayForEach(f, formats) {
            if (cJSON_IsString(f) && strcmp(f->valuestring, "jpeg") == 0)
                has_jpeg = true;
        }
    }
    unsigned best = 0;
    if (cJSON_IsArray(sizes)) {
        unsigned over = 0, largest = 0;
        const cJSON *sz;
        cJSON_ArrayForEach(sz, sizes) {
            if (!cJSON_IsNumber(sz))
                continue;
            int v = sz->valueint;
            if (v < 16 || v > 2048)
                continue;
            if ((unsigned)v > largest)
                largest = (unsigned)v;
            if ((unsigned)v >= 256 && (!over || (unsigned)v < over))
                over = (unsigned)v;
        }
        best = over ? over : largest;
    }
    if (has_jpeg && best) {
        char q[32];
        int qn = snprintf(q, sizeof(q), "&size=%u&format=jpeg", best);
        if (qn > 0 && n + (size_t)qn < sizeof(path))
            memcpy(path + n, q, (size_t)qn + 1);
    }
    l->avatar_pending_ms = updated_ms;
    l->avatar_img_stream = open_stream_svc(l, SK_AVATAR_IMG, ServiceType::Gadget, "GET",
                                           path, nullptr, 0, NULL, 0, true);
    cb_log("avatar: fetching %s image, stream %lld", best ? "jpeg" : "still",
           (long long)l->avatar_img_stream);
}

static void handle_avatar_identity(Link *l, const std::vector<uint8_t> &buf)
{
    cJSON *root = cJSON_ParseWithLength(buf.empty() ? "" : (const char *)buf.data(), buf.size());
    if (!root) {
        cb_log("avatar: identity JSON parse failed");
        return;
    }
    const cJSON *ok = cJSON_GetObjectItemCaseSensitive(root, "ok");
    const cJSON *result = cJSON_GetObjectItemCaseSensitive(root, "result");
    const cJSON *avatar = cJSON_GetObjectItemCaseSensitive(result, "avatar");
    const cJSON *image = cJSON_GetObjectItemCaseSensitive(avatar, "image");
    const cJSON *updated = cJSON_GetObjectItemCaseSensitive(result, "updated_ms");
    int64_t updated_ms = 0;
    if (cJSON_IsNumber(updated) && updated->valuedouble >= 0 &&
        updated->valuedouble < 9007199254740992.0)
        updated_ms = (int64_t)updated->valuedouble;
    if (cJSON_IsTrue(ok) && cJSON_IsObject(avatar) && cJSON_IsObject(image))
        avatar_request_image(l, avatar, image, updated_ms);
    else
        cb_log("avatar: identity has no avatar image");
    cJSON_Delete(root);
}

// Called once a stream's body has ended (or was reset), before its slot is
// freed: list/history bodies are parsed here, chat acks are flushed.
static void finish_stream(Link *l, Stream *s)
{
    if (!s)
        return;
    if (s->kind == SK_LIST) {
        if (l->list_stream == s->id)
            l->list_stream = 0;
        if (s->status >= 200 && s->status < 300) {
            parse_chat_list(l, s->buf);
        } else if (g_cb.on_chats) {
            g_cb.on_chats(NULL, 0, 0);
        }
    } else if (s->kind == SK_HIST) {
        if (l->hist_stream == s->id)
            l->hist_stream = 0;
        if (s->status >= 200 && s->status < 300) {
            parse_history(l, s->buf);
        } else {
            if (s->status)
                cb_log("chat/history -> HTTP %d", s->status);
            if (g_cb.on_history_begin)
                g_cb.on_history_begin();
            if (g_cb.on_history_end)
                g_cb.on_history_end(0);
        }
    } else if (s->kind == SK_CHAT) {
        // The ack may arrive without a trailing newline; hand over what's left.
        if (!s->buf.empty())
            handle_chat_ack(l, (const char *)s->buf.data(), s->buf.size());
        s->buf.clear();
    } else if (s->kind == SK_AVATAR_ID) {
        if (l->avatar_id_stream == s->id)
            l->avatar_id_stream = 0;
        if (s->status >= 200 && s->status < 300) {
            handle_avatar_identity(l, s->buf);
        } else if (s->status) {
            cb_log("avatar: identity -> HTTP %d", s->status);
        }
    } else if (s->kind == SK_AVATAR_IMG) {
        if (l->avatar_img_stream == s->id)
            l->avatar_img_stream = 0;
        bool jpeg = s->status >= 200 && s->status < 300 && !s->overflow &&
                    s->buf.size() > 4 && s->buf[0] == 0xFF && s->buf[1] == 0xD8;
        if (jpeg) {
            l->avatar_updated_ms = l->avatar_pending_ms;
            l->avatar_have = true;
            cb_log("avatar: image %u bytes (revision %lld)", (unsigned)s->buf.size(),
                   (long long)l->avatar_updated_ms);
            if (g_cb.on_avatar)
                g_cb.on_avatar(s->buf.data(), s->buf.size(), l->avatar_updated_ms);
        } else {
            cb_log("avatar: image -> HTTP %d, %u bytes (not a JPEG)",
                   s->status, (unsigned)s->buf.size());
        }
    }
}

static void handle_frame(Link *l, const DecodedServiceFrame &frame)
{
    Stream *s = find_stream(l, frame.stream_id);
    switch (frame.kind) {
    case ServiceFrameKind::Response: {
        int status = frame.response.status;
        if (s) {
            s->status = status;
            if (s->kind == SK_CHAT) {
                cb_log("chat/stream -> HTTP %d", status);
                if (status >= 400 && l->turn_active) {
                    bool was_voice = l->turn_voice;
                    l->turn_active = false;
                    l->turn_voice = false;
                    l->turn_heard = false;
                    set_status(l, MUSE_STATUS_READY, "online");
                    cb_log("chat request failed (HTTP %d)", status);
                    if (was_voice && g_cb.on_reply_done) {
                        char msg[96];
                        snprintf(msg, sizeof(msg), "Couldn't send that voice note (HTTP %d).", status);
                        g_cb.on_reply_done(msg);
                    }
                }
            } else if (s->kind == SK_SUB) {
                cb_log("chat/subscribe -> HTTP %d", status);
                if (status >= 200 && status < 300) {
                    if (l->want_history_limit > 0) {
                        int lim = l->want_history_limit;
                        l->want_history_limit = 0;
                        muse_fetch_history(lim);
                    }
                } else if (status == 404 && l->chat_is_side && !l->chat_pending_new) {
                    // The side chat is gone: fall back to the main chat.
                    cb_log("side chat not found - back to the main chat");
                    l->chat_id[0] = '\0';
                    snprintf(l->chat_title, sizeof(l->chat_title), "Main chat");
                    l->chat_is_side = false;
                    l->want_history_limit = 0;
                    notify_chat_changed(l);
                    open_subscribe(l, true, MUSE_HISTORY_LIMIT);
                } else {
                    l->want_history_limit = 0;
                }
            } else if (s->kind == SK_CTRL) {
                cb_log("link-control -> HTTP %d", status);
            } else if (s->kind == SK_LIST) {
                cb_log("session/list -> HTTP %d", status);
            } else if (s->kind == SK_HIST) {
                cb_log("chat/history -> HTTP %d", status);
            }
        }
        if (!frame.response.body.empty())
            stream_feed(l, s, frame.response.body.data(), frame.response.body.size());
        if (frame.response.end_body && s) {
            finish_stream(l, s);
            free_stream(l, frame.stream_id);
        }
        break;
    }
    case ServiceFrameKind::BodyChunk:
        stream_feed(l, s, frame.body_chunk.data.data(), frame.body_chunk.data.size());
        if (frame.body_chunk.end_body && s) {
            finish_stream(l, s);
            free_stream(l, frame.stream_id);
        }
        break;
    case ServiceFrameKind::Reset: {
        cb_log("stream %lld reset (code %d) %.*s", (long long)frame.stream_id,
               (int)frame.reset.code, (int)frame.reset.reason.size(), frame.reset.reason.data());
        if (s && s->kind == SK_CHAT && l->turn_active) {
            bool voice_fail = l->turn_voice && l->turn_text.empty();
            l->turn_active = false;
            l->turn_voice = false;
            l->turn_heard = false;
            set_status(l, MUSE_STATUS_READY, "online");
            if (g_cb.on_reply_done)
                g_cb.on_reply_done(voice_fail ? "Couldn't send that voice note - try again."
                                              : l->turn_text.c_str());
            l->turn_text.clear();
        }
        if (s)
            finish_stream(l, s);
        free_stream(l, frame.stream_id);
        break;
    }
    default:
        break;
    }
}

// ---------------------------------------------------------------------------
// connect / disconnect
// ---------------------------------------------------------------------------

extern "C" void muse_link_set_callbacks(const muse_callbacks_t *cbs)
{
    if (cbs)
        g_cb = *cbs;
    else
        memset(&g_cb, 0, sizeof(g_cb));
}

extern "C" int muse_fetch_avatar(void)
{
    Link *l = g_link;
    if (!l || !l->connected || !l->session)
        return -1;
    int64_t id = open_stream_svc(l, SK_AVATAR_ID, ServiceType::Gadget, "GET",
                                 "/api/gadget/identity", nullptr, 0, NULL, 0, true);
    if (!id)
        return -1;
    l->avatar_id_stream = id;
    return 0;
}

extern "C" void muse_avatar_set_revision(int64_t updated_ms)
{
    Link *l = g_link;
    if (!l)
        return;
    l->avatar_updated_ms = updated_ms > 0 ? updated_ms : 0;
    l->avatar_have = updated_ms > 0;
}

extern "C" const char *muse_vm_id(void)
{
    return g_link ? g_link->vm_id : "";
}

extern "C" int muse_is_connected(void)
{
    return (g_link && g_link->connected) ? 1 : 0;
}

extern "C" void muse_disconnect(void)
{
    Link *l = g_link;
    if (!l)
        return;
    if (l->session) {
        delete l->session;
        l->session = nullptr;
    }
    if (l->ws_up) {
        ws_free(&l->ws);
        l->ws_up = false;
    }
    if (l->tls_up) {
        tls_close(&l->tls);
        l->tls_up = false;
    }
    if (l->fd >= 0) {
        net_close(l->fd);
        l->fd = -1;
    }
    for (int i = 0; i < MAX_STREAMS; i++) {
        l->streams[i].kind = SK_NONE;
        l->streams[i].id = 0;
        l->streams[i].buf.clear();
    }
    l->connected = false;
    l->registered = false;
    l->turn_active = false;
    l->turn_have_msg = false;
    l->turn_voice = false;
    l->turn_heard = false;
    l->turn_text.clear();
    l->ctrl_stream = 0;
    l->sub_stream = 0;
    l->hist_stream = 0;
    l->list_stream = 0;
    l->want_history_limit = 0;
    l->chat_pending_new = false;
}

static char *build_register_json(Link *l, const char *req_id)
{
    cJSON *root = cJSON_CreateObject();
    cJSON_AddStringToObject(root, "type", "req");
    cJSON_AddStringToObject(root, "id", req_id);
    cJSON_AddStringToObject(root, "method", "link.register");
    cJSON *p = cJSON_CreateObject();
    cJSON_AddStringToObject(p, "node_id", l->node_id);
    cJSON_AddStringToObject(p, "display_name", l->display_name);
    cJSON_AddStringToObject(p, "platform", "nintendo-3ds");
    cJSON_AddStringToObject(p, "version", MUSE_APP_VERSION);
    cJSON_AddStringToObject(p, "device_family", "link");
    cJSON_AddStringToObject(p, "model_id", "muse-3ds");
    cJSON_AddBoolToObject(p, "is_wakeup_supported", false);
    cJSON *cmds = cJSON_CreateObject();
    cJSON *h = cJSON_CreateObject();
    cJSON_AddStringToObject(h, "description",
                            "Report basic health of the 3DS gadget (platform, firmware, uptime).");
    cJSON_AddItemToObject(h, "required", cJSON_CreateObject());
    cJSON_AddItemToObject(h, "optional", cJSON_CreateObject());
    cJSON_AddItemToObject(cmds, "device.health", h);
    cJSON_AddItemToObject(p, "commands_v2", cmds);
    cJSON_AddItemToObject(root, "params", p);
    char *json = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    return json;
}

static int build_upgrade_path(Link *l, char *out, size_t cap)
{
    char e_vm[512], e_tok[4096], e_not[2560], req_id[48];
    if (http_url_encode(l->vm_id, e_vm, sizeof(e_vm)) < 0 ||
        http_url_encode(l->token, e_tok, sizeof(e_tok)) < 0 ||
        http_url_encode(l->notary, e_not, sizeof(e_not)) < 0)
        return -1;
    make_uuid(req_id, sizeof(req_id));
    int n = snprintf(out, cap,
                     NOISE_PATH "?vm_id=%s&auth_token=%s&notary_token=%s&app_id=" WEB_APP_ID
                                "&app_version=2&request_id=%s",
                     e_vm, e_tok, e_not, req_id);
    return (n > 0 && (size_t)n < cap) ? 0 : -1;
}

extern "C" int muse_connect(char *err, size_t err_cap)
{
    if (err && err_cap)
        err[0] = '\0';
    if (!g_link)
        g_link = new Link();
    Link *l = g_link;
    if (l->connected)
        return 0;

    load_node_id(l);

    // Ensure we have the web-chain credentials.
    if (!l->token[0] || !l->notary[0] || !l->vm_id[0]) {
        char cookie[MUSE_COOKIE_MAX];
        if (!muse_cookie_load(cookie, sizeof(cookie))) {
            snprintf(err, err_cap, "not signed in");
            return -1;
        }
        set_status(l, MUSE_STATUS_SIGNING_IN, "Signing in to muse.ai...");
        int rc = muse_web_signin(cookie, err, err_cap);
        if (rc != 0)
            return -1;
    }

    set_status(l, MUSE_STATUS_CONNECTING, "Reaching the Muse gateway...");
    l->wsOut.assign(WS_OUT_CAP, 0);
    l->svcScratch.assign(SCRATCH_CAP, 0);
    l->envScratch.assign(SCRATCH_CAP, 0);
    l->tfScratch.assign(SCRATCH_CAP, 0);
    l->srScratch.assign(SCRATCH_CAP, 0);
    l->wsRx.assign(160 * 1024, 0);
    l->hdrStorage.assign(16, HeaderView{});

    l->fd = net_tcp_connect(GATEWAY_HOST, GATEWAY_PORT, 15000);
    if (l->fd < 0) {
        snprintf(err, err_cap, "cannot reach %s", GATEWAY_HOST);
        return -1;
    }
    if (tls_connect(&l->tls, l->fd, GATEWAY_HOST) != 0) {
        snprintf(err, err_cap, "TLS: %s", tls_last_error());
        net_close(l->fd);
        l->fd = -1;
        return -1;
    }
    l->tls_up = true;

    char *path = (char *)malloc(8192);
    if (!path) {
        snprintf(err, err_cap, "out of memory");
        muse_disconnect();
        return -1;
    }
    if (build_upgrade_path(l, path, 8192) != 0) {
        free(path);
        snprintf(err, err_cap, "upgrade path too long");
        muse_disconnect();
        return -1;
    }
    int wrc = ws_connect(&l->ws, &l->tls, GATEWAY_HOST, path, NULL, 15000);
    free(path);
    if (wrc != 0) {
        // 502/503/504: the gateway could not reach the VM (suspended). Tell
        // the caller so it can wake the VM and try again.
        int asleep = (wrc == 502 || wrc == 503 || wrc == 504);
        if (wrc > 0)
            snprintf(err, err_cap, "gateway refused the upgrade (HTTP %d: %.150s)", wrc,
                     ws_last_response());
        else
            snprintf(err, err_cap, "websocket upgrade failed");
        muse_disconnect();
        return asleep ? MUSE_CONNECT_ASLEEP : -1;
    }
    l->ws_up = true;

    // Noise XX handshake.
    set_status(l, MUSE_STATUS_CONNECTING, "Noise handshake...");
    l->session = new ClientSession(l->crypto);
    {
        StatusWithSize m1 = l->session->WriteHandshakeMessage1(ByteSpan(l->wsOut.data(), l->wsOut.size()));
        if (!m1.ok() || ws_send_binary(&l->ws, l->wsOut.data(), m1.size()) != 0) {
            snprintf(err, err_cap, "handshake msg1 failed");
            muse_disconnect();
            return -1;
        }
        int n = ws_recv(&l->ws, l->wsRx.data(), l->wsRx.size(), 15000);
        if (n <= 0) {
            snprintf(err, err_cap, "no handshake reply from gateway");
            muse_disconnect();
            return -1;
        }
        uint8_t peer_extra[256];
        size_t peer_extra_written = 0;
        Status s2 = l->session->ReadHandshakeMessage2(
            ConstByteSpan(l->wsRx.data(), (size_t)n), ByteSpan(peer_extra, sizeof(peer_extra)),
            peer_extra_written);
        if (!s2.ok()) {
            snprintf(err, err_cap, "handshake msg2 rejected: %s", s2.str());
            muse_disconnect();
            return -1;
        }
        ConstByteSpan empty_auth(static_cast<const uint8_t *>(nullptr), 0);
        StatusWithSize m3 = l->session->WriteHandshakeMessage3(
            empty_auth, ByteSpan(l->wsOut.data(), l->wsOut.size()));
        if (!m3.ok() || ws_send_binary(&l->ws, l->wsOut.data(), m3.size()) != 0) {
            snprintf(err, err_cap, "handshake msg3 failed");
            muse_disconnect();
            return -1;
        }
        if (!l->session->isEstablished()) {
            snprintf(err, err_cap, "noise session not established");
            muse_disconnect();
            return -1;
        }
    }
    cb_log("noise session established");

    // Open POST /link-control and register.
    set_status(l, MUSE_STATUS_CONNECTING, "Registering gadget...");
    l->next_stream_id = 1;
    l->ctrl_stream = open_stream(l, SK_CTRL, "POST", "/link-control", NULL, 0, NULL, 0, false);
    if (!l->ctrl_stream) {
        snprintf(err, err_cap, "cannot open /link-control");
        muse_disconnect();
        return -1;
    }
    make_uuid(l->register_id, sizeof(l->register_id));
    char *reg = build_register_json(l, l->register_id);
    if (!reg || !ctrl_send_json(l, reg)) {
        if (reg)
            cJSON_free(reg);
        snprintf(err, err_cap, "cannot send link.register");
        muse_disconnect();
        return -1;
    }
    cJSON_free(reg);

    l->connected = true;
    l->last_ping_ms = net_now_ms();
    uint32_t deadline = net_now_ms() + 15000;
    while (!l->registered && l->connected) {
        if ((int32_t)(deadline - net_now_ms()) <= 0) {
            snprintf(err, err_cap, "link.register timed out");
            muse_disconnect();
            return -1;
        }
        if (muse_poll(150) < 0) {
            snprintf(err, err_cap, "connection lost during registration");
            return -1;
        }
    }
    if (!l->registered) {
        snprintf(err, err_cap, "registration failed");
        muse_disconnect();
        return -1;
    }

    // A fresh connection starts on the main chat and follows it; the history
    // replay is fetched once the subscription is accepted.
    l->chat_id[0] = '\0';
    snprintf(l->chat_title, sizeof(l->chat_title), "Main chat");
    l->chat_is_side = false;
    l->chat_pending_new = false;
    notify_chat_changed(l);
    if (open_subscribe(l, true, MUSE_HISTORY_LIMIT) != 0) {
        snprintf(err, err_cap, "cannot open /chat/subscribe");
        muse_disconnect();
        return -1;
    }

    set_status(l, MUSE_STATUS_READY, "online");
    cb_log("connected to VM %.36s", l->vm_id);
    return 0;
}

// ---------------------------------------------------------------------------
// poll + chat
// ---------------------------------------------------------------------------

extern "C" int muse_poll(int timeout_ms)
{
    Link *l = g_link;
    if (!l || !l->connected || !l->session)
        return -1;

    uint32_t now = net_now_ms();
    if ((int32_t)(now - l->last_ping_ms) >= 15000) {
        ws_send_ping(&l->ws);
        l->last_ping_ms = now;
    }

    int n = ws_recv(&l->ws, l->wsRx.data(), l->wsRx.size(), timeout_ms);
    if (n == 0)
        return 0;
    if (n < 0) {
        if (n == -3)
            cb_log("gateway frame larger than receive buffer");
        else if (l->ws.closed)
            cb_log("connection closed by gateway (code %d%s%s)", l->ws.close_code,
                   l->ws.close_reason[0] ? " " : "", l->ws.close_reason);
        else
            cb_log("connection closed by gateway");
        set_status(l, MUSE_STATUS_ERROR, "disconnected");
        muse_disconnect();
        return -1;
    }

    for (int attempt = 0; attempt < 3; attempt++) {
        ClientSessionInboundResult res = l->session->ProcessInboundWebSocketPayload(
            ConstByteSpan(l->wsRx.data(), (size_t)n),
            ByteSpan(l->tfScratch.data(), l->tfScratch.size()),
            ByteSpan(l->srScratch.data(), l->srScratch.size()),
            Span<HeaderView>(l->hdrStorage.data(), l->hdrStorage.size()));
        if (res.ok() && res.frame_status == InboundFrameStatus::Complete) {
            handle_frame(l, res.frame);
            return 0;
        }
        if (res.frame_status == InboundFrameStatus::NeedMore) {
            if (res.required_headers > l->hdrStorage.size()) {
                l->hdrStorage.resize(res.required_headers);
                continue;
            }
            return 0; // more transport frames needed
        }
        cb_log("inbound frame error: %s", res.status.str());
        set_status(l, MUSE_STATUS_ERROR, "protocol error");
        muse_disconnect();
        return -1;
    }
    return 0;
}

// Open a /chat/stream turn and send the body (whole when small, else in
// 16 KiB chunks so the encrypted frame stays inside WS_OUT_CAP).
static int start_chat_turn(Link *l, const char *json, size_t len, bool voice)
{
    char req_id[48];
    make_uuid(req_id, sizeof(req_id));
    HeaderView hdrs[4];
    size_t nh = 0;
    hdrs[nh++] = {StringView("x-request-id"), StringView(req_id)};
    hdrs[nh++] = {StringView("x-app-id"), StringView(WEB_APP_ID)};
    hdrs[nh++] = {StringView("Content-Type"), StringView("application/json")};

    l->turn_active = true;
    l->turn_have_msg = false;
    l->turn_voice = voice;
    l->turn_heard = false;
    l->turn_msg_id[0] = 0;
    l->turn_text.clear();

    bool whole = len <= 60000;
    int64_t id = open_stream(l, SK_CHAT, "POST", "/chat/stream", hdrs, nh, whole ? json : NULL,
                             whole ? len : 0, whole);
    bool ok = id != 0;
    if (ok && !whole) {
        size_t off = 0;
        while (off < len) {
            size_t chunk = len - off > 16384 ? 16384 : len - off;
            if (!send_body_chunk(l, id, (const uint8_t *)json + off, chunk, off + chunk == len)) {
                ok = false;
                break;
            }
            off += chunk;
        }
    }
    if (!ok) {
        l->turn_active = false;
        l->turn_voice = false;
        l->turn_heard = false;
        cb_log("chat/stream send failed");
        return -1;
    }
    set_status(l, MUSE_STATUS_THINKING, "thinking...");
    return 0;
}

extern "C" int muse_send_chat(const char *text)
{
    Link *l = g_link;
    if (!l || !l->connected || !l->session || !text)
        return -1;
    if (l->turn_active) {
        cb_log("still waiting for the previous reply");
        return -1;
    }

    cJSON *body = cJSON_CreateObject();
    cJSON_AddStringToObject(body, "message", text);
    cJSON_AddStringToObject(body, "output_modality", "text");
    if (l->chat_id[0])
        cJSON_AddStringToObject(body, "session_id", l->chat_id);
    char *json = cJSON_PrintUnformatted(body);
    cJSON_Delete(body);
    if (!json)
        return -1;
    int rc = start_chat_turn(l, json, strlen(json), false);
    cJSON_free(json);
    return rc;
}

// ---------------------------------------------------------------------------
// voice notes
// ---------------------------------------------------------------------------
//
// A voice note is the same POST /chat/stream as a text turn, with the WAV
// (16 kHz mono PCM16) base64-encoded in an audio/wav item and Meta's
// plain-text instruction in "message" (same body the ESP32 gadget sends).
// The transcript comes back as a message.user row on /chat/subscribe.

#define MUSE_VOICE_NOTE_INSTRUCTION \
    "This query comes from a voice note, never answer in markdown format or with " \
    "emojis; use plain text, because emojis and markdown cause problems for audio playback."

static const char VOICE_NOTE_HEAD[] =
    "{\"message\":\"" MUSE_VOICE_NOTE_INSTRUCTION "\",\"output_modality\":\"text\"";

static const char VOICE_NOTE_ITEMS[] =
    ",\"items\":[{\"type\":\"file\","
    "\"mime_type\":\"audio/wav\",\"filename\":\"voice_note.wav\",\"data_base64\":\"";

static const char VOICE_NOTE_TAIL[] = "\"}]}";

static void put_u16le(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xFF);
    p[1] = (uint8_t)((v >> 8) & 0xFF);
}

static void put_u32le(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFF);
    p[1] = (uint8_t)((v >> 8) & 0xFF);
    p[2] = (uint8_t)((v >> 16) & 0xFF);
    p[3] = (uint8_t)((v >> 24) & 0xFF);
}

static void wav_header(uint8_t h[44], uint32_t rate, uint32_t data_bytes)
{
    memcpy(h, "RIFF", 4);
    put_u32le(h + 4, 36 + data_bytes);
    memcpy(h + 8, "WAVE", 4);
    memcpy(h + 12, "fmt ", 4);
    put_u32le(h + 16, 16);         // fmt chunk size
    put_u16le(h + 20, 1);          // PCM
    put_u16le(h + 22, 1);          // mono
    put_u32le(h + 24, rate);
    put_u32le(h + 28, rate * 2);   // byte rate
    put_u16le(h + 32, 2);          // block align
    put_u16le(h + 34, 16);         // bits per sample
    memcpy(h + 36, "data", 4);
    put_u32le(h + 40, data_bytes);
}

static size_t b64_encode(const uint8_t *src, size_t n, char *out)
{
    static const char T[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    char *o = out;
    size_t i = 0;
    while (i + 3 <= n) {
        uint32_t v = ((uint32_t)src[i] << 16) | ((uint32_t)src[i + 1] << 8) | (uint32_t)src[i + 2];
        *o++ = T[(v >> 18) & 63];
        *o++ = T[(v >> 12) & 63];
        *o++ = T[(v >> 6) & 63];
        *o++ = T[v & 63];
        i += 3;
    }
    size_t rem = n - i;
    if (rem == 1) {
        uint32_t v = (uint32_t)src[i] << 16;
        *o++ = T[(v >> 18) & 63];
        *o++ = T[(v >> 12) & 63];
        *o++ = '=';
        *o++ = '=';
    } else if (rem == 2) {
        uint32_t v = ((uint32_t)src[i] << 16) | ((uint32_t)src[i + 1] << 8);
        *o++ = T[(v >> 18) & 63];
        *o++ = T[(v >> 12) & 63];
        *o++ = T[(v >> 6) & 63];
        *o++ = '=';
    }
    return (size_t)(o - out);
}

extern "C" int muse_send_voice(const int16_t *pcm, size_t samples)
{
    Link *l = g_link;
    if (!l || !l->connected || !l->session || !pcm || samples == 0)
        return -1;
    if (l->turn_active) {
        cb_log("still waiting for the previous reply");
        return -1;
    }
    if (samples > (size_t)MUSE_VOICE_RATE * 60) {
        cb_log("voice note too long");
        return -1;
    }
    size_t data_bytes = samples * 2;
    size_t wav_bytes = 44 + data_bytes;
    uint8_t *wav = (uint8_t *)malloc(wav_bytes);
    if (!wav) {
        cb_log("out of memory for voice note");
        return -1;
    }
    wav_header(wav, MUSE_VOICE_RATE, (uint32_t)data_bytes);
    memcpy(wav + 44, pcm, data_bytes);

    size_t b64_len = 4 * ((wav_bytes + 2) / 3);
    char sid[96];
    if (l->chat_id[0])
        snprintf(sid, sizeof(sid), ",\"session_id\":\"%s\"", l->chat_id);
    else
        sid[0] = '\0';
    size_t sid_len = strlen(sid);
    size_t head_len = (sizeof(VOICE_NOTE_HEAD) - 1) + sid_len + (sizeof(VOICE_NOTE_ITEMS) - 1);
    size_t tail_len = sizeof(VOICE_NOTE_TAIL) - 1;
    size_t body_len = head_len + b64_len + tail_len;
    char *body = (char *)malloc(body_len + 1);
    if (!body) {
        free(wav);
        cb_log("out of memory for voice note");
        return -1;
    }
    char *p = body;
    memcpy(p, VOICE_NOTE_HEAD, sizeof(VOICE_NOTE_HEAD) - 1);
    p += sizeof(VOICE_NOTE_HEAD) - 1;
    memcpy(p, sid, sid_len);
    p += sid_len;
    memcpy(p, VOICE_NOTE_ITEMS, sizeof(VOICE_NOTE_ITEMS) - 1);
    p += sizeof(VOICE_NOTE_ITEMS) - 1;
    b64_encode(wav, wav_bytes, p);
    p += b64_len;
    memcpy(p, VOICE_NOTE_TAIL, tail_len);
    body[body_len] = '\0';
    free(wav);

    cb_log("voice note: %.1fs, %u PCM bytes, %u body bytes",
           (double)samples / (double)MUSE_VOICE_RATE, (unsigned)data_bytes, (unsigned)body_len);
    int rc = start_chat_turn(l, body, body_len, true);
    free(body);
    if (rc == 0)
        cb_log("voice note sent");
    return rc;
}

extern "C" void muse_cancel_turn(void)
{
    Link *l = g_link;
    if (!l)
        return;
    l->turn_active = false;
    l->turn_have_msg = false;
    l->turn_voice = false;
    l->turn_heard = false;
    l->turn_msg_id[0] = 0;
    l->turn_text.clear();
    set_status(l, MUSE_STATUS_READY, "online");
}

// ---------------------------------------------------------------------------
// side chats: list, switch, history
// ---------------------------------------------------------------------------

static void cancel_turn_state(Link *l)
{
    l->turn_active = false;
    l->turn_have_msg = false;
    l->turn_voice = false;
    l->turn_heard = false;
    l->turn_msg_id[0] = 0;
    l->turn_text.clear();
}

static void close_chat_streams(Link *l)
{
    if (l->sub_stream) {
        reset_stream(l, l->sub_stream, "chat switch");
        free_stream(l, l->sub_stream);
        l->sub_stream = 0;
    }
    if (l->hist_stream) {
        reset_stream(l, l->hist_stream, "chat switch");
        free_stream(l, l->hist_stream);
        l->hist_stream = 0;
    }
    l->want_history_limit = 0;
}

extern "C" int muse_list_chats(void)
{
    Link *l = g_link;
    if (!l || !l->connected || !l->session)
        return -1;
    if (l->list_stream) {
        reset_stream(l, l->list_stream, "new list request");
        free_stream(l, l->list_stream);
        l->list_stream = 0;
    }
    char req_id[48];
    make_uuid(req_id, sizeof(req_id));
    HeaderView hdrs[3];
    size_t nh = 0;
    hdrs[nh++] = {StringView("x-request-id"), StringView(req_id)};
    hdrs[nh++] = {StringView("x-app-id"), StringView(WEB_APP_ID)};
    hdrs[nh++] = {StringView("accept"), StringView("application/json")};
    int64_t id = open_stream(l, SK_LIST, "GET", "/api/session/list?include_peer_sidechats=true",
                             hdrs, nh, "", 0, true);
    if (!id)
        return -1;
    l->list_stream = id;
    return 0;
}

extern "C" int muse_fetch_history(int limit)
{
    Link *l = g_link;
    if (!l || !l->connected || !l->session)
        return -1;
    if (limit < 1)
        limit = 1;
    if (limit > 50)
        limit = 50;
    if (l->hist_stream) {
        reset_stream(l, l->hist_stream, "new history request");
        free_stream(l, l->hist_stream);
        l->hist_stream = 0;
    }
    char req_id[48];
    make_uuid(req_id, sizeof(req_id));
    HeaderView hdrs[3];
    size_t nh = 0;
    hdrs[nh++] = {StringView("x-request-id"), StringView(req_id)};
    hdrs[nh++] = {StringView("x-app-id"), StringView(WEB_APP_ID)};
    hdrs[nh++] = {StringView("accept"), StringView("application/json")};
    char path[192];
    if (l->chat_id[0])
        snprintf(path, sizeof(path), "/chat/history?limit=%d&session_id=%s", limit, l->chat_id);
    else
        snprintf(path, sizeof(path), "/chat/history?limit=%d", limit);
    int64_t id = open_stream(l, SK_HIST, "GET", path, hdrs, nh, "", 0, true);
    if (!id)
        return -1;
    l->hist_stream = id;
    return 0;
}

extern "C" int muse_switch_chat(const char *session_id, const char *title)
{
    Link *l = g_link;
    if (!l || !l->connected || !l->session)
        return -1;
    cancel_turn_state(l);
    close_chat_streams(l);
    l->chat_pending_new = false;
    if (session_id && session_id[0]) {
        snprintf(l->chat_id, sizeof(l->chat_id), "%s", session_id);
        snprintf(l->chat_title, sizeof(l->chat_title), "%s", (title && title[0]) ? title : "Side chat");
        l->chat_is_side = true;
    } else {
        l->chat_id[0] = '\0';
        snprintf(l->chat_title, sizeof(l->chat_title), "Main chat");
        l->chat_is_side = false;
    }
    cb_log("switching to %s chat (%.36s)", l->chat_is_side ? "side" : "main", l->chat_title);
    notify_chat_changed(l);
    if (open_subscribe(l, true, MUSE_HISTORY_LIMIT) != 0) {
        cb_log("cannot open /chat/subscribe");
        // Mark the link failed so the main loop's poll recovery runs instead
        // of leaving the link without a subscription.
        set_status(l, MUSE_STATUS_ERROR, "disconnected");
        muse_disconnect();
        return -1;
    }
    set_status(l, MUSE_STATUS_READY, "online");
    return 0;
}

extern "C" int muse_new_side_chat(void)
{
    Link *l = g_link;
    if (!l || !l->connected || !l->session)
        return -1;
    cancel_turn_state(l);
    close_chat_streams(l);
    char id[MUSE_CHAT_ID_MAX];
    make_uuid(id, sizeof(id));
    snprintf(l->chat_id, sizeof(l->chat_id), "%s", id);
    snprintf(l->chat_title, sizeof(l->chat_title), "New side chat");
    l->chat_is_side = true;
    l->chat_pending_new = true;
    cb_log("new side chat %.36s", l->chat_id);
    notify_chat_changed(l);
    set_status(l, MUSE_STATUS_READY, "online");
    return 0;
}

extern "C" const char *muse_active_chat_id(void)
{
    return g_link ? g_link->chat_id : "";
}

extern "C" const char *muse_active_chat_title(void)
{
    return g_link ? g_link->chat_title : "Main chat";
}

extern "C" int muse_active_is_side(void)
{
    return (g_link && g_link->chat_is_side) ? 1 : 0;
}
