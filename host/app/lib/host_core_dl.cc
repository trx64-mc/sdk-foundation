// T328 D14-D22, T239.4.2 (UI-2): F5 Download and the sources of F8 tab 4 Registries (host_core_dl.h). The rules are the client's (regclient.cc); this file
// keeps the page (the window, the question, the bar, the note) and says what an outcome means in one line. T239.4.2 D10: F5 shows the kept list at once
// and reads the indexes behind it on a task of its own; while that task runs nothing here calls into the client (it would run in the app beside the
// read): the page reads only the client's inline accessors, and hc_dl_poll takes the result on the screen's task.
#include "host_core_dl.h"
#include "host_core_fh.h"
#include "host_core.h"
#include "host_core_flow.h"
#include "host_core_flow_util.h"
#include "host_core_job.h"
#include "host_core_ui.h"
#include "hostkeys.h"
#include "keyboard.h"
#include "regaccess.h"
#include "regrow.h"
#include "regsetup.h"
#include "listwin.h"
#include "svcjson.h"
#include <stdio.h>
#include <string.h>

namespace {

HcDlEnv g_e;
// boot.cfg may have changed (a line added, refreshed or removed): the boot menu's per-entry state no longer lines up and is read again
static void menu_changed(void)
{
    if (g_e.menu_changed) {
        g_e.menu_changed(g_e.ctx);
    }
}
RegClient *g_rc;                       // held while F5 is up (reg_open on entry, parked on leaving)
RegClient *g_spare;                    // T407: the client F5 left, kept for the next opening (no reg_close): its list is parsed, only the folders are listed again
bool kept_list(void)                   // D10: the kept list; a cut update is repaired before it is shown (T412 D4), which can write a menu line
{
    const unsigned saves = hc_cfg_saves();
    const bool kept = g_rc->index_kept();
    if (hc_cfg_saves() != saves) {
        menu_changed();
    }
    return kept;
}
int g_state = HDL_CLOSED;
char g_why[160];
HttpsGate g_gate;
int g_sel, g_first, g_rows = 8;
int g_ask, g_ask_row;                  // HDQ_* and the row it is about
int g_home_act;                        // the action that waits for the home medium: 1 install, 2 download, 3 host update, 4 host download
char g_home[6][12];
int g_nhome, g_home_i;
char g_note[200];
uint8_t g_note_tone;
bool g_busy;
char g_ptitle[96];
uint32_t g_pdone, g_ptotal, g_pdrawn;
int g_pk, g_pn;
bool g_cancelled;
// T239.4.2 D10: the read of the indexes on its own task
RcWatch g_w;                           // written by the read (or a download) through the client (regclient.h: seq odd while it is written)
RcWatch g_wv;                          // the last whole copy of it
volatile bool g_rd;                    // the read's task runs
bool g_stop;                           // <- came while it runs
bool g_app;                            // the registry app is being loaded (reg_open)
bool g_read_start;                     // a read began in this start of the host: the first F5 of each start reads, the next ones show the kept list
bool g_defer_read;                     // T407 E8: the read of the registries waits until the files are known
uint32_t g_steps_at;                   // T407: when the files began to be read (the bar comes after half a second)
bool g_close_after;                    // F5 was left while the read ran: the client goes when it has ended
HttpsGate g_rgate;                     // the read's four checks
RcResult g_rr;
uint32_t g_wdrawn, g_wseen;
struct Failed {                        // T328 D21: a core the last U did not update, and why; its row's help says it while the row is marked update
    char id[RC_ID_MAX];
    char why[RC_WHY];
};
Failed g_failed[RC_FAILS];
int g_nfailed;

void copy(char *d, int n, const char *s) { snprintf(d, (size_t)n, "%s", s ? s : ""); }
void note(const char *t, int tone) { copy(g_note, sizeof(g_note), t); g_note_tone = (uint8_t)tone; }
void paint(void) { if (g_e.paint) g_e.paint(g_e.ctx); }
uint32_t now(void) { return g_e.now ? g_e.now(g_e.ctx) : 0; }

// "1,234,567": the small printf of the board knows no grouping
void group(char *out, int n, uint32_t v)
{
    char d[16];
    int k = snprintf(d, sizeof(d), "%u", (unsigned)v), o = 0;
    for (int i = 0; i < k && o < n - 1; i++) {
        if (i && (k - i) % 3 == 0 && o < n - 2) {
            out[o++] = ',';
        }
        out[o++] = d[i];
    }
    out[o] = 0;
}

int prog_cb(void *, uint32_t done, uint32_t total)
{
    g_pdone = done;
    g_ptotal = total;
    if (g_w.all) {                                                 // T374: a firmware's three steps under one bar
        g_pdone = g_w.base + done;
        g_ptotal = g_w.all;
    }
    const uint32_t t = now();
    if (done == 0 || done >= total || t - g_pdrawn >= 150) {      // a frame costs more than a chunk: at most every 150 ms, the first and the last always
        paint();
        g_pdrawn = now();
    }
    if (g_e.abort_key && g_e.abort_key(g_e.ctx)) {
        g_cancelled = true;
        return 1;
    }
    return 0;
}

// T328 D19: a row without an entry is an installed core no index lists; its name and registry are its .cor's and its source record's
const char *name_of(int row) { return g_rc->has_entry(row) ? g_rc->entry_of(row).name : g_rc->loose_of(row).name; }

void bar_begin(const RcEntry &e, int k, int n)
{
    memset((void *)&g_w, 0, sizeof(g_w));
    memset(&g_wv, 0, sizeof(g_wv));
    if (e.site[0]) {                                              // T374: a maker's firmware is downloaded, unpacked and made into a .cor: the line below names the step
        snprintf(g_ptitle, sizeof(g_ptitle), "%s", e.name);
    } else {
        snprintf(g_ptitle, sizeof(g_ptitle), "Downloading %s %s", e.name, e.version);
    }
    g_pdone = 0;
    g_ptotal = e.size;
    g_pk = k;
    g_pn = n;
    g_busy = true;
    g_cancelled = false;
    g_pdrawn = now();
    paint();
}

int all_cb(void *, int k, int n, int row)                         // the client names the row: two sources may list one id (review A7)
{
    if (g_rc && row >= 0 && row < g_rc->count() && g_rc->has_entry(row)) {
        bar_begin(g_rc->entry_of(row), k, n);
    }
    if (g_e.abort_key && g_e.abort_key(g_e.ctx)) {
        g_cancelled = true;
        return 1;
    }
    return 0;
}

const char *mark_text(int m)
{
    switch (m) {
    case RCM_TEST: return "test";
    case RCM_HOST: return "host";
    case RCM_INSTALLED: return "installed";
    case RCM_UPDATE: return "update";
    case RCM_NOSOURCE: return "no source";
    case RCM_NEEDFW: return "needs fw";
    case RCM_NOFIT: return "no fit";
    case RCM_SKIPPED: return "skipped";
    }
    return "";
}

int mark_tone(int m)
{
    switch (m) {
    case RCM_HOST: return HCT_HOST;
    case RCM_INSTALLED: return HCT_OK;
    case RCM_UPDATE:
    case RCM_NEEDFW:
    case RCM_NOFIT: return HCT_WARN;
    }
    return HCT_MUTED;
}

// T379: U may update patches beside cores: "core", or "entry" when one of them is a patch
bool g_mixed;                                                     // taken when U asks: the rows change while it runs
void mixed_now(void)
{
    g_mixed = false;
    for (int i = 0; g_rc && i < g_rc->count(); i++) {
        g_mixed = g_mixed || (g_rc->row(i).mark == RCM_UPDATE && g_rc->has_entry(i) && g_rc->entry_of(i).kind == RCK_PATCH);
    }
}
const char *things(int n) { return g_mixed ? (n == 1 ? "entry" : "entries") : n == 1 ? "core" : "cores"; }

// T379: why the patch of row `row` cannot start now, and what helps; "" when it fits
void patch_needs(int row, char *t, int n)
{
    const RcRow &r = g_rc->row(row);
    const RcEntry &e = g_rc->entry_of(row);
    const char *offer = "";                                       // the version of that firmware this list offers
    for (int i = 0; i < g_rc->count(); i++) {
        if (g_rc->has_entry(i) && g_rc->entry_of(i).fw && !strcmp(g_rc->entry_of(i).id, e.fwid)) {
            offer = g_rc->entry_of(i).version;
        }
    }
    const bool same = !strcmp(offer, e.fwver);
    t[0] = 0;
    if (r.fit == RCP_NOMENU) {
        snprintf(t, (size_t)n, "Its %s %s is installed but not in the boot menu: add it in F3.", e.fwname, e.fwver);
    } else if (r.fit == RCP_NOFW && (same || !offer[0])) {
        snprintf(t, (size_t)n, "It needs %s %s, which is not in the boot menu%s", e.fwname, e.fwver, same ? ": install that from this list." : ".");
    } else if (r.fit == RCP_NOFW) {
        snprintf(t, (size_t)n, "It needs %s %s; the maker offers %s now, which it does not fit yet.", e.fwname, e.fwver, offer);
    } else if (r.fit == RCP_OTHER && same) {
        snprintf(t, (size_t)n, "It needs %s %s, installed is %s: update that first.", e.fwname, e.fwver, r.fwhave[0] ? r.fwhave : "another");
    } else if (r.fit == RCP_OTHER) {
        snprintf(t, (size_t)n, "It does not fit yet: it needs %s %s, installed is %s.", e.fwname, e.fwver, r.fwhave[0] ? r.fwhave : "another");
    }
}

// the version stands here too: at 480p the row's column cuts 1.2.1s2p24 before the number that counts
void patch_help(int row, char *h, int n)
{
    const RcRow &r = g_rc->row(row);
    const RcEntry &e = g_rc->entry_of(row);
    const char *reg = g_rc->source(e.src).name;
    char t[160];
    patch_needs(row, t, sizeof(t));
    if (r.flags & RCF_OTHER_SOURCE) {
        snprintf(h, (size_t)n, "Version %s, a patch. Installed on %s from another registry: %s does not replace it.", e.version, r.medium, reg);
    } else if ((r.flags & RCF_HOLDS) && t[0]) {
        snprintf(h, (size_t)n, "Installed %s fits and stays. The list has %s. %s", r.installed, e.version, t);
    } else if (r.mark == RCM_NOSOURCE) {
        snprintf(h, (size_t)n, "On %s without a source. RETURN or I binds it to %s: the file is replaced by %s.", r.medium, reg, e.version);
    } else if (r.flags & RCF_INSTALLED) {
        if (t[0]) {
            snprintf(h, (size_t)n, "Installed %s. %s DEL removes it.", r.installed, t);
        } else if (r.mark == RCM_UPDATE) {
            snprintf(h, (size_t)n, "Installed %s on %s; %s has %s. RETURN or I updates it.", r.installed, r.medium, reg, e.version);
        } else {
            snprintf(h, (size_t)n, "Installed %s. RIGHT on the boot menu's row of %s %s chooses it. DEL removes it.", r.installed, e.fwname, e.fwver);
        }
    } else if (t[0]) {
        snprintf(h, (size_t)n, "Version %s, a patch. %s RETURN or I installs it anyway.", e.version, t);
    } else {
        snprintf(h, (size_t)n, "Version %s, a patch for %s %s. RETURN or I installs it; RIGHT on that firmware's boot menu row then chooses it.", e.version, e.fwname, e.fwver);
    }
}

void clamp(void)
{
    const int n = g_rc ? g_rc->count() : 0;
    g_sel = g_sel >= n ? n - 1 : g_sel;
    g_sel = g_sel < 0 ? 0 : g_sel;
    if (g_sel < g_first) {
        g_first = g_sel;
    }
    if (g_sel >= g_first + g_rows) {
        g_first = g_sel - g_rows + 1;
    }
    if (g_first > n - g_rows) {
        g_first = n - g_rows;
    }
    g_first = g_first < 0 ? 0 : g_first;
}

void fail_note(const char *name, int r, const RcOutcome &o)
{
    char m[200];
    if (g_cancelled) {
        snprintf(m, sizeof(m), "%s: cancelled, nothing was kept", name);
        note(m, HCT_MUTED);
        return;
    }
    snprintf(m, sizeof(m), "%s: %s", name, o.why[0] ? o.why : rc_result_str(r));
    note(m, HCT_BAD);
}

// The watch as it was last whole (the read's task may be in the middle of writing it)
// T407: the cursor stays on its row while the rows are made again (a read's end, a step): by the row's id
bool web_rid_of(int i, char *rid, int n)
{
    if (!g_rc || i < 0 || i >= g_rc->count()) {
        return false;
    }
    if (g_rc->has_entry(i)) {
        snprintf(rid, (size_t)n, "%s@%d", g_rc->entry_of(i).id, g_rc->entry_of(i).src);
    } else {
        snprintf(rid, (size_t)n, "%s@-", g_rc->loose_of(i).id);
    }
    return true;
}

struct Cursor {
    char rid[RC_ID_MAX + 8];
    bool have;
};
Cursor cursor_take(void)
{
    Cursor c;
    c.have = web_rid_of(g_sel, c.rid, sizeof(c.rid));
    return c;
}
void cursor_put(const Cursor &c)
{
    char rid[RC_ID_MAX + 8];
    for (int i = 0; c.have && g_rc && i < g_rc->count(); i++) {
        if (web_rid_of(i, rid, sizeof(rid)) && !strcmp(rid, c.rid)) {
            g_sel = i;
            break;
        }
    }
    clamp();
}
// ... and when the first file is waited for: a bar after half a second (E8)
void steps_begin(void)
{
    if (g_rc && g_rc->pending()) {
        g_steps_at = now();
    }
}

// T407: F5 is left: the client is parked, not closed
void client_park(void)
{
    if (g_rc) {
        g_rc->park();
        g_spare = g_rc;
        g_rc = 0;
    }
}
// ... and let go: the registries changed, or it cannot be used again
void spare_drop(void)
{
    if (g_spare) {
        g_spare = 0;
        reg_close();
    }
}
// The parked client for this opening: true when it is taken and its list and rows are up
bool client_resume(void)
{
    if (g_rc || !g_spare) {
        return false;
    }
    g_rc = g_spare;
    g_spare = 0;
    const unsigned saves = hc_cfg_saves();
    const bool up = g_rc->resume();
    if (hc_cfg_saves() != saves) {                                     // T412 D4: as kept_list
        menu_changed();
    }
    if (up) {
        return true;
    }
    g_rc = 0;
    reg_close();
    return false;
}

void wsnap(void)
{
    for (int i = 0; i < 8; i++) {
        const uint32_t s0 = g_w.seq;
        __sync_synchronize();
        if (s0 & 1) {
            continue;
        }
        RcWatch c;
        memcpy(&c, (const void *)&g_w, sizeof(c));
        __sync_synchronize();
        if (g_w.seq == s0) {
            memcpy(&g_wv, &c, sizeof(c));
            return;
        }
    }
}

void read_task(void *)
{
    g_rr = g_rc->index_read(&g_rgate);
    __sync_synchronize();
    g_w.over = true;
}

void read_end(void)
{
    g_rd = false;
    const unsigned saves = hc_cfg_saves();
    const Cursor cur = cursor_take();
    const RcResult r = g_rc->index_take();
    if (hc_cfg_saves() != saves) {
        menu_changed();                                            // index_take's clean_cut rescue wrote boot.cfg (a line added or refreshed)
    }
    if (g_close_after) {                                           // F5 was left meanwhile
        g_close_after = false;
        g_state = HDL_CLOSED;
        client_park();
        return;
    }
    char m[200];
    if (r == RCR_GATE) {
        g_gate = g_rgate;
    }
    if (g_rc->read_time()) {                                       // a list: the new one, or the kept one when this read got none
        g_state = HDL_LIST;
        cursor_put(cur);
        steps_begin();
        if (r == RCR_OK) {
            for (int i = 0; i < g_rc->source_count(); i++) {     // a source that did not answer: the others are listed (T239.4.2 S21)
                if (!g_rc->source(i).ok) {
                    snprintf(m, sizeof(m), "%s was not read: %s", g_rc->source(i).name, g_rc->source(i).why);
                    note(m, HCT_WARN);
                    break;
                }
            }
        } else if (r == RCR_GATE) {
            snprintf(m, sizeof(m), "Not read anew. %s", g_gate.why[0] ? g_gate.why : "R reads again.");
            note(m, HCT_WARN);
        } else {
            snprintf(m, sizeof(m), "Not read anew: %s. R reads again.", g_rc->index_why()[0] ? g_rc->index_why() : "no answer");
            note(m, r == RCR_DOWNLOAD ? HCT_MUTED : HCT_WARN);
        }
        return;
    }
    if (r == RCR_GATE) {
        g_state = HDL_GATE;
        return;
    }
    g_state = HDL_NOINDEX;
    if (r == RCR_DOWNLOAD) {
        copy(g_why, sizeof(g_why), "Not read: cancelled. Press RETURN to read the registries.");
        return;
    }
    const RcSource &s = g_rc->source(0);
    // UX review 0.3.5: one short line for the problem, one for what to do (no brackets inside brackets). "No connection to <host>: <host> was not found" says the host once.
    const char *why = s.why[0] ? s.why : "no answer";
    const char *nf = strstr(why, " was not found");
    const char *colon = strstr(why, ": ");
    if (!strncmp(why, "No connection to ", 17) && nf && colon && colon < nf) {
        why = colon + 2;
    }
    snprintf(g_why, sizeof(g_why), "%s: %s.\nCheck the network, then press RETURN.", s.name, why);
}

// D10: the read on its own task; the overlay names its step, <- stops it (hc_dl_key), hc_dl_poll takes its result
void read_start(void)
{
    memset((void *)&g_w, 0, sizeof(g_w));
    memset(&g_wv, 0, sizeof(g_wv));
    g_rc->set_watch(&g_w);
    g_rd = true;
    g_stop = false;
    g_read_start = true;
    g_note[0] = 0;
    g_wdrawn = now();
    g_wseen = 0;
    paint();                                                       // the gate may ask NTP (up to 25 s) and each source is read over TLS: the overlay is up first
    if (!g_e.spawn || !g_e.spawn(g_e.ctx, read_task, 0)) {
        read_task(0);                                              // no task could be had: on this one, as before D10
    }
    if (g_w.over) {
        read_end();
    }
}

// F5 opens (again false), or RETURN on the box of the checks / R reads anew (again true)
void load(bool again)
{
    g_ask = HDQ_NONE;
    g_note[0] = 0;
    g_why[0] = 0;
    g_nfailed = 0;
    memset(&g_gate, 0, sizeof(g_gate));
    const uint32_t t0 = now();
    const bool resumed = client_resume();
    if (!g_rc) {
        g_state = HDL_LOADING;
        g_app = true;
        paint();                                                   // loading the app from the flash drive takes a moment: the overlay says so
        g_rc = reg_open(g_why, sizeof(g_why));
        g_app = false;
    }
    if (!g_rc) {
        g_state = HDL_NOCLIENT;
        if (!g_why[0]) {
            copy(g_why, sizeof(g_why), "The registry client could not be loaded.");
        }
        return;
    }
    g_rc->set_watch(&g_w);
    g_defer_read = false;
    if (again && g_state == HDL_LIST) {
        const Cursor cur = cursor_take();
        g_rc->refresh();                                           // R: the folders too
        cursor_put(cur);
    }
    const uint32_t t1 = now();
    const bool kept = !again && (resumed || kept_list());
    if (!again) {
        printf("[host] time: F5 opened: client %u ms%s, list %u ms\n", (unsigned)(t1 - t0), resumed ? " (kept)" : "", (unsigned)(now() - t1));
    }
    if (kept) {                                                    // D10: the kept list at once, with the time it was read
        g_state = HDL_LIST;
        clamp();
        if (g_read_start) {
            steps_begin();
            return;                                                // read in this start already: R reads anew
        }
        if (g_rc->pending()) {                                     // T407 E8: the files first, then the network
            steps_begin();
            g_defer_read = true;
            return;
        }
    } else if (!again || g_state != HDL_LIST) {
        g_state = HDL_LOADING;
    }
    read_start();
}

void home_ask(int act, int row)
{
    g_nhome = g_e.media ? g_e.media(g_e.ctx, g_home, 6) : 0;
    if (!g_nhome) {
        note("No card or stick is in: a core has nowhere to go.", HCT_BAD);
        return;
    }
    g_home_act = act;
    g_ask = HDQ_HOME;
    g_ask_row = row;
    g_home_i = 0;
}

void act(int row, int what);
const char *const STILL_READING = "Still being read. One moment.";
int g_pend_what = 1;                                               // T389: what the job of the row does: 1 install, 2 download, 3 update all
// T391 D5: a host that is not newer than the one that runs is not installed, on no way (rc_row_act says which); D downloads it
const char *const NOT_NEWER = "Not newer than the host that runs. D downloads it.";
bool host_refused(int row)
{
    return g_rc->entry_of(row).kind == RCK_HOST && !rc_row_act(g_rc->row(row), RCK_HOST)[0];
}
int g_pend_row = -1;                                               // #499: the row of the host update the question was asked for

bool g_act_ok;                                                     // the last act did what it was asked to

void act(int row, int what)                                       // what: 1 install (RETURN, I), 2 download (D)
{
    g_act_ok = false;
    if (!g_rc || row < 0 || row >= g_rc->count()) {
        return;
    }
    if (!g_rc->has_entry(row)) {                                   // T328 D19: no registry lists it: I, D and U do nothing on it; RETURN (and I, D15) says why
        if (what == 1) {
            note("No registry lists this core - add its registry in F8, tab 4", HCT_WARN);
        }
        return;
    }
    const RcEntry e = g_rc->entry_of(row);
    if (g_rc->row(row).flags & RCF_PENDING) {                      // T407 E5
        note(STILL_READING, HCT_WARN);
        return;
    }
    if (what == 1 && host_refused(row)) {
        note(NOT_NEWER, HCT_WARN);
        return;
    }
    if (e.kind == RCK_HOST && what == 1 && g_e.locked && g_e.locked(g_e.ctx)) {
        g_pend_row = row;                                          // #499: the question is up, the update is not downloaded (D only downloads: no write follows); a yes to "once" goes on (hc_dl_resume)
        return;
    }
    g_pend_row = -1;
    RcOutcome o;
    memset(&o, 0, sizeof(o));
    char m[200];
    g_rc->set_progress(prog_cb, 0);
    bar_begin(e, 0, 0);
    const unsigned saves = hc_cfg_saves();
    RcResult r;
    if (e.kind == RCK_HOST) {
        r = g_rc->install_host(row, &o);                           // T239.4.2 S24: downloaded to <home>/txu/ and checked; the flow of the .txu asks before it writes
    } else {
        r = what == 1 ? g_rc->install(row, &o) : g_rc->download(row, &o);
    }
    g_busy = false;
    g_rc->set_progress(0, 0);
    steps_begin();                                                 // T407 F4: what still waits is read on
    if (e.kind != RCK_HOST && (what == 1 || hc_cfg_saves() != saves)) {
        menu_changed();                                            // I and RETURN also after a failure (a replace can fail after its line moved); D when it refreshed the line of an installed core
    }
    clamp();
    if (r == RCR_HOME_ASK) {
        home_ask(e.kind == RCK_HOST ? (what == 1 ? 3 : 4) : what, row);
        return;
    }
    if (r != RCR_OK) {
        fail_note(e.name, r, o);
        return;
    }
    g_act_ok = true;
    if (e.kind == RCK_HOST) {
        if (what == 1 && g_e.update) {
            snprintf(m, sizeof(m), "Host update %s checked: %s", e.version, o.path);
            note(m, HCT_OK);
            g_e.update(g_e.ctx, o.path);
        } else {
            snprintf(m, sizeof(m), "Downloaded and checked: %s", o.path);
            note(m, HCT_OK);
        }
        return;
    }
    if (e.kind == RCK_PATCH) {                                     // T379
        char t[160] = "";
        for (int i = 0; i < g_rc->count(); i++) {                  // the rows were made anew
            if (g_rc->has_entry(i) && g_rc->entry_of(i).kind == RCK_PATCH && g_rc->entry_of(i).src == e.src && !strcmp(g_rc->entry_of(i).id, e.id)) {
                patch_needs(i, t, sizeof(t));
            }
        }
        snprintf(m, sizeof(m), "%s %s %s. %s", e.name, e.version, o.replaced ? "is in place of the old one" : "installed", t[0] ? t : "RIGHT on its firmware's boot menu row chooses it.");
        note(m, t[0] ? HCT_WARN : HCT_OK);
        return;
    }
    if (o.bound) {
        snprintf(m, sizeof(m), "%s bound to %s: its updates come from there", e.name, g_rc->source(e.src).name);
    } else if (o.replaced) {
        snprintf(m, sizeof(m), "%s updated to %s", e.name, e.version);
    } else if (what == 1) {
        snprintf(m, sizeof(m), "Installed: %s%s", o.path, o.added ? ", in the boot menu" : "");
    } else {
        snprintf(m, sizeof(m), "Downloaded: %s (not in the boot menu)", o.path);
    }
    note(m, HCT_OK);
}

void update_all(void)
{
    RcAllOutcome o;
    memset(&o, 0, sizeof(o));
    g_nfailed = 0;
    g_rc->set_progress(prog_cb, 0);
    g_rc->set_all_progress(all_cb, 0);
    g_cancelled = false;
    g_rc->update_all(&o);
    g_busy = false;
    g_rc->set_progress(0, 0);
    g_rc->set_all_progress(0, 0);
    steps_begin();
    menu_changed();
    clamp();
    char m[200];
    if (o.cancelled) {
        snprintf(m, sizeof(m), "Stopped: %d of %d %s updated", o.updated, o.total, things(o.total));
        note(m, HCT_MUTED);
        return;
    }
    if (!o.failed) {
        snprintf(m, sizeof(m), "Updated %d of %d %s", o.updated, o.total, things(o.total));
        note(m, HCT_OK);
        return;
    }
    // T328 D21: the others went on; one line that fits at 480p, and each core that failed says why in its row's help (D6's info line) when selected
    for (int i = 0; i < o.nfail; i++) {
        copy(g_failed[i].id, sizeof(g_failed[i].id), o.fail[i].id);
        copy(g_failed[i].why, sizeof(g_failed[i].why), o.fail[i].why[0] ? o.fail[i].why : rc_result_str(o.fail[i].result));
    }
    g_nfailed = o.nfail;
    snprintf(m, sizeof(m), "Updated %d of %d %s - %d not updated", o.updated, o.total, things(o.total), o.failed);
    note(m, HCT_BAD);
}

// T412 S7: what DEL takes along, for its question
void before_text(int row, char *out, int n)
{
    out[0] = 0;
    if (g_rc && row >= 0 && row < g_rc->count() && g_rc->row(row).before[0]) {
        snprintf(out, (size_t)n, " and its version before (%s)", g_rc->row(row).before);
    }
}

void previous_text(int row, char *out, int n)
{
    const RcRow &r = g_rc->row(row);
    snprintf(out, (size_t)n, "Change %s from %s to %s?", name_of(row), r.installed[0] ? r.installed : "this version", r.before);
}

void help_of(int row, char *h, int n)
{
    h[0] = 0;
    if (!g_rc || row < 0 || row >= g_rc->count()) {
        return;
    }
    const RcRow &r = g_rc->row(row);
    if (!g_rc->has_entry(row)) {                                   // T328 D19
        snprintf(h, (size_t)n, "Installed %s on %s from %s; no registry lists it now. It starts as before and takes no updates. %s%s%sDEL removes %s; its folder stays.",
                 r.installed[0] ? r.installed : "?", r.medium, g_rc->loose_of(row).source, r.before[0] ? "B changes to " : "", r.before,
                 r.before[0] ? ". " : "", r.before[0] ? "both" : "it");
        return;
    }
    const RcEntry &e = g_rc->entry_of(row);
    if (r.flags & RCF_PENDING) {
        if (r.flags & RCF_INSTALLED) {
            snprintf(h, (size_t)n, "Installed on %s. The file is being read: its version and mark follow.", r.medium);
        } else {
            copy(h, n, "Its firmware's file is being read: the mark follows.");
        }
        return;
    }
    const char *reg = e.fw ? e.site : g_rc->source(e.src).name;     // T374: a firmware comes from its maker's site
    for (int i = 0; r.mark == RCM_UPDATE && i < g_nfailed; i++) {   // T328 D21: the reason of the last U
        if (!strcmp(g_failed[i].id, e.id)) {
            if (e.kind == RCK_PATCH) {                              // the version here too, as in patch_help
                snprintf(h, (size_t)n, "Not updated by U to %s: %s. RETURN or I tries again.", e.version, g_failed[i].why);
            } else {
                snprintf(h, (size_t)n, "Not updated by U: %s. RETURN or I tries again; its folder (ROMs, saves, configs) stays.", g_failed[i].why);
            }
            return;
        }
    }
    if (e.kind == RCK_PATCH) {
        patch_help(row, h, n);
        return;
    }
    if (r.mark == RCM_HOST) {
        if (r.flags & RCF_HOST_NEWER) {
            snprintf(h, (size_t)n, "Host update %s. RETURN or I downloads and checks it, then the update asks before it writes. D only downloads it.", e.version);
        } else {
            snprintf(h, (size_t)n, "The host of %s, %s: not newer than the host that runs. D downloads it.", reg, e.version);
        }
    } else if (r.mark == RCM_SKIPPED) {                            // T412 D3
        const int l = snprintf(h, (size_t)n, "Installed %s on %s. You went back from %s, so U leaves ", r.installed, r.medium, r.skipped);
        char *q = h + (l < n ? l : n - 1);
        const size_t room = (size_t)(h + n - q);
        if (strcmp(e.version, r.skipped)) {                        // the registry went back as well
            snprintf(q, room, "%s out. RETURN or I installs it%s%s.", e.version, r.before[0] ? ", B changes to " : "", r.before);
        } else {
            snprintf(q, room, strcmp(e.version, r.before) ? "it out. RETURN or I installs it again." : "it out. RETURN, I or B installs it again.");
        }
    } else if (r.before[0] && (r.mark == RCM_UPDATE || r.mark == RCM_INSTALLED)) {   // T412 D5: shorter, so the end of the line is there
        if (r.mark == RCM_UPDATE) {
            snprintf(h, (size_t)n, "Installed %s on %s; %s has %s. RETURN or I updates it, B changes to %s, the version before%s; its folder stays.", r.installed, r.medium, reg, e.version, r.before,
                     strcmp(r.before, r.skipped) ? "" : " (skipped)");
        } else {
            snprintf(h, (size_t)n, "Installed %s on %s from %s. B changes to %s, the version before. DEL removes both; its folder stays.", r.installed[0] ? r.installed : e.version, r.medium, reg, r.before);
        }
    } else if (r.mark == RCM_UPDATE) {
        snprintf(h, (size_t)n, "Installed %s on %s; %s has %s. RETURN or I updates it; its folder (ROMs, saves, configs) stays.", r.installed, r.medium, reg, e.version);
    } else if (r.mark == RCM_INSTALLED) {
        snprintf(h, (size_t)n, "Installed %s on %s from %s. DEL removes it; its folder (ROMs, saves, configs) stays.", r.installed[0] ? r.installed : e.version, r.medium, reg);
    } else if (r.mark == RCM_NOSOURCE) {
        snprintf(h, (size_t)n, e.fw ? "On %s without a source. RETURN or I binds it to %s and makes it anew from version %s." : "On %s without a source. RETURN or I binds it to %s: the .cor is replaced by %s, its folder stays.", r.medium, reg, e.version);
        if (r.before[0]) {                                         // T412 D5
            const size_t l = strlen(h);
            snprintf(h + l, l < (size_t)n ? (size_t)n - l : 0, " B changes to %s.", r.before);
        }
    } else if (r.flags & RCF_OTHER_SOURCE) {
        snprintf(h, (size_t)n, "Installed on %s from another registry: %s does not replace it.", r.medium, reg);
    } else if (e.fw) {
        snprintf(h, (size_t)n, "The official firmware from %s. RETURN or I downloads it, makes a .cor of it and adds it to the boot menu; D leaves the boot menu as it is.", e.site);
    } else {
        snprintf(h, (size_t)n, "%s%s. RETURN or I installs it and adds it to the boot menu; D only downloads it to the core folder.", r.mark == RCM_TEST ? "A test entry from " : "From ", reg);
    }
}

}  // namespace

void hc_dl_init(const HcDlEnv *e)
{
    if (e) {
        g_e = *e;
    }
    hc_dl_leave();                                                // a new start holds no client and no question of the last one
    spare_drop();
    g_sel = g_first = 0;
    g_read_start = false;                                         // D10: the first F5 of this start reads
}

void hc_dl_geometry(int rows)
{
    g_rows = rows < 1 ? 1 : rows > HC_DL_ROWS ? HC_DL_ROWS : rows;
    clamp();
}

void hc_dl_enter(void)
{
    if (g_rd) {                                                   // F5 again while its read runs: it goes on
        g_close_after = false;
        return;
    }
    load(false);
}

bool hc_dl_poll(void)
{
    if (!g_rd) {
        return false;
    }
    if (g_w.over) {
        __sync_synchronize();
        read_end();
        return true;
    }
    const uint32_t t = now();
    if (g_w.seq != g_wseen && t - g_wdrawn >= 150) {              // as a download's bar: at most every 150 ms
        g_wseen = g_w.seq;
        g_wdrawn = t;
        return true;
    }
    return false;
}

bool hc_dl_link(void)
{
    if (!g_rc || g_state != HDL_LIST || g_rd || g_busy || g_ask != HDQ_NONE) {
        return false;                                             // only on a settled list: not while a read, a download or a question is under way
    }
    if (g_defer_read && !g_rc->pending()) {                       // T407 E8: every file is known: now the registries
        g_defer_read = false;
        read_start();
        return true;
    }
    const Cursor cur = cursor_take();
    const int s = g_rc->link_step();
    if (s != RCLK_LINKED && s != RCLK_ROW) {
        return false;
    }
    cursor_put(cur);
    return true;
}

void hc_dl_leave(void)
{
    g_ask = HDQ_NONE;
    g_note[0] = 0;
    g_nfailed = 0;
    g_defer_read = false;
    if (g_rd) {                                                   // the read's task still runs in the client: it stops, and the client goes when it has ended
        g_w.cancel = true;
        g_stop = true;
        g_close_after = true;
        return;
    }
    g_state = HDL_CLOSED;
    client_park();
}

int hc_dl_state(void) { return g_state; }
bool hc_dl_busy(void) { return g_busy; }
bool hc_dl_reading(void) { return g_rd; }

int hc_dl_ctx(void)
{
    if (g_busy || g_rd) {
        return HCX_DL_BUSY;
    }
    if (g_ask == HDQ_HOME) {
        return HCX_DL_HOME;
    }
    if (g_ask) {
        return HCX_DL_ASK;
    }
    if (g_state == HDL_GATE || g_state == HDL_NOCLIENT || g_state == HDL_NOINDEX) {
        return HCX_DL_GATE;
    }
    return HCX_DOWNLOAD;
}

// T328 D22, T239.4.2 D10: the box in the middle: what runs, the step it is at, the bar, the bytes; U adds "core k of n", a read of several registries
// "registry k of n"
static void overlay(HcDlView *v)
{
    v->busy = true;
    v->foot = HCF_DL_BUSY;
    v->prange = 1;
    if (g_app) {
        copy(v->ptitle, sizeof(v->ptitle), "Reading the registries");
        copy(v->pwhat, sizeof(v->pwhat), "Loading the registry app");
        v->foot = -1;                                              // nothing to cancel: the app comes from the flash drive
        return;
    }
    wsnap();
    const RcWatch &w = g_wv;
    uint32_t done = w.done, total = w.total;
    if (g_busy) {
        copy(v->ptitle, sizeof(v->ptitle), g_ptitle);
        done = g_pdone;
        total = g_ptotal;
        if (g_pn) {
            snprintf(v->pstep, sizeof(v->pstep), "%s %d of %d", things(1), g_pk, g_pn);
        }
        if (w.all) {                                               // T374: the step is named; the bar runs over all three
            const size_t k = strlen(v->pstep);
            snprintf(v->pstep + k, sizeof(v->pstep) - k, "%sstep %d of 3", k ? ", " : "", w.step == RCS_MAKE ? 3 : w.step == RCS_UNPACK ? 2 : 1);
        }
    } else {
        copy(v->ptitle, sizeof(v->ptitle), "Reading the registries");
        if (w.nsrc > 1) {                                          // T356 D4: the step and the name; the one registry of a single read is named by the line above
            snprintf(v->pstep, sizeof(v->pstep), "registry %d of %d%s%s", w.src + 1, w.nsrc, w.name[0] && w.step != RCS_INDEX ? ": " : "", w.step == RCS_INDEX ? "" : w.name);   // the index step's own line names it
        }
    }
    char a[24], b[24];
    if (g_stop) {
        copy(v->pwhat, sizeof(v->pwhat), "Stopping ...");
    } else if (g_busy && w.step == RCS_UNPACK) {
        copy(v->pwhat, sizeof(v->pwhat), "Unpacking the file for this machine");
    } else if (g_busy && w.step == RCS_MAKE) {
        copy(v->pwhat, sizeof(v->pwhat), "Making the .cor for the boot menu");
    } else if (g_busy && w.attempt > 1) {                          // T239.4.2 D13: a try after the first resumes where the file broke off
        group(a, sizeof(a), w.from);
        if (w.from) {
            snprintf(v->pwhat, sizeof(v->pwhat), "Resuming from %s bytes, try %d of %d", a, w.attempt, w.attempts);
        } else {
            snprintf(v->pwhat, sizeof(v->pwhat), "Starting again, try %d of %d", w.attempt, w.attempts);
        }
    } else if (w.step == RCS_CONNECT) {
        snprintf(v->pwhat, sizeof(v->pwhat), "Connecting to %s", w.host);
    } else if (w.step == RCS_INDEX) {
        snprintf(v->pwhat, sizeof(v->pwhat), "Reading the index of %s", w.name);
    } else if (w.step == RCS_FILE && w.host[0]) {
        snprintf(v->pwhat, sizeof(v->pwhat), "Receiving from %s", w.host);
    } else {
        copy(v->pwhat, sizeof(v->pwhat), g_busy ? "Starting the download" : "Checking the network and the clock");
    }
    // T356 D1, D5: the bytes and the bar of a download only while its file is received (the connection is made: "Receiving from <host>"); a read of the registries has none
    // (its bytes are the index files', too short for a percentage, T356 section 1 P3); a try that resumes shows its bytes in its text and its bar comes back at them
    if (!g_busy || (w.step != RCS_FILE && w.step != RCS_UNPACK && w.step != RCS_MAKE) || !w.host[0] || g_stop) {
        return;
    }
    group(a, sizeof(a), done);
    if (total) {
        v->pbar = true;
        group(b, sizeof(b), total);
        if (!w.all) {                                              // T374: over three steps the bytes of one say nothing beside the bar's percentage
            snprintf(v->pbytes, sizeof(v->pbytes), "%s of %s bytes", a, b);
        }
        const unsigned pct = (unsigned)((uint64_t)done * 100 / total);
        snprintf(v->ppct, sizeof(v->ppct), "%u %s", pct > 100 ? 100 : pct, "%");   // the firmware's printf has no %% (it prints both)
        v->pval = (int)(done / 1024);
        v->prange = (int)(total / 1024) ? (int)(total / 1024) : 1;
    } else if (done) {
        snprintf(v->pbytes, sizeof(v->pbytes), "%s bytes", a);
    }
}

static const char *previous_refused(int row);

void hc_dl_view(HcDlView *v)
{
    memset(v, 0, sizeof(*v));
    v->state = g_state;
    v->foot = -1;
    const char *glab[4] = { "Network", "Clock", "TLS", "Random generator" };
    for (int i = 0; i < 4; i++) {
        copy(v->gate_lab[i], sizeof(v->gate_lab[i]), glab[i]);
    }
    switch (g_state) {
    case HDL_LOADING:
        copy(v->sub, sizeof(v->sub), "Reading the registries ...");
        if (g_rd || g_app) {
            overlay(v);
        }
        return;
    case HDL_NOCLIENT:
    case HDL_NOINDEX:
        copy(v->sub, sizeof(v->sub), "Registry not read");
        copy(v->why, sizeof(v->why), g_why);
        v->foot = HCF_DL_GATE;
        return;
    case HDL_GATE: {
        copy(v->sub, sizeof(v->sub), "Registry not read");
        const bool ok[4] = { g_gate.network, g_gate.clock, g_gate.tls, g_gate.random };
        const char *yes[4] = { "connected", "set", "ready", "ok" };
        const char *no[4] = { "no network", "not set", "the root certificates did not load",
                              g_gate.random_fault == HTTPS_RANDOM_ABSENT ? "not in this gateware" : g_gate.random_fault == HTTPS_RANDOM_START ? "did not start" :
                                                                           "failed its health test" };   // review D6
        for (int i = 0; i < 4; i++) {
            copy(v->gate_val[i], sizeof(v->gate_val[i]), ok[i] ? yes[i] : no[i]);
            v->gate_tone[i] = ok[i] ? HCT_OK : HCT_BAD;            // T328 D20: the failing one in the error colour
        }
        snprintf(v->why, sizeof(v->why), "Nothing can be downloaded. %s", g_gate.why[0] ? g_gate.why : "Press RETURN to try again.");
        v->foot = HCF_DL_GATE;
        return;
    }
    case HDL_LIST:
        break;
    default:
        return;
    }
    clamp();
    v->n = g_rc->count();
    v->first = g_first;
    v->rows = g_rows;
    v->sel = g_sel;
    int ok = 0, last = 0;
    for (int i = 0; i < g_rc->source_count(); i++) {
        if (g_rc->source(i).ok) {
            ok++;
            last = i;
        }
    }
    int ne = 0;                                                    // the rows of the indexes; a core no index lists is no entry (T328 D19)
    for (int i = 0; i < v->n; i++) {
        ne += g_rc->has_entry(i) ? 1 : 0;
    }
    if (ok == 1) {
        snprintf(v->sub, sizeof(v->sub), "%d entr%s from %s", ne, ne == 1 ? "y" : "ies", g_rc->source(last).name);
        if (v->n > ne) {                                           // UX review 0.3.5: the position counts these rows too (installed cores no registry lists)
            const size_t k = strlen(v->sub);
            snprintf(v->sub + k, sizeof(v->sub) - k, ", %d more on the media", v->n - ne);
        }
    } else {
        snprintf(v->sub, sizeof(v->sub), "%d entr%s from %d registries", ne, ne == 1 ? "y" : "ies", ok);
    }
    char when[32] = "";
    const int pend = g_rc->pending();
    if (pend && now() - g_steps_at >= 500) {                       // T407 E8: a bar with the count
        v->prog_n = g_rc->pending_total();
        v->prog_k = v->prog_n - pend + 1;
        const size_t k = strlen(v->sub);
        snprintf(v->sub + k, sizeof(v->sub) - k, ", reading core %d of %d", v->prog_k, v->prog_n);
    } else if (g_rd) {
        const size_t k = strlen(v->sub);
        snprintf(v->sub + k, sizeof(v->sub) - k, ", reading the registries ...");
    } else if (g_e.when && g_rc->read_time()) {                            // D10: when the list was read (the kept one too)
        g_e.when(g_e.ctx, g_rc->read_time(), when, sizeof(when));
    }
    if (when[0]) {
        const size_t k = strlen(v->sub);
        snprintf(v->sub + k, sizeof(v->sub) - k, ", read %s", when);
    }
    if (!v->n) {
        copy(v->empty, sizeof(v->empty), g_rc->show_test() ? "The registries list no core for this board."
                                                            : "The registries list no core for this board. F8, tab 4: Show test entries lists the test entries too.");
    }
    for (int k = 0; k < g_rows && g_first + k < v->n; k++) {
        const int i = g_first + k;
        const RcRow &r = g_rc->row(i);
        HcDlRow &o = v->row[k];
        if (g_rc->has_entry(i)) {
            const RcEntry &e = g_rc->entry_of(i);
            copy(o.name, sizeof(o.name), e.name);
            copy(o.ver, sizeof(o.ver), rc_row_version(r, e.version));
            o.host = e.kind == RCK_HOST;
            // Alex 2026-12-18 ("1: '-', origin unknown"): the cell of a row marked no source is where the installed core came from, the registry its .source
            // record names, "-" when it has no record; every other row shows the registry that offers it (the two rows of an id installed from another source differ by it)
            if (!o.host && r.mark == RCM_NOSOURCE) {
                copy(o.reg, sizeof(o.reg), r.origin[0] ? r.origin : "-");
            } else {
                copy(o.reg, sizeof(o.reg), e.fw ? e.site : g_rc->source(e.src).name);
            }
        } else {                                                   // T328 D19: the .cor's name and version, the registry its record names
            const RcLoose &l = g_rc->loose_of(i);
            copy(o.name, sizeof(o.name), l.name);
            copy(o.ver, sizeof(o.ver), r.installed);
            copy(o.reg, sizeof(o.reg), l.source);
        }
        const bool pending = (r.flags & RCF_PENDING) != 0;         // T407 E5
        if (pending) {
            o.ver[0] = 0;
        }
        copy(o.mark, sizeof(o.mark), pending ? "..." : mark_text(r.mark));
        o.mark_tone = (uint8_t)(pending ? HCT_MUTED : mark_tone(r.mark));
    }
    if (v->n > g_rows) {
        snprintf(v->pos, sizeof(v->pos), "%d-%d of %d", g_first + 1, g_first + g_rows > v->n ? v->n : g_first + g_rows, v->n);
    }
    if (g_busy) {                                                  // T328 D22, D10: the overlay of the download or the read
        overlay(v);
        return;
    }
    if (g_rd) {                                                    // T407: a read behind a list that is shown: no overlay; <- stops it
        help_of(g_sel, v->help, sizeof(v->help));
        copy(v->note, sizeof(v->note), g_note);
        v->note_tone = g_note_tone;
        v->foot = HCF_DL_BUSY;
        return;
    }
    help_of(g_sel, v->help, sizeof(v->help));                     // the help of the selected row (not while a download runs: its bar says what happens)
    if (g_ask == HDQ_REMOVE && g_ask_row < v->n) {
        const RcRow &r = g_rc->row(g_ask_row);
        char ver[72];
        before_text(g_ask_row, ver, sizeof(ver));
        snprintf(v->note, sizeof(v->note), "Remove %s%s from %s? RETURN = yes, <- = no", name_of(g_ask_row), ver, r.medium);
        v->note_tone = HCT_WARN;
        v->foot = HCF_DL_ASK;
        return;
    }
    if (g_ask == HDQ_PREVIOUS && g_ask_row < v->n) {
        char q[140];
        previous_text(g_ask_row, q, sizeof(q));
        snprintf(v->note, sizeof(v->note), "%s RETURN = yes, <- = no", q);
        v->note_tone = HCT_WARN;
        v->foot = HCF_DL_ASK;
        return;
    }
    if (g_ask == HDQ_ALL) {
        const int n = g_rc->update_count();
        snprintf(v->note, sizeof(v->note), "Update %d %s? RETURN = yes, <- = no", n, things(n));
        v->note_tone = HCT_WARN;
        v->foot = HCF_DL_ASK;
        return;
    }
    if (g_ask == HDQ_HOME) {
        snprintf(v->note, sizeof(v->note), "No core yet: put the cores on %s? RETURN = yes, <- = no", g_home[g_home_i]);
        v->note_tone = HCT_WARN;
        v->foot = HCF_DL_HOME;
        return;
    }
    copy(v->note, sizeof(v->note), g_note);
    v->note_tone = g_note_tone;
    const bool before = v->n > 0 && !previous_refused(v->sel);     // T412 D5: it names B only while the selected row has a version before
    v->foot = g_rc->update_count() ? (before ? HCF_DL_BEFORE : HCF_DOWNLOAD) : before ? HCF_DL_NOU_BEFORE : HCF_DL_NOU;   // T328 D21: and U only while a row is marked update
}

// T209 D4, T328 D15: a list longer than its window names its paging keys as the foot's last words, as the File Browser's and the boot menu's do
const char *hc_dl_foot(const HcDlView *v)
{
    if (v->foot < 0) {
        return "";
    }
    const char *base = hc_foot(v->foot);
    if ((v->foot != HCF_DOWNLOAD && v->foot != HCF_DL_NOU && v->foot != HCF_DL_BEFORE && v->foot != HCF_DL_NOU_BEFORE) || v->n <= v->rows) {
        return base;
    }
    static char buf[320];
    return hc_foot_page(buf, sizeof(buf), base, HCX_DOWNLOAD);
}

static void remove_row(int row)                                     // DEL after its question
{
    char name[RC_NAME_MAX];
    const bool patch = g_rc->has_entry(row) && g_rc->entry_of(row).kind == RCK_PATCH;
    copy(name, sizeof(name), name_of(row));                        // the rows are made again by the remove
    RcOutcome o;
    memset(&o, 0, sizeof(o));
    g_cancelled = false;                                           // a cancel of an earlier download is not this remove's reason (review C7)
    const RcResult r = g_rc->remove(row, &o);
    g_act_ok = r == RCR_OK;
    steps_begin();
    menu_changed();
    clamp();
    if (r != RCR_OK) {
        fail_note(name, r, o);
        return;
    }
    char m[200];
    snprintf(m, sizeof(m), patch ? "%s removed; its firmware starts plain" : "%s removed; its folder stays", name);
    note(m, HCT_OK);
}

// T412 D3: why B does nothing on this row; null: it asks
static const char *previous_refused(int row)
{
    if (row >= g_rc->count() || !(g_rc->row(row).flags & (RCF_INSTALLED | RCF_PENDING))) {
        return "That one is not installed.";
    }
    const RcRow &r = g_rc->row(row);
    return r.flags & RCF_PENDING ? STILL_READING : r.flags & RCF_OTHER_SOURCE ? "Installed from another registry." : r.before[0] ? 0 : "There is no version before.";
}

static void previous_row(int row)                                   // B after its question
{
    char name[RC_NAME_MAX], to[RC_VER_MAX];
    copy(name, sizeof(name), name_of(row));                        // the rows are made again
    copy(to, sizeof(to), g_rc->row(row).before);
    RcOutcome o;
    memset(&o, 0, sizeof(o));
    g_cancelled = false;
    const RcResult r = g_rc->previous(row, &o);
    g_act_ok = r == RCR_OK;
    steps_begin();
    menu_changed();
    clamp();
    if (r != RCR_OK) {
        fail_note(name, r, o);
        return;
    }
    char m[200];
    snprintf(m, sizeof(m), "%s is %s now", name, to);
    note(m, HCT_OK);
}

static bool removable(int row)                                      // T328 D16: only an installed core of this source
{
    return row < g_rc->count() && (g_rc->row(row).flags & (RCF_INSTALLED | RCF_PENDING)) == RCF_INSTALLED && (!g_rc->has_entry(row) || g_rc->entry_of(row).kind != RCK_HOST);
}

// T389: a key of the list calls its operation with the row's id
static void row_op(const char *op, int row)
{
    char id[RC_ID_MAX + 8];
    if (web_rid_of(row, id, sizeof(id))) {
        hostops_board(op, 0, 0, id);
    }
}

void hc_dl_key(int a)
{
    const int ctx = hc_dl_ctx();
    if (ctx == HCX_DL_BUSY) {
        if (g_rd && a == HCA_BACK) {                               // D10: the read stops at its next read or write; the kept list stays
            g_w.cancel = true;
            g_stop = true;
        } else if (g_rd && g_state == HDL_LIST && (a == HCA_CURSOR_UP || a == HCA_CURSOR_DOWN)) {
            g_sel += a == HCA_CURSOR_UP ? -1 : 1;
            clamp();
            g_note[0] = 0;
        }
        return;
    }
    if (ctx == HCX_DL_GATE) {
        if (a == HCA_DL_RETRY) {
            hostops_board("cores.read");
        }
        return;
    }
    if (ctx == HCX_DL_HOME) {
        if (a == HCA_DL_HOME_PREV || a == HCA_DL_HOME_NEXT) {
            g_home_i = (g_home_i + (a == HCA_DL_HOME_NEXT ? 1 : g_nhome - 1)) % g_nhome;
            return;
        }
        g_ask = HDQ_NONE;
        if (a != HCA_DL_YES) {
            note("Not done. Nothing was changed.", HCT_MUTED);
            return;
        }
        g_rc->set_home(g_home[g_home_i]);                          // T239.4.2 S16: asked once; the answer holds for this session
        row_op(g_home_act == 2 || g_home_act == 4 ? "cores.download" : "cores.install", g_ask_row);
        return;
    }
    if (ctx == HCX_DL_ASK) {
        const int q = g_ask;
        g_ask = HDQ_NONE;
        if (a != HCA_DL_YES) {
            note("Not done. Nothing was changed.", HCT_MUTED);
            return;
        }
        if (q == HDQ_ALL) {
            hostops_board("cores.update_all");
        } else if (q == HDQ_REMOVE) {
            row_op("cores.remove", g_ask_row);
        } else if (q == HDQ_PREVIOUS) {
            row_op("cores.previous", g_ask_row);
        }
        return;
    }
    if (g_state != HDL_LIST || !g_rc) {
        return;
    }
    switch (a) {
    case HCA_CURSOR_UP:
    case HCA_CURSOR_DOWN:
        g_sel += a == HCA_CURSOR_UP ? -1 : 1;
        clamp();
        g_note[0] = 0;                                             // the note of the last action belongs to that row
        break;
    case HCA_LIST_PAGE_DOWN:
    case HCA_LIST_PAGE_UP:                                         // + / - and PGDN / PGUP: a page, as every host list (T296)
    case HCA_LIST_JUMP_DOWN:                                       // T348 D1: SHIFT with + / -
    case HCA_LIST_JUMP_UP:
        hc_list_pages(&g_sel, &g_first, g_rc->count(), g_rows, a);
        clamp();
        g_note[0] = 0;
        break;
    case HCA_DL_INSTALL:
    case HCA_DL_KEY_INSTALL:                                       // T328 D15: RETURN and I do the same
        g_note[0] = 0;
        row_op("cores.install", g_sel);
        break;
    case HCA_DL_DOWNLOAD:
        g_note[0] = 0;
        row_op("cores.download", g_sel);
        break;
    case HCA_DL_REMOVE:                                            // T328 D16: after a question
        if (g_sel < g_rc->count() && (g_rc->row(g_sel).flags & RCF_PENDING)) {
            note(STILL_READING, HCT_WARN);
        } else if (removable(g_sel)) {
            g_ask = HDQ_REMOVE;
            g_ask_row = g_sel;
        }
        break;
    case HCA_DL_PREVIOUS: {                                        // T412 D3: after a question
        const char *no = previous_refused(g_sel);
        if (no) {
            note(no, HCT_WARN);
        } else {
            g_ask = HDQ_PREVIOUS;
            g_ask_row = g_sel;
        }
        break;
    }
    case HCA_DL_ALL:                                               // T328 D21: one question with the count
        if (g_rc->pending()) {                                     // T407: the count is not known yet
            note(STILL_READING, HCT_WARN);
        } else if (g_rc->update_count()) {
            mixed_now();
            g_ask = HDQ_ALL;
        }
        break;
    case HCA_DL_READ:                                              // T239.4.2 D10: R reads the registries anew, behind the list
        hostops_board("cores.read");
        break;
    }
}

// ---- F8 tab 4 Registries ----------------------------------------------------------------------------------------------------------------------------
namespace {
struct Src {
    char name[48];
    char url[RC_URL_MAX];
    bool official;
    bool ok;                 // its index was read at the last load of the client that filled this copy
    char why[RC_WHY];        // when not ok: what the client says went wrong ("" when nothing was read yet)
};
Src g_src[HC_REG_SRC_MAX];
int g_nsrc;
char g_rwhy[160];

// The client for one action of the tab: F5's when it is held, else opened for the action and closed after it (reg_open / reg_close stay paired)
RegClient *tab_open(bool *opened)
{
    *opened = false;
    if (g_rd) {                                                    // D10: the read task is inside the app; the UI task makes no call into it
        copy(g_rwhy, sizeof(g_rwhy), "F5 is reading the registries.");
        return 0;
    }
    if (g_rc) {
        return g_rc;
    }
    if (g_spare) {                                                 // T407: F5's parked client; it stays parked
        return g_spare;
    }
    g_rwhy[0] = 0;
    RegClient *rc = reg_open(g_rwhy, sizeof(g_rwhy));
    *opened = rc != 0;
    if (!rc && !g_rwhy[0]) {
        copy(g_rwhy, sizeof(g_rwhy), "The registry client could not be loaded.");
    }
    return rc;
}

void tab_copy(RegClient *rc)
{
    g_nsrc = 0;
    for (int i = 0; rc && i < rc->source_count() && g_nsrc < HC_REG_SRC_MAX; i++) {
        Src &s = g_src[g_nsrc++];
        copy(s.name, sizeof(s.name), rc->source(i).name);
        copy(s.url, sizeof(s.url), rc->source(i).url);
        s.official = rc->source(i).official;
        s.ok = rc->source(i).ok;
        copy(s.why, sizeof(s.why), rc->source(i).why);
    }
}
}  // namespace

bool hc_reg_read(void)
{
    bool opened;
    RegClient *rc = tab_open(&opened);
    tab_copy(rc);
    if (opened) {
        reg_close();
    }
    return rc != 0;
}

void hc_reg_refresh(void)
{
    if (!hc_reg_read()) {
        hc_ui_note(g_rwhy, HCT_WARN);                                  // without the client the tab has no source rows: the note says why (review C4)
    }
}

int hc_reg_count(void) { return g_nsrc; }
const char *hc_reg_name(int i) { return i >= 0 && i < g_nsrc ? g_src[i].name : ""; }
const char *hc_reg_url(int i) { return i >= 0 && i < g_nsrc ? g_src[i].url : ""; }
bool hc_reg_official(int i) { return i >= 0 && i < g_nsrc && g_src[i].official; }
bool hc_reg_read_ok(int i) { return i >= 0 && i < g_nsrc && g_src[i].ok; }
const char *hc_reg_read_why(int i) { return i >= 0 && i < g_nsrc ? g_src[i].why : ""; }
const char *hc_reg_why(void) { return g_rwhy; }

bool hc_reg_remove_ask(int i, char *q, int qn)
{
    if (i < 0 || i >= g_nsrc || g_src[i].official) {                 // T328 D14: the official registry has no DEL
        copy(q, qn, "");
        return false;
    }
    snprintf(q, (size_t)qn, "Remove %s? RETURN = yes, <- = no", g_src[i].name);      // T328 D19: the question names only the registry
    return true;
}

bool hc_reg_remove(int i, char *note_, int n)
{
    bool opened;
    spare_drop();                                                    // a parked client has the list of registries of its time: the file is read anew before it is written
    RegClient *rc = tab_open(&opened);
    if (!rc) {
        copy(note_, n, g_rwhy);
        return false;
    }
    const char *name = i >= 0 && i < g_nsrc ? g_src[i].name : "";
    char nm[48];
    copy(nm, sizeof(nm), name);
    int idx = -1;
    for (int k = 0; k < rc->source_count(); k++) {                     // by its address: the list of the tab is a copy
        if (i >= 0 && i < g_nsrc && !strcmp(rc->source(k).url, g_src[i].url)) {
            idx = k;
        }
    }
    const RcResult r = idx < 0 ? RCR_BAD_ROW : rc->source_remove(idx);
    tab_copy(rc);
    if (r != RCR_OK) {                                               // the reason is the app's text: taken before reg_close, after it no app answers
        snprintf(note_, (size_t)n, "%s not removed: %s", nm, rc_result_str(r));
    } else {
        snprintf(note_, (size_t)n, "%s removed; its cores stay, marked no source in F5", nm);
    }
    if (opened) {
        reg_close();
    }
    if (r == RCR_OK) {
        spare_drop();
    }
    return r == RCR_OK;
}

bool hc_reg_add(const char *typed, char *note_, int n)
{
    bool opened;
    spare_drop();                                                    // a parked client has the list of registries of its time: the file is read anew before it is written
    RegClient *rc = tab_open(&opened);
    if (!rc) {
        copy(note_, n, g_rwhy);
        return false;
    }
    const RcResult r = rc->source_add(typed);
    tab_copy(rc);
    if (r != RCR_OK) {                                               // the reason is the app's text: taken before reg_close, after it no app answers
        snprintf(note_, (size_t)n, "Not added: %s", rc_result_str(r));
    } else {
        snprintf(note_, (size_t)n, "%s added. F5 Download lists its cores.", g_nsrc ? g_src[g_nsrc - 1].name : typed);
    }
    if (opened) {
        reg_close();
    }
    if (r == RCR_OK) {
        spare_drop();
    }
    return r == RCR_OK;
}

bool hc_reg_show_test(void) { return rs_show_test(); }

bool hc_reg_show_test_toggle(char *note_, int n)
{
    const bool on = !rs_show_test();
    if (!rs_show_test_set(on)) {
        char b[96];
        copy(note_, n, hc_save_failed_text(b, sizeof(b), "Show test entries: host.cfg could not be written"));
        return false;
    }
    copy(note_, n, on ? "Show test entries: On - F5 Download lists the test entries too" : "Show test entries: Off - F5 Download lists the stable entries");
    return true;
}

#ifdef HOSTUI_RENDER_TEST
// T356 S4: the overlay of a download (busy) or of a read at a state of the client's watch that the bench cannot hold still (a connection that is made, a resume): the bench
// writes the watch and the counts, the overlay is built from them as hc_dl_view builds it, and everything is put back.
void hc_dl_test_overlay(HcDlView *v, const RcWatch &w, bool busy, uint32_t done, uint32_t total)
{
    const RcWatch w0 = g_w;
    const RcWatch wv0 = g_wv;
    const bool busy0 = g_busy, app0 = g_app;
    const uint32_t d0 = g_pdone, t0 = g_ptotal;
    memcpy((void *)&g_w, &w, sizeof(w));
    g_w.seq = 0;
    g_busy = busy;
    g_app = false;
    g_pdone = done;
    g_ptotal = total;
    memset(v, 0, sizeof(*v));
    overlay(v);
    g_w = w0;
    g_wv = wv0;
    g_busy = busy0;
    g_app = app0;
    g_pdone = d0;
    g_ptotal = t0;
}
#endif

// #499: the person allowed this one host update at the question that came before its download: the update starts now, as the key that asked would have started it
void hc_dl_resume(void)
{
    const int row = g_pend_row;
    g_pend_row = -1;
    if (row >= 0 && g_rc) {
        act(row, 1);
    }
}

// ---- T360: the page's F5 --------------------------------------------------------------------------------------------------------------------------
// The page uses the same client and the same rows as the board's F5 (this file's state), on the UI task, whatever view the board shows. Not while the board is on F5 itself (the
// caller checks): one list, one reader. The client is held while the page needs it and let go by hc_dl_web_close (the page leaves F5/F1, or hostapi_pass after a quiet time).
// It never reads the registries: while they are read no remote intent is taken (owner() is "download"), which is right on F5, where the board's own keys are bound as well, and wrong
// on F1 and F7, where the page only wants the installed versions (its clicks were refused for as long as the read ran). F5 reads, in its first view of a start and with R.
bool hc_dl_web_open(void)
{
    if (g_rd || g_rc) {
        return true;
    }
    g_ask = HDQ_NONE;
    g_note[0] = 0;
    g_why[0] = 0;
    g_nfailed = 0;
    const bool resumed = client_resume();
    if (!g_rc) {
        g_rc = reg_open(g_why, sizeof(g_why));
    }
    if (!g_rc) {
        g_state = HDL_NOCLIENT;
        if (!g_why[0]) {
            copy(g_why, sizeof(g_why), "The registry client could not be loaded.");
        }
        return false;
    }
    g_rc->set_watch(&g_w);
    if (resumed || kept_list()) {
        g_state = HDL_LIST;
        clamp();
        steps_begin();
    } else {
        g_state = HDL_NOINDEX;
        copy(g_why, sizeof(g_why), "The registries were not read yet.");
    }
    return true;
}

void hc_dl_web_close(void)
{
    if (g_state != HDL_CLOSED || g_rc) {
        hc_dl_leave();
    }
}

bool hc_dl_web_open_now(void) { return g_rc != 0 || g_rd; }

static int web_find_row(const char *rid)
{
    char want[RC_ID_MAX + 8];
    if (web_rid_of(g_sel, want, sizeof(want)) && !strcmp(want, rid)) {
        return g_sel;                                              // a core that no registry lists may be on two media: the one under the cursor
    }
    for (int i = 0; g_rc && i < g_rc->count(); i++) {
        if (web_rid_of(i, want, sizeof(want)) && !strcmp(want, rid)) {
            return i;
        }
    }
    return -1;
}

// The board's keys (F5's list is up, its box shows what runs): at once, on this task
int hc_dl_act_now(const char *id, int what)
{
    const int row = web_find_row(id);
    if (row < 0) {
        return 1;
    }
    act(row, what);
    return g_act_ok ? 0 : 2;
}
void hc_dl_update_all_now(void) { update_all(); }
void hc_dl_read_now(void) { load(true); }


class InstallJob : public HcJob {
public:
    explicit InstallJob(const HcFlowEnv &en) : HcJob(en), row(g_pend_row), what(g_pend_what) { g_pend_what = 1; }

protected:
    bool run() override
    {
        HJ_BEGIN();
        state = HCJ_RUNNING;
        if (what == 3) {
            update_all();
            return finish(g_note_tone == HCT_OK);
        }
        act(row, what);
        if (g_ask == HDQ_HOME) {                                 // S16: no medium holds cores yet
            g_ask = HDQ_NONE;
            state = HCJ_ASKING;
            hp_page(&pg, HCT_WARN, "Where do the cores go?");
            hp_line(&pg, 0, HCT_INK, "There is no core on a medium yet. New ones go to the medium you choose.");
            for (k = 0; k < g_nhome; k++) {
                const size_t l = strlen(pg.hint);
                snprintf(pg.hint + l, sizeof(pg.hint) - l, "%d %s    ", k + 1, g_home[k]);
                if (k < HC_CHOICES - 1) {                        // the last place is Cancel's
                    hp_choice(&pg, g_home[k], g_home[k], '1' + k);
                }
            }
            snprintf(pg.hint + strlen(pg.hint), sizeof(pg.hint) - strlen(pg.hint), "<- cancels");
            hp_choice(&pg, "no", "Cancel", KEY_ESCAPE);
            hcf::draw(env, pg);
            do {
                HJ_WAIT_KEY(k);
                k = k == KEY_RETURN && g_nhome == 1 ? '1' : k;
            } while ((k < '1' || k >= '1' + g_nhome) && k != KEY_ESCAPE && k != KEY_BREAK && k != KEY_LEFT);
            if (k < '1' || k >= '1' + g_nhome) {
                note("Not done. Nothing was changed.", HCT_MUTED);
                return finish(false);
            }
            state = HCJ_RUNNING;
            g_rc->set_home(g_home[k - '1']);
            act(row, what);
        }
        return finish(g_act_ok);
        HJ_END();
    }

private:
    int row, what, k;
    HcPage pg;
};

HcJob *hc_dl_install_job(const HcFlowEnv &env) { return new InstallJob(env); }

static bool list_there(char *msg, int n)
{
    if (!hc_dl_web_open() || g_state != HDL_LIST) {
        copy(msg, n, g_why[0] ? g_why : "The registries were not read yet.");
        return false;
    }
    return true;
}

bool hc_dl_op_row(const char *id, char *msg, int n, int *code)
{
    *code = 2;
    if (!list_there(msg, n)) {
        return false;
    }
    const int row = web_find_row(id);
    if (row < 0) {
        *code = 1;
        copy(msg, n, "No such row. Read the list cores again.");
        return false;
    }
    g_note[0] = 0;
    g_sel = row;
    clamp();
    return true;
}

static int row_start(const char *id, int what, char *msg, int n)
{
    int code;
    if (!hc_dl_op_row(id, msg, n, &code)) {
        return code;
    }
    const int row = g_sel;
    if (!g_rc->has_entry(row)) {
        copy(msg, n, "No registry lists this core.");
        return 2;
    }
    if (g_rc->row(row).flags & RCF_PENDING) {
        copy(msg, n, STILL_READING);
        return 2;
    }
    if (what == 1 && host_refused(row)) {                          // before the question about the write lock and the job
        copy(msg, n, NOT_NEWER);
        return 2;
    }
    g_pend_row = row;
    if (what == 1 && g_rc->entry_of(row).kind == RCK_HOST && g_e.locked && g_e.locked(g_e.ctx)) {
        return 0;                                                  // its yes goes on with the install
    }
    g_pend_what = what;
    hc_ui_env().flow(hc_ui_env().ctx, HUF_INSTALL, name_of(row), 0);
    return 0;
}

int hc_dl_install_start(const char *id, char *msg, int n) { return row_start(id, 1, msg, n); }
int hc_dl_download_start(const char *id, char *msg, int n) { return row_start(id, 2, msg, n); }

int hc_dl_updates(char *msg, int n) { return list_there(msg, n) ? g_rc->update_count() : -1; }

int hc_dl_update_all_start(char *msg, int n)
{
    if (!list_there(msg, n)) {
        return 2;
    }
    if (g_rc->pending()) {
        copy(msg, n, STILL_READING);
        return 2;
    }
    mixed_now();
    g_note[0] = 0;
    g_pend_row = -1;
    g_pend_what = 3;
    hc_ui_env().flow(hc_ui_env().ctx, HUF_INSTALL, "all updates", 0);
    return 0;
}

bool hc_dl_removable(const char *id, char *name, int nn, char *msg, int n, int *code)
{
    if (!hc_dl_op_row(id, msg, n, code)) {
        return false;
    }
    copy(name, nn, name_of(g_sel));
    if (!removable(g_sel)) {
        copy(msg, n, (g_rc->row(g_sel).flags & RCF_PENDING) ? STILL_READING : "That one is not installed.");
        return false;
    }
    return true;
}

bool hc_dl_remove_run(const char *id, char *msg, int n)
{
    int code;
    if (!hc_dl_op_row(id, msg, n, &code)) {
        return false;
    }
    remove_row(g_sel);
    copy(msg, n, g_note);
    return g_act_ok;
}

void hc_dl_before_text(char *out, int n) { before_text(g_sel, out, n); }

bool hc_dl_previous_ask(const char *id, char *ask, int an, char *msg, int n, int *code)
{
    if (!hc_dl_op_row(id, msg, n, code)) {
        return false;
    }
    const char *no = previous_refused(g_sel);
    if (no) {
        copy(msg, n, no);
        return false;
    }
    previous_text(g_sel, ask, an);
    return true;
}

bool hc_dl_previous_run(const char *id, char *msg, int n)
{
    int code;
    if (!hc_dl_op_row(id, msg, n, &code)) {
        return false;
    }
    previous_row(g_sel);
    copy(msg, n, g_note);
    return g_act_ok;
}

bool hc_dl_read_start(char *msg, int n)
{
    if (!hc_dl_web_open()) {
        copy(msg, n, g_why);
        return false;
    }
    if (!g_rd) {
        load(true);
    }
    return true;
}

const char *hc_dl_note(int *tone)
{
    *tone = g_note_tone;
    return g_note;
}

bool hc_dl_asks(char *text, int n, int *nmedia)
{
    const int c = hc_dl_ctx();
    if (c != HCX_DL_ASK && c != HCX_DL_HOME) {
        return false;
    }
    *nmedia = c == HCX_DL_HOME ? g_nhome : 0;
    if (c == HCX_DL_HOME) {
        copy(text, n, "No core yet: which medium do the cores go to?");
    } else if (g_ask == HDQ_ALL) {
        snprintf(text, (size_t)n, "Update %d %s?", g_rc->update_count(), things(g_rc->update_count()));
    } else if (g_ask == HDQ_PREVIOUS) {
        previous_text(g_ask_row, text, n);
    } else {
        char ver[72];
        before_text(g_ask_row, ver, sizeof(ver));
        snprintf(text, (size_t)n, "Remove %s%s from %s?", name_of(g_ask_row), ver, g_rc->row(g_ask_row).medium);
    }
    return true;
}

const char *hc_dl_medium(int i) { return g_home[i]; }
void hc_dl_medium_pick(const char *name)
{
    for (int i = 0; i < g_nhome; i++) {
        g_home_i = strcmp(g_home[i], name) ? g_home_i : i;
    }
}

// Row i of F5 as JSON, for the page's address and for /v1/list/cores
bool hc_dl_web_put(int i, char *out, int cap, int *p)
{
    const RcRow &r = g_rc->row(i);
    char rid[RC_ID_MAX + 8];
    const bool e = g_rc->has_entry(i);
    if (e) {
        snprintf(rid, sizeof(rid), "%s@%d", g_rc->entry_of(i).id, g_rc->entry_of(i).src);
    } else {
        snprintf(rid, sizeof(rid), "%s@-", g_rc->loose_of(i).id);
    }
    const char *fail = "";
    for (int k = 0; k < g_nfailed; k++) {
        if (e && !strcmp(g_failed[k].id, g_rc->entry_of(i).id)) {
            fail = g_failed[k].why;
        }
    }
    const bool patch = e && g_rc->entry_of(i).kind == RCK_PATCH;
    char needs[160] = "";
    if (patch) {
        patch_needs(i, needs, sizeof(needs));
    }
    return json_put(out, cap, p, "{\"id\":") && json_put_string(out, cap, p, rid) && json_put(out, cap, p, ",\"name\":") &&
         json_put_string(out, cap, p, name_of(i)) && json_put(out, cap, p, ",\"kind\":\"%s\",\"mark\":", e && g_rc->entry_of(i).kind == RCK_HOST ? "host" : patch ? "patch" : "core") &&
         json_put_string(out, cap, p, (r.flags & RCF_PENDING) ? "..." : r.mark != RCM_HOST ? mark_text(r.mark) : (r.flags & RCF_HOST_NEWER) ? "host update" : "not newer") && json_put(out, cap, p, ",\"version\":") && json_put_string(out, cap, p, e ? g_rc->entry_of(i).version : "") &&
         json_put(out, cap, p, ",\"installed\":") && json_put_string(out, cap, p, r.installed) && json_put(out, cap, p, ",\"before\":") && json_put_string(out, cap, p, r.before) &&
         json_put(out, cap, p, ",\"skipped\":") && json_put_string(out, cap, p, r.skipped) && json_put(out, cap, p, ",\"medium\":") && json_put_string(out, cap, p, r.medium) &&
         json_put(out, cap, p, ",\"src\":%d,\"origin\":", e ? g_rc->entry_of(i).src : -1) && json_put_string(out, cap, p, e ? r.origin : g_rc->loose_of(i).source) &&
         json_put(out, cap, p, ",\"site\":") && json_put_string(out, cap, p, e ? g_rc->entry_of(i).site : "") &&
         json_put(out, cap, p, ",\"size\":%u,\"flags\":%u,\"act\":\"%s\"", e ? (unsigned)g_rc->entry_of(i).size : 0u, r.flags, e ? rc_row_act(r, g_rc->entry_of(i).kind) : "") &&
         json_put(out, cap, p, ",\"failed\":") && json_put_string(out, cap, p, fail) && (!patch || (json_put(out, cap, p, ",\"needs\":") && json_put_string(out, cap, p, needs))) && json_put(out, cap, p, "}");
}

const char *hc_dl_web_state(int *rows, const char **why)
{
    *rows = g_rc && (g_state == HDL_LIST || ((g_state == HDL_NOINDEX || g_state == HDL_GATE) && !g_rd)) && !g_busy ? g_rc->count() : 0;
    *why = g_why;
    return g_rd ? "reading" : g_state == HDL_LIST ? "list" : g_state == HDL_NOCLIENT ? "noclient" : g_state == HDL_GATE ? "gate" : g_state == HDL_NOINDEX ? "noindex" :
           g_state == HDL_LOADING ? "reading" : "closed";
}

// What the list cores says beside its rows: the state, what the read is doing, the gate and the sources, as members after the items. The length, -1 when it does not fit.
int hc_dl_web_more(char *out, int cap)
{
    int p = 0;
    int rows;
    const char *why;
    const char *st = hc_dl_web_state(&rows, &why);
    bool ok = json_put(out, cap, &p, ",\"state\":\"%s\",\"busy\":%s,\"why\":", st, g_busy ? "true" : "false") && json_put_string(out, cap, &p, g_why);
    ok = ok && json_put(out, cap, &p, ",\"note\":") && json_put_string(out, cap, &p, g_note);
    if (g_rd) {
        wsnap();
        ok = ok && json_put(out, cap, &p, ",\"read\":{\"step\":%d,\"src\":%d,\"nsrc\":%d,\"name\":", g_wv.step, g_wv.src, g_wv.nsrc) && json_put_string(out, cap, &p, g_wv.name) &&
             json_put(out, cap, &p, ",\"done\":%u,\"total\":%u}", (unsigned)g_wv.done, (unsigned)g_wv.total);
    }
    if (g_rc && g_state == HDL_LIST && g_rc->pending()) {           // T407: the board's "core k of n"
        ok = ok && json_put(out, cap, &p, ",\"cores\":{\"k\":%d,\"n\":%d}", g_rc->pending_total() - g_rc->pending() + 1, g_rc->pending_total());
    }
    if (g_state == HDL_GATE) {
        ok = ok && json_put(out, cap, &p, ",\"gate\":{\"network\":%s,\"clock\":%s,\"tls\":%s,\"random\":%s,\"why\":", g_gate.network ? "true" : "false", g_gate.clock ? "true" : "false",
                            g_gate.tls ? "true" : "false", g_gate.random ? "true" : "false") && json_put_string(out, cap, &p, g_gate.why) && json_put(out, cap, &p, "}");
    }
    if (g_rc && (g_state == HDL_LIST || g_state == HDL_NOINDEX || g_state == HDL_GATE) && !g_rd && !g_busy) {
        ok = ok && json_put(out, cap, &p, ",\"time\":%u,\"updates\":%d,\"sources\":[", (unsigned)g_rc->read_time(), g_rc->update_count());
        for (int i = 0; ok && i < g_rc->source_count(); i++) {
            const RcSource &s = g_rc->source(i);
            ok = json_put(out, cap, &p, "%s{\"name\":", i ? "," : "") && json_put_string(out, cap, &p, s.name) && json_put(out, cap, &p, ",\"ok\":%s,\"why\":", s.ok ? "true" : "false") &&
                 json_put_string(out, cap, &p, s.why) && json_put(out, cap, &p, "}");
        }
        ok = ok && json_put(out, cap, &p, "]");
    }
    return ok ? p : -1;
}

// T360 D13: the page shows the board's own F5: the row the board's cursor is on (as an id of the list above), what the board asks and what it does. The page selects a row through
// hc_dl_web_select: the same g_sel the board's keys move.
bool hc_dl_web_select(const char *rid)
{
    const int row = web_find_row(rid);
    if (row < 0 || g_state != HDL_LIST || hc_dl_ctx() != HCX_DOWNLOAD) {
        return false;
    }
    g_sel = row;
    clamp();
    g_note[0] = 0;
    hc_ui_changed();                                               // the board draws its cursor there
    return true;
}

int hc_dl_web_live(char *out, int cap)
{
    const int ctx = hc_dl_ctx();
    char rid[RC_ID_MAX + 8];
    if (!web_rid_of(g_sel, rid, sizeof(rid))) {
        rid[0] = 0;
    }
    int p = 0;
    bool ok = json_put(out, cap, &p, "{\"sel\":") && json_put_string(out, cap, &p, rid) &&
              json_put(out, cap, &p, ",\"ask\":\"%s\",\"busy\":%s,\"reading\":%s,\"note\":", ctx == HCX_DL_ASK ? "ask" : ctx == HCX_DL_HOME ? "home" : "", g_busy ? "true" : "false", g_rd ? "true" : "false");
    HcDlView v;
    hc_dl_view(&v);
    ok = ok && json_put_string(out, cap, &p, v.note) && json_put(out, cap, &p, ",\"title\":") && json_put_string(out, cap, &p, v.ptitle) && json_put(out, cap, &p, ",\"step\":") &&
         json_put_string(out, cap, &p, v.pstep) && json_put(out, cap, &p, ",\"what\":") && json_put_string(out, cap, &p, v.pwhat) && json_put(out, cap, &p, ",\"bytes\":") && json_put_string(out, cap, &p, v.pbytes) && json_put(out, cap, &p, ",\"pct\":") &&
         json_put_string(out, cap, &p, v.ppct) && json_put(out, cap, &p, "}");
    return ok ? p : -1;
}

