#include "webui.h"
#include "webapi.h"
#include "videomode.h"
#include "hostvideo.h"
#include "bugreport.h"
#include "hostreport.h"
#include "configlist.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <stddef.h>

// ---- the mailbox (T106 D2) ---------------------------------------------------------------------
// The UI task writes the snapshot and takes commands; the web tasks read the snapshot and post commands. The small fields (the command, the note) are in a critical section
// (a few bytes). The snapshot is ~60 KB with 256 entries: it is guarded by a mutex of its own, never by a critical section (interrupts stay on while it is copied). Both
// sides are tasks (the UI task publishes; web_copy and web_has_net run in the web tasks); a holder only copies memory and waits for nothing, so neither can hold the mutex
// while waiting for the other. A copy takes the header and the rows in use, not the whole array of 256.
#ifndef WEBUI_NO_BOARD
#include "FreeRTOS.h"
#include "task.h"
#include "semphr.h"
#include "hostdomain.h"
#define WEB_LOCK() portENTER_CRITICAL()
#define WEB_UNLOCK() portEXIT_CRITICAL()
static SemaphoreHandle_t g_snap_mx;
static bool snap_take(void)
{
    if (!g_snap_mx) {
        SemaphoreHandle_t m = xSemaphoreCreateMutex();
        WEB_LOCK();
        if (!g_snap_mx) {
            g_snap_mx = m;
            m = 0;
        }
        WEB_UNLOCK();
        if (m) {
            vSemaphoreDelete(m);
        }
    }
    return g_snap_mx && xSemaphoreTake(g_snap_mx, portMAX_DELAY) == pdTRUE;
}
static void snap_give(void) { xSemaphoreGive(g_snap_mx); }
#else
#define WEB_LOCK() do { } while (0)
#define WEB_UNLOCK() do { } while (0)
static bool snap_take(void) { return true; }
static void snap_give(void) { }
#endif

static WebSnapshot *g_snap;                // T347 D6: ~60 KB with 256 entries: from the heap at the first publish
static volatile bool g_snap_valid;
static volatile unsigned g_menu_rev;       // the revision of the menu list the page reads (webapi_snap_rev), kept for the UI service's snapshot
static WebCmd g_cmd;
static volatile bool g_cmd_waiting;
static char g_note[96];

// The header, the rows 0..n-1 of each per-entry array and the tail: what a reader of the snapshot looks at (every loop of it runs to s->n).
static void snap_copy(WebSnapshot *d, const WebSnapshot *s)
{
    int n = s->n < 0 ? 0 : s->n > BOOT_MAX ? BOOT_MAX : s->n;
    memcpy(d, s, offsetof(WebSnapshot, name));
    memcpy(d->name, s->name, (size_t)n * sizeof(s->name[0]));
    memcpy(d->path, s->path, (size_t)n * sizeof(s->path[0]));
    memcpy(d->state, s->state, (size_t)n * sizeof(s->state[0]));
    memcpy(d->configs, s->configs, (size_t)n * sizeof(s->configs[0]));
    memcpy(d->startable, s->startable, (size_t)n * sizeof(s->startable[0]));
    memcpy(&d->app_date, &s->app_date, offsetof(WebSnapshot, size) - offsetof(WebSnapshot, app_date));
    memcpy(d->size, s->size, (size_t)n * sizeof(s->size[0]));
    memcpy(d->hash, s->hash, (size_t)n * sizeof(s->hash[0]));
    memcpy(d->defcfg, s->defcfg, (size_t)n * sizeof(s->defcfg[0]));
    memcpy(&d->settext, &s->settext, sizeof(WebSnapshot) - offsetof(WebSnapshot, settext));
}

void web_publish(const WebSnapshot *s)
{
    if (!g_snap) {
        g_snap = (WebSnapshot *)malloc(sizeof(WebSnapshot));         // the one writer is the UI task
    }
    if (!g_snap || !snap_take()) {
        return;
    }
    snap_copy(g_snap, s);
    g_snap_valid = true;
    g_menu_rev = webapi_snap_rev(s);
    snap_give();
}

unsigned web_menu_rev(void) { return g_menu_rev; }

bool web_take(WebCmd *out)
{
    WEB_LOCK();
    bool had = g_cmd_waiting;
    if (had) {
        *out = g_cmd;
        g_cmd_waiting = false;
    }
    WEB_UNLOCK();
    return had;
}

void web_result(const char *text)
{
    WEB_LOCK();
    snprintf(g_note, sizeof(g_note), "%s", text ? text : "");
    WEB_UNLOCK();
}

const char *web_note(void) { return g_note; }

void web_queue_for_test(const WebCmd *c)
{
    web_post(c);
}

bool web_post(const WebCmd *c)
{
    WEB_LOCK();
    bool free_slot = !g_cmd_waiting;
    if (free_slot) {
        g_cmd = *c;
        g_cmd_waiting = true;
    }
    WEB_UNLOCK();
    return free_slot;
}

const WebSnapshot *web_request_snap;

void web_copy(WebSnapshot *s, char *note, int notelen)
{
    if (g_snap_valid && g_snap && snap_take()) {
        snap_copy(s, g_snap);
        snap_give();
    } else {
        memset(s, 0, sizeof(*s));
    }
    WEB_LOCK();
    snprintf(note, notelen, "%s", g_note);
    WEB_UNLOCK();
}

bool web_has_net(char *ip, int len)
{
    bool up = false;
    if (g_snap_valid && g_snap && snap_take()) {
        up = g_snap->net;
        if (up) {
            snprintf(ip, len, "%s", g_snap->ip);
        }
        snap_give();
    }
    return up;
}

// ---- small helpers -------------------------------------------------------------------------------
#define EMIT(...) do { int w_ = snprintf(out + n, max - n, __VA_ARGS__); \
                       if (w_ < 0 || w_ >= max - n) { out[n] = 0; return n; } n += w_; } while (0)

// One field out of "a=1&b=2". Returns false when the key is not there.
static char g_parse_why[96];                 // why the last web_parse said 400 ("" = no reason)
const char *web_parse_why(void) { return g_parse_why; }

static bool field(const char *body, const char *key, char *out, int max)
{
    int kl = (int)strlen(key);
    for (const char *p = body; p && *p; ) {
        const char *amp = strchr(p, '&');
        if (!strncmp(p, key, kl) && p[kl] == '=') {
            const char *v = p + kl + 1;
            int len = (int)((amp ? amp : v + strlen(v)) - v);
            if (len > max - 1) {
                len = max - 1;
            }
            // percent decoding, enough for a path: %XX and +
            int o = 0;
            for (int i = 0; i < len && o < max - 1; i++) {
                if (v[i] == '%' && i + 2 < len) {
                    char h[3] = { v[i + 1], v[i + 2], 0 };
                    out[o++] = (char)strtol(h, 0, 16);
                    i += 2;
                } else {
                    out[o++] = (v[i] == '+') ? ' ' : v[i];
                }
            }
            out[o] = 0;
            return true;
        }
        if (!amp) {
            break;
        }
        p = amp + 1;
    }
    return false;
}

bool web_form_field(const char *body, const char *key, char *out, int max) { return field(body, key, out, max); }

static int field_int(const char *body, const char *key, int def)
{
    char v[24];
    return field(body, key, v, sizeof(v)) ? atoi(v) : def;
}

// ---- the JSON ------------------------------------------------------------------------------------
static const char *jesc(const char *s)
{
    static char buf4[4][200];
    static int turn;
    char *buf = buf4[turn++ & 3];
    const int max = (int)sizeof(buf4[0]);
    int n = 0;
    for (; s && *s && n < max - 3; s++) {
        if (*s == '"' || *s == '\\') {
            buf[n++] = '\\';
            buf[n++] = *s;
        } else if ((unsigned char)*s >= 0x20) {
            buf[n++] = *s;
        }
    }
    buf[n] = 0;
    return buf;
}

int web_json(const WebSnapshot *s, const char *note, char *out, int max)
{
    int n = 0;
    EMIT("{\"app\":\"%s\",\"network\":%s,\"ip\":\"%s\",",
         jesc(s->app), s->net ? "true" : "false", s->ip);
    EMIT("\"video\":{\"system\":%d,\"hdmi\":%d,\"system_name\":\"%s\",\"hdmi_name\":\"%s\",\"default\":%d,\"offered\":[",
         s->vid_sys, s->vid_hdmi, video_sys_name(s->vid_sys), video_hdmi_name(s->vid_hdmi), s->vid_def);
    {
        int hl[VID_HDMI_COUNT];
        int hn = hv_list((uint16_t)s->vid_mask, s->vid_sys, hl);
        for (int k = 0; k < hn; k++) {
            EMIT("%s%d", k ? "," : "", hl[k]);
        }
    }
    EMIT("]},");
    EMIT("\"media\":{\"usb\":%s,\"sd\":%s,\"text\":\"%s\"},",
         s->usb ? "true" : "false", s->sd ? "true" : "false", jesc(s->media));
    EMIT("\"boot\":\"%s\",\"default\":%d,\"note\":\"%s\",\"menu\":[", bootcfg_boot_name(s->boot), s->def,
         jesc(note ? note : ""));
    for (int i = 0; i < s->n; i++) {
        EMIT("%s{\"name\":\"%s\"", i ? "," : "", jesc(s->name[i]));
        EMIT(",\"path\":\"%s\",\"state\":\"%s\",\"startable\":%s,\"configs\":%d}",
             jesc(s->path[i]), s->state[i], s->startable[i] ? "true" : "false", s->configs[i]);
    }
    EMIT("]");
    if (s->q_text[0]) {
        EMIT(",\"question\":{\"id\":\"%s\",\"text\":\"%s\"}", jesc(s->q_id), jesc(s->q_text));
    }
    EMIT("}");
    return n;
}

// ---- T162: GET /v1/report ------------------------------------------------------------------------
WebGet web_get_route(const char *path)
{
    return path && !strcmp(path, "/v1/status") ? WEBGET_STATUS : path && !strcmp(path, "/v1/report") ? WEBGET_REPORT : WEBGET_NONE;
}

int web_report_head(uint32_t fattime, bool time_valid, char *out, int max)
{
    char stamp[BR_STAMP_LEN];
    br_stamp(stamp, fattime, time_valid);
    return snprintf(out, max, "Content-Type: text/plain; charset=utf-8\r\nContent-Disposition: attachment; filename=\"%s.txt\"\r\n", stamp);
}

// ---- the routes ----------------------------------------------------------------------------------
bool web_parse(const char *path, const char *query, const char *body, WebCmd *cmd, const WebSnapshot *s, int *status)
{
    memset(cmd, 0, sizeof(*cmd));
    g_parse_why[0] = 0;
    *status = 404;
    if (!path) {
        return false;
    }
    if (!body || !*body) {
        body = query ? query : "";
    }

    if (!strcmp(path, "/v1/video")) {
        int hdmi = field_int(body, "hdmi", -2);
        if (hdmi < -1 || hdmi >= VID_HDMI_COUNT) {
            *status = 400;
            return false;
        }
        cmd->kind = WEB_VIDEO;
        cmd->a = 0;
        cmd->b = hdmi;
        *status = 202;
        return true;
    }
    if (!strcmp(path, "/v1/boot")) {
        int i = field_int(body, "index", -1);
        if (i < 0 || i >= s->n) {
            *status = 400;
            return false;
        }
        if (!s->startable[i]) {
            *status = 409;                   // it is in the menu but cannot be started
            return false;
        }
        cmd->kind = WEB_BOOT;
        cmd->a = i;
        cmd->config[0] = 0;
        char cfgname[96];
        if (field(body, "config", cfgname, sizeof(cfgname)) && cfgname[0]) {                 // T198 S13: the same start as the overlay's RETURN on a config; absent = the entry's auto config, as RETURN on its row
            const char *why = config_name_why(cfgname);                       // a name that is not a config name is refused, never cut to 32 characters
            if (why[0]) {
                snprintf(g_parse_why, sizeof(g_parse_why), "%s", why);
                for (char *q = g_parse_why; *q; q++) {
                    if (*q == '"' || *q == '\\') {
                        *q = '\'';                                             // the reason goes into a JSON string as it is
                    }
                }
                *status = 400;
                return false;
            }
            snprintf(cmd->config, sizeof(cmd->config), "%s", cfgname);
        }
        *status = 202;
        return true;
    }
    if (!strcmp(path, "/v1/menu/remove") || !strcmp(path, "/v1/default")) {
        int i = field_int(body, "index", -1);
        if (i < 0 || i >= s->n) {
            *status = 400;
            return false;
        }
        cmd->kind = path[4] == 'd' ? WEB_DEFAULT : WEB_REMOVE;
        cmd->a = i;
        *status = 202;
        return true;
    }
    if (!strcmp(path, "/v1/powercycle")) {                       // T290 D6: the ESP32 power cycle, as the stock firmware's menu item (the board starts again from the power-on)
        cmd->kind = WEB_POWERCYCLE;
        *status = 202;
        return true;
    }
    return false;
}

#ifndef WEBUI_NO_BOARD
#include "webnet.h"
#include "webapi.h"
#include "webfile.h"
#include "hostfs.h"
#include "cor.h"
#include "filemanager.h"
#include "nettransport.h"
#include "netalloc.h"

namespace {

bool g_up;

class HostWs : public NetWs {            // no RTTI in the image: the kind is a field
public:
    bool ui;
    explicit HostWs(bool u) : ui(u) { }
};

class WebWs : public HostWs {
public:
    WebWs() : HostWs(false) { }
    WebnetWs w;
    int handle(const char *msg, int n, char *out, int cap) { return webnet_ws_handle(&w, msg, n, out, cap); }
    int next(char *out, int cap) { return webnet_ws_next(&w, out, cap); }
};

// The host application's side of the shared transport (coreapp/src/nettransport.h): the answers are webnet.cc's.
// The UI socket /v1/ui/ws: a client session of the service (webnet_ui_*).
class UiWsConn : public HostWs {
public:
    UicClient *c;
    WebnetPage page;                     // T360 D14: one page at a time
    UiWsConn() : HostWs(true), c(0) { page.epoch = page.drop = 0; page.terminal = page.told = false; }
    int kept(int n) { return webnet_page_gone(&page) ? 0 : n; }      // T360 D17: a new access key was made while the message was made: it may show the new key
    int handle(const char *msg, int n, char *out, int cap) { return webnet_page_gone(&page) ? 0 : kept(webnet_ui_handle(c, msg, n, out, cap)); }
    int next(char *out, int cap)
    {
        int t = webnet_page_next(&page, out, cap);
        if (t > 0 || webnet_page_gone(&page)) return t;                // the taken-over page gets its one message and nothing after it
        return kept(webnet_ui_next(c, out, cap));
    }
    bool done() { return webnet_page_gone(&page) || webnet_ui_done(c); }
};

class HostNet : public NetApp {
public:
    int serve(const HttpReq &q, char *out, int cap, bool *ws) { return webnet_serve(q, out, cap, ws); }
    int serve_bad(const HttpReq &q, char *out, int cap) { return webnet_serve_bad(q, out, cap); }
    int body_plan(HttpReq *q) { return strcmp(q->method, "PUT") ? -1 : webfile_plan(q, webnet_guard(*q)); }        // T360 B: the page's upload; every other body stays inline
    NetStream *open_stream(const HttpReq &q) { return strcmp(q.method, "GET") ? 0 : webfile_open_download(q, webnet_guard(q)); }
    NetWs *ws_open_path(const char *path, bool terminal)
    {
        if (!strcmp(path, "/v1/ui/ws")) {
            UiWsConn *w = net_new<UiWsConn>();
            if (!w) {
                return 0;
            }
            w->c = webnet_ui_open();
            if (!w->c) {
                net_delete(w);
                return 0;
            }
            webnet_page_claim(&w->page, terminal);  // the newest page wins; the one before is told on its next turn (<= 100 ms)
            return w;
        }
        return ws_open();
    }
    NetWs *ws_open()
    {
        WebWs *w = net_new<WebWs>();
        if (w) {
            webnet_ws_open(&w->w);
        }
        return w;
    }
    void ws_close(NetWs *w)
    {
        if (static_cast<HostWs *>(w)->ui) {
            UiWsConn *u = static_cast<UiWsConn *>(w);
            webnet_ui_close(u->c);
            net_delete(u);
        } else {
            net_delete(static_cast<WebWs *>(w));
        }
    }
};
HostNet g_net;

// The icon of a core file for the page: the file's own icon part (a large .cor), read with the network task's own FileSource as the listings are. A .cfw has none here (the page shows its tag).
bool web_icon(const char *path, uint8_t *out, uint32_t *tag)
{
    uint32_t size = 0, mtime = 0;
    if (!hostfs_stat(path, &size, &mtime)) {
        return false;
    }
    CorInfo *ci = net_new<CorInfo>();
    if (!ci) {
        return false;
    }
    bool ok = false;
    FileSource src(path);
    if (src.ok() && cor_probe(src, *ci) == COR_ERR_LARGE && ci->size[COR_PART_ICON] == 2048) {
        ok = cor_read_part(src, *ci, COR_PART_ICON, out, 0, 0, false) == COR_OK;
    }
    net_delete(ci);
    *tag = size * 2654435761u ^ mtime;
    return ok;
}
bool web_fm_private(const char *path) { return FileManager::getFileManager()->is_private_path(path); }
bool web_fm_busy(const char *path) { return FileManager::getFileManager()->is_open_for_writing(path); }
uint32_t web_conn_id() { return (uint32_t)(uintptr_t)xTaskGetCurrentTaskHandle(); }
void web_crit_enter() { portENTER_CRITICAL(); }
void web_crit_exit() { portEXIT_CRITICAL(); }
SemaphoreHandle_t g_serve_lock;
void web_serve_take() { xSemaphoreTake(g_serve_lock, portMAX_DELAY); }
void web_serve_give() { xSemaphoreGive(g_serve_lock); }

// D6: no address, nothing to serve
bool net_up(char *ip, int len)
{
    return web_has_net(ip, len);
}

}  // namespace

// What a request needs besides a network: the host's applications ask without one (T324 D10).
void web_env_init(void)
{
    if (g_serve_lock) {
        return;
    }
    g_serve_lock = xSemaphoreCreateMutex();
    webnet_set_lock(web_serve_take, web_serve_give);
    static const WebFs fs = { hostfs_media, hostfs_page, hostfs_why, web_icon, webfile_settle };      // the page reads the media with the network task's own calls (as FTP does)
    webapi_set_fs(&fs);
    webnet_set_crit(web_crit_enter, web_crit_exit);
    webnet_set_conn_id(web_conn_id);
    static const WebFileEnv fenv = { hostfs_fo(), web_fm_private, web_crit_enter, web_crit_exit, web_fm_busy, hostapi_fs_touched };
    webfile_set_env(&fenv);
}

void web_start(void)
{
    if (g_up) {
        return;
    }
    g_up = true;
    NetConfig cfg;
    cfg.port = WEB_PORT;
    cfg.clients_max = 4;                     // a browser opens several connections at once
    cfg.ws_max = 3;                          // the page, a terminal and the one that takes a place over; the last slot stays for plain requests
    cfg.out_max = HOST_REPORT_OUT_MAX > WEB_PAGE_MAX ? HOST_REPORT_OUT_MAX : WEB_PAGE_MAX;   // the bug report (HOST_REPORT_MAX) goes out in one piece with its headers, and the page lists every entry (T347)
    cfg.share_out = true;                    // ... in one buffer for all clients
    cfg.stack_words = 2 * configMINIMAL_STACK_SIZE;
    cfg.ws_msg_max = 12288;                  // the UI service's snapshot goes out in one message
    cfg.name = "web";
    web_env_init();
    nettransport_start(&g_net, cfg, net_up);
}
#endif
