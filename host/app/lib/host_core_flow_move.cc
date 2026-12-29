// MultiCore's folder and settings to another place, and the settings of one stock firmware into another (host_core_flow_move.h).
#include "host_core_flow_move.h"
#include "host_core_flow_util.h"
#include "host_core_job.h"
#include "host_core.h"
#include "host_core_cfgov.h"
#include "host_core_wiz.h"
#include "fmtconfirm.h"
#include "hostfs.h"
#include "keyboard.h"
#include "listwin.h"
#include "mcmove.h"
#include <new>
#include <stdio.h>
#include <string.h>

using namespace hcf;

bool hostapi_key_local();                                               // hostdomain.h (not included: it pulls the service's headers); tests/hostapp/test_txp_host.cc stands in

static int no_volumes(SetVolume *, int) { return 0; }

void hc_move_env(McEnv *e)
{
    memset(e, 0, sizeof(*e));
    e->fs = hostfs_fo();
    e->page = hostfs_page;
    e->io = &hostfs_setio();
    e->volumes = setloc_volumes_fn() ? setloc_volumes_fn() : no_volumes;
}

namespace {

// "SD, folder /MultiCore" / "SD (no folder of its own)"; long folders keep their end
void place_text(const McPlace &p, char *out, int n)
{
    const size_t l = strlen(p.folder);
    if (!l) {
        snprintf(out, (size_t)n, "%s", p.vol);
    } else if (l <= 40) {
        snprintf(out, (size_t)n, "%s, folder %s", p.vol, p.folder);
    } else {
        snprintf(out, (size_t)n, "%s, folder ...%s", p.vol, p.folder + l - 37);
    }
}
void mb_text(uint64_t bytes, char *out, int n)
{
    const unsigned mb = (unsigned)((bytes + 1048575) / 1048576);
    if (mb < 10000) {
        snprintf(out, (size_t)n, "%u MB", mb);
    } else {
        snprintf(out, (size_t)n, "%u.%u GB", mb / 1024, mb % 1024 * 10 / 1024);
    }
}

// `text` from line `n` on, broken at a space where the panel ends at 480p (about 48 characters); the next free line
int wrap_page(HcPage *pg, int n, int tone, const char *text)
{
    const int COLS = 48;
    char l[COLS + 1];
    while (n < HC_PAGE_LINES && *text) {
        int len = (int)strlen(text), cut = len;
        if (len > COLS) {
            for (cut = COLS; cut > COLS / 2 && text[cut] != ' '; cut--) { }
            cut = text[cut] == ' ' ? cut : COLS;
        }
        memcpy(l, text, (size_t)cut);
        l[cut] = 0;
        hp_line(pg, n++, tone, l);
        text += cut;
        while (*text == ' ') {
            text++;
        }
    }
    return n;
}

// Does this RETURN answer? One from the page does at once; the board's own by the rule of fmtconfirm.h (a held key, or a second tap, must not answer what the first one opened)
bool return_counts(ReturnGuard &g, const HcFlowEnv &e) { return !hostapi_key_local() || g.counts(e.now(e.ctx)); }

// A list of the panel the WiFi page's lists use (board and web page): `result` the row, -1 cancelled
struct PickSub {
    const HcWifiEnv *e;
    const char *title, *sub, *keys;
    char row[HCW_PICK_MAX][40];
    int n, sel, result;
    void begin(const HcWifiEnv &en, const char *t, const char *s)
    {
        e = &en;
        title = t;
        sub = s;
        keys = 0;
        sel = 0;
        result = -1;
        pc = 0;
    }
    bool step(HcJob &j)
    {
        int k;
        if (pc == 0) {
            if (!e->panels(e->ctx) || !n) {
                return true;
            }
            first = 0;
            show(true);
            ret.open(e->base->now(e->base->ctx));
            pc = 1;
        }
        for (;;) {
            k = j.poll_key();
            if (k < 0) {
                hcf::sleep_ms(*e->base, 20);
                return false;
            }
            if (k == KEY_RETURN && !return_counts(ret, *e->base)) {
                continue;
            }
            const int rows = e->pick_rows(e->ctx);
            if (k == KEY_UP && sel > 0) {
                sel--;
            } else if (k == KEY_DOWN && sel + 1 < n) {
                sel++;
            } else if (listwin_key(k)) {
                listwin_page(&sel, &first, n, rows, listwin_key(k));
            } else if (k == KEY_RETURN || k == KEY_ESCAPE || k == KEY_BREAK) {
                result = k == KEY_RETURN ? sel : -1;
                e->pick_end(e->ctx);
                return true;
            }
            listwin_fix(sel, n, rows, &first);
            show(false);
        }
    }

private:
    void show(bool fresh)
    {
        const char *names[HCW_PICK_MAX];
        for (int i = 0; i < n; i++) {
            names[i] = row[i];
        }
        hc_choice_pick(&pk, title, sub, names, n, sel, first);
        if (keys) {
            pk.keys = keys;
        }
        e->draw_pick(e->ctx, pk, fresh);
    }
    HcWifiPick pk;
    int pc, first;
    ReturnGuard ret;
};

bool same_folder(const McPlace &a, const McPlace &b) { return !strcasecmp(a.vol, b.vol) && !strcasecmp(a.folder, b.folder); }

class MoveJob : public HcJob {
public:
    MoveJob(const HcFoEnv &fe, const HcWifiEnv &w, const HcMoveGate &g, const char *a) : HcJob(*fe.base), browse(false), we(w), gate(g), closed(false), pl(), nplace(0), nvol(0), last(0), shown(-1), stopped(false), running(false), ok_run(false)
    {
        kind = 13;
        snprintf(arg, sizeof(arg), "%s", a);
        hc_move_env(&me);
        me.buf = fe.buf;
        me.buf_size = fe.buf_size;
        me.tick = tick;
        me.step = step;
        me.ctx = this;
        memset(&to, 0, sizeof(to));
        memset(&from, 0, sizeof(from));
    }
    ~MoveJob()
    {
        open_gate();
        mc_plan_free(&pl);
    }
    bool browse;

protected:
    bool run() override;

private:
    static bool tick(void *ctx, const char *what, uint64_t done, uint64_t total);
    static void step(void *ctx, int phase, const char *what, int done, int total);
    void say(int tone, const char *title, const char *l0, const char *hint)
    {
        hp_page(&pg, tone, title);
        wrap(0, HCT_INK, l0);
        snprintf(pg.hint, sizeof(pg.hint), "%s", hint);
        snprintf(pg.yes, sizeof(pg.yes), "%s", "Close");
        draw(env, pg, true);
    }
    int wrap(int n, int tone, const char *text) { return wrap_page(&pg, n, tone, text); }
    // From before the plan until the restart nothing else writes: an upload would go to the old place, or be deleted with it
    bool close_gate()
    {
        static char p[MC_FOLDERS_MAX][SETLOC_PATH_MAX];
        const char *q[MC_FOLDERS_MAX];
        if (!gate.uploads_stop()) {
            snprintf(pl.err, sizeof(pl.err), "%s", "An upload from the browser is still running. Try again when it is done.");
            return false;
        }
        const int n = mc_folders(from, to, setloc_medium() == SETM_FLASH && (one || pl.what != MCW_ALL), p);
        for (int i = 0; i < n; i++) {
            q[i] = p[i];
        }
        closed = true;
        if (!gate.hold(q, n)) {
            open_gate();
            snprintf(pl.err, sizeof(pl.err), "%s", "A file in the MultiCore folder is being written now (FTP). Try again when it is done.");
            return false;
        }
        return true;
    }
    void open_gate()
    {
        if (closed) {
            closed = false;
            gate.hold(0, 0);
            gate.uploads_go();
        }
    }
    bool asked() const { return !strncmp(arg, "settings", 8); }
    void question();
    void targets();
    const HcWifiEnv &we;
    const HcMoveGate &gate;
    bool closed;
    McEnv me;
    McPlan pl;
    McPlace from, to, half, place[4], vol[8];   // half: where an unfinished copy went
    int id[5], nplace, nvol, left;
    PickSub pick;
    ReturnGuard ret;
    HcPage pg;
    RestartSub restart;
    char arg[200], sub[96];
    uint32_t last;
    int shown;
    bool stopped, running, ok_run;
    bool copied = false;                                                 // the cores were copied to another medium: that bar is the move's only one
    bool one = false, set_too = false;                                   // T383: everything into the folder; the settings of the flash with it, as the second step
    McTidy tidy;
    McPlace was;                                                         // where MultiCore lay before the move: its patches, reports and updates come along
    void outside();
    int phase = -1, base = 0, weights = 0, ntidy = 0;                    // T383 D10: one bar over the steps of a move that copies no cores
    int rline = 5;                                                       // where the restart's countdown stands on the end page
};

static const int STEP_WEIGHT[] = { 20, 50, 30 };                         // McPhase: their share of the bar

void MoveJob::step(void *ctx, int phase, const char *what, int done, int total)
{
    static const char *const text[] = { "Moving the settings ...", "Adapting the cores' settings ...", "Moving patches, reports and updates ..." };
    MoveJob &j = *(MoveJob *)ctx;
    const uint32_t t = j.env.now ? j.env.now(j.env.ctx) : 0;
    const bool first = phase != j.phase;
    if (first) {
        j.base += j.phase < 0 ? 0 : STEP_WEIGHT[j.phase];
        j.phase = phase;
    }
    if (phase == MCP_TIDY) {
        total = j.ntidy;
    }
    int pct = total > 0 ? (done < total ? done : total) * STEP_WEIGHT[phase] / total : 0;
    pct = j.weights ? (j.base + pct) * 100 / j.weights : 0;
    pct = pct > 100 ? 100 : pct;
    if (!first && pct == j.shown && t - j.last <= 250) {
        return;
    }
    j.shown = pct;
    j.last = t ? t : 1;
    hp_page(&j.pg, HCT_HOST, "MultiCore folder");
    hp_line(&j.pg, 0, HCT_INK, text[phase]);
    hp_line(&j.pg, 1, HCT_MUTED, what);
    if (!j.copied) {                                                     // after a copy, whose bar was full: the steps name themselves, no second bar from 0
        j.pg.bar = pct;
        fw_pct(j.pg.pct, sizeof(j.pg.pct), (unsigned)pct);
    }
    snprintf(j.pg.hint, sizeof(j.pg.hint), "%s", "Do not switch off");
    draw(j.env, j.pg, true);
    idle(j.env);
}

bool MoveJob::tick(void *ctx, const char *what, uint64_t done, uint64_t total)
{
    MoveJob &j = *(MoveJob *)ctx;
    char l[124], a[24], b[24];
    if (j.phase >= 0) {                                                  // a file within a step: its page stays, and nothing is stopped half way
        idle(j.env);
        return false;
    }
    j.stopped = j.stopped || abort_key(j.env);
    const int pct = total ? (int)(done * 100 / total) : -1;
    const uint32_t t = j.env.now ? j.env.now(j.env.ctx) : 0;
    if (pct != j.shown || !j.last || t - j.last > 250) {
        j.shown = pct;
        j.last = t ? t : 1;
        hp_page(&j.pg, HCT_HOST, "MultiCore folder");
        hp_line(&j.pg, 0, HCT_INK, j.ok_run ? "Deleting the old copy ..." : j.running ? "Copying and reading back ..." : "Counting the files ...");
        hp_line(&j.pg, 1, HCT_MUTED, what);
        if (total) {
            mb_text(done / 2, a, sizeof(a));
            mb_text(total / 2, b, sizeof(b));
            snprintf(l, sizeof(l), "%s of %s", a, b);
            hp_line(&j.pg, 2, HCT_MUTED, l);
            j.pg.bar = pct;
            fw_pct(j.pg.pct, sizeof(j.pg.pct), (unsigned)pct);
        }
        snprintf(j.pg.hint, sizeof(j.pg.hint), "%s", j.ok_run ? "Do not switch off" : "<- stops, nothing is changed then");
        draw(j.env, j.pg, true);
        idle(j.env);
    }
    return j.stopped && !j.ok_run;
}

// The media everything can go to: a new /MultiCore on each volume but where it is
void MoveJob::targets()
{
    SetVolume v[SETLOC_VOLS_MAX];
    const int n = me.volumes(v, SETLOC_VOLS_MAX);
    char p[SETLOC_PATH_MAX], g[20], f[24];
    nvol = 0;
    for (int i = 0; i < n && nvol < 8; i++) {
        McPlace &t = vol[nvol];
        snprintf(p, sizeof(p), "/%s%s", v[i].name, MC_FOLDER);
        if (!mc_volume(me, p, &t) || (!strcasecmp(t.vol, from.vol) && !strcasecmp(t.folder, from.folder))) {
            continue;
        }
        uint64_t room = 0;
        snprintf(p, sizeof(p), "/%s", v[i].name);
        me.fs->free_bytes(p, &room);
        setloc_size_text(v[i].mib, g, sizeof(g));
        mb_text(room, f, sizeof(f));
        snprintf(pick.row[nvol], sizeof(pick.row[0]), "%s  %s, %s free", v[i].name, g, f);
        nvol++;
    }
    snprintf(pick.row[nvol], sizeof(pick.row[0]), "%s", "Another folder (File Browser)");
    pick.n = nvol + 1;
}

// T383: the question of "Put everything into the folder": what comes from where
void MoveJob::outside()
{
    char a[80], l[124], x[24], hcfg[SETLOC_PATH_MAX + 16];
    int n = 0;
    FoStat st;
    mc_path(to, "trx/host.cfg", hcfg, sizeof(hcfg));                     // the plan so far is the cores' step: the settings' step, which would say it, is planned after the answer
    const bool later = set_too && pl.what == MCW_ALL && me.fs->stat(hcfg, &st);
    hp_page(&pg, HCT_HOST, same_folder(from, to) ? "Put everything into the folder?" : "Put everything into /MultiCore?");
    place_text(to, a, sizeof(a));
    snprintf(l, sizeof(l), "Folder: %s", a);
    n = wrap(n, HCT_INK, l);
    if (!same_folder(from, to)) {
        n = wrap(n, HCT_MUTED, "Folder cores moves into it, with ROMs and saves.");
    }
    if (set_too) {
        snprintf(l, sizeof(l), "Settings, passwords and keys move there from the flash. The %s must then stay in.", !strncasecmp(to.vol, "SD", 2) ? "card" : "stick");
        n = wrap(n, HCT_WARN, l);
    }
    if (tidy.files) {
        mb_text(tidy.bytes, x, sizeof(x));
        snprintf(l, sizeof(l), "Also %d file%s%s%s%s: patches, reports, updates%s.", tidy.files, tidy.files == 1 ? "" : "s", tidy.bytes ? " (" : "", tidy.bytes ? x : "", tidy.bytes ? ")" : "", tidy.flash ? ", programs" : "");
        n = wrap(n, HCT_MUTED, l);
    }
    if (pl.over || later) {
        n = wrap(n, HCT_WARN, "Settings already in that folder are replaced.");
    }
    n = wrap(n, HCT_MUTED, "The board restarts at the end.");
    n = wrap(n, HCT_MUTED, "Files of yours in the old folders stay there.");     // last: with every other line there the page is full
    snprintf(pg.hint, sizeof(pg.hint), "%s", "RETURN starts    <- cancels");
    snprintf(pg.yes, sizeof(pg.yes), "%s", "Start");
    draw(env, pg, true);
}

void MoveJob::question()
{
    char a[80], l[124], x[24], y[24];
    int n = 0;
    const bool all = pl.what == MCW_ALL, use = pl.what == MCW_USE;
    hp_page(&pg, HCT_HOST, use ? "Use this folder for MultiCore?" : all ? "Move MultiCore?" : pl.what == MCW_TO_FOLDER ? "Move the settings to the folder?" : "Move the settings to the flash?");
    if (all) {
        place_text(pl.from, a, sizeof(a));
        snprintf(l, sizeof(l), "From: %s", a);
        n = wrap(n, HCT_INK, l);
    }
    if (pl.what != MCW_TO_FLASH) {
        place_text(pl.to, a, sizeof(a));
        snprintf(l, sizeof(l), "%s: %s", all ? "To" : "Folder", a);
        n = wrap(n, HCT_INK, l);
    }
    if (all && !pl.rename) {
        mb_text(pl.bytes, x, sizeof(x));
        mb_text(pl.room, y, sizeof(y));
        snprintf(l, sizeof(l), "%d files, %s. Free: %s.", pl.files, x, y);
        hp_line(&pg, n++, HCT_MUTED, l);
    } else if (all) {
        hp_line(&pg, n++, HCT_MUTED, "The same medium: renamed, no file is copied.");
    }
    if (use) {
        hp_line(&pg, n++, HCT_MUTED, "No core is copied. The old folder stays.");
    }
    if (all || use) {
        hp_line(&pg, n++, HCT_MUTED, pl.settings_after ? "The settings are in that folder afterwards." : "The settings stay in the flash.");
    }
    if (pl.settings_after && !pl.settings_in_mc) {
        hp_line(&pg, n++, HCT_WARN, "Saved passwords and keys go with them.");
    }
    if (pl.over) {
        n = wrap(n, HCT_WARN, pl.what == MCW_TO_FOLDER ? "Settings already in that folder are replaced." : "Older settings are in the flash. They are replaced.");
    }
    n = wrap(n, HCT_MUTED, "The board restarts at the end.");
    snprintf(pg.hint, sizeof(pg.hint), "%s", "RETURN starts    <- cancels");
    snprintf(pg.yes, sizeof(pg.yes), "%s", "Start");
    draw(env, pg, true);
}

bool MoveJob::run()
{
    int k, i;
    char a[80];
    HJ_BEGIN();
    state = HCJ_PROBING;
    nplace = mc_places(me, place, 4);
    if (!strncmp(arg, "use:", 4)) {
        if (nplace) {
            from = place[0];
        }
        if (!mc_volume(me, arg + 4, &to)) {
            snprintf(pl.err, sizeof(pl.err), "%s", "Only a folder on the SD card or a USB stick can be used.");
            goto refused;
        }
        pl.what = MCW_USE;
        goto plan;
    }
    if (!nplace) {
        snprintf(pl.err, sizeof(pl.err), "%s", setloc_notice()[0] ? setloc_notice() : "No folder named cores was found on the SD card or a stick.");
        goto refused;
    }
    from = place[0];
    state = HCJ_ASKING;
    if (nplace > 1) {
        for (i = 0; i < nplace; i++) {
            snprintf(pick.row[i], sizeof(pick.row[0]), "%s%s", place[i].vol, place[i].folder);
        }
        pick.n = nplace;
        pick.begin(we, "Which MultiCore folder?", asked() ? "The settings move into the one you choose." : "The one you choose is moved and used.");
        HJ_SUB(pick);
        if (pick.result < 0) {
            return finish(false);
        }
        from = place[pick.result];
    }
    to = from;
    if (!strncmp(arg, "to:", 3)) {
        if (!mc_volume(me, arg + 3, &to)) {
            snprintf(pl.err, sizeof(pl.err), "%s", "Only a folder on the SD card or a USB stick can be used.");
            goto refused;
        }
        if (!to.folder[0]) {
            snprintf(to.folder, sizeof(to.folder), "%s", MC_FOLDER);        // D12: a new place is one folder
        }
        pl.what = MCW_ALL;
        goto plan;
    }
    if (asked()) {
        pl.what = MCW_TO_FOLDER;
        goto plan;
    }
    set_too = setloc_medium() == SETM_FLASH;                             // T383 D1, D7: what lies outside the folder, and the one row that brings it in
    if (mc_old_layout(me, from)) {
        snprintf(to.folder, sizeof(to.folder), "%s", MC_FOLDER);
    }
    mc_tidy(me, &from, to, false, &tidy);
    place_text(from, a, sizeof(a));
    if (set_too || tidy.files) {
        char f[24];
        snprintf(f, sizeof(f), "%d file%s", tidy.files, tidy.files == 1 ? "" : "s");
        snprintf(sub, sizeof(sub), "Now: %s. Outside it: %s%s%s.", a, set_too ? "the settings" : "", set_too && tidy.files ? ", " : "", tidy.files ? f : "");
    } else {
        snprintf(sub, sizeof(sub), "Now: %s.%s", a, same_folder(from, to) ? " Everything is in it." : "");
    }
    pick.n = 0;
    if (set_too || tidy.files || !same_folder(from, to)) {
        id[pick.n] = 0;
        snprintf(pick.row[pick.n++], sizeof(pick.row[0]), "%s", same_folder(from, to) ? "Put everything into the folder" : "Put everything into /MultiCore");
    }
    id[pick.n] = MCW_ALL;
    snprintf(pick.row[pick.n++], sizeof(pick.row[0]), "%s", "Move all to another medium or folder");
    left = mc_unfinished(me, &half);                                        // 1, -1: a copy the power (or a stick) cut
    if (left) {
        id[pick.n] = -1;
        snprintf(pick.row[pick.n++], sizeof(pick.row[0]), "%s", left > 0 ? "Remove the unfinished copy" : "Forget the unfinished copy");
        snprintf(sub, sizeof(sub), "Now: %s. Not finished: the copy to %s%s.", a, half.vol, half.folder);
    }
    pick.begin(we, "MultiCore folder", sub);
    HJ_SUB(pick);
    if (pick.result < 0) {
        return finish(false);
    }
    pl.what = id[pick.result];
    if (pl.what == -1) {
        state = HCJ_RUNNING;
        env.note(env.ctx, !mc_drop_copy(me) ? "The unfinished copy could not be removed." : left > 0 ? "The unfinished copy was removed." : "Forgotten. A folder cores.new on that medium can be deleted.", HCT_MUTED);
        return finish(true);
    }
    if (pl.what == 0) {                                                 // D14, T383 D7: up to three steps, each whole on its own: the cores' folder, the settings, the rest
        one = true;
        pl.what = !same_folder(from, to) ? MCW_ALL : set_too ? MCW_TO_FOLDER : 0;
    } else if (pl.what == MCW_ALL) {
        to = from;
        targets();
        pick.begin(we, "Move all to", "Cores, ROMs and saves go into /MultiCore there.");
        HJ_SUB(pick);
        if (pick.result < 0) {
            return finish(false);
        }
        if (pick.result == nvol) {
            browse = true;
            return finish(false);
        }
        to = vol[pick.result];
    }
plan:
    state = HCJ_PROBING;
    last = 0;
    stopped = false;
    hc_order_flush();                                                    // F7's order may still be in memory only
    was = from;
    if (!close_gate() || (pl.what && !mc_plan(me, pl.what, from, to, &pl))) {
        goto refused;
    }
    if (asked() && nplace == 1 && (!pl.over || arg[8] == '+')) {         // D19: the page before this said it all
        goto go;
    }
    state = HCJ_ASKING;
    if (one) {
        outside();
    } else {
        question();
    }
    ret.open(env.now(env.ctx));
    for (;;) {
        HJ_WAIT_KEY(k);
        if (k == KEY_RETURN) {
            if (return_counts(ret, env)) {
                break;
            }
            continue;
        }
        if (k == KEY_ESCAPE || k == KEY_BREAK || k == KEY_LEFT) {
            env.note(env.ctx, "Cancelled. Nothing was moved.", HCT_MUTED);
            return finish(false);
        }
    }
go:
    if (gate.decided && (pl.what == MCW_TO_FOLDER || pl.what == MCW_TO_FLASH || (one && set_too))) {
        gate.decided();
    }
    state = HCJ_RUNNING;
    running = true;
    last = 0;
    shown = -1;
    stopped = false;
    hp_page(&pg, HCT_HOST, "MultiCore folder");
    hp_line(&pg, 0, HCT_INK, "Starting ...");
    pg.bar = 0;
    fw_pct(pg.pct, sizeof(pg.pct), 0);
    snprintf(pg.hint, sizeof(pg.hint), "%s", "Do not switch off");
    draw(env, pg, true);
    HJ_YIELD();
    if (one || asked() || pl.what == MCW_ALL) {
        mc_tidy(me, &was, pl.what ? pl.to : to, false, &tidy);
        ntidy = tidy.files;
    }
    phase = -1;
    base = 0;
    weights = (pl.what == MCW_TO_FOLDER || pl.what == MCW_TO_FLASH || (one && set_too) || (pl.what == MCW_ALL && pl.settings_in_mc) ? STEP_WEIGHT[MCP_SETTINGS] : 0) +
              (pl.what == MCW_ALL && pl.rename ? STEP_WEIGHT[MCP_PATHS] : 0) + (ntidy ? STEP_WEIGHT[MCP_TIDY] : 0);
    copied = pl.what == MCW_ALL && !pl.rename;
    mc_places(me, place, 4);
    if (pl.what && !mc_run(me, &pl) && !pl.switched && !pl.begun) {
        flog(env, "[host] move: %s", pl.err);
        goto refused;
    }
    if (one && set_too && pl.what == MCW_ALL && !pl.err[0]) {            // the cores have their folder: now the settings into it
        if (!mc_plan(me, MCW_TO_FOLDER, to, to, &pl) || !mc_run(me, &pl)) {
            char w[sizeof(pl.err)];
            snprintf(w, sizeof(w), "%s", pl.err);
            snprintf(pl.err, sizeof(pl.err), "The settings are still in the flash: %s", w);
            pl.settings_after = false;
        }
    }
    if (!pl.what) {
        pl.to = to;
        pl.settings_after = true;
    }
    memset(&tidy, 0, sizeof(tidy));
    if ((one || asked() || pl.what == MCW_ALL) && !pl.err[0]) {                     // T383: patches, reports, updates and the registry app
        if (!mc_tidy(me, &was, pl.to, true, &tidy)) {
            flog(env, "[host] move: %s", tidy.err);
        }
        flog(env, "[host] move: %d files brought into the folder, %d kept", tidy.files, tidy.kept);
        stopped = false;
    }
    can_cancel = false;                                                  // from here on only the restart ends it: what is in memory was read at the old place
    flog(env, "[host] move: MultiCore is at /%s%s, settings %s%s%s", pl.to.vol, pl.to.folder, pl.settings_after ? "there" : "in the flash", pl.err[0] ? ": " : "", pl.err);
    if (!pl.rename && pl.what && pl.what != MCW_USE && !pl.err[0]) {
        state = HCJ_ASKING;
        pick.n = 2;
        snprintf(pick.row[0], sizeof(pick.row[0]), "%s", "Keep the old copy");
        snprintf(pick.row[1], sizeof(pick.row[0]), "%s", "Delete the old copy");
        pick.begin(we, "Moved and checked", pl.what == MCW_ALL ? "The old folder is not used any more." : pl.what == MCW_TO_FOLDER ? "Older cores still read the settings in the flash." : "The settings in the folder are not used any more.");
        pick.keys = "UP/DOWN select    RETURN choose    <- keeps it";     // the move is done: nothing is cancelled here
        HJ_SUB(pick);
        state = HCJ_RUNNING;
        if (pick.result == 1) {
            ok_run = true;
            phase = -1;
            last = 0;
            tick(this, "", 0, 0);
            mc_delete_old(me, &pl);
        }
    }
    state = HCJ_RESULT;
    hp_page(&pg, pl.err[0] || pl.kept || tidy.err[0] ? HCT_WARN : HCT_OK, "MultiCore folder");
    place_text(pl.to, a, sizeof(a));
    {
        char l[124];
        int n;
        snprintf(l, sizeof(l), "MultiCore: %s", a);
        n = wrap(0, HCT_OK, l);
        n = wrap(n, HCT_OK, pl.settings_after ? "Settings: in that folder" : "Settings: in the flash");
        if (tidy.files) {
            snprintf(l, sizeof(l), "Patches, reports, updates: %d file%s moved", tidy.files, tidy.files == 1 ? "" : "s");
            n = wrap(n, HCT_OK, l);
        }
        if (tidy.err[0]) {
            snprintf(l, sizeof(l), "Not moved: %s", tidy.err);
            n = wrap(n, HCT_WARN, l);
        }
        if (pl.err[0]) {
            n = wrap(n, HCT_WARN, pl.err);
        } else if (pl.kept) {
            snprintf(l, sizeof(l), "%d files of the old place were kept: changed since the copy, or not in the new one.", pl.kept);
            n = wrap(n, HCT_WARN, l);
        }
        rline = n + 1 < 5 ? 5 : n + 1 < HC_PAGE_LINES ? n + 1 : HC_PAGE_LINES - 1;
    }
    restart.begin(env, pg, rline, "from there", "");
    HJ_SUB(restart);
    say(HCT_WARN, "MultiCore folder", "Switch the power off and on. The settings are read again then.", "");      // no way back into the menu: a setting saved now would go to the old place
    for (;;) {
        HJ_WAIT_KEY(k);
    }
refused:
    open_gate();
    state = HCJ_RESULT;
    say(HCT_WARN, pl.what == MCW_USE ? "The folder cannot be used" : "Nothing was moved", pl.err, "RETURN back");
    for (;;) {
        HJ_WAIT_KEY(k);
        if (k == KEY_RETURN || k == KEY_ESCAPE || k == KEY_BREAK || k == KEY_LEFT) {
            return finish(false);
        }
    }
    HJ_END();
}

// T382: "Take over settings from ..." of the config overlay (host_core_cfgov.h has the list, the words and the copy)
class TakeJob : public HcJob {
public:
    TakeJob(const HcFlowEnv &e, const HcWifiEnv &w) : HcJob(e), we(w), more(false), n(0), i(0), k(0) { kind = 14; }

protected:
    bool run() override
    {
        HJ_BEGIN();
        we.pick_end(we.ctx);                                             // the overlay's panel goes; its state stays, sj_finish draws it again
        n = hc_cfgov_take_paths(fw, HCW_PICK_MAX, &more);
        hp_page(&pg, HCT_HOST, "Take over settings");
        hp_line(&pg, 0, HCT_INK, "Reading the firmware files ...");
        draw(env, pg, true);
        HJ_YIELD();
        for (i = 0; i < n && i <= HC_TAKE_MAX;) {                        // one more than the list holds: then there are more
            if (hc_cfgov_take_read(&fw[i])) {
                i++;
            } else {
                memmove(&fw[i], &fw[i + 1], (size_t)(--n - i) * sizeof(fw[0]));
            }
            HJ_YIELD();
        }
        more = more || i > HC_TAKE_MAX;
        n = i < HC_TAKE_MAX ? i : HC_TAKE_MAX;
        hc_cfgov_take_target(&to);
        if (!n) {
            hc_cfgov_say("No other stock firmware in the boot menu has settings yet.", HCT_WARN);
            return finish(false);
        }
        hc_cfgov_take_labels(fw, n);
        for (i = 0; i < n; i++) {
            snprintf(pick.row[i], sizeof(pick.row[0]), "%s", fw[i].label);
        }
        pick.n = n;
        state = HCJ_ASKING;
        snprintf(sub, sizeof(sub), "%s", "Copied once. The one you choose keeps its own.");
        if (more) {
            snprintf(sub, sizeof(sub), "Only the first %d are shown. Copied once.", n);
        }
        pick.begin(we, "Take over settings from", sub);
        HJ_SUB(pick);
        if (pick.result < 0) {
            hc_cfgov_say("Cancelled. Nothing was changed.", HCT_MUTED);
            return finish(false);
        }
        hc_cfgov_take_ask(fw[pick.result], to, &ask);
        hp_page(&pg, HCT_HOST, "Take over these settings?");
        for (i = k = 0; i < ask.n; i++) {
            k = wrap_page(&pg, k, ask.tone[i], ask.line[i]);
        }
        snprintf(pg.hint, sizeof(pg.hint), "%s", "RETURN takes them over    <- cancels");
        snprintf(pg.yes, sizeof(pg.yes), "%s", "Take over");
        draw(env, pg, true);
        ret.open(env.now(env.ctx));
        for (;;) {
            HJ_WAIT_KEY(k);
            if (k == KEY_RETURN) {
                if (return_counts(ret, env)) {
                    break;
                }
                continue;
            }
            if (k == KEY_ESCAPE || k == KEY_BREAK || k == KEY_LEFT) {
                hc_cfgov_say("Cancelled. Nothing was changed.", HCT_MUTED);
                return finish(false);
            }
        }
        state = HCJ_RUNNING;
        can_cancel = false;
        hp_page(&pg, HCT_HOST, "Take over settings");
        hp_line(&pg, 0, HCT_INK, "Copying and reading back ...");
        draw(env, pg, true);
        ok = hc_cfgov_take(fw[pick.result]);
        while (env.getch_nowait(env.ctx) >= 0) { }                       // a key pressed during the copy is no answer to its result: ESC would close the overlay with the message
        return finish(ok);
        HJ_END();
    }

private:
    const HcWifiEnv &we;
    HcTakeFw fw[HCW_PICK_MAX], to;
    HcTakeAsk ask;
    PickSub pick;
    ReturnGuard ret;
    HcPage pg;
    char sub[96];
    bool more;
    int n, i, k;
};

}  // namespace

HcJob *hc_take_job(const HcFlowEnv &env, const HcWifiEnv &we) { return new TakeJob(env, we); }
HcJob *hc_move_job(const HcFoEnv &fe, const HcWifiEnv &we, const HcMoveGate &gate, const char *arg) { return new MoveJob(fe, we, gate, arg); }
bool hc_move_wants_folder(HcJob *j) { return ((MoveJob *)j)->browse; }

bool hc_move_offer(HcMoveOffer *o)
{
    McEnv e;
    McPlace p[4], left;
    McPlan pl;
    memset(o, 0, sizeof(*o));
    if (setloc_medium() != SETM_FLASH) {
        return false;
    }
    hc_move_env(&e);
    const int n = mc_places(e, p, 4);
    if (!n || mc_unfinished(e, &left)) {                                 // a cut move is F8's
        return false;
    }
    int ok = 0;
    for (int i = 0; i < n; i++) {
        const bool can = mc_plan(e, MCW_TO_FOLDER, p[i], p[i], &pl);
        printf("[host] settings question: %s%s: %s\n", p[i].vol, p[i].folder, can ? "can take the settings" : pl.err);
        ok += can;
        o->over = can && pl.over;
        mc_plan_free(&pl);
    }
    o->several = n > 1;
    o->over = o->over && n == 1;
    o->card = !strncasecmp(p[0].vol, "SD", 2);
    if (n == 1) {
        char g[20];
        setloc_size_text(p[0].mib, g, sizeof(g));
        if (!o->card) {
            snprintf(o->where, sizeof(o->where), "USB stick (%s, %s)", p[0].vol, g);
        } else {
            snprintf(o->where, sizeof(o->where), "SD card%s%s%s", p[0].vol[2] ? " (" : "", p[0].vol[2] ? p[0].vol + 3 : "", p[0].vol[2] ? ")" : "");
        }
    }
    return ok > 0;
}

static void row_now(char *out, int n)
{
    McEnv e;
    McPlace p[4];
    hc_move_env(&e);
    const int k = mc_places(e, p, 4);
    if (!k) {
        snprintf(out, (size_t)n, "%s", setloc_mc_medium() == SETM_FLASH ? "no cores yet" : "medium missing");
        return;
    }
    char w[SETLOC_VOL_MAX + 20];
    const size_t l = strlen(p[0].folder);
    snprintf(w, sizeof(w), "%s%s%s", p[0].vol, l > 14 ? "/..." : "", l > 14 ? p[0].folder + l - 11 : p[0].folder);
    snprintf(out, (size_t)n, "%s%s%s", w, k > 1 ? " ..." : "", setloc_medium() == SETM_FLASH ? "" : " + settings");
}

void hc_move_row(char *out, int n)
{
    static char text[64];                                                // the row is drawn often, the media are asked now and then
    static uint32_t at;
    const uint32_t t = hc_now_ms();
    if (text[0] && t - at < 3000) {
        snprintf(out, (size_t)n, "%s", text);
        return;
    }
    at = t;
    row_now(text, sizeof(text));
    snprintf(out, (size_t)n, "%s", text);
}
