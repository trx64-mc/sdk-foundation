// MultiCore's folder and settings to another place (host_core_flow_move.h).
#include "host_core_flow_move.h"
#include "host_core_flow_util.h"
#include "host_core_job.h"
#include "host_core.h"
#include "hostfs.h"
#include "keyboard.h"
#include "listwin.h"
#include "mcmove.h"
#include <new>
#include <stdio.h>
#include <string.h>

using namespace hcf;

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

// A list of the panel the WiFi page's lists use (board and web page): `result` the row, -1 cancelled
struct PickSub {
    const HcWifiEnv *e;
    const char *title, *sub;
    char row[HCW_PICK_MAX][40];
    int n, sel, result;
    void begin(const HcWifiEnv &en, const char *t, const char *s)
    {
        e = &en;
        title = t;
        sub = s;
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
            t0 = e->base->now(e->base->ctx);
            pc = 1;
        }
        for (;;) {
            k = j.poll_key();
            if (k < 0) {
                hcf::sleep_ms(*e->base, 20);
                return false;
            }
            if (k == KEY_RETURN && e->base->now(e->base->ctx) - t0 < 300) {     // the repeat of the key that opened the list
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
        e->draw_pick(e->ctx, pk, fresh);
    }
    HcWifiPick pk;
    int pc, first;
    uint32_t t0;
};

class MoveJob : public HcJob {
public:
    MoveJob(const HcFoEnv &fe, const HcWifiEnv &w, const HcMoveGate &g, const char *a) : HcJob(*fe.base), browse(false), we(w), gate(g), closed(false), nplace(0), nvol(0), last(0), shown(-1), stopped(false), running(false), ok_run(false)
    {
        kind = 13;
        snprintf(arg, sizeof(arg), "%s", a);
        hc_move_env(&me);
        me.buf = fe.buf;
        me.buf_size = fe.buf_size;
        me.tick = tick;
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
    void say(int tone, const char *title, const char *l0, const char *hint)
    {
        hp_page(&pg, tone, title);
        wrap(0, HCT_INK, l0);
        snprintf(pg.hint, sizeof(pg.hint), "%s", hint);
        snprintf(pg.yes, sizeof(pg.yes), "%s", "Close");
        draw(env, pg, true);
    }
    // `text` from line `n` on, broken at a space where the panel ends at 480p (about 48 characters); the next free line
    int wrap(int n, int tone, const char *text)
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
            hp_line(&pg, n++, tone, l);
            text += cut;
            while (*text == ' ') {
                text++;
            }
        }
        return n;
    }
    // From before the plan until the restart nothing else writes: an upload would go to the old place, or be deleted with it
    bool close_gate()
    {
        static char p[6][SETLOC_PATH_MAX];
        const char *q[6];
        if (!gate.uploads_stop()) {
            snprintf(pl.err, sizeof(pl.err), "%s", "An upload from the browser is still running. Try again when it is done.");
            return false;
        }
        const int n = mc_folders(from, to, setloc_medium() == SETM_FLASH && pl.what != MCW_ALL, p);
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
    void question();
    void targets();
    const HcWifiEnv &we;
    const HcMoveGate &gate;
    bool closed;
    McEnv me;
    McPlan pl;
    McPlace from, to, place[4], vol[8];
    int id[5], nplace, nvol, left;
    PickSub pick;
    HcPage pg;
    RestartSub restart;
    char arg[200], sub[96];
    uint32_t last;
    int shown;
    bool stopped, running, ok_run;
    int rline = 5;                                                       // where the restart's countdown stands on the end page
};

bool MoveJob::tick(void *ctx, const char *what, uint64_t done, uint64_t total)
{
    MoveJob &j = *(MoveJob *)ctx;
    char l[124], a[24], b[24];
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
        n = wrap(n, HCT_WARN, pl.what == MCW_TO_FOLDER ? "Settings of another board are in that folder. They are replaced." : "Older settings are in the flash. They are replaced.");
    }
    hp_line(&pg, n++, HCT_MUTED, "The board restarts at the end.");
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
        pick.begin(we, "Which MultiCore folder?", "The one you choose is moved and used.");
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
    place_text(from, a, sizeof(a));
    snprintf(sub, sizeof(sub), "Now: %s. Settings: in the %s.", a, setloc_medium() == SETM_FLASH ? "flash" : "folder");
    pick.n = 0;
    id[pick.n] = MCW_ALL;
    snprintf(pick.row[pick.n++], sizeof(pick.row[0]), "%s", "Move all to another medium or folder");
    id[pick.n] = setloc_medium() == SETM_FLASH ? MCW_TO_FOLDER : MCW_TO_FLASH;
    snprintf(pick.row[pick.n++], sizeof(pick.row[0]), "%s", setloc_medium() == SETM_FLASH ? "Move settings to the MultiCore folder" : "Move settings to the flash");
    if (mc_old_layout(me, from)) {
        id[pick.n] = 0;
        snprintf(pick.row[pick.n++], sizeof(pick.row[0]), "%s", "Put everything into /MultiCore");
    }
    left = mc_unfinished(me, &to);                                        // 1, -1: a copy the power (or a stick) cut
    if (left) {
        id[pick.n] = -1;
        snprintf(pick.row[pick.n++], sizeof(pick.row[0]), "%s", left > 0 ? "Remove the unfinished copy" : "Forget the unfinished copy");
        snprintf(sub, sizeof(sub), "Not finished: the copy to %s%s.", to.vol, to.folder);
        to = from;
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
    if (pl.what == 0) {                                                 // D14
        pl.what = MCW_ALL;
        snprintf(to.folder, sizeof(to.folder), "%s", MC_FOLDER);
    } else if (pl.what == MCW_ALL) {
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
    if (!close_gate() || !mc_plan(me, pl.what, from, to, &pl)) {
        goto refused;
    }
    state = HCJ_ASKING;
    question();
    for (;;) {
        HJ_WAIT_KEY(k);
        if (k == KEY_RETURN) {
            break;
        }
        if (k == KEY_ESCAPE || k == KEY_BREAK || k == KEY_LEFT) {
            env.note(env.ctx, "Cancelled. Nothing was moved.", HCT_MUTED);
            return finish(false);
        }
    }
    state = HCJ_RUNNING;
    running = true;
    last = 0;
    shown = -1;
    stopped = false;
    hp_page(&pg, HCT_HOST, "MultiCore folder");
    hp_line(&pg, 0, HCT_INK, "Working ...");
    draw(env, pg, true);
    HJ_YIELD();
    mc_places(me, place, 4);
    if (!mc_run(me, &pl) && !pl.switched && !pl.begun) {
        flog(env, "[host] move: %s", pl.err);
        goto refused;
    }
    can_cancel = false;                                                  // from here on only the restart ends it: what is in memory was read at the old place
    flog(env, "[host] move: MultiCore is at /%s%s, settings %s%s%s", pl.to.vol, pl.to.folder, pl.settings_after ? "there" : "in the flash", pl.err[0] ? ": " : "", pl.err);
    if (!pl.rename && pl.what != MCW_USE && !pl.err[0]) {
        state = HCJ_ASKING;
        pick.n = 2;
        snprintf(pick.row[0], sizeof(pick.row[0]), "%s", "Keep the old copy");
        snprintf(pick.row[1], sizeof(pick.row[0]), "%s", "Delete the old copy");
        pick.begin(we, "Moved and checked", pl.what == MCW_ALL ? "The old folder is not used any more." : "Cores older than SDK 0.8.0 still read them.");
        HJ_SUB(pick);
        state = HCJ_RUNNING;
        if (pick.result == 1) {
            ok_run = true;
            last = 0;
            tick(this, "", 0, 0);
            mc_delete_old(me, &pl);
        }
    }
    state = HCJ_RESULT;
    hp_page(&pg, pl.err[0] || pl.kept ? HCT_WARN : HCT_OK, "MultiCore folder");
    place_text(pl.to, a, sizeof(a));
    {
        char l[124];
        int n;
        snprintf(l, sizeof(l), "MultiCore: %s", a);
        n = wrap(0, HCT_OK, l);
        n = wrap(n, HCT_OK, pl.settings_after ? "Settings: in that folder" : "Settings: in the flash");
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

}  // namespace

HcJob *hc_move_job(const HcFoEnv &fe, const HcWifiEnv &we, const HcMoveGate &gate, const char *arg) { return new MoveJob(fe, we, gate, arg); }
bool hc_move_wants_folder(HcJob *j) { return ((MoveJob *)j)->browse; }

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
