#include "hostdomain.h"
#include "host_core_webcfg.h"
#include "hostdecl.h"
#include "host_core.h"
#include "webui.h"
#include "webapi.h"
#include "hostops.h"
#include "hostlists.h"
#include "host_core_flow_wifi.h"
#include "svc.h"
#include "ops_glue.h"
#include "host_core_ui.h"
#include "host_core_cfgov.h"
#include "host_core_dl.h"
#include "keyboard.h"
#include "webfsops.h"
#include "host_core_flow_roms.h"
#include "webfile.h"
#include "svcjson.h"
#include "coretouch.h"
#include "host_core_txp.h"

FoFs *hostfs_fo(void);          // hostfs.h (not included: it pulls the file layer); tests/hostapp/hostcore_stubs.cc stands in
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

namespace {

#define SNAP_MAX 12000                    // under the host's WebSocket message limit (webui.cc ws_msg_max 12288) with room for the envelope: a snapshot is one message
#define QMAX 320
#define ROWS_WINDOW 24                    // rows of a list in a snapshot: the window around the cursor
#define PICK_MAX 24
static_assert(HC_TAKE_MAX <= PICK_MAX, "the page shows every firmware of the list of T382");
#define CMD_BASE 0x10000                  // queue entries from CMD_BASE to CMD_BASE + CMD_N - 1 are commands; HC_ACT_KEY values (host_core.h) are intents; the rest are keys
#define CMD_N 16

enum DlgKind { DK_NONE = 0, DK_PAGE, DK_ENTRY, DK_PICK };

struct Dlg {
    int kind;
    HostPageInfo page;
    int yes_key, no_key;
    bool destructive;
    char entry_title[96], entry_sub[140], entry_typed[96], entry_hint[124];
    char pick_title[96], pick_hint[124];
    char pick_label[PICK_MAX][60];
    char pick_id[PICK_MAX][UIC_ID_MAX + 1];      // made from the label; no two rows have the same
    char pick_badge[PICK_MAX][40];
    char pick_msg[96];
    int pick_tone;                      // HcTone of pick_msg: the page takes the colour the board has
    bool pick_cfg, pick_armed;
    bool entry_secret;
    int pick_n, pick_sel;
};

// A command in the queue: it runs when it is popped, in order with the keys before it (a view change is a key, so a focus or a field step that belongs to the
// new view has to wait for it).
enum CmdKind { CMD_FOCUS_ROW = 1, CMD_FOCUS_FIELD, CMD_STEP, CMD_SET, CMD_GOTO, CMD_ARM_TEXT };
struct Cmd {
    int kind;
    char a[40], b[96];
    int n;
};

HostModel *g_m;
HostApiPlatform g_plat;
UicService g_svc;
char g_snap[SNAP_MAX];
bool g_up;

int g_q[QMAX];
int g_qh, g_qn;
Cmd g_cmd[CMD_N];
int g_cmd_next;
bool g_cmd_busy[CMD_N];

Dlg g_dlg;
bool g_waiting;
// T324 D5: an application's question is up (hostapps.cc): the screen waits for it on every pass; a text and a path are answered by the application's dialog itself.
bool g_app_up;
int g_app_kind;
char g_app_title[64];
bool (*g_app_answer)(const char *, char *, int);
bool g_in_pump;
char g_ask_text[200];
int g_ask_yes, g_ask_no;
bool g_ask_remote;
char g_arm_text[96];
bool g_arm_text_set;

char g_flow_id[8];
bool g_flow_on;
bool g_flow_cancel_sent;
bool g_flow_bad;
char g_flow_last_note[100];
bool g_flow_remote;                        // the running flow was started by an operation: a question that writes answers no after a minute, as long as nothing is written yet
char g_flow_why[160];                      // why it cannot be stopped now
bool g_answered;                           // an answer from outside is on its way to the screen as keys: until they are taken no question is reported

// The destructive row action that waits for its answer. The screen owns the arm (hostmodel.h, HostModel::arm): the question is open exactly as long as the screen is
// armed with `token`. `used` with token 0: the question is being raised (claimed, the arm not made yet).
struct Pend {
    bool used;
    uint32_t token;
    char ask[200];                         // what UicQuestion::text holds
    bool op;                               // T389: the question of an operation (g_op): its page is up as a job, token 0
    int key;                               // ... and the key of an answer from outside, until that job took it
};
Pend g_pend;
// T389: the operation that waits for its question
struct OpAsked {
    char name[UIC_ID_MAX + 1];
    char args[UIC_ARGS_MAX];
};
OpAsked g_op;
bool g_op_on, g_op_yes;                    // a handler runs; ... and the person said yes to it
char g_flow_title[64];
char g_version[24];
// T360: a job the page asked for that outlives its intent, run by the UI loop after the reply (hostapi_pass) as a job of the service: the add of a core file to the menu (the SHA-256 of
// a large one takes seconds), or the host update of an uploaded .txu (reg 5, addpath)
struct WebJob {
    bool pending;
    int reg;
    bool add;
    char addpath[220];
};
WebJob g_wjob;
char g_hold[8];                            // what the board holds for the browser now: "upload" or ""; the snapshot names it so the page does not draw the board's page too
const HostWebModel *g_wm;                  // T360: the page's reads and actions on the host's models (hostdomain.h), set by the app
uint32_t g_reg_last;                       // when the page last asked for the registry (hostapi_pass lets the client go after a quiet time)
bool (*g_job_tick)(const char *);          // the screen's line between the chunks of a job (hostapi_set_job_tick)
bool g_key_local = true;                   // the key the screen handles now came from the board

const HostDecl &D() { return host_decl(); }

// ---- the queue -------------------------------------------------------------------------------------------------------------------------
// A remote key waits at the tail and may not take the last QLOCAL_RESERVE places; the board's own key goes in front of whatever waits and may use them (T192 L5: the person at
// the device is never behind a remote client, and a key of theirs is not dropped without a word).
#define QLOCAL_RESERVE 16
#define QLOCAL 0x40000000                  // set on a key of the board's own: the screen tells a key at the board from one of the queue's
bool q_push(int v, bool local = false)
{
    if (g_qn >= (local ? QMAX : QMAX - QLOCAL_RESERVE)) {
        return false;
    }
    if (local) {
        g_qh = (g_qh + QMAX - 1) % QMAX;
        g_q[g_qh] = v | QLOCAL;
    } else {
        g_q[(g_qh + g_qn) % QMAX] = v;
    }
    g_qn++;
    return true;
}

// An intent of host_core in the queue, in order with the keys and commands around it; the screen takes it as it takes a key (on_key).
bool q_act(int act, bool local)
{
    return q_push(HC_ACT_KEY(act), local);
}

bool q_cmd(int kind, const char *a, const char *b, int n)
{
    for (int t = 0; t < CMD_N; t++) {
        int i = (g_cmd_next + t) % CMD_N;
        if (!g_cmd_busy[i]) {
            g_cmd_busy[i] = true;
            g_cmd[i].kind = kind;
            snprintf(g_cmd[i].a, sizeof(g_cmd[i].a), "%s", a ? a : "");
            snprintf(g_cmd[i].b, sizeof(g_cmd[i].b), "%s", b ? b : "");
            g_cmd[i].n = n;
            g_cmd_next = (i + 1) % CMD_N;
            if (!q_push(CMD_BASE + i)) {
                g_cmd_busy[i] = false;
                return false;
            }
            return true;
        }
    }
    return false;
}

void run_cmd(const Cmd &c)
{
    char why[120];
    why[0] = 0;
    switch (c.kind) {
    case CMD_FOCUS_ROW: g_m->focus(c.a, c.n); break;
    case CMD_FOCUS_FIELD: g_m->field_focus(c.a); break;
    case CMD_STEP: g_m->field_step(c.a, c.n, why, sizeof(why)); break;
    case CMD_SET: g_m->field_set(c.a, c.b, why, sizeof(why)); break;
    case CMD_GOTO: g_m->browse_goto(c.a, why, sizeof(why)); break;
    case CMD_ARM_TEXT:
        snprintf(g_arm_text, sizeof(g_arm_text), "%s", c.b);
        g_arm_text_set = true;
        break;
    }
    if (why[0]) {
        hostapi_note(why, true);
    }
}

// ---- key names ---------------------------------------------------------------------------------------------------------------------------
int key_code(const char *name)
{
    static const struct { const char *n; int k; } K[] = {
        { "up", KEY_UP }, { "down", KEY_DOWN }, { "left", KEY_LEFT }, { "right", KEY_RIGHT }, { "ret", KEY_RETURN }, { "return", KEY_RETURN },
        { "enter", KEY_RETURN }, { "back", KEY_ESCAPE }, { "esc", KEY_ESCAPE }, { "del", KEY_DELETE }, { "bksp", KEY_BACK }, { "runstop", KEY_BREAK },
        { "space", KEY_SPACE }, { "home", KEY_HOME }, { "pgup", KEY_PAGEUP }, { "pgdn", KEY_PAGEDOWN }, { "tab", KEY_TAB }, { "any", KEY_SPACE },
        { "ins", KEY_INSERT }, { "clear", KEY_CLEAR }, { "end", KEY_END }, { "find", KEY_CBM_SPACE },
        { "f1", KEY_F1 }, { "f2", KEY_F2 }, { "f3", KEY_F3 }, { "f4", KEY_F4 }, { "f5", KEY_F5 }, { "f6", KEY_F6 }, { "f7", KEY_F7 }, { "f8", KEY_F8 }
    };
    for (unsigned i = 0; i < sizeof(K) / sizeof(K[0]); i++) {
        if (!strcasecmp(name, K[i].n)) {
            return K[i].k;
        }
    }
    if (name[0] == '#' && name[1]) {                    // a raw code: the board's own keys enter by it
        return atoi(name + 1);
    }
    if (name[0] && !name[1] && (unsigned char)name[0] >= 0x20 && (unsigned char)name[0] < 0x7F) {
        return (unsigned char)name[0];
    }
    return -1;
}

// A key code as a `key` intent names it (what the snapshot advertises for a question).
void key_name(int k, char *out)
{
    out[0] = out[1] = out[2] = out[3] = out[4] = 0;
    if (k == KEY_RETURN) strcpy(out, "ret");
    else if (k == KEY_ESCAPE) strcpy(out, "esc");
    else if (k == KEY_LEFT) strcpy(out, "left");
    else if (k == KEY_DELETE) strcpy(out, "del");
    else if (k >= 0x20 && k < 0x7F) { out[0] = (char)k; }
    else snprintf(out, 8, "#%d", k);
}

// The intent that opens a view (the five navigation keys are intents of host_core).
int nav_act(int view)
{
    switch (view) {
    case HVW_MENU: return HCA_NAV_MENU;
    case HVW_BROWSE: return HCA_NAV_BROWSE;
    case HVW_DOWNLOAD: return HCA_NAV_DOWNLOAD;
    case HVW_EDIT: return HCA_NAV_EDIT;
    case HVW_SET: return HCA_NAV_SETTINGS;
    }
    return HCA_NONE;
}

bool q_act(int act, bool local = false);

// ---- rows and their ids -------------------------------------------------------------------------------------------------------------------
struct RowKey {
    char id[UIC_ID_MAX + 1];
};

void make_row_id(const char *prefix, const char *ident, int dup, char *out, int cap)
{
    uic_id_make(prefix, ident, out, cap);
    if (dup) {
        char suf[8];
        snprintf(suf, sizeof(suf), ".%d", dup + 1);
        int sl = (int)strlen(suf), l = (int)strlen(out);
        if (l + sl > UIC_ID_MAX) {
            l = UIC_ID_MAX - sl;
        }
        memcpy(out + l, suf, sl + 1);
    }
}

char g_seen[200][UIC_ID_MAX + 1];

// The id of row i of the list in the page; the same rule in the snapshot and in the lookup (a row whose identity another shares gets an ordinal).
int find_row(const HPage &pg, const char *id)
{
    if (!pg.list) {
        return -1;
    }
    int n = g_m->rows(pg.list);
    int nseen = 0;
    for (int i = 0; i < n; i++) {
        HRow r;
        if (!g_m->row(pg.list, i, &r)) {
            continue;
        }
        int dup = 0;
        for (int k = 0; k < nseen; k++) {
            char tmp[UIC_ID_MAX + 1];
            uic_id_make(pg.prefix, r.ident, tmp, sizeof(tmp));
            if (!strcmp(g_seen[k], tmp)) {
                dup++;
            }
        }
        char rid[UIC_ID_MAX + 1];
        make_row_id(pg.prefix, r.ident, dup, rid, sizeof(rid));
        if (nseen < 200) {
            uic_id_make(pg.prefix, r.ident, g_seen[nseen++], UIC_ID_MAX + 1);
        }
        if (!strcmp(rid, id)) {
            return i;
        }
    }
    return -1;
}

// T328 D10: F8 tab 2 shows the data lines of the page "net" above its rows, so the page "settings" lists them there
bool item_on_page(const HItem &it, const HPage &pg)
{
    return !strcmp(it.page, pg.id) || (!strcmp(pg.id, "settings") && !strcmp(it.page, "net") && g_m->set_tab() == 1);
}

const HItem *find_item_on(const HPage &pg, const char *id)
{
    const HostDecl &d = D();
    for (int i = 0; i < d.nitems; i++) {
        if (!item_on_page(d.items[i], pg)) {
            continue;
        }
        char iid[UIC_ID_MAX + 1];
        hd_item_id(d.items[i], iid, sizeof(iid));
        if (!strcmp(iid, id)) {
            return &d.items[i];
        }
    }
    return 0;
}

// An item by its full id, its short id, or its field key, on any page (a setting is set from wherever the menu is).
const HItem *find_item_any(const char *name)
{
    const HostDecl &d = D();
    const HItem *short_hit = 0;
    int shorts = 0;
    for (int i = 0; i < d.nitems; i++) {
        char iid[UIC_ID_MAX + 1];
        hd_item_id(d.items[i], iid, sizeof(iid));
        if (!strcmp(iid, name) || !strcmp(d.items[i].field, name)) {
            return &d.items[i];
        }
        if (!strcmp(d.items[i].id, name)) {
            short_hit = &d.items[i];
            shorts++;
        }
    }
    return shorts == 1 ? short_hit : 0;
}

// T360 D13: a row of a list by position ("#12", with the row's identity in `val` as a check) or by what it is ("=", the identity in `val`): the page holds the whole list and the
// snapshot only a window of it. -1: no such row (the list moved: the page reads again).
int row_by_ref(const char *src, const char *item, const char *val)
{
    if (!src) {
        return -1;
    }
    const int n = g_m->rows(src);
    char want[96];
    snprintf(want, sizeof(want), "%s", val);                   // HRow::ident is cut at this length too
    HRow r;
    if (item[0] == '#') {
        const int i = atoi(item + 1);
        if (i < 0 || i >= n || (val[0] && (!g_m->row(src, i, &r) || strcmp(r.ident, want)))) {
            return -1;
        }
        return i;
    }
    for (int i = 0; val[0] && i < n; i++) {
        if (g_m->row(src, i, &r) && !strcmp(r.ident, want)) {
            return i;
        }
    }
    return -1;
}

const char *kind_name(int k)
{
    switch (k) {
    case HI_TOGGLE: return "toggle";
    case HI_VALUE: return "value";
    case HI_CHOICE: return "choice";
    case HI_TEXT: return "text";
    case HI_BUTTON: return "button";
    }
    return "info";
}

// ---- the owner of the keys --------------------------------------------------------------------------------------------------------------
// The text field the board has open for a client's text: a typed entry, a page with an input, or the search overlay's query (cleared with its own BACKSPACE keys: the board's key path only)
bool text_field_open(bool *overlay = 0)
{
    if (overlay) *overlay = false;
    if (g_dlg.kind == DK_ENTRY || (g_dlg.kind == DK_PAGE && g_dlg.page.input)) return true;
    static HostOverlay o;
    if (g_dlg.kind == DK_NONE && g_m->overlay(&o) && o.text) {
        if (overlay) *overlay = true;
        return true;
    }
    return false;
}

// The field is emptied (a client sends the whole text, not a keystroke)
void text_field_clear(bool overlay)
{
    if (!overlay && g_dlg.kind == DK_PAGE) {
        for (int i = (int)strlen(g_dlg.page.typed); i > 0 && g_qn < QMAX - 2; i--) q_push(KEY_BACK);
        return;
    }
    if (!overlay) {
        q_push(KEY_CLEAR);
        return;
    }
    static HostOverlay o;
    if (g_m->overlay(&o)) {
        for (int i = (int)strlen(o.typed) + 8; i > 0 && g_qn < QMAX - 2; i--) q_push(KEY_BACK);   // the typed text as it was on the last pass, plus keys still waiting
    }
}

const char *owner()
{
    if (g_m->picture_pending()) {
        return "picture";
    }
    if (g_m->overlay_open()) {
        return g_m->find_open() ? "search" : "overlay";                           // T192.4: the overlay owns every key; an intent of a remote client is refused with the reason (do_op, do_open, do_key)
    }
    if (g_waiting && (g_dlg.kind == DK_PAGE || g_dlg.kind == DK_ENTRY)) {
        return "dialog";                           // a pick list is rows to select and activate: the menu's own kind of screen
    }
    if (g_ask_text[0]) {
        return "dialog";
    }
    if (g_flow_on) {
        return "job";
    }
    if (g_m->dl_reading()) {
        return "download";                         // T239.4.2 D10: F5's read task is inside the registry client; nothing of a remote client reaches the app meanwhile
    }
    return "menu";
}

// F5's read is running: not a refusal for good but "not now" (the read ends on its own)
bool busy_reading(UicReply *r)
{
    if (!g_m->dl_reading()) {
        return false;
    }
    r->r = UR_BUSY;
    snprintf(r->why, sizeof(r->why), "F5 is reading the registries");
    return true;
}

bool action_applies(const HAction &a, HostModel &m)
{
    if (a.view >= 0 && a.view != m.view() && !(a.flags & HAF_GLOBAL)) {
        // a view-bound action is offered on its own view and runs from another one after the navigation key
    }
    if (a.mode >= 0 && m.view() == HVW_BROWSE && a.mode != m.mode()) {
        return false;
    }
    return true;
}

// Queues the action: the navigation key if the menu is on another view, the focus of its row or field, then its keys or its field step.
int queue_action(const HAction &a, int row, const char *text, char *why, int whycap)
{
    if (g_m->dl_reading()) {
        snprintf(why, whycap, "F5 is reading the registries");
        return UR_BUSY;
    }
    const int act = a.kind == HA_KEYS ? hc_act_by_name(a.name) : HCA_NONE;
    if (a.kind == HA_KEYS && act == HCA_NONE) {
        snprintf(why, whycap, "%s is not an intent of the host", a.name);
        return UR_BAD;
    }
    const char *list_src = a.src;
    bool nav = a.view >= 0 && a.view != g_m->view() && a.view != HVW_COLORS;
    if (a.mode >= 0 && !nav && g_m->view() == HVW_BROWSE && g_m->mode() != a.mode) {
        snprintf(why, whycap, "not in this mode of the browser");
        return UR_REFUSED;
    }
    if ((a.flags & HAF_ROW) && row < 0) {
        snprintf(why, whycap, "%s needs a row (target)", a.name);
        return UR_BAD;
    }
    if (g_qn + 8 > QMAX) {
        snprintf(why, whycap, "too many keys waiting");
        return UR_BUSY;
    }
    if (nav) {
        int na = nav_act(a.view);
        if (na != HCA_NONE) {
            q_act(na);
        }
    }
    if (a.kind == HA_KEYS && act == HCA_NET_COLORS) {
        q_act(HCA_SET_TAB1);                                    // T328: C is a key of F8 tab 1
    }
    bool ok = true;
    if (list_src && row >= 0) {
        ok = q_cmd(CMD_FOCUS_ROW, list_src, 0, row) && ok;
    }
    if (a.kind == HA_KEYS) {
        if (a.field) {
            ok = q_cmd(CMD_FOCUS_FIELD, a.field, 0, 0) && ok;
        }
        if ((a.flags & HAF_TEXT) && text && text[0]) {
            ok = q_cmd(CMD_ARM_TEXT, 0, text, 0) && ok;
        }
        q_act(act);
    } else if (a.kind == HA_FIELD) {
        ok = q_cmd(CMD_STEP, a.field, 0, a.dir) && ok;
    }
    if (!ok) {
        snprintf(why, whycap, "too many commands waiting");
        return UR_BUSY;
    }
    return UR_TAKEN;
}

}  // namespace

// ---- the domain -----------------------------------------------------------------------------------------------------------------------------
namespace {

void item_json(UicW &w, const HItem &it, const char *focus_field, HostModel &m, bool *focused_out, char *focus_id)
{
    HField f;
    memset(&f, 0, sizeof(f));
    if (!m.field(it.field, &f)) {
        f.visible = true;
        f.enabled = true;
    }
    if (!f.visible) {
        return;
    }
    char id[UIC_ID_MAX + 1];
    hd_item_id(it, id, sizeof(id));
    w.sep();
    w.open('{');
    w.ks("id", id);
    w.ks("kind", kind_name(it.kind));
    w.ks("title", it.title);
    if (f.value[0]) {
        w.ks("value", f.value);
    }
    w.kb("enabled", f.enabled);
    if (it.kind == HI_TOGGLE) {
        w.kb("on", f.on);
    }
    if (it.activate) {
        w.ks("act", it.activate);
    }
    if (focus_field && !strcmp(focus_field, it.field)) {
        w.kb("focused", true);
        if (f.help[0]) {
            w.ks("help", f.help);
        }
        snprintf(focus_id, UIC_ID_MAX + 1, "%s", id);
        *focused_out = true;
    }
    w.close('}');
}

void ops_json(UicW &w, HostModel &m)
{
    const HostDecl &d = D();
    const HPage &pg = hd_current_page(d, m);
    w.kopen("ops", '[');
    for (int i = 0; i < d.nactions; i++) {
        const HAction &a = d.actions[i];
        bool here = (a.flags & HAF_GLOBAL) || a.view < 0 || a.view == pg.view;
        if (!here || !action_applies(a, m)) {
            continue;
        }
        if (w.cap - w.p < 400) {
            break;
        }
        w.sep();
        w.open('{');
        w.ks("id", a.name);
        w.ks("title", a.title);
        if (a.flags & HAF_DESTRUCTIVE) w.kb("destructive", true);
        if (a.flags & HAF_ROW) w.kb("row", true);
        if (a.flags & HAF_TEXT) w.kb("text", true);
        if (a.flags & HAF_FLOW) w.kb("flow", true);
        w.close('}');
    }
    w.close(']');
}

// F8: a number that changes when what the page's settings list shows changes (the board's rows of every tab, their values, switches and the state of the registries and drives), so
// the page reads the list again when the board changed it by its own keys. The cursor is not part of it.
static uint32_t web_settings_sig()
{
    uint32_t h = 2166136261u;
    auto mix = [&h](const char *t) {
        for (; *t; t++) {
            h = (h ^ (uint8_t)*t) * 16777619u;
        }
        h = (h ^ 0xffu) * 16777619u;
    };
    const HostDecl &d = D();
    for (int i = 0; i < d.nitems; i++) {
        HField f;
        memset(&f, 0, sizeof(f));
        g_m->field(d.items[i].field, &f);
        mix(f.value);
        mix(f.on ? "1" : "0");
        mix(f.enabled ? "1" : "0");
    }
    static char ob[6144];
    const int n = g_wm && g_wm->set_order ? g_wm->set_order(ob, (int)sizeof(ob) - 1) : -1;
    if (n > 0) {
        ob[n] = 0;
        mix(ob);
    }
    static char db[2048];
    const int dn = g_wm && g_wm->set_data && hd_current_page(d, *g_m).view == HVW_SET ? g_wm->set_data(g_m->set_tab(), db, (int)sizeof(db) - 1) : 0;
    if (dn > 0) {
        db[dn] = 0;
        mix(db);                                                       // the boxes above the rows follow the board too
    }
    return h;
}

class HostDomain : public UicDomain {
public:
    const char *app() override { return "host"; }
    const char *version() override { return g_version; }
    const char *keys_owner() override { return owner(); }

    void snapshot(UicW &w) override
    {
        const HostDecl &d = D();
        const HPage &pg = hd_current_page(d, *g_m);
        char tmp[200];
        w.ks("screen", pg.id);
        w.ks("title", pg.title);
        w.ku("mrev", web_menu_rev());                                      // the boot menu's revision: the page reads the list again when it changes (no polling)
        if (pg.view == HVW_SET) {
            w.ki("tab", g_m->set_tab());                                   // T360 D13: F8's tab, so the page shows the board's
        }
        if (pg.view == HVW_DOWNLOAD && g_wm && g_wm->reg_live) {           // F5: the board's own row, question, note and bar
            char lv[1024];
            const int ln = g_wm->reg_live(lv, sizeof(lv));
            if (ln > 0) {
                w.sep();
                w.key("dl");
                w.raw(lv);
            }
        }
        if (g_m->text("crumb", tmp, sizeof(tmp))) {
            w.ks("crumb", tmp);
        }
        w.kopen("areas", '[');
        for (int i = 0; i < d.npages; i++) {
            if (!d.pages[i].nav) {
                continue;
            }
            w.sep();
            w.open('{');
            w.ks("id", d.pages[i].id);
            w.ks("title", d.pages[i].title);
            w.ks("key", d.pages[i].nav);
            w.kb("active", d.pages[i].view == pg.view);
            w.close('}');
        }
        w.close(']');
        w.kopen("tabs", '[');
        w.close(']');
        // the cursor
        char cursor[80];
        cursor[0] = 0;
        g_m->text("cursor", cursor, sizeof(cursor));
        char focus[UIC_ID_MAX + 1];
        focus[0] = 0;
        bool focused = false;
        int rows_first = 0, rows_total = 0;
        w.kopen("items", '[');
        if (g_dlg.kind == DK_PICK) {
            for (int i = 0; i < g_dlg.pick_n; i++) {
                const char *id = g_dlg.pick_id[i];
                w.sep();
                w.open('{');
                w.ks("id", id);
                w.ks("kind", "choice");
                w.ks("title", g_dlg.pick_label[i]);
                if (g_dlg.pick_badge[i][0]) w.ks("badge", g_dlg.pick_badge[i]);
                w.kb("enabled", true);
                if (i == g_dlg.pick_sel) {
                    w.kb("focused", true);
                    snprintf(focus, sizeof(focus), "%s", id);
                    focused = true;
                }
                w.close('}');
            }
        } else {
            for (int i = 0; i < d.nitems; i++) {
                if (item_on_page(d.items[i], pg)) {
                    item_json(w, d.items[i], cursor, *g_m, &focused, focus);
                }
            }
            int first = 0, total = 0;
            if (pg.list) {
                total = g_m->rows(pg.list);
                int cur = g_m->cursor(pg.list);
                first = cur - 4 < 0 ? 0 : cur - 4;                       // the cursor row is near the top of the window: a cut at the size limit keeps it
                int last = first + ROWS_WINDOW < total ? first + ROWS_WINDOW : total;
                const char *const *acts = pg.view == HVW_EDIT ? d.row_actions_edit : pg.view == HVW_BROWSE ? d.row_actions_file : d.row_actions_entry;
                // the ordinals of rows that share an identity count from the first row, whatever the window
                int nseen = 0;
                for (int i = 0; i < last; i++) {
                    HRow r;
                    if (!g_m->row(pg.list, i, &r)) {
                        continue;
                    }
                    char base[UIC_ID_MAX + 1];
                    uic_id_make(pg.prefix, r.ident, base, sizeof(base));
                    int dup = 0;
                    for (int k = 0; k < nseen; k++) {
                        if (!strcmp(g_seen[k], base)) dup++;
                    }
                    if (nseen < 200) snprintf(g_seen[nseen++], UIC_ID_MAX + 1, "%s", base);
                    if (i < first) {
                        continue;
                    }
                    if (w.cap - w.p < 900) {
                        w.kb("more", true);
                        break;
                    }
                    char rid[UIC_ID_MAX + 1];
                    make_row_id(pg.prefix, r.ident, dup, rid, sizeof(rid));
                    w.sep();
                    w.open('{');
                    w.ks("id", rid);
                    w.ks("kind", !strcmp(pg.list, "entry") ? "entry" : r.dir ? "dir" : "file");
                    w.ks("title", r.title);
                    if (r.sub[0]) w.ks("sub", r.sub);
                    if (r.badge[0]) w.ks("badge", r.badge);
                    if (r.ver[0]) w.ks("ver", r.ver);
                    if (r.value[0]) w.ks("value", r.value);
                    w.kb("enabled", r.enabled);
                    if (r.def) w.kb("default", true);
                    if (r.configs) w.ki("configs", r.configs);
                    if (!strcmp(pg.list, "entry")) w.kb("startable", r.startable);
                    if (r.marked) w.kb("marked", true);
                    if (acts) {
                        w.kopen("acts", '[');
                        for (const char *const *a = acts; *a; a++) {
                            w.sep();
                            w.str(*a);
                        }
                        w.close(']');
                    }
                    if (i == cur) {
                        w.kb("focused", true);
                        snprintf(focus, sizeof(focus), "%s", rid);
                        focused = true;
                    }
                    w.close('}');
                }
            }
            rows_first = first;
            rows_total = total;
        }
        w.close(']');
        w.ks("focus", focused ? focus : "");
        if (pg.view == HVW_SET) {
            w.ku("srev", web_settings_sig());                              // F8: the page reads its list again when this changes
        }
        if (pg.view == HVW_SET && cursor[0]) {
            w.ks("sel", cursor);                                           // F8: the key of the board's selected row, with its place for a registry or a drive ("settings.source#1")
            HField hf;
            memset(&hf, 0, sizeof(hf));
            if (g_m->field(cursor, &hf) && hf.help[0]) {
                w.ks("shelp", hf.help);                                    // the info line under the board's rows: the selected row's help
            }
        }
        w.kopen("rows", '{');
        w.ki("first", rows_first);
        w.ki("total", g_dlg.kind == DK_PICK ? g_dlg.pick_n : rows_total);
        w.close('}');
        if (!strcmp(pg.id, "settings/cores")) {                              // the lines of the Cores and ROMs page (what the board lists under its head)
            w.kopen("lines", '[');
            const int nl = g_m->rows("cmline");
            for (int i = 0; i < nl && i < 60 && w.cap - w.p > 400; i++) {
                HRow r;
                if (g_m->row("cmline", i, &r)) {
                    w.sep();
                    w.str(r.title);
                }
            }
            w.close(']');
        }
        if (g_m->text("path", tmp, sizeof(tmp))) {
            w.ks("path", tmp);
        }
        if (pg.view == HVW_BROWSE) {
            w.ks("mode", g_m->mode() == HMODE_PICK ? "pick" : g_m->mode() == HMODE_INSPECT ? "inspect" : "normal");
            if (g_m->text("detail", tmp, sizeof(tmp))) {
                w.ks("detail", tmp);
            }
        }
        if (g_m->text("footer", tmp, sizeof(tmp))) {
            w.kopen("footer", '{');
            w.ks("legend", tmp);
            w.close('}');
        }
        w.kopen("status", '{');
        if (g_m->text("note", tmp, sizeof(tmp))) {
            w.ks("text", tmp);
        } else {
            w.ks("text", "");
        }
        w.kb("bad", g_flow_bad);
        w.close('}');
        w.kb("picture_pending", g_m->picture_pending());
        // a header: what the chips say
        w.kopen("header", '{');
        if (g_m->text("chips", tmp, sizeof(tmp))) {
            w.ks("chips", tmp);
        }
        w.close('}');
        // the modal the app waits in
        static HostOverlay ovl;
        enum { HOST_OVL_LINES = sizeof(ovl.lines) };            // a line of the board's text is shown whole (it was cut at 95 characters)
        if (g_dlg.kind == DK_NONE && !g_ask_text[0] && g_m->overlay(&ovl)) {      // the board's overlays that are no page of the declaration: ONE generic form
            w.kopen("modal", '{');
            w.ks("kind", "overlay");
            w.ks("ov", ovl.kind);
            w.ks("title", ovl.title);
            if (ovl.sub[0]) w.ks("sub", ovl.sub);
            if (ovl.text) w.ks("typed", ovl.masked ? "" : ovl.typed);                 // a password field: never a character, only their number
            if (ovl.masked) w.ki("masked", ovl.masked);
            w.kopen("lines", '[');
            for (const char *c = ovl.lines; *c;) {
                const char *e = strchr(c, '\n');
                char one[HOST_OVL_LINES];
                int n = e ? (int)(e - c) : (int)strlen(c);
                if (n > (int)sizeof(one) - 1) n = (int)sizeof(one) - 1;
                memcpy(one, c, n);
                one[n] = 0;
                w.sep();
                w.str(one);
                c = e ? e + 1 : c + strlen(c);
            }
            w.close(']');
            w.kopen("rows", '[');
            for (int i = 0; i < ovl.nrows; i++) {
                w.sep();
                w.open('{');
                w.ks("name", ovl.row[i].name);
                w.ks("value", ovl.row[i].value);
                w.kb("focused", ovl.row[i].focused);
                w.kb("enabled", ovl.row[i].enabled);
                if (ovl.row[i].heading) w.kb("heading", true);
                if (ovl.row[i].tag[0]) w.ks("tag", ovl.row[i].tag);
                if (ovl.row[i].act) w.ki("act", ovl.row[i].act);
                w.close('}');
            }
            w.close(']');
            w.ki("first", ovl.first);
            w.ki("total", ovl.total);
            if (ovl.msg[0]) {
                w.ks("msg", ovl.msg);
                w.ki("tone", ovl.tone);
            }
            w.ks("footer", ovl.footer);
            w.close('}');
        } else if (g_dlg.kind == DK_PAGE) {
            w.kopen("modal", '{');
            w.ks("kind", g_dlg.page.bar >= 0 ? "progress" : "page");
            w.ks("title", g_dlg.page.title);
            w.kopen("lines", '[');
            for (int i = 0; i < g_dlg.page.nlines; i++) {
                w.sep();
                w.str(g_dlg.page.line[i]);
            }
            w.close(']');
            if (g_dlg.page.hint[0]) w.ks("hint", g_dlg.page.hint);
            if (g_dlg.page.msg[0]) w.ks("msg", g_dlg.page.msg);
            if (g_dlg.page.input) w.ks("typed", g_dlg.page.typed);
            if (g_dlg.page.bar >= 0) w.ki("bar", g_dlg.page.bar);
            if (g_dlg.page.pct[0]) w.ks("pct", g_dlg.page.pct);
            if (g_dlg.page.scroll) w.kb("scroll", true);
            if (g_dlg.page.yes[0]) w.ks("yes", g_dlg.page.yes);
            w.close('}');
        } else if (g_dlg.kind == DK_ENTRY) {
            w.kopen("modal", '{');
            w.ks("kind", "entry");
            w.ks("title", g_dlg.entry_title);
            w.ks("sub", g_dlg.entry_sub);
            if (g_dlg.entry_secret) {                         // a password: the board's state holds the number of characters, never the characters
                w.kb("secret", true);
                w.ki("masked", (int)strlen(g_dlg.entry_typed));
                w.ks("typed", "");
            } else {
                w.ks("typed", g_dlg.entry_typed);
            }
            w.ks("hint", g_dlg.entry_hint);
            w.close('}');
        } else if (g_dlg.kind == DK_PICK) {
            w.kopen("modal", '{');
            w.ks("kind", "pick");
            w.ks("title", g_dlg.pick_title);
            if (g_dlg.pick_hint[0]) w.ks("hint", g_dlg.pick_hint);
            if (g_dlg.pick_msg[0]) {
                w.ks("msg", g_dlg.pick_msg);
                w.ki("tone", g_dlg.pick_tone);
            }
            if (g_dlg.pick_cfg) w.kb("cfg", true);
            if (g_dlg.pick_armed) w.kb("armed", true);
            w.close('}');
        } else if (g_ask_text[0]) {
            w.kopen("modal", '{');
            w.ks("kind", "page");
            w.ks("title", g_ask_text);
            w.close('}');
        }
        if (g_hold[0]) {
            w.ks("hold", g_hold);
        }
        ops_json(w, *g_m);
    }

    // ---- intents -------------------------------------------------------------------------------------------------------------------------
    void intent(const UicIntent &in, UicReply *r) override
    {
        switch (in.kind) {
        case UD_SELECT:
        case UD_ACTIVATE:
            select_or_activate(in, r);
            return;
        case UD_SET:
            do_set(in, r);
            return;
        case UD_OP:
            do_op(in, r);
            return;
        case UD_KEY:
            do_key(in, r);
            return;
        case UD_TEXT: {                                   // T192 D21: the open text field gets the text (and RETURN with `submit`)
            bool ovl = false;
            if (!text_field_open(&ovl)) {
                r->r = UR_BLOCKED;
                snprintf(r->why, sizeof(r->why), "no text field is open");
                return;
            }
            r->r = type_in(in.value, g_dlg.kind == DK_ENTRY || ovl, ovl, in.submit) ? UR_TAKEN : UR_BUSY;
            if (r->r == UR_BUSY) {
                snprintf(r->why, sizeof(r->why), "too much text at once");
            }
            return;
        }
        case UD_BACK: {
            if (g_pend.used && g_pend.op) {
                answer("no");
                uic_close(&g_svc, "remote", "no");
                r->r = UR_TAKEN;
                return;
            }
            if (g_pend.used) {                                // back on a question the screen shows is its no
                Pend p = g_pend;
                g_pend.used = false;
                if (p.token) {
                    g_m->disarm(p.token);
                }
                uic_close(&g_svc, "remote", "no");
                hostapi_note("Cancelled. Nothing was changed.", false);
                r->r = UR_TAKEN;
                return;
            }
            if (g_dlg.kind == DK_NONE && !g_ask_text[0] && !g_flow_on) {
                q_act(HCA_BACK);
                r->r = UR_TAKEN;
                return;
            }
            q_push(g_dlg.kind == DK_PAGE ? g_dlg.no_key : g_ask_text[0] ? g_ask_no : KEY_ESCAPE);
            r->r = UR_TAKEN;
            return;
        }
        case UD_OPEN:
            do_open(in, r);
            return;
        default:
            r->r = UR_BAD;
        }
    }

    static bool type_in(const char *text, bool clear, bool ovl, bool submit)
    {
        const int n = (int)strlen(text);
        if (n + 2 + g_qn + (ovl ? 40 : 0) > QMAX) {
            return false;
        }
        if (clear) {
            text_field_clear(ovl);
        }
        for (int i = 0; i < n; i++) {
            q_push((unsigned char)text[i]);
        }
        if (submit) {
            q_push(KEY_RETURN);
        }
        return true;
    }

    // The cursor of the open pick list goes to the row of that id, and with `take` RETURN is pressed there
    static bool pick_row(const char *id, bool take)
    {
        for (int i = 0; i < g_dlg.pick_n; i++) {
            if (!strcmp(g_dlg.pick_id[i], id)) {
                int delta = i - g_dlg.pick_sel;
                for (int k = 0; k < (delta < 0 ? -delta : delta) && g_qn < QMAX - 2; k++) {
                    q_push(delta < 0 ? KEY_UP : KEY_DOWN);
                }
                if (take) {
                    q_push(KEY_RETURN);
                }
                return true;
            }
        }
        return false;
    }

    void select_or_activate(const UicIntent &in, UicReply *r)
    {
        const HostDecl &d = D();
        const HPage &pg = hd_current_page(d, *g_m);
        if (g_dlg.kind == DK_PICK) {
            if (pick_row(in.item, in.kind == UD_ACTIVATE)) {
                r->r = UR_TAKEN;
                return;
            }
            r->r = UR_GONE;
            snprintf(r->why, sizeof(r->why), "no choice with that id");
            return;
        }
        char base[UIC_ID_MAX + 1], fkey[UIC_ID_MAX + 8];                    // F8's rows of a field that stands for several (a registry, a network drive): "settings.source#2"
        const char *place = !strncmp(in.item, "settings.", 9) ? strchr(in.item, '#') : 0;
        base[0] = 0;                                                        // by hand: the firmware's printf has no %.*s
        if (place) {
            const size_t bl = (size_t)(place - in.item) < sizeof(base) - 1 ? (size_t)(place - in.item) : sizeof(base) - 1;
            memcpy(base, in.item, bl);
            base[bl] = 0;
        }
        if (const HItem *it = find_item_on(pg, place ? base : in.item)) {
            snprintf(fkey, sizeof(fkey), "%s%s", it->field, place ? place : "");
            HField f;
            memset(&f, 0, sizeof(f));
            g_m->field(fkey, &f);
            if (it->kind == HI_INFO && !it->activate && !place) {
                r->r = UR_REFUSED;
                snprintf(r->why, sizeof(r->why), "that line only shows a state");
                return;
            }
            if (in.kind == UD_SELECT) {
                g_m->field_focus(fkey);
                r->r = UR_TAKEN;
                return;
            }
            if (!it->activate) {
                r->r = UR_REFUSED;
                snprintf(r->why, sizeof(r->why), "set it with a value (a typed address)");
                g_m->field_focus(fkey);
                return;
            }
            if (!f.enabled) {
                r->r = UR_REFUSED;
                snprintf(r->why, sizeof(r->why), "%s", f.help[0] ? f.help : "that row does nothing now");
                return;
            }
            g_m->field_focus(it->field);
            run_action_named(it->activate, -1, "", r);
            return;
        }
        if (!strncmp(in.item, "reg:", 4)) {                   // T360 D13: F5's rows are the registry client's: the board's own cursor goes there; an activate is the board's RETURN
            if (pg.view != HVW_DOWNLOAD || !g_wm || !g_wm->reg_select || !g_wm->reg_select(in.item + 4)) {
                r->r = UR_GONE;
                snprintf(r->why, sizeof(r->why), "no row with that id (the list is read again)");
                return;
            }
            if (in.kind == UD_ACTIVATE) {
                q_push(KEY_RETURN);
            }
            r->r = UR_TAKEN;
            return;
        }
        int idx = (in.item[0] == '#' || in.item[0] == '=') ? row_by_ref(pg.list, in.item, in.value) : find_row(pg, in.item);
        if (idx < 0) {
            r->r = UR_GONE;
            snprintf(r->why, sizeof(r->why), "no row or item with that id on this screen");
            return;
        }
        if (in.kind == UD_SELECT) {
            g_m->focus(pg.list, idx);
            r->r = UR_TAKEN;
            return;
        }
        if (!pg.activate) {
            g_m->focus(pg.list, idx);
            r->r = UR_REFUSED;
            snprintf(r->why, sizeof(r->why), "this screen's rows take actions: use op with one of the row's acts");
            return;
        }
        run_action_named(pg.activate, idx, "", r);
    }

    void do_set(const UicIntent &in, UicReply *r)
    {
        set_by_name(in.key[0] ? in.key : in.item, in.value, r);
        if (r->r == UR_TAKEN) {
            r->why[0] = 0;                                    // an intent's `why` is a reason; the sentence of a change is for the operation's caller
        }
    }
    static void set_by_name(const char *name, const char *value, UicReply *r)
    {
        const HItem *it = find_item_any(name);
        if (!it) {
            r->r = UR_GONE;
            snprintf(r->why, sizeof(r->why), "no such setting");
            return;
        }
        HField f;
        memset(&f, 0, sizeof(f));
        g_m->field(it->field, &f);
        if (it->kind == HI_INFO || it->kind == HI_BUTTON) {
            r->r = UR_REFUSED;
            snprintf(r->why, sizeof(r->why), "that item has no value to set (activate it)");
            return;
        }
        if (!f.enabled) {
            r->r = UR_REFUSED;
            snprintf(r->why, sizeof(r->why), "%s", f.help[0] ? f.help : "that setting does nothing now");
            return;
        }
        r->why[0] = 0;
        int rc = g_m->field_set(it->field, value, r->why, sizeof(r->why));
        r->r = rc == 0 ? UR_TAKEN : UR_REFUSED;
    }

    // An action by name, with the row of its list and a text; the destructive ones ask first (D19a).
    void run_action_named(const char *name, int row, const char *text, UicReply *r)
    {
        const HAction *a = hd_action(D(), name);
        if (!a) {
            r->r = UR_GONE;
            snprintf(r->why, sizeof(r->why), "no such action");
            return;
        }
        run_action(*a, row, text, r);
    }

    // The screen's arm that belongs to a declared action ("key, same key"), or 0.
    static int arm_act_of(const HAction &a)
    {
        if (!(a.flags & HAF_DESTRUCTIVE) || a.kind != HA_KEYS) {
            return HARM_NONE;
        }
        if (!strcmp(a.name, "entry.remove")) return HARM_ENTRY_REMOVE;
        if (!strcmp(a.name, "browse.delete")) return HARM_FILE_DELETE;
        if (!strcmp(a.name, "wifi.forget")) return HARM_WIFI_FORGET;
        return HARM_NONE;
    }

    void run_action(const HAction &a, int row, const char *text, UicReply *r)
    {
        if (a.flags & HAF_DESTRUCTIVE) {
            const int act = arm_act_of(a);
            if (act) {
                ask_on_screen(a, act, row, r);
                return;
            }
            if (!(a.flags & HAF_FLOW)) {                      // no way to ask: it does not run (a flow's own page is its question: Cores and ROMs, delete)
                r->r = UR_REFUSED;
                snprintf(r->why, sizeof(r->why), "%s has no confirmation", a.name);
                return;
            }
        }
        r->why[0] = 0;
        r->r = queue_action(a, row, text, r->why, sizeof(r->why));
    }

    // T192 D21: the question is the screen's own arm. The question slot is claimed first; the screen arms (its own first key's code, on its own view) and may refuse; only
    // then the service's question is raised, so a refusal leaves nothing open and nothing queued.
    void ask_on_screen(const HAction &a, int act, int row, UicReply *r)
    {
        if (g_pend.used || g_svc.q_open) {
            r->r = UR_BUSY;
            snprintf(r->why, sizeof(r->why), "a confirmation is open already");
            return;
        }
        if (busy_reading(r)) {
            return;
        }
        const char *own = owner();
        if (strcmp(own, "menu") || g_dlg.kind == DK_PICK) {    // a dialog, a typed entry, a pick list, a job: the user is in the middle of something
            r->r = UR_BLOCKED;
            snprintf(r->why, sizeof(r->why), "the keys belong to %s now", strcmp(own, "menu") ? own : "a choice list");
            return;
        }
        if (g_qn > 0) {
            r->r = UR_BUSY;
            snprintf(r->why, sizeof(r->why), "keys are still waiting: try again");
            return;
        }
        if (a.flags & HAF_ROW) {
            if (row < 0) {
                r->r = UR_BAD;
                snprintf(r->why, sizeof(r->why), "%s needs a row (target)", a.name);
                return;
            }
        }
        HRow rr;
        memset(&rr, 0, sizeof(rr));
        if (a.src && row >= 0 && !g_m->row(a.src, row, &rr)) {
            r->r = UR_GONE;
            snprintf(r->why, sizeof(r->why), "no row to ask about");
            return;
        }
        g_pend.used = true;                                   // claimed
        g_pend.token = 0;
        r->why[0] = 0;
        uint32_t tok = 0;
        int ar = g_m->arm(act, row, rr.ident, &tok, r->why, sizeof(r->why));
        if (ar != HARM_ARMED) {
            g_pend.used = false;                              // released: the screen's words are the reply
            r->r = ar == HARM_BUSY ? UR_BUSY : UR_REFUSED;
            return;
        }
        g_pend.token = tok;
        snprintf(g_pend.ask, sizeof(g_pend.ask), "%s%s%s", a.ask ? a.ask : "Run it?", rr.title[0] ? " " : "", rr.title);
        UicQuestion q;
        memset(&q, 0, sizeof(q));
        snprintf(q.text, sizeof(q.text), "%s", g_pend.ask);
        q.destructive = true;
        snprintf(q.def, sizeof(q.def), "no");
        q.timeout_ms = 60000;
        if (!uic_ask(&g_svc, q, r->q)) {                      // cannot be: the slot was free
            g_pend.used = false;
            g_m->disarm(tok);
            r->r = UR_BUSY;
            snprintf(r->why, sizeof(r->why), "a question is open already");
            return;
        }
        r->why[0] = 0;
        r->r = UR_ASKED;
    }

    // ---- T360: the web page's ops, screen-free. They run here, on the UI task (the one writer), whatever the board shows; a dialog, a flow or a typed entry at the board refuses
    // them (the person there is in the middle of something). The page names the entry by id and the list by revision: a list that changed since the page read it is refused
    // (`refused`, why "The list changed ..."), never applied to another entry.
    static bool jget(const UicIntent &in, const char *key, char *out, int cap) { return uic_json_get(in.args, (int)strlen(in.args), key, out, cap) != 0; }

    // The two file operations that the board's file browser has no row for: web.fs.rename {path} and web.fs.mkdir {path = the folder it goes into}. The board opens its own text
    // entry (the one F7's rename uses, hostui.cc); what is typed shows on the board and in the page, either side answers, and the name is committed by hostapi_name_commit.
    // Copy, move and delete are the board's own (browse.copy, browse.move, browse.delete).
    bool web_fs_op(const UicIntent &in, UicReply *r)
    {
        const char *op = in.item + 7;
        if (busy_reading(r)) {
            return true;
        }
        if (strcmp(owner(), "menu") || g_dlg.kind != DK_NONE || g_flow_on || g_wjob.pending || hc_cfgov_is_open() || hc_setov_is_open()) {
            r->r = UR_BLOCKED;
            snprintf(r->why, sizeof(r->why), "The board is busy with something else: finish it there first.");
            return true;
        }
        char path[220], np[220];
        const char *why = "";
        const int kind = !strcmp(op, "rename") ? 0 : !strcmp(op, "mkdir") ? 1 : -1;
        if (kind < 0) {
            r->r = UR_GONE;
            snprintf(r->why, sizeof(r->why), "no such action: %s", in.item);
            return true;
        }
        char probe[240];
        probe[0] = 0;
        if (jget(in, "path", path, sizeof(path))) {
            snprintf(probe, sizeof(probe), kind == 0 ? "%s" : "%s/x", path);
        }
        int st = probe[0] ? webfile_check(probe, np, sizeof(np), &why, kind == 0 ? WFU_AWAY : WFU_READ) : 400;
        if (kind == 1 && !st) {
            *strrchr(np, '/') = 0;                                  // the folder the new one goes into
        }
        FoStat fst;
        if (!st && kind == 0 && !hostfs_fo()->stat(np, &fst)) {
            st = 404;
            why = "That is not there any more.";
        }
        if (st) {
            r->r = st == 404 ? UR_GONE : UR_BAD;
            snprintf(r->why, sizeof(r->why), "%s", why[0] ? why : "A path is needed.");
            return true;
        }
        hc_ui_web_name(kind, np);
        r->r = UR_TAKEN;
        return true;
    }

    // Adds the file at `path` to the boot menu: refused at once, or the job runs after this reply (hostapi_pass).
    static void add_start(const char *path, UicReply *r)
    {
        char np[220];
        const char *why = "";
        if (g_wjob.pending || g_flow_on) {
            r->r = UR_BUSY;
            snprintf(r->why, sizeof(r->why), "Another job is running.");
            return;
        }
        int st = path[0] ? webfile_check(path, np, sizeof(np), &why) : 400;
        FoStat fst;
        if (!st && (!hostfs_fo()->stat(np, &fst) || fst.dir)) {
            st = 404;
            why = "That file is not there.";
        } else if (!st && hc_in_menu(np) >= 0) {
            st = 409;
            why = "That file is in the boot menu already.";
        } else if (!st && hc_cfg().n >= BOOT_MAX) {
            st = 409;
            why = "The boot menu is full: remove an entry first.";
        }
        if (st) {
            r->r = st == 404 ? UR_GONE : st == 400 ? UR_BAD : UR_REFUSED;
            snprintf(r->why, sizeof(r->why), "%s", why[0] ? why : "A path is needed.");
            return;
        }
        const char *nm = strrchr(np, '/');
        char title[120];
        snprintf(title, sizeof(title), "Adding %s", nm ? nm + 1 : np);
        if (!hostapi_flow_begin("add", title, false)) {
            r->r = UR_BUSY;
            snprintf(r->why, sizeof(r->why), "Another job is running.");
            return;
        }
        g_wjob.add = true;
        snprintf(g_wjob.addpath, sizeof(g_wjob.addpath), "%s", np);
        g_wjob.pending = true;
        r->r = UR_TAKEN;
    }

    // The checks of an update file: 0 and its path in np, else the status and why
    static int update_check(const char *path, char *np, int cap, const char **why)
    {
        int st = path[0] ? webfile_check(path, np, cap, why) : 400;
        FoStat fst;
        const size_t l = st ? 0 : strlen(np);
        if (!st && (l < 5 || strcasecmp(np + l - 4, ".txu"))) {
            st = 400;
            *why = "That is not an update file (.txu).";
        } else if (!st && (!hostfs_fo()->stat(np, &fst) || fst.dir)) {
            st = 404;
            *why = "That file is not there.";
        }
        return st;
    }

    // web.sys.update {path}: the host update of a .txu the page uploaded (F8's power and access key rows are the board's own).
    bool web_sys_op(const UicIntent &in, UicReply *r)
    {
        const char *op = in.item + 8;
        if (strcmp(owner(), "menu") || g_dlg.kind != DK_NONE || g_flow_on || g_wjob.pending) {
            r->r = UR_BLOCKED;
            snprintf(r->why, sizeof(r->why), "The board is busy with something else: finish it there first.");
            return true;
        }
        if (!strcmp(op, "update")) {
            char p[220], np[220];
            const char *why = "";
            const int st = update_check(jget(in, "path", p, sizeof(p)) ? p : "", np, sizeof(np), &why);
            if (st || !g_wm || !g_wm->update_run) {
                r->r = st == 404 ? UR_GONE : UR_BAD;
                snprintf(r->why, sizeof(r->why), "%s", st ? why : "This host does not offer that.");
                return true;
            }
            g_wjob.reg = 5;
            g_wjob.add = false;
            snprintf(g_wjob.addpath, sizeof(g_wjob.addpath), "%s", np);
            g_wjob.pending = true;
            r->r = UR_TAKEN;
            return true;
        }
        if (!strcmp(op, "romdrop") || !strcmp(op, "roms")) {      // T373: files dropped on Cores and ROMs. romdrop {path: the drive}: an empty folder for them; roms {path: the drive}: the import of it
            char p[220], dir[220];
            const char *why = "Which drive?";
            bool okv = g_wm && g_wm->roms_run && jget(in, "path", p, sizeof(p)) && strlen(p) < 100;
            if (okv && op[3] == 'd') {
                okv = g_wm->roms_drop(p, &why);
            } else if (okv) {
                snprintf(dir, sizeof(dir), "%s/%s", p, HC_ROMS_DROP);
                okv = hc_roms_drop_root(p) && hc_roms_drop_ours(*hostfs_fo(), dir);
                why = "The files are not there any more. Drop them again.";
                if (okv) {
                    g_wjob.reg = 6;
                    g_wjob.add = false;
                    snprintf(g_wjob.addpath, sizeof(g_wjob.addpath), "%s", dir);
                    g_wjob.pending = true;
                }
            }
            r->r = okv ? UR_TAKEN : UR_REFUSED;
            if (!okv) {
                snprintf(r->why, sizeof(r->why), "%s", why);
            }
            return true;
        }
        r->r = UR_GONE;
        snprintf(r->why, sizeof(r->why), "no such action: %s", in.item);
        return true;
    }

    // The settings of a core: web.cfg.edit {id, config} opens the settings overlay of the board (host_core_webcfg.h: one state, both displays; every key and every change is the board's own, the
    // page sends keys). It opens only from the page; "New config" opens the board's text entry under the config overlay. The configs themselves are the board's overlay.
    bool web_cfg_op(const UicIntent &in, UicReply *r)
    {
        const char *op = in.item + 8;
        if (busy_reading(r)) {
            return true;
        }
        if (!strcmp(op, "create")) {                              // "New config" of the open overlay (D6): the board's text entry opens for the name, both displays show it
            const HcCfgOv &o = hc_cfgov();
            if (!hc_cfgov_is_open() || g_flow_on || g_wjob.pending) {
                r->r = UR_BLOCKED;
                snprintf(r->why, sizeof(r->why), "Open the config list of a core first.");
            } else if (o.fw || o.l.n >= CONFIGS_MAX || o.l.more) {
                r->r = UR_REFUSED;
                snprintf(r->why, sizeof(r->why), o.fw ? "This core file has no configs." : "A core has at most 64 configs. Delete one first.");
            } else {
                hc_ui_web_name(2, o.path);
                r->r = UR_TAKEN;
            }
            return true;
        }
        char id[16], c[CONFIG_NAME_MAX + 8];
        c[0] = 0;
        const int i = jget(in, "id", id, sizeof(id)) ? webapi_find(&hc_cfg(), id) : -1;
        if (i < 0 || !g_wm || !g_wm->cfg_op) {
            r->r = i < 0 ? UR_GONE : UR_BLOCKED;
            snprintf(r->why, sizeof(r->why), i < 0 ? "That entry is not in the list any more. It is read again." : "This host does not offer that.");
            return true;
        }
        if (strcmp(op, "edit")) {
            r->r = UR_GONE;
            snprintf(r->why, sizeof(r->why), "no such action: %s", in.item);
            return true;
        }
        const bool inov = hc_cfgov_is_open();                      // the config overlay it is opened from may be up; any other page of the board is not to be covered
        if (g_flow_on || g_wjob.pending || g_ask_text[0] || (!inov && (strcmp(owner(), "menu") || g_dlg.kind != DK_NONE))) {
            r->r = UR_BLOCKED;
            snprintf(r->why, sizeof(r->why), "The board is busy with something else: finish it there first.");
            return true;
        }
        jget(in, "config", c, sizeof(c));
        const char *why = "";
        const int st = g_wm->cfg_op(HWC_EDIT, hc_cfg().e[i].path, i, hc_cfg().e[i].name, "", c, &why);
        r->r = !st ? UR_TAKEN : UR_REFUSED;
        snprintf(r->why, sizeof(r->why), "%s", why);
        return true;
    }

    bool web_op(const UicIntent &in, UicReply *r)
    {
        if (!strncmp(in.item, "web.cfg.", 8)) {
            return web_cfg_op(in, r);
        }
        if (!strncmp(in.item, "web.fs.", 7)) {
            return web_fs_op(in, r);
        }
        if (!strncmp(in.item, "web.sys.", 8)) {
            return web_sys_op(in, r);
        }
        if (strncmp(in.item, "web.menu.", 9)) {
            return false;
        }
        const char *op = in.item + 9;
        if (busy_reading(r)) {
            return true;
        }
        if (strcmp(owner(), "menu") || g_dlg.kind != DK_NONE) {
            r->r = UR_BLOCKED;
            snprintf(r->why, sizeof(r->why), "The board is busy with something else: finish it there first.");
            return true;
        }
        if (!strcmp(op, "move")) {                                // T360 D19: {ident, row, to}: the entry of that name at that place goes to place `to`
            char ident[96], at[12], to[12], ref[16];
            if (!jget(in, "ident", ident, sizeof(ident)) || !jget(in, "row", at, sizeof(at)) || !jget(in, "to", to, sizeof(to)) || to[0] < '0' || to[0] > '9' || atoi(to) >= g_m->rows("entry")) {
                r->r = UR_BAD;
                snprintf(r->why, sizeof(r->why), "ident, row and to are needed");
                return true;
            }
            if (g_qn > 0) {                                       // one place is handed over at a time
                r->r = UR_BUSY;
                snprintf(r->why, sizeof(r->why), "keys are still waiting: try again");
                return true;
            }
            snprintf(ref, sizeof(ref), "#%s", at);
            const int row = row_by_ref("entry", ref, ident);
            if (row < 0) {
                r->r = UR_GONE;
                snprintf(r->why, sizeof(r->why), "The list has changed.");
                return true;
            }
            hc_ui_web_arg(atoi(to));
            run_action_named("web.move", row, 0, r);
            return true;
        }
        if (!strcmp(op, "add")) {                                 // T360: add a core file to the boot menu (F3's A for a path of the page)
            char p[220];
            p[0] = 0;
            jget(in, "path", p, sizeof(p));
            add_start(p, r);
            return true;
        }
        r->r = UR_GONE;
        snprintf(r->why, sizeof(r->why), "no such action: %s", in.item);
        return true;
    }

    // T389 3.5: what the person at the board is in the middle of, in words; an operation from outside waits for it
    static bool op_busy(UicReply *r)
    {
        if (busy_reading(r)) {
            return true;
        }
        const char *what = "", *t = "";
        if (g_dlg.kind == DK_ENTRY) {
            what = "A text field is open at the board: ";
            t = g_dlg.entry_title;
        } else if (g_dlg.kind == DK_PICK) {
            what = "A list is open at the board: ";
            t = g_dlg.pick_title;
        } else if (g_pend.used || g_svc.q_open || g_ask_text[0]) {
            what = "A question is open: ";
            t = g_pend.used ? g_pend.ask : g_svc.q_open ? g_svc.q.text : g_ask_text;
        } else if (g_flow_on) {
            what = "A job is running: ";
            t = g_flow_title;
        } else if (g_dlg.kind == DK_PAGE) {
            what = "The board shows: ";
            t = g_dlg.page.title;
        } else if (hc_dl_busy()) {
            what = "The board is downloading from a registry.";
        } else if (g_wjob.pending || g_op_on) {
            what = "A job is about to start.";
        } else if (g_m->picture_pending()) {
            what = "The question about the picture is open.";
        } else if (g_m->overlay_open() || hc_cfgov_is_open() || hc_setov_is_open()) {
            what = "The board has a page open over the menu: close it there first.";
        } else if (hc_ui_env().busy && hc_ui_env().busy(hc_ui_env().ctx)) {
            what = "The board is busy with something else.";
        } else if (g_qn > 0) {
            what = "Keys are still waiting: try again.";
        } else {
            return false;
        }
        r->r = UR_BUSY;
        snprintf(r->why, sizeof(r->why), "%s%s", what, t);
        return true;
    }

    // Runs an operation of the register. The reply: done, the job it started, or the question it opened (hostapi_op_confirmed).
    static void op_run(const char *name, const char *args, UicReply *r)
    {
        static JsonObj a;                                     // the UI task alone, one at a time (g_op_on)
        static OpResult res;
        a.n = a.used = 0;
        r->why[0] = 0;
        if (args[0] && json_parse_object(args, (int)strlen(args), &a, r->why, sizeof(r->why))) {
            r->r = UR_BAD;
            return;
        }
        const bool flow0 = g_flow_on;
        if (!g_op_yes) {
            snprintf(g_op.name, sizeof(g_op.name), "%s", name);
            snprintf(g_op.args, sizeof(g_op.args), "%s", args);
        }
        g_op_on = true;
        const bool board = hostops_from_board(false);         // a key's long operation serves the service while it runs: this call is not the key's
        svc_call(hostops_ctx(), name, &a, &res);
        hostops_from_board(board);
        g_op_on = false;
        r->r = hostops_ur(res.code);
        snprintf(r->why, sizeof(r->why), "%s", res.msg);
        if (g_pend.used && g_pend.op) {
            r->r = UR_ASKED;
            snprintf(r->q, sizeof(r->q), "%s", g_svc.q_id);
        } else if (g_flow_on && !flow0) {
            snprintf(r->job, sizeof(r->job), "%s", g_flow_id);
        }
        if (g_up) {
            uic_note(&g_svc);
        }
    }

    void do_op(const UicIntent &in, UicReply *r)
    {
        if (ops_of(hostops_ctx())->find_op(in.item)) {
            if (in.args_cut) {
                r->r = UR_BAD;
                snprintf(r->why, sizeof(r->why), "the arguments are longer than %d bytes", UIC_ARGS_MAX - 1);
            } else if (!op_busy(r)) {
                op_run(in.item, in.args, r);
            }
            return;
        }
        if (web_op(in, r)) {
            return;
        }
        const HAction *a = hd_action(D(), in.item);
        if (!a) {
            r->r = UR_GONE;
            snprintf(r->why, sizeof(r->why), "no such action: %s", in.item);
            return;
        }
        if (busy_reading(r)) {
            return;
        }
        const char *own = owner();
        bool free_action = (a->flags & HAF_GLOBAL) || !strcmp(a->name, "back") || !strncmp(a->name, "cursor.", 7);
        if (strcmp(own, "menu") && (!free_action || !strcmp(own, "search") || !strcmp(own, "download"))) {
            r->r = UR_BLOCKED;
            snprintf(r->why, sizeof(r->why), "the keys belong to %s now", own);
            return;
        }
        int row = -1;
        char ident[96];
        if (jget(in, "ident", ident, sizeof(ident))) {        // T360 D13: the row by what it is (its name; with `row`, its place too), whatever the window of the snapshot
            char at[12], ref[16];
            snprintf(ref, sizeof(ref), "%s%s", jget(in, "row", at, sizeof(at)) ? "#" : "=", jget(in, "row", at, sizeof(at)) ? at : "");
            row = row_by_ref(a->src, ref, ident);
            if (row < 0) {
                r->r = UR_GONE;
                snprintf(r->why, sizeof(r->why), "no row with that name");
                return;
            }
        } else if (in.target[0] == '#') {                     // a row by its index (the T106 page knows no ids)
            row = atoi(in.target + 1);
            const HostDecl &d = D();
            (void)d;
            if (!a->src || row < 0 || row >= g_m->rows(a->src)) {
                r->r = UR_GONE;
                snprintf(r->why, sizeof(r->why), "no row with that index");
                return;
            }
        } else if (in.target[0]) {
            const HostDecl &d = D();
            const HPage *pg = 0;
            // the row belongs to the list of the action's own view
            for (int i = 0; i < d.npages && !pg; i++) {
                if (d.pages[i].list && a->src && !strcmp(d.pages[i].list, a->src) && (a->view < 0 || d.pages[i].view == a->view)) {
                    pg = &d.pages[i];
                }
            }
            if (!pg) {
                r->r = UR_BAD;
                snprintf(r->why, sizeof(r->why), "%s takes no row", a->name);
                return;
            }
            row = find_row(*pg, in.target);
            if (row < 0) {
                r->r = UR_GONE;
                snprintf(r->why, sizeof(r->why), "no row with that id");
                return;
            }
        } else if ((a->flags & HAF_ROW) && a->src) {
            row = g_m->cursor(a->src);                        // the row the cursor is on
            if (row < 0) {
                r->r = UR_GONE;
                snprintf(r->why, sizeof(r->why), "no row to act on");
                return;
            }
        }
        run_action(*a, row, in.value, r);
    }

    void do_key(const UicIntent &in, UicReply *r)
    {
        if (!strcmp(in.key, "text") || (!in.key[0] && in.value[0])) {
            bool ovl = false;
            if (!text_field_open(&ovl)) {
                r->r = UR_BLOCKED;
                snprintf(r->why, sizeof(r->why), "no text field is open");
                return;
            }
            int n = (int)strlen(in.value);
            if (n + g_qn > QMAX) {
                r->r = UR_BUSY;
                snprintf(r->why, sizeof(r->why), "too much text at once (%d at most)", QMAX - g_qn);
                return;
            }
            for (int i = 0; i < n; i++) {
                q_push((unsigned char)in.value[i]);
            }
            r->r = UR_TAKEN;
            return;
        }
        if (g_pend.used && !in.local) {
            r->r = UR_BLOCKED;
            snprintf(r->why, sizeof(r->why), "a question is open: answer it first");
            return;
        }
        int k = in.key[0] ? key_code(in.key) : -1;
        if (k < 0) {
            r->r = UR_BAD;
            snprintf(r->why, sizeof(r->why), "unknown key name");
            return;
        }
        if (!q_push(k, in.local)) {
            r->r = UR_BUSY;
            snprintf(r->why, sizeof(r->why), "too many keys waiting");
            if (in.local) {
                hostapi_note("Key dropped: the key queue is full", true);
            }
            return;
        }
        r->r = UR_TAKEN;
    }

    void do_open(const UicIntent &in, UicReply *r)
    {
        const char *t = in.target;
        if (!t[0]) {
            r->r = UR_TAKEN;                                  // the host's menu is always open
            return;
        }
        if (busy_reading(r)) {
            return;
        }
        if (strcmp(owner(), "menu")) {
            r->r = UR_BLOCKED;
            snprintf(r->why, sizeof(r->why), "the keys belong to %s now", owner());
            return;
        }
        const HPage *p = 0;
        if (!strncmp(t, "browse:", 7)) {
            q_act(HCA_NAV_BROWSE);
            q_cmd(CMD_GOTO, t + 7, 0, 0);
            r->r = UR_TAKEN;
            return;
        }
        p = hd_page(D(), t);
        if (!p) {
            r->r = UR_GONE;
            snprintf(r->why, sizeof(r->why), "no such screen");
            return;
        }
        if (p->nav) {
            q_act(nav_act(p->view));
        } else if (!strcmp(p->id, "settings/wifi")) {
            q_act(HCA_NAV_SETTINGS);
            q_cmd(CMD_STEP, "settings.wifi", 0, 1);
        } else if (!strcmp(p->id, "settings/cores")) {
            q_act(HCA_NAV_SETTINGS);
            q_cmd(CMD_STEP, "settings.cores", 0, 1);
        } else if (!strcmp(p->id, "settings/eth")) {
            q_act(HCA_NAV_SETTINGS);
            q_cmd(CMD_STEP, "settings.eth", 0, 1);
        } else if (!strcmp(p->id, "net")) {
            q_act(HCA_NAV_NET);                                 // T328: the data box is F8 tab 2
        } else {
            q_act(HCA_NAV_SETTINGS);
            q_act(HCA_SET_TAB1);                                // the colour test is a key of tab 1
            q_act(HCA_NET_COLORS);
        }
        r->r = UR_TAKEN;
    }

    // ---- questions ------------------------------------------------------------------------------------------------------------------
    static void remote_no(UicQuestion *q)                     // D19a: a question a remote client raised answers no after 60 s; the board's own has no time-out
    {
        snprintf(q->def, sizeof(q->def), "no");
        q->timeout_ms = 60000;
    }

    static void choice(UicQuestion *q, const char *id, const char *label)
    {
        if (q->nchoice < UIC_CHOICES) {
            UicChoice &c = q->choice[q->nchoice++];
            snprintf(c.id, sizeof(c.id), "%s", id);
            snprintf(c.label, sizeof(c.label), "%s", label);
        }
    }

    // The picture's question and a page of the setup. The other overlays are pages with keys of their own, like the config list: no question.
    static bool overlay_question(UicQuestion *q)
    {
        static HostOverlay o;
        if (!g_m->overlay(&o)) {
            return false;
        }
        if (!strcmp(o.kind, "picture")) {
            snprintf(q->text, sizeof(q->text), "%s", o.title);
            choice(q, "yes", "Keep it");
            choice(q, "no", "Go back");
            return true;
        }
        if (strcmp(o.kind, "wizard") || o.coach) {
            return false;
        }
        snprintf(q->text, sizeof(q->text), "%s", o.title);
        const bool few = o.nrows && o.nrows < UIC_CHOICES && o.total <= o.nrows;         // its rows are the answers, by their number; a longer list: RETURN on the row the cursor is on
        for (int i = 0; few && i < o.nrows; i++) {
            const char id[2] = { (char)('1' + i), 0 };
            choice(q, id, o.row[i].name);
        }
        if (!few) {
            choice(q, "ok", "Continue");
        }
        choice(q, "no", "End the setup");
        return true;
    }

    static void overlay_answer(const char *id)
    {
        static HostOverlay o;
        if (!g_m->overlay(&o)) {
            return;
        }
        if (id[0] >= '1' && id[0] <= '9') {
            int at = 0;
            while (at < o.nrows && !o.row[at].focused) {
                at++;
            }
            for (int d = id[0] - '1' - at; d && at < o.nrows; d += d < 0 ? 1 : -1) {
                q_push(d < 0 ? KEY_UP : KEY_DOWN);
            }
        }
        g_answered = q_push(strcmp(id, "no") ? KEY_RETURN : KEY_ESCAPE);
    }

    bool takes_rows() override { return g_dlg.kind == DK_PICK; }

    bool question(UicQuestion *q) override
    {
        if (g_answered) {
            g_answered = g_qn > 0;
            return false;
        }
        if (g_pend.used) {
            snprintf(q->text, sizeof(q->text), "%s", g_pend.ask);
            q->destructive = true;
            snprintf(q->def, sizeof(q->def), "no");
            q->timeout_ms = 60000;
            return true;
        }
        {
            int act = 0;                                        // the board's own first DEL / F: the same question on the page; yes is the board's second key, no drops the arm
            if (!g_dlg.kind && !g_ask_text[0] && g_m->arm_open(q->text, sizeof(q->text), &act)) {
                q->destructive = true;
                snprintf(q->def, sizeof(q->def), "no");
                key_name(act == HARM_WIFI_FORGET ? 'F' : KEY_DELETE, q->yes_key);
                key_name(KEY_ESCAPE, q->no_key);
                return true;
            }
        }
        if (g_app_up && g_app_kind) {
            q->kind = (UicQKind)g_app_kind;
            snprintf(q->text, sizeof(q->text), "%s", g_app_title);
            return true;
        }
        if (g_waiting && g_dlg.kind == DK_PAGE && g_dlg.page.bar < 0 && g_dlg.yes_key) {
            const HostPageInfo &p = g_dlg.page;
            int o = snprintf(q->text, sizeof(q->text), "%s", p.ask[0] ? p.ask : p.title);
            for (int i = 0; !p.ask[0] && i < p.nlines && o < (int)sizeof(q->text) - 2; i++) {
                if (p.line[i][0]) {
                    o += snprintf(q->text + o, sizeof(q->text) - o, " %s", p.line[i]);
                }
            }
            q->destructive = g_dlg.destructive;
            key_name(g_dlg.yes_key, q->yes_key);
            key_name(g_dlg.no_key, q->no_key);
            q->kind = p.input && !p.nchoice ? UQ_TEXT : UQ_CHOICE;
            q->nchoice = p.nchoice;
            for (int i = 0; i < p.nchoice; i++) {
                snprintf(q->choice[i].id, sizeof(q->choice[i].id), "%s", p.choice[i].id);
                snprintf(q->choice[i].label, sizeof(q->choice[i].label), "%s", p.choice[i].label);
            }
            if (g_flow_on && g_flow_remote && q->destructive && q->kind == UQ_CHOICE && !p.late) {       // after a write that failed "no" would leave a flash that does not boot
                remote_no(q);
            }
            return true;
        }
        if (g_dlg.kind == DK_ENTRY) {
            snprintf(q->text, sizeof(q->text), "%s%s%s", g_dlg.entry_title, g_dlg.entry_sub[0] ? ": " : "", g_dlg.entry_sub);
            q->kind = UQ_TEXT;
            q->hidden = g_dlg.entry_secret;
            return true;
        }
        if (g_dlg.kind == DK_PICK && !g_dlg.pick_cfg) {         // the config overlay is a page with keys of its own, no question
            snprintf(q->text, sizeof(q->text), "%s%s%s", g_dlg.pick_title, g_dlg.pick_hint[0] ? ": " : "", g_dlg.pick_hint);
            q->kind = UQ_LIST;
            return true;
        }
        int media = 0;
        if (!g_dlg.kind && hc_dl_asks(q->text, sizeof(q->text), &media)) {        // F5's own questions
            q->destructive = !media;
            for (int i = 0; i < media && i < UIC_CHOICES - 1; i++) {
                choice(q, hc_dl_medium(i), hc_dl_medium(i));
            }
            if (media) {
                choice(q, "no", "Cancel");
            }
            return true;
        }
        if (!g_dlg.kind && !g_ask_text[0] && g_m->overlay_open() && overlay_question(q)) {
            return true;
        }
        if (g_ask_text[0]) {
            snprintf(q->text, sizeof(q->text), "%s", g_ask_text);
            if (g_ask_yes == g_ask_no) {                        // it only says something: any key leaves
                q->nchoice = 1;
                snprintf(q->choice[0].id, sizeof(q->choice[0].id), "ok");
                snprintf(q->choice[0].label, sizeof(q->choice[0].label), "OK");
                return true;
            }
            q->destructive = true;
            if (g_ask_remote) {
                remote_no(q);
            }
            key_name(g_ask_yes, q->yes_key);
            key_name(g_ask_no, q->no_key);
            return true;
        }
        return false;
    }

    void answer(const char *choice) override
    {
        bool yes = !strcmp(choice, "yes");
        if (g_pend.used) {
            if (g_pend.op) {                                  // the page of the question takes it as its key (tick)
                g_pend.key = yes ? KEY_RETURN : KEY_ESCAPE;
                return;
            }
            Pend p = g_pend;
            g_pend.used = false;
            if (yes) {                                        // the screen runs it only while it is armed with this token
                char why[120];
                why[0] = 0;
                if (!g_m->confirm(p.token, why, sizeof(why))) {
                    hostapi_note(why[0] ? why : "Not done: the screen is not armed for it any more", true);
                }
            } else {
                g_m->disarm(p.token);
                hostapi_note("Cancelled. Nothing was changed.", false);
            }
            return;
        }
        if (g_dlg.kind == DK_PAGE) {
            int k = yes ? g_dlg.yes_key : g_dlg.no_key;
            for (int i = 0; i < g_dlg.page.nchoice; i++) {
                if (!strcmp(g_dlg.page.choice[i].id, choice)) {
                    k = g_dlg.page.choice[i].key;
                }
            }
            g_answered = q_push(k);
            return;
        }
        char t[8];
        int media = 0;
        if (!g_dlg.kind && hc_dl_asks(t, sizeof(t), &media)) {
            if (media && strcmp(choice, "no")) {
                hc_dl_medium_pick(choice);
                yes = true;
            }
            g_answered = q_push(yes ? KEY_RETURN : KEY_ESCAPE);
            return;
        }
        if (!g_dlg.kind && !g_ask_text[0] && g_m->overlay_open()) {
            overlay_answer(choice);
            return;
        }
        if (!g_dlg.kind && !g_ask_text[0]) {
            int act = 0;
            if (uint32_t tok = g_m->arm_open(0, 0, &act)) {
                if (yes) {
                    q_push(act == HARM_WIFI_FORGET ? 'F' : KEY_DELETE, true);   // the board's own confirming key
                } else {
                    g_m->disarm(tok);
                    hostapi_note("Cancelled. Nothing was changed.", false);
                }
                return;
            }
        }
        if (g_ask_text[0]) {
            q_push(yes ? g_ask_yes : g_ask_no);
        }
    }

    // T389 D8: the answer becomes the keys the board's own person would press
    bool answer_any(const UicQuestion &q, const char *choice, const char *text, char *why, int n) override
    {
        if (g_app_up && g_app_kind && (int)q.kind == g_app_kind) {
            return g_app_answer(text, why, n);                // T324 D5; "no" comes with no text
        }
        if (q.kind == UQ_CHOICE) {
            answer(choice);
            return true;
        }
        if (!text) {
            g_answered = q_push(strcmp(choice, "yes") ? KEY_ESCAPE : KEY_RETURN);
            return true;
        }
        if (q.kind == UQ_LIST) {
            g_answered = pick_row(text, true);
            if (!g_answered) {
                snprintf(why, (size_t)n, "No such row: the answer is the id of one of the items.");
            }
            return g_answered;
        }
        bool ovl = false;
        if (!text_field_open(&ovl)) {
            snprintf(why, (size_t)n, "The field is not open any more.");
            return false;
        }
        g_answered = type_in(text, true, ovl, true);
        if (!g_answered) {
            snprintf(why, (size_t)n, "The text is too long.");
        }
        return g_answered;
    }

    void cancel_why(char *why, int n) override { snprintf(why, (size_t)n, "%s", g_flow_why); }
    void set_text(const char *text) override
    {
        if (g_dlg.kind != DK_ENTRY) {
            return;
        }
        q_push(KEY_CLEAR);                                    // the field is cleared, then typed
        for (const char *c = text; *c && g_qn < QMAX - 1; c++) {
            q_push((unsigned char)*c);
        }
    }

    void tick(uint32_t) override
    {
        if (g_pend.used && g_pend.op && g_pend.key && g_qn == 0) {
            q_push(g_pend.key);
        }
        if (g_pend.used && g_pend.token && !g_m->armed(g_pend.token)) {      // the screen lost the arm without a word: the question closes (gone)
            hostapi_arm_end(g_pend.token, HARM_END_GONE);
        }
        if (g_flow_on && !g_flow_cancel_sent && uic_job_cancel_requested(&g_svc, g_flow_id)) {
            g_flow_cancel_sent = true;
            q_push(KEY_ESCAPE);                              // the flows poll the key path for the abort key
        }
    }
};

HostDomain g_dom;

// ---- the platform in the service's terms ---------------------------------------------------------------------------------------------------
uint32_t p_now(void *) { return g_plat.now_ms(); }
void p_lock(void *) { g_plat.lock(); }
void p_unlock(void *) { g_plat.unlock(); }
void p_sleep(void *, int ms) { g_plat.sleep_ms(ms); }
bool p_ui(void *) { return g_plat.on_ui(); }
int p_entropy(void *, uint8_t *out, int n) { return g_plat.entropy ? g_plat.entropy(out, n) : 0; }
int p_load(void *, char *b, int c) { return g_plat.file_load(b, c); }
bool p_save(void *, const char *b, int n) { return g_plat.file_save(b, n); }

}  // namespace

void hostapi_init(HostModel *model, const HostApiPlatform *plat)
{
    if (g_up) {
        return;
    }
    g_m = model;
    g_plat = *plat;
    UicPort port;
    memset(&port, 0, sizeof(port));
    port.now_ms = p_now;
    port.lock = p_lock;
    port.unlock = p_unlock;
    port.sleep_ms = p_sleep;
    port.on_ui_task = p_ui;
    port.entropy = p_entropy;
    if (plat->file_load && plat->file_save) {
        port.file_load = p_load;
        port.file_save = p_save;
    }
    uic_init(&g_svc, &port, &g_dom, g_snap, sizeof(g_snap));
    g_up = true;
}

UicService *hostapi_service() { return g_up ? &g_svc : 0; }

void hostapi_apply(const UicIntent &in, UicReply *r)
{
    memset(r, 0, sizeof(*r));
    if (!g_m) {
        r->r = UR_BLOCKED;
        snprintf(r->why, sizeof(r->why), "the service is not up");
        return;
    }
    g_dom.intent(in, r);
}

void hostapi_bind_model(HostModel *model)
{
    if (!g_m) {
        g_m = model;
    }
}

// The screen's own line between the slices of a job the page asked for (the add of a core to the menu).
void hostapi_set_job_tick(bool (*tick)(const char *text)) { g_job_tick = tick; }
static uint32_t g_add_last;                                    // the total of the part being hashed: another total means the next part (application, icon, bitstream ...) began
static int g_add_part;
static void web_add_slice(uint32_t done, uint32_t total, void *)
{
    if (total != g_add_last) {
        g_add_last = total;
        g_add_part++;
    }
    const int pct = total ? (int)((uint64_t)done * 100 / total) : 0;
    char step[64];
    snprintf(step, sizeof(step), "Checking the package (SHA-256), part %d", g_add_part);
    hostapi_flow_progress(pct, 100, step);
    char t[96];
    snprintf(t, sizeof(t), "Checking the package, part %d: %d %s", g_add_part, pct, "%");
    if (g_job_tick && g_job_tick(t)) {
        hostapi_pump();
    }
}

static void web_add_run(const char *path)
{
    g_add_part = 0;
    char msg[160];
    msg[0] = 0;
    g_add_last = 0;
    if (g_wm && g_wm->add_progress) {
        g_wm->add_progress(web_add_slice, 0);                  // the SHA-256 of a large core takes seconds: it runs in chunks, and between them the job, the screen and a cancel go on
    }
    const bool ok = hc_ui_web_add(path, msg, sizeof(msg));
    if (g_wm && g_wm->add_progress) {
        g_wm->add_progress(0, 0);
    }
    hostapi_flow_end(ok, ok ? "Added to the boot menu." : (msg[0] ? msg : "Not added."));
    hostapi_note(ok ? "Added to the boot menu." : (msg[0] ? msg : "Not added."), !ok);
}

static void web_reg_run(const WebJob &j);
static void web_job_run()
{
    WebJob j = g_wjob;
    g_wjob.pending = false;
    g_wjob.add = false;
    g_wjob.reg = 0;
    if (j.reg) {
        web_reg_run(j);
        return;
    }
    if (j.add) {
        web_add_run(j.addpath);
        return;
    }
}


// ---- T360: the page's reads of the models (hostdomain.h HostWebModel) ---------------------------------------------------------------------------------------------
void hostapi_set_web_model(const HostWebModel *m) { g_wm = m; }

static int web_err(char *out, int cap, int *status, int code, const char *why)
{
    *status = code;
    int p = 0;
    return json_put(out, cap, &p, "{\"error\":%d,\"why\":", code) && json_put_string(out, cap, &p, why) && json_put(out, cap, &p, "}") ? p : -1;
}

int hostapi_setting_count(void) { return D().nitems; }
bool hostapi_put_setting(int i, char *out, int cap, int *p)
{
    const HostDecl &d = D();
    const HItem &it = d.items[i];
    char id[UIC_ID_MAX + 1];
    hd_item_id(it, id, sizeof(id));
    HField f;
    memset(&f, 0, sizeof(f));
    g_m->field(it.field, &f);
    bool ok = json_put(out, cap, p, "{\"id\":") && json_put_string(out, cap, p, id) && json_put(out, cap, p, ",\"page\":") && json_put_string(out, cap, p, it.page) &&
         json_put(out, cap, p, ",\"kind\":%d,\"title\":", it.kind) && json_put_string(out, cap, p, it.title) && json_put(out, cap, p, ",\"value\":") && json_put_string(out, cap, p, f.value) &&
         json_put(out, cap, p, ",\"help\":") && json_put_string(out, cap, p, f.help) &&
         json_put(out, cap, p, ",\"enabled\":%s,\"visible\":%s,\"on\":%s,\"action\":%s", f.enabled ? "true" : "false", f.visible ? "true" : "false", f.on ? "true" : "false", it.activate ? "true" : "false");
    int tab = -1;
    if (ok && g_wm && g_wm->set_tab && !g_wm->set_tab(it.field, &tab)) {
        tab = -1;
    }
    ok = ok && json_put(out, cap, p, ",\"tab\":%d", tab);
    for (int k = 0; ok && it.activate && k < d.nactions; k++) {         // a choice that the board steps to the left as well names that action
        const HAction &a = d.actions[k];
        if (a.kind == HA_FIELD && a.field && !strcmp(a.field, it.field) && a.dir < 0) {
            ok = json_put(out, cap, p, ",\"prev\":") && json_put_string(out, cap, p, a.name);
        }
    }
    return ok && json_put(out, cap, p, "}");
}

// The settings of the host as its own declaration lists them (hostdecl.h ITEMS) with the model's field values: the page groups them by page id and lists them in declared order.
static int web_settings_json(char *out, int cap, int *status)
{
    const HostDecl &d = D();
    int p = 0;
    bool ok = json_put(out, cap, &p, "{\"tabs\":[");
    for (int t = 0; ok && t < 5; t++) {                                // the board's five tabs of F8, as it titles them
        ok = json_put(out, cap, &p, "%s", t ? "," : "") && json_put_string(out, cap, &p, g_wm && g_wm->tab_title ? g_wm->tab_title(t) : "");
    }
    ok = ok && json_put(out, cap, &p, "],\"items\":[");
    bool first = true;
    for (int i = 0; ok && i < d.nitems; i++) {
        ok = json_put(out, cap, &p, "%s", first ? "" : ",") && hostapi_put_setting(i, out, cap, &p);
        first = false;
    }
    ok = ok && json_put(out, cap, &p, "]");
    if (ok && g_wm && g_wm->set_order) {                               // the board's own list of rows, tab by tab (the declaration's order is not the board's)
        ok = json_put(out, cap, &p, ",");
        const int m = ok ? g_wm->set_order(out + p, cap - p) : -1;
        ok = ok && m >= 0;
        p += ok ? m : 0;
    }
    if (ok && g_wm && g_wm->set_data && hd_current_page(d, *g_m).view == HVW_SET) {   // the boxes of the tab the board has up
        const int m = g_wm->set_data(g_m->set_tab(), out + p, cap - p);
        ok = m >= 0;
        p += ok ? m : 0;
    }
    ok = ok && json_put(out, cap, &p, "}");
    *status = 200;
    return ok ? p : -1;
}

static void reg_ready()
{
    const bool board_f5 = g_wm->view_busy && g_wm->view_busy();          // the board's own F5 owns the client: the page shows its list
    if (!board_f5 && !g_wm->reg_is_open()) {
        g_wm->reg_open();
    }
    g_reg_last = g_plat.now_ms ? g_plat.now_ms() : 0;
}

static int web_read_now(int kind, const char *q, char *out, int cap, int *status)
{
    *status = 200;
    if (kind == HWR_LIST) {
        if (!strncmp(q, "cores|", 6) && g_wm && g_wm->reg_open) {
            reg_ready();
        }
        return hostlists_now(q, out, cap, status);
    }
    if (kind == HWR_SETTINGS) {
        return web_settings_json(out, cap, status);
    }
    if (!g_wm) {
        return web_err(out, cap, status, 503, "This host does not offer that.");
    }
    if (kind == HWR_ROMS) {
        return g_wm->roms_json ? g_wm->roms_json(q, out, cap, status) : web_err(out, cap, status, 503, "This host does not offer that.");
    }
    if (kind != HWR_REGISTRY || !g_wm->reg_open) {
        return web_err(out, cap, status, 404, "No such read.");
    }
    reg_ready();
    return g_wm->reg_json(out, cap);
}

struct WebCall {
    volatile int state;                    // 0 idle, 1 queued, 2 running, 3 done
    bool used;                             // a network task owns the slot
    int kind, n, status;
    char q[300];
    char *out;
    int cap;
};
static WebCall g_wc;

static void web_call_service()
{
    if (g_wc.state != 1) {
        return;
    }
    g_plat.lock();
    const bool take = g_wc.state == 1;
    if (take) {
        g_wc.state = 2;
    }
    g_plat.unlock();
    if (!take) {
        return;
    }
    g_wc.n = web_read_now(g_wc.kind, g_wc.q, g_wc.out, g_wc.cap, &g_wc.status);
    g_plat.lock();
    g_wc.state = 3;
    g_plat.unlock();
}

bool hostapi_web_read(int kind, const char *query, char *out, int cap, int *status, int *n)
{
    if (!g_up) {
        *status = 503;
        return false;
    }
    if (g_plat.on_ui && g_plat.on_ui()) {
        *n = web_read_now(kind, query ? query : "", out, cap, status);
        return true;
    }
    g_plat.lock();
    if (g_wc.used) {
        g_plat.unlock();
        *status = 503;
        return false;
    }
    g_wc.used = true;
    g_wc.kind = kind;
    snprintf(g_wc.q, sizeof(g_wc.q), "%s", query ? query : "");
    g_wc.out = out;
    g_wc.cap = cap;
    g_wc.state = 1;
    g_plat.unlock();
    const uint32_t t0 = g_plat.now_ms();
    for (;;) {
        g_plat.sleep_ms(5);
        g_plat.lock();
        const int st = g_wc.state;
        if (st == 3) {
            *n = g_wc.n;
            *status = g_wc.status;
            g_wc.state = 0;
            g_wc.used = false;
            g_plat.unlock();
            return true;
        }
        if (st == 1 && g_plat.now_ms() - t0 > 6000) {          // the UI task has not started it (a long job): the call is withdrawn
            g_wc.state = 0;
            g_wc.used = false;
            g_plat.unlock();
            *status = 503;
            return false;
        }
        g_plat.unlock();
    }
}

static void web_reg_run(const WebJob &j)
{
    if (j.reg == 5 && g_wm && g_wm->update_run) {          // the host update of an uploaded .txu: its own flow runs on this task and asks at the board
        g_wm->update_run(j.addpath);
    }
    if (j.reg == 6 && g_wm && g_wm->roms_run) {
        g_wm->roms_run(j.addpath);
    }
}

static void web_call_idle()
{
    if (hc_dl_reading() && g_plat.now_ms) {
        g_reg_last = g_plat.now_ms();                         // cores.read outside F5: the client stays while it reads, and its list for the time after
        return;
    }
    if (g_wm && g_wm->reg_is_open && g_wm->reg_is_open() && g_plat.now_ms && g_plat.now_ms() - g_reg_last > 180000 && !g_wjob.pending && !g_flow_on && g_m && g_m->view() != HVW_DOWNLOAD) {      // never the board's own F5: its list, its install and its read hold the client
        g_wm->reg_close();                                    // the page left F5 or F1 without a word: the client goes back to the heap
    }
}

bool hostapi_pass(bool changed)
{
    if (!g_up) {
        return false;
    }
    web_call_service();
    web_call_idle();
    if (g_wjob.pending && (g_wjob.add || !g_flow_on) && !g_in_pump) {      // an add began its flow with the reply
        web_job_run();
    }
    g_waiting = g_app_up;
    if (g_arm_text_set && g_qn == 0 && g_dlg.kind != DK_ENTRY && !g_flow_on) {
        g_arm_text_set = false;                               // the action's keys are spent and no entry opened: the text is not kept for the next one
    }
    if (changed) {
        uic_note(&g_svc);
    }
    return uic_service(&g_svc) > 0;
}

void hostapi_pump()
{
    if (!g_up || g_in_pump) {
        return;
    }
    g_in_pump = true;
    web_call_service();
    uic_service(&g_svc);
    g_in_pump = false;
}

void hostapi_progress()
{
    if (g_up && !g_in_pump) {
        uic_note(&g_svc);                                     // a step of a long job changed what the board shows: the snapshot is built again
    }
    hostapi_pump();
}

void hostapi_waiting()
{
    if (!g_up) {
        return;
    }
    g_waiting = true;
    hostapi_pump();
}

void hostapi_app_question(bool up, int qkind, const char *title, bool (*answer)(const char *, char *, int))
{
    g_app_up = up;
    g_app_kind = up ? qkind : 0;
    snprintf(g_app_title, sizeof(g_app_title), "%s", up && title ? title : "");
    g_app_answer = answer;
}

void hostapi_local_key(int k)
{
    if (!g_up) {
        q_push(k);
        return;
    }
    if (k == KEY_ESCAPE && g_flow_on && !g_flow_cancel_sent && uic_job_cancel_local(&g_svc, g_flow_id)) {
        g_flow_cancel_sent = true;                            // the abort key of a cancelable flow, pressed at the board: the flow ends as cancelled, like after the cancel intent
    }
    UicIntent in;
    memset(&in, 0, sizeof(in));
    in.kind = UD_KEY;
    in.local = true;
    snprintf(in.key, sizeof(in.key), "#%d", k);
    UicReply r;
    uic_local(&g_svc, in, &r);
}

int hostapi_pop_key()
{
    while (g_qn > 0) {
        int v = g_q[g_qh];
        const int vc = v & ~QLOCAL;
        if (vc >= CMD_BASE && vc < CMD_BASE + CMD_N && g_m && g_m->dl_reading()) {
            break;                                           // T239.4.2 D10: the commands of the service wait until F5's read has ended (the keys behind them too: the order stays)
        }
        g_qh = (g_qh + 1) % QMAX;
        g_qn--;
        const bool local = (v & QLOCAL) != 0;
        v &= ~QLOCAL;
        if (v >= CMD_BASE && v < CMD_BASE + CMD_N) {
            int i = v - CMD_BASE;
            Cmd c = g_cmd[i];
            g_cmd_busy[i] = false;
            run_cmd(c);
            continue;
        }
        g_key_local = local || !g_up;
        return v;
    }
    g_key_local = true;
    return -1;
}

bool hostapi_watched() { return g_svc.nclients > 0; }

bool hostapi_key_local() { return g_key_local; }

void hostapi_arm_end(uint32_t token, int how)
{
    if (!g_up || !g_pend.used || !token || g_pend.token != token) {
        return;
    }
    g_pend.used = false;
    uic_close(&g_svc, "screen", how == HARM_END_YES ? "yes" : how == HARM_END_NO ? "no" : "");
    if (how == HARM_END_GONE) {
        hostapi_note("Cancelled. Nothing was changed.", false);
    }
}

bool hostapi_push_key(int k) { return q_push(k); }

void hostapi_rest_text(bool net, char *out, int n)
{
    if (!g_up) {
        snprintf(out, n, "off");
    } else if (!net) {
        snprintf(out, n, "waiting for the network");
    } else if (!g_svc.port.file_load) {
        snprintf(out, n, "on, port %d, no access key asked", WEB_PORT);
    } else {
        uic_hold(&g_svc);
        bool have = g_svc.tok_have;
        uic_release(&g_svc);
        snprintf(out, n, "on, port %d, %s", WEB_PORT, have ? "access key required" : uic_key_unread(&g_svc) ? "access key cannot be read now" : "no access key yet");
    }
}

int hostapi_render(char *out, int cap) { return g_up ? uic_render(&g_svc, out, cap) : -1; }

void hostapi_page(const HostPageInfo &p, int yes_key, int no_key, bool destructive)
{
    bool same = g_dlg.kind == DK_PAGE && g_dlg.yes_key == yes_key && g_dlg.no_key == no_key && !memcmp(&g_dlg.page, &p, sizeof(p));
    g_dlg.kind = DK_PAGE;
    g_dlg.page = p;
    g_dlg.yes_key = yes_key;
    g_dlg.no_key = no_key;
    g_dlg.destructive = destructive;
    if (g_flow_on && p.bar >= 0) {
        uic_job_step(&g_svc, g_flow_id, p.bar, 100, p.line[0]);
    }
    if (g_up && !same) {
        uic_note(&g_svc);
    }
}

void hostapi_page_end()
{
    if (g_dlg.kind == DK_PAGE) {
        g_dlg.kind = DK_NONE;
        if (g_up) uic_note(&g_svc);
    }
}

void hostapi_entry(const char *title, const char *sub, const char *typed, const char *hint, bool secret)
{
    g_dlg.entry_secret = secret;
    bool fresh = g_dlg.kind != DK_ENTRY;
    g_dlg.kind = DK_ENTRY;
    snprintf(g_dlg.entry_title, sizeof(g_dlg.entry_title), "%s", title ? title : "");
    snprintf(g_dlg.entry_sub, sizeof(g_dlg.entry_sub), "%s", sub ? sub : "");
    snprintf(g_dlg.entry_typed, sizeof(g_dlg.entry_typed), "%s", typed ? typed : "");
    snprintf(g_dlg.entry_hint, sizeof(g_dlg.entry_hint), "%s", hint ? hint : "");
    if (fresh && g_arm_text_set) {                           // an action brought its text along: it is typed and sent
        g_arm_text_set = false;
        q_push(KEY_CLEAR);
        for (const char *c = g_arm_text; *c && g_qn < QMAX - 2; c++) {
            q_push((unsigned char)*c);
        }
        q_push(KEY_RETURN);
    }
    if (g_up) uic_note(&g_svc);
}

void hostapi_entry_end()
{
    if (g_dlg.kind == DK_ENTRY) {
        g_dlg.kind = DK_NONE;
        if (g_up) uic_note(&g_svc);
    }
}

void hostapi_pick(const char *title, const char *const *labels, int n, int sel, const char *hint)
{
    g_dlg.kind = DK_PICK;
    snprintf(g_dlg.pick_title, sizeof(g_dlg.pick_title), "%s", title ? title : "");
    snprintf(g_dlg.pick_hint, sizeof(g_dlg.pick_hint), "%s", hint ? hint : "");
    g_dlg.pick_n = n < PICK_MAX ? n : PICK_MAX;
    for (int i = 0; i < g_dlg.pick_n; i++) {
        snprintf(g_dlg.pick_label[i], sizeof(g_dlg.pick_label[i]), "%s", labels[i]);
        bool taken = true;
        for (int dup = 0; taken; dup++) {
            make_row_id("pick:", g_dlg.pick_label[i], dup, g_dlg.pick_id[i], sizeof(g_dlg.pick_id[i]));
            taken = false;
            for (int k = 0; k < i; k++) {
                taken = taken || !strcmp(g_dlg.pick_id[k], g_dlg.pick_id[i]);
            }
        }
    }
    g_dlg.pick_sel = sel;
    g_dlg.pick_cfg = false;
    g_dlg.pick_armed = false;
    g_dlg.pick_msg[0] = 0;
    g_dlg.pick_tone = 0;
    memset(g_dlg.pick_badge, 0, sizeof(g_dlg.pick_badge));
    if (g_up) uic_note(&g_svc);
}

void hostapi_pick_cfg(const char *const *badges, const char *msg, int tone, bool armed)
{
    if (g_dlg.kind != DK_PICK) {
        return;
    }
    g_dlg.pick_cfg = true;
    g_dlg.pick_armed = armed;
    snprintf(g_dlg.pick_msg, sizeof(g_dlg.pick_msg), "%s", msg ? msg : "");
    g_dlg.pick_tone = tone;
    for (int i = 0; i < g_dlg.pick_n; i++) {
        snprintf(g_dlg.pick_badge[i], sizeof(g_dlg.pick_badge[i]), "%s", badges && badges[i] ? badges[i] : "");
    }
    if (g_up) uic_note(&g_svc);
}

void hostapi_pick_end()
{
    if (g_dlg.kind == DK_PICK) {
        g_dlg.kind = DK_NONE;
        if (g_up) uic_note(&g_svc);
    }
}

void hostapi_set_version(const char *v) { snprintf(g_version, sizeof(g_version), "%s", v ? v : ""); }

static volatile uint32_t g_fs_gen;
void hostapi_fs_touched() { g_fs_gen = g_fs_gen + 1; }
bool hostapi_fs_changed()
{
    static uint32_t seen;
    const uint32_t g = g_fs_gen;
    const bool c = g != seen;
    seen = g;
    return c;
}

bool hostapi_key_new() { return g_up && uic_key_new(&g_svc); }
bool hostapi_key_text(char out[UIC_TOKEN_LEN + 1])
{
    out[0] = 0;
    return g_up && uic_key_text(&g_svc, out);
}
bool hostapi_pin_set(const char *pin) { return g_up && uic_pin_set(&g_svc, pin); }
bool hostapi_pin_text(char out[UIC_PIN_LEN + 1])
{
    out[0] = 0;
    return g_up && uic_pin_text(&g_svc, out);
}
bool hostapi_key_unread() { return g_up && uic_key_unread(&g_svc); }

void hostapi_hold(const char *kind)
{
    const char *k = kind ? kind : "";
    if (strcmp(g_hold, k)) {
        snprintf(g_hold, sizeof(g_hold), "%s", k);
        if (g_up) {
            uic_note(&g_svc);
        }
    }
}

// The name the person typed in the board's text entry for a rename or a new folder of the page (hostui.cc): done here, with the page's rules. 0, or the status with a sentence.
int hostapi_name_commit(int kind, const char *path, const char *name, const char **why)
{
    FoFs &fs = *hostfs_fo();
    int st;
    if (kind == 2) {                                           // a config of the open overlay, made from the core's saved settings (hc_web_cfg_op); the overlay shows it
        *why = "";
        st = !g_wm || !g_wm->cfg_op || !hc_cfgov_is_open() ? 404 : g_wm->cfg_op(HWC_CREATE, hc_cfgov().path, hc_cfgov().entry, name, "", "", why);
        if (!st) {
            hc_cfgov_created(name);
        } else if (!(*why)[0]) {
            *why = "That config could not be made.";
        }
        return st;
    }
    if (kind == 3) {                                           // the text of the row the settings overlay is on (hc_setov_text_commit); a refusal stays in the entry
        *why = "";
        st = !g_wm || !g_wm->cfg_op ? 404 : g_wm->cfg_op(HWC_EDITTEXT, "", 0, name, "", "", why);
        if (st && !(*why)[0]) {
            *why = "That value was not saved.";
        }
        return st;
    }
    if (kind == 0) {
        char np[260];
        int idx[BOOT_MAX];
        const int nref = fo_boot_refs(hc_cfg(), path, idx, BOOT_MAX);
        st = webfs_rename(fs, path, name, np, sizeof(np), why);
        if (!st) {
            core_touched(path);
            core_touched(np);
            for (int k = 0; k < nref; k++) {
                hc_lazy_mark(idx[k]);
            }
        }
    } else {
        char p[260];
        snprintf(p, sizeof(p), "%s%s%s", path, !strcmp(path, "/") || !path[0] || path[strlen(path) - 1] == '/' ? "" : "/", name);
        st = webfs_mkdir(fs, p, why);
    }
    if (!st) {
        hostapi_fs_touched();
    }
    return st;
}

void hostapi_ask(const char *text, int yes_key, int no_key, bool remote)
{
    snprintf(g_ask_text, sizeof(g_ask_text), "%s", text ? text : "");
    g_ask_yes = yes_key;
    g_ask_no = no_key;
    g_ask_remote = remote && text && text[0];
    if (g_up) uic_note(&g_svc);
}

bool hostapi_flow_begin(const char *kind, const char *title, bool cancelable)
{
    if (!g_up || g_flow_on) {
        return false;
    }
    if (!uic_job_begin(&g_svc, kind, title, cancelable, g_flow_id)) {
        return false;
    }
    g_flow_on = true;
    g_flow_remote = g_op_on;
    g_flow_why[0] = 0;
    snprintf(g_flow_title, sizeof(g_flow_title), "%s", title);
    uic_quiet(&g_svc, true);                                  // no read of the key's file in the middle of a flash write
    g_flow_cancel_sent = false;
    g_flow_bad = false;
    g_flow_last_note[0] = 0;
    return true;
}

bool hostapi_flow_remote(bool set) { return g_flow_remote = g_flow_on && (set || g_flow_remote); }

void hostapi_flow_cancelable(bool on, const char *why)
{
    if (g_flow_on) {
        snprintf(g_flow_why, sizeof(g_flow_why), "%s", why);
        uic_job_cancelable(&g_svc, g_flow_id, on);
    }
}

void hostapi_flow_progress(int done, int total, const char *step)
{
    if (!g_flow_on) {
        return;
    }
    uic_job_step(&g_svc, g_flow_id, done, total, step);
    hostapi_pump();
}

void hostapi_flow_end(bool ok, const char *text)
{
    if (!g_flow_on) {
        return;
    }
    g_flow_on = false;
    uic_quiet(&g_svc, false);
    bool good = ok && !g_flow_bad && !g_flow_cancel_sent;     // a flow that was asked to cancel ends as cancelled (the service sets that phase for a not-ok end after a cancel)
    uic_job_end(&g_svc, g_flow_id, good, text && text[0] ? text : g_flow_last_note);
    g_dlg.kind = g_dlg.kind == DK_PAGE ? DK_NONE : g_dlg.kind;
    uic_note(&g_svc);
}

bool hostapi_flow_running() { return g_flow_on; }

void hostapi_note(const char *text, bool bad)
{
    if (!g_up || !text || !text[0]) {
        return;
    }
    snprintf(g_flow_last_note, sizeof(g_flow_last_note), "%s", text);
    if (g_flow_on && bad) {
        g_flow_bad = true;
    }
    uic_toast(&g_svc, text);
}

void hostapi_history(const char *text)
{
    if (g_up) {
        uic_history_add(&g_svc, text);
    }
}

// ---- T389: what the operations (hostops.cc) need of the dispatcher -------------------------------------------------------------------------------------------
int hostapi_setting_set(const char *name, const char *value, char *why, int n)
{
    UicReply r;
    memset(&r, 0, sizeof(r));
    HostDomain::set_by_name(name, value, &r);
    snprintf(why, (size_t)n, "%s", r.why);
    return r.r;
}

int hostapi_action(const char *name, int row, char *why, int n)
{
    UicReply r;
    memset(&r, 0, sizeof(r));
    g_dom.run_action_named(name, row, 0, &r);
    snprintf(why, (size_t)n, "%s", r.why);
    return r.r;
}

int hostapi_add(const char *path, char *why, int n)
{
    UicReply r;
    memset(&r, 0, sizeof(r));
    HostDomain::add_start(path, &r);
    snprintf(why, (size_t)n, "%s", r.why);
    return r.r;
}

int hostapi_update_check(const char *path, char *np, int cap, const char **why) { return HostDomain::update_check(path, np, cap, why); }

bool hostapi_op_confirmed(const char *title, const char *text)
{
    if (g_op_yes) {                                           // T389 §6 question 1: a "yes" that comes with the call would count here
        return true;
    }
    const HcUiEnv &e = hc_ui_env();
    if (!g_up || !g_op_on || !e.job || !e.wifi || !e.wifi->base) {
        return false;
    }
    UicQuestion q;
    memset(&q, 0, sizeof(q));
    snprintf(g_pend.ask, sizeof(g_pend.ask), "%s", text);
    snprintf(q.text, sizeof(q.text), "%s", g_pend.ask);
    q.destructive = true;
    snprintf(q.def, sizeof(q.def), "no");
    q.timeout_ms = 60000;
    if (!uic_ask(&g_svc, q, 0)) {
        return false;
    }
    g_pend.used = g_pend.op = true;
    g_pend.token = 0;
    g_pend.key = 0;
    e.job(e.ctx, hc_ask_job(*e.wifi->base, title, g_pend.ask));
    return false;
}

void hostapi_op_answered(bool yes)
{
    if (!g_pend.used || !g_pend.op) {
        return;
    }
    yes = yes && g_pend.key != KEY_ESCAPE;                    // a "no" from outside or the clock is on its way: a RETURN pressed in the same pass does not win
    g_pend.used = g_pend.op = false;
    uic_close(&g_svc, "screen", yes ? "yes" : "no");          // answered at the board; from outside or by the clock it is closed already
    if (!yes) {
        hc_ui_note("Not done. Nothing was changed.", HCT_MUTED);
        return;
    }
    static UicReply r;
    memset(&r, 0, sizeof(r));
    g_op_yes = true;
    HostDomain::op_run(g_op.name, g_op.args, &r);
    g_op_yes = false;
    if (r.why[0]) {
        hc_ui_note(r.why, r.r == UR_TAKEN ? HCT_OK : HCT_BAD);
    }
}

void hostapi_running(char *job, int n, char *question, int qn)
{
    job[0] = question[0] = 0;
    if (!g_up) {
        return;
    }
    uic_hold(&g_svc);
    for (int i = 0; i < UIC_JOBS; i++) {
        const UicJob &j = g_svc.job[i];
        if (j.used && j.phase < 3) {
            snprintf(job, (size_t)n, "%s%s%s", j.title, j.step[0] ? ": " : "", j.step);
        }
    }
    if (g_svc.q_open) {
        snprintf(question, (size_t)qn, "%s", g_svc.q.text);
    }
    uic_release(&g_svc);
}
