// The File Browser's file operations as the core runs them (host_core_flow_fileops.h). The text of every note is the old hostui.cc's, word for word.
#include "host_core_flow_fileops.h"
#include "keyboard.h"
#include "host_core_flow_util.h"
#include "host_core_job.h"
#include "hostdomain.h"
#include "mediaui.h"
#include "hostfs.h"
#include "bootcfg.h"
#include "hostown.h"
#include "host_core.h"
#include "host_core_txp.h"
#include "host_core_cfgov.h"
#include "configlist.h"
#include "coretouch.h"
#include <stdio.h>
#include <string.h>
#include <strings.h>

namespace {

struct Scope {                                  // the flow the service tells, for the span of one operation
    const HcFoEnv &e;
    bool own;
    Scope(const HcFoEnv &env, const char *kind, const char *title) : e(env), own(false)
    {
        if (e.scope_begin) {
            own = e.scope_begin(e.ctx, kind, title, true);
        }
    }
    ~Scope()
    {
        if (e.scope_end) {
            e.scope_end(e.ctx, own);
        }
    }
};

struct Pick {
    bool move;                                  // the file is moved, not copied
    char src[200];                              // the file
    char back[160];                             // the folder the browser comes back to
    int bsel;                                   // ... and the row
    FoPlan rp;                                  // a copy or move that waits for the answer "replace the file that is there?"
    bool rp_pending;
    bool reg;                                   // T271: the copy that waits is the registering of a .txp (its note says which cores offer the patch)
    bool roms, mc;                           // T373: the pick is the folder of the ROM import
};
Pick pk;

char fo_label[56];                              // the file the progress line speaks of
const HcFoEnv *fo_env;                          // the operation that runs (the progress callback has no other way to its environment)
HcPage *fo_page;                                // a copy or move that is a job: its page, the bar is drawn there

bool is_boot_cfg(const char *path) { return !strcasecmp(path, BOOTCFG_PATH); }
bool is_menu_cfg(const char *path) { return !strcasecmp(path, MENUCFG_PATH) || !strcasecmp(path, MENUNEW_PATH); }          // T347 D1: the list of the boot menu, and the copy it is written to first (a whole menu.new is the list when a cut left no menu.cfg)
void note(const HcFoEnv &e, const char *text, int tone) { e.base->note(e.base->ctx, text, tone); }
const char *base_of(const char *p) { return hcf::base_of(p); }
void join_path(char *out, int n, const char *dir, const char *name) { snprintf(out, n, "%s%s%s", dir, strcmp(dir, "/") ? "/" : "", name); }

int fo_progress(void *, int phase, uint64_t done, uint64_t total)
{
    static uint32_t last_draw, last_poll;
    if (phase == FO_PHASE_DELETE) {
        return 0;
    }
    const HcFoEnv &e = *fo_env;
    uint32_t t = e.base->now(e.base->ctx);
    char line[160];
    line[0] = 0;
    if (t - last_draw >= 150 || done == total) {
        last_draw = t;
        snprintf(line, sizeof(line), "%s %s: %d%s    <- cancels", phase == FO_PHASE_COPY ? "Copying" : "Reading back", fo_label,
                 total ? (int)(done * 100 / total) : 100, "%");   // the firmware's printf has no %% (it prints both)
    }
    const int pct = total ? (int)(done * 100 / total) : 100;
    const char *what = phase == FO_PHASE_COPY ? "copying" : "reading back";
    if (fo_page) {
        fo_page->bar = pct;
        hp_line(fo_page, 0, HCT_MUTED, what);
        hcf::draw(*e.base, *fo_page, false);
    } else {
        e.progress(e.ctx, pct, what, line[0] ? line : 0);
    }
    if (t - last_poll >= 50) {
        last_poll = t;
        int k;
        while ((k = e.base->getch_nowait(e.base->ctx)) >= 0) {       // ESC and RUN/STOP only (the left arrow is not a cancel here)
            if (k == KEY_BREAK || k == KEY_ESCAPE) {
                return 1;
            }
        }
    }
    return 0;
}

// What a refusal says; the numbers of "no room" are the plan's.
void fo_text_of(FoResult r, const FoPlan *p, char *t, int n)
{
    const char *why = hostfs_fo()->refuse_why();                              // T352: a network drive says why a copy or a delete failed (read only, server gone), once
    if (r == FO_ERR_NOROOM && p) {
        char fr[24], nd[24];
        ui_size_text(fr, sizeof(fr), p->free);
        ui_size_text(nd, sizeof(nd), p->size);
        snprintf(t, (size_t)n, "No room for %s: %s free, %s needed. Nothing was written.", base_of(p->src), fr, nd);
    } else if (r == FO_CANCELLED) {
        snprintf(t, (size_t)n, "Cancelled. The source is untouched; no half copy is left.");
    } else {
        snprintf(t, (size_t)n, "%s", why && (r == FO_ERR_WRITE || r == FO_ERR_READ || r == FO_ERR_VERIFY || r == FO_ERR_FS || r == FO_ERR_DELETE) ? why : fo_text(r));
    }
    if (fo_left_part() && r != FO_OK && r != FO_CANCELLED && (int)strlen(t) < n - 80) {       // F18: the half copy could not be removed (the server is gone): it is there, and the next copy tries again
        snprintf(t + strlen(t), (size_t)n - strlen(t), " %s stays on the drive.", base_of(fo_left_part()));
    }
}

void fo_say(const HcFoEnv &e, FoResult r, const FoPlan *p)
{
    char t[160];
    fo_text_of(r, p, t, sizeof(t));
    note(e, t, r == FO_CANCELLED ? HCT_MUTED : (r == FO_ERR_NOROOM || r == FO_ERR_SAME || r == FO_ERR_NOTDIR || r == FO_ERR_DIR_NOTEMPTY ? HCT_WARN : HCT_BAD));
}

// T271 D12: what the registering says when the copy is there: the patch by its manifest's name and version, the entries that offer it, or the firmware it needs.
// The entries' bitstreams: a .ue2 / .cfw that has no hash stored yet is read now (a few seconds), so the answer does not wait for the quiet pass.
void reg_report(const HcFoEnv &e, const char *src, const char *verb)
{
    CorSource *s = hc_fs() ? hc_fs()->open(src) : 0;
    static TxpInfo ti;
    bool ok = s && txp_probe(*s, ti) == TXP_OK;
    delete s;
    if (!ok) {
        note(e, "Registered.", HCT_OK);
        return;
    }
    hc_cfgov_forget();                                  // the registry is read again, the badges are counted again
    char names[120] = "";
    int nfit = 0;
    const BootCfg &c = hc_cfg();
    e.busy(e.ctx, "looking for the cores this patch fits...");
    for (int i = 0; i < c.n; i++) {
        if (!hc_efull(i)) {
            continue;
        }
        char sha[65];
        const char *bs = hc_ebitsha(i);
        if (!bs[0] && cfw_is_name(c.e[i].path) && hc_est(i) != ES_MISSING && hc_bitsha_now(c.e[i].path, sha)) {
            bs = sha;
        }
        if (bs[0] && txp_fits(ti, bs)) {
            size_t l = strlen(names);
            snprintf(names + l, sizeof(names) - l, "%s%s", nfit ? ", " : "", c.e[i].name);
            nfit++;
        }
    }
    char t[200];
    if (nfit) {
        snprintf(t, sizeof(t), "%s: %s %s. It is offered by: %s.", verb, ti.name, ti.version, names);
        note(e, t, HCT_OK);
    } else {
        snprintf(t, sizeof(t), "%s: %s %s. Needs %s %s.", verb, ti.name, ti.version, ti.base_product, ti.base_version);
        note(e, t, HCT_WARN);
    }
}

bool fo_run(const HcFoEnv &e, const FoPlan &plan, bool move, bool replace, HcPage *page = 0)      // page: a job's, no pick of the browser ends with it
{
    Scope flow_(e, move ? "move" : "copy", base_of(plan.src));
    const bool reg = pk.reg && !move;                     // T271: the registering of a .txp (the pick's end below drops the flag; the browser was not in a pick)
    snprintf(fo_label, sizeof(fo_label), "%s", base_of(plan.src));
    int idx[BOOT_MAX];
    int nref = move ? fo_boot_refs(hc_cfg(), plan.src, idx, BOOT_MAX) : 0;
    FoFs &fs = *hostfs_fo();
    fo_env = &e;
    fo_page = page;
    FoResult r = move ? fo_move(fs, plan, replace, e.buf, e.buf_size, fo_progress, 0) : fo_copy(fs, plan, replace, e.buf, e.buf_size, fo_progress, 0);
    fo_env = 0;
    fo_page = 0;
    core_touched(plan.dst);                               // T319 S4: a .cor copied or moved in (or replaced), and the one a move took away: the core table hears it, also after
    if (move) {                                           // a failure (a part may have been written or removed)
        core_touched(plan.src);
    }
    char dir[160];
    snprintf(dir, sizeof(dir), "%s", plan.dst);
    char *sl = strrchr(dir, '/');
    if (sl && sl != dir) {
        *sl = 0;
    }
    hcf::flog(*e.base, "[host] %s %s -> %s: %s", move ? "move" : "copy", plan.src, plan.dst, fo_text(r));
    if (!reg && !page) {
        e.pick_end(e.ctx);
    }
    if (r != FO_OK) {
        fo_say(e, r, &plan);
        return false;
    }
    if (hc_txp_under(plan.src) || hc_txp_under(plan.dst)) {
        hc_cfgov_forget();                                // T271: a file that came into or left a patches folder changes what the Config menus offer (a plain copy changes nothing there)
    }
    if (reg) {
        pk.reg = false;
        reg_report(e, plan.dst, "Registered");
        return true;
    }
    char t[160];
    if (move && nref > 0) {
        for (int k = 0; k < nref && k < BOOT_MAX; k++) {
            e.mark(e.ctx, idx[k]);
        }
        snprintf(t, sizeof(t), "Moved %s to %s. %d menu entr%s now point%s at a file that is not there.", fo_label, dir, nref, nref == 1 ? "y" : "ies",
                 nref == 1 ? "s" : "");
        note(e, t, HCT_WARN);
    } else {
        snprintf(t, sizeof(t), move ? "Moved %s to %s" : "Copied %s to %s (read back, SHA-256 equal)", fo_label, dir);
        note(e, t, HCT_OK);
    }
    return true;
}

// Why this file is not copied or moved here; null: it may be
const char *refuse_src(const char *path, bool move)
{
    return is_boot_cfg(path) ? "Flash:/boot.cfg is the boot menu itself and is not copied or moved here" :
           is_menu_cfg(path) ? "menu.cfg is the boot menu's list and is not copied or moved here" : move && hostown(path, true) ? HOSTOWN_WHY : 0;
}

struct { FoPlan plan; bool move; char reg[FO_PATH_MAX]; } next_job;             // what hc_fo_paths planned; reg: the .txp that hc_fo_register_next named instead
enum { REG_DONE, REG_COPY, REG_ASK };                    // register_plan: refused or there already (the note says it); to be copied; a patch of that file name is registered: `ask` says so
int register_plan(const HcFoEnv &e, const char *path, FoPlan *plan, char *ask, int an, bool *ok);

class FilesJob : public HcJob {
public:
    explicit FilesJob(const HcFoEnv &en) : HcJob(*en.base), e(en), plan(next_job.plan), move(next_job.move)
    {
        snprintf(reg, sizeof(reg), "%s", next_job.reg);
        next_job.reg[0] = 0;
    }

protected:
    bool run() override
    {
        HJ_BEGIN();
        if (reg[0]) {
            state = HCJ_RUNNING;
            HJ_YIELD();
            k = register_plan(e, reg, &plan, q, sizeof(q), &ok);
            if (k == REG_DONE) {
                return finish(ok);
            }
            move = false;
            plan.exists = k == REG_ASK;
        }
        if (plan.exists) {
            state = HCJ_ASKING;
            hp_page(&pg, HCT_WARN, reg[0] ? "Register a patch" : move ? "Move" : "Copy");
            if (reg[0]) {
                snprintf(pg.ask, sizeof(pg.ask), "%s Replace it?", q);
            } else {
                snprintf(pg.ask, sizeof(pg.ask), "%s is there already. Write over it?", base_of(plan.dst));
            }
            hp_line(&pg, 0, HCT_WARN, pg.ask);
            hp_line(&pg, 1, HCT_MUTED, strlen(plan.dst) < sizeof(pg.line[1]) ? plan.dst : plan.dst + strlen(plan.dst) + 1 - sizeof(pg.line[1]));
            snprintf(pg.hint, sizeof(pg.hint), "RETURN yes    <- no");
            hp_yesno(&pg, "Write over it", KEY_RETURN);
            hcf::draw(env, pg);
            do {
                HJ_WAIT_KEY(k);
            } while (k != KEY_RETURN && k != KEY_ESCAPE && k != KEY_BREAK && k != KEY_LEFT);
            if (k != KEY_RETURN) {
                note(e, "Not done. Nothing was changed.", HCT_MUTED);
                return finish(false);
            }
        }
        state = HCJ_RUNNING;
        snprintf(t, sizeof(t), "%s %s", move ? "Moving" : "Copying", base_of(plan.src));
        hp_page(&pg, HCT_HOST, t);
        snprintf(pg.hint, sizeof(pg.hint), "<- or RUN/STOP cancels");
        pk.reg = reg[0] != 0;
        ok = fo_run(e, plan, move, plan.exists, &pg);
        pk.reg = false;
        hostapi_fs_touched();                                    // F3 reads its folder again
        return finish(ok);
        HJ_END();
    }

private:
    const HcFoEnv &e;
    FoPlan plan;
    bool move;
    int k;
    char t[72], reg[FO_PATH_MAX], q[96];
    HcPage pg;
};

// The entry goes into the menu (after the checks of the firmware).
bool add_entry(const HcFoEnv &e, const char *name, const char *path, const char *hash, uint32_t size, uint32_t hdr, const char *what,
               const char *old_name)
{
    FileStat fst;
    if (!hostfs_stat(path, &fst.size, &fst.mtime)) {
        char t[96];
        snprintf(t, sizeof(t), "cannot read the directory entry of the %s", what);
        note(e, t, HCT_BAD);
        return false;
    }
    if (hc_cfg().n >= BOOT_MAX && hc_in_menu(path) < 0) {                              // T223 P4: the full menu says so, and how many entries it holds
        char t[120];
        snprintf(t, sizeof(t), "Menu full (%d/%d): remove one in F7 first.", hc_cfg().n, BOOT_MAX);
        note(e, t, HCT_BAD);
        return false;
    }
    if (!bootcfg_path_fits(path)) {                             // T358 review F4 (D16): a deep folder: refused with a word, never a path cut short
        char t[120];
        snprintf(t, sizeof(t), "cannot add: the path is longer than %d characters", BOOT_PATH_MAX);
        note(e, t, HCT_BAD);
        return false;
    }
    int ar = hc_entry_add(name, path, hash, size, fst.mtime, hdr, old_name);     // T254 D7: an entry named old_name takes name
    if (ar == HCR_REFUSED) {
        note(e, "cannot add: the name has a '|' or a line break", HCT_BAD);
        return false;
    }
    e.after_add(e.ctx, ar, path);
    char b[120];
    int m = hc_in_menu(path);                                   // T254: a refresh keeps the entry's name (T198 D17): the note names what the menu shows
    snprintf(b, sizeof(b), "%s is in the boot menu", m >= 0 ? hc_cfg().e[m].name : name);
    note(e, b, HCT_OK);
    return true;
}

}  // namespace

// ---- the target pick ----------------------------------------------------------------------------------------------------------

bool hc_fo_pick_start(const HcFoEnv &e, bool move, bool at_media, const char *sel_path, const char *bpath, int bsel)
{
    if (at_media || !sel_path) {
        note(e, move ? "Select a file to move" : "Select a file to copy", HCT_WARN);
        return false;
    }
    if (const char *why = refuse_src(sel_path, move)) {
        note(e, why, HCT_WARN);
        return false;
    }
    snprintf(pk.src, sizeof(pk.src), "%s", sel_path);
    snprintf(pk.back, sizeof(pk.back), "%s", bpath);
    pk.bsel = bsel;
    pk.move = move;
    pk.reg = false;
    pk.roms = pk.mc = false;
    return true;
}

// The board's copy and move: `src` into the folder `dir`; a file that is there already is the browser's question (RETURN replaces it).
void hc_fo_copy_to(const HcFoEnv &e, bool move, const char *src, const char *dir)
{
    FoPlan plan;
    char dst[260];
    pk.move = move;
    join_path(dst, sizeof(dst), dir, base_of(src));
    if (hostown(dst, false)) {                                  // nor does a copy or a move put another file in the place of one of the host's own
        note(e, HOSTOWN_WHY, HCT_WARN);
        return;
    }
    FoResult r = fo_plan(*hostfs_fo(), src, dir, move, &plan);
    if (r == FO_EXISTS) {
        pk.rp = plan;
        pk.rp_pending = true;
        char t[160];
        snprintf(t, sizeof(t), "%s is already in %s. RETURN replaces it, any other key cancels.", base_of(plan.src), dir);
        note(e, t, HCT_WARN);
        if (e.ask) {
            e.ask(e.ctx, t);
        }
        return;
    }
    if (r != FO_OK) {
        fo_say(e, r, &plan);
        return;
    }
    fo_run(e, plan, move, false);
}

const char *hc_fo_paths(bool move, const char *from, const char *to, char *why, int n, bool *gone)
{
    *gone = false;
    const char *w = refuse_src(from, move);
    if (w || hostown(to, false)) {
        return w ? w : HOSTOWN_WHY;
    }
    char dir[FO_PATH_MAX];
    if (strlen(to) >= sizeof(dir)) {
        return "The target's path is too long.";
    }
    snprintf(dir, sizeof(dir), "%s", to);
    char *sl = strrchr(dir, '/');
    *sl = 0;
    next_job.move = move;
    const FoResult r = fo_plan(*hostfs_fo(), from, dir, move, &next_job.plan, sl + 1);
    if (r == FO_OK || r == FO_EXISTS) {
        return 0;
    }
    *gone = r == FO_ERR_NOSRC || r == FO_ERR_NOTDIR;
    fo_text_of(r, &next_job.plan, why, n);
    return why;
}

void hc_fo_register_next(const char *path) { snprintf(next_job.reg, sizeof(next_job.reg), "%s", path); }

HcJob *hc_fo_job(const HcFoEnv &e) { return new FilesJob(e); }

void hc_fo_pick_roms_start(const char *bpath, int bsel)
{
    pk.src[0] = 0;
    snprintf(pk.back, sizeof(pk.back), "%s", bpath);
    pk.bsel = bsel;
    pk.move = pk.reg = false;
    pk.roms = true;
    pk.mc = false;
}

void hc_fo_pick_mc_start(const char *bpath, int bsel)
{
    hc_fo_pick_roms_start(bpath, bsel);
    pk.roms = false;
    pk.mc = true;
}

bool hc_fo_pick_roms(void) { return pk.roms; }
bool hc_fo_pick_mc(void) { return pk.mc; }
bool hc_fo_pick_move(void) { return pk.move; }
const char *hc_fo_pick_src(void) { return pk.src; }
const char *hc_fo_pick_back(void) { return pk.back; }
int hc_fo_pick_bsel(void) { return pk.bsel; }
bool hc_fo_replace_pending(void) { return pk.rp_pending; }
bool hc_fo_replace_is_reg(void) { return pk.rp_pending && pk.reg; }

// ---- register a .txp (T271 D12, D14) ------------------------------------------------------------------------------------------------------------------
// P on a .txp in the File Browser: the file is checked (header, manifest, the application's SHA-256), copied to the patches folder (the copy is read back), and the note says which cores
// of the boot menu offer it; none: it is registered anyway and the note names the firmware it needs. No place for it: nothing is registered. A name that is there asks Replace? Y/N.
namespace {
int register_plan(const HcFoEnv &e, const char *path, FoPlan *plan, char *ask, int an, bool *ok)
{
    *ok = false;
    if (!hc_txp_place()) {
        note(e, "Cannot register: there is no SD card and no MultiCore folder.", HCT_BAD);
        return REG_DONE;
    }
    if (strlen(base_of(path)) > HC_TXP_FILE_MAX) {
        char t[120];
        snprintf(t, sizeof(t), "Cannot register: name over %d characters. Rename it.", HC_TXP_FILE_MAX);
        note(e, t, HCT_WARN);
        return REG_DONE;
    }
    char as[HC_TXP_FILE_MAX + 4];                          // the patch is an entry's default config "@<file>": the name must pass the config name rule as such
    snprintf(as, sizeof(as), "@%s", base_of(path));
    if (!config_name_ok(as)) {
        note(e, "Cannot register: plain ASCII, no special characters. Rename it.", HCT_WARN);
        return REG_DONE;
    }
    e.busy(e.ctx, "checking the patch (SHA-256)...");
    FileSource fs(path);
    static TxpInfo ti;
    txp_result_t r = fs.ok() ? txp_probe(fs, ti) : TXP_ERR_IO;
    if (r == TXP_OK) {
        r = txp_verify_app(fs, ti);
    }
    if (r != TXP_OK) {
        char t[160];
        if (r == TXP_ERR_HASH) {
            snprintf(t, sizeof(t), "Cannot register: the patch file is damaged. Copy it again.");
        } else {
            snprintf(t, sizeof(t), "Cannot register: %s.", txp_result_str(r));
        }
        note(e, t, r == TXP_ERR_FORMAT ? HCT_WARN : HCT_BAD);
        return REG_DONE;
    }
    FoFs &ffs = *hostfs_fo();
    FoStat st;
    if (!ffs.stat(HC_TXP_DIR, &st) && !ffs.make_dir(HC_TXP_DIR)) {
        note(e, "Cannot register: the patches folder could not be made.", HCT_BAD);
        return REG_DONE;
    }
    const FoResult pr = fo_plan(ffs, path, HC_TXP_DIR, false, plan);
    if (pr == FO_ERR_SAME) {
        reg_report(e, path, "Already registered");
        *ok = true;
        return REG_DONE;
    }
    if (pr == FO_EXISTS) {
        static TxpInfo old;                                // the patch that is registered under that file name (D14: "prkl 1.2.1s2p19 is already registered. Replace? Y/N")
        CorSource *os = hc_fs() ? hc_fs()->open(plan->dst) : 0;
        const TxpInfo &w = os && txp_probe(*os, old) == TXP_OK ? old : ti;
        delete os;
        snprintf(ask, (size_t)an, "%s %s is already registered.", w.name, w.version);
        return REG_ASK;
    }
    if (pr != FO_OK) {
        fo_say(e, pr, plan);
        return REG_DONE;
    }
    return REG_COPY;
}
}  // namespace

void hc_fo_register_txp(const HcFoEnv &e, const char *path)
{
    Scope flow_(e, "register", base_of(path));
    pk.reg = false;
    FoPlan plan;
    char ask[160], t[200];
    bool ok;
    const int r = register_plan(e, path, &plan, ask, sizeof(ask), &ok);
    if (r == REG_DONE) {
        return;
    }
    pk.reg = true;
    if (r == REG_ASK) {
        pk.rp = plan;
        pk.rp_pending = true;
        pk.move = false;
        snprintf(t, sizeof(t), "%s Replace? Y/N", ask);
        note(e, t, HCT_WARN);
        if (e.ask) {
            e.ask(e.ctx, t);
        }
        return;
    }
    fo_run(e, plan, false, false);
    pk.reg = false;
}
void hc_fo_replace_drop(void) { pk.rp_pending = false; }       // the screen drops the question, then runs the answer: pk.reg (a registering) stays until that run ends
void hc_fo_replace_run(const HcFoEnv &e)
{
    fo_run(e, pk.rp, pk.move, true);
    pk.reg = false;
}

// ---- delete -------------------------------------------------------------------------------------------------------------------

int hc_fo_delete_check(const HcFoRow &row, char *path, int cap, const char **warn)
{
    *warn = 0;
    if (!row.valid || !strcmp(row.name, "..")) {
        return 1;
    }
    join_path(path, cap, row.dir, row.name);
    if (is_boot_cfg(path)) {
        *warn = "Flash:/boot.cfg is the boot menu itself and is not deleted here";
        return 2;
    }
    if (is_menu_cfg(path)) {
        *warn = "menu.cfg is the boot menu's list and is not deleted here";
        return 2;
    }
    if (hostown(path, true)) {
        *warn = HOSTOWN_WHY;
        return 2;
    }
    if (row.is_dir && hostfs_fo()->dir_entries(path) > 0) {
        *warn = "The folder is not empty: only empty folders are deleted";
        return 2;
    }
    return 0;
}

void hc_fo_delete_arm_text(const HcFoRow &row, const char *path, char *t, int cap)
{
    int idx[BOOT_MAX];
    int nref = row.is_dir ? 0 : fo_boot_refs(hc_cfg(), path, idx, BOOT_MAX);
    if (nref == 1) {
        snprintf(t, cap, "DEL again deletes %s. Menu entry %s points at this file. Any other key cancels.", row.name, hc_cfg().e[idx[0]].name);
    } else if (nref > 1) {
        snprintf(t, cap, "DEL again deletes %s. %d menu entries point at this file (%s, ...). Any other key cancels.", row.name, nref,
                 hc_cfg().e[idx[0]].name);
    } else {
        snprintf(t, cap, "DEL again deletes %s. Any other key cancels.", row.name);
    }
}

bool hc_fo_delete_run(const HcFoEnv &e, const HcFoRow &row, const char *path)
{
    int idx[BOOT_MAX];
    int nref = row.is_dir ? 0 : fo_boot_refs(hc_cfg(), path, idx, BOOT_MAX);
    char t[160];
    FoResult r = fo_delete(*hostfs_fo(), path);
    core_touched(path);                                  // T319 S4: a .cor (or a folder of them) deleted: the core table drops it
    hcf::flog(*e.base, "[host] delete %s: %s", path, fo_text(r));
    if (r != FO_OK) {
        fo_say(e, r, 0);
        return false;
    }
    for (int k = 0; k < nref && k < BOOT_MAX; k++) {
        e.mark(e.ctx, idx[k]);                           // the menu shows them as missing, as for any file that is gone
    }
    if (hc_txp_under(path)) {
        hc_cfgov_forget();                               // T271 D12: a patch is removed by deleting its file; every Config menu stops offering it
    }
    if (!row.is_dir && hc_txp_under(path) && strlen(base_of(path)) <= HC_TXP_FILE_MAX) {
        hc_txp_gone(base_of(path));
    }
    if (nref) {
        snprintf(t, sizeof(t), "Deleted %s. %d menu entr%s now show%s as missing.", row.name, nref, nref == 1 ? "y" : "ies", nref == 1 ? "s" : "");
    } else {
        snprintf(t, sizeof(t), "Deleted %s", row.name);
    }
    e.reload(e.ctx);                                     // the selection stays on the row, which now holds the neighbour
    note(e, t, nref ? HCT_WARN : HCT_OK);
    return true;
}

// ---- add and recheck ----------------------------------------------------------------------------------------------------------

void hc_fo_refuse(cor_result_t r, const CorInfo &ci, char *out, int cap, int *tone)
{
    if (r == COR_ERR_PARTIAL) {
        snprintf(out, cap, "%s", cor_result_str(r));     // T284 S3: the F1 words; the sentence says it is refused and what to do, and fits 480p
        *tone = HCT_WARN;
    } else {
        snprintf(out, cap, "refused: not a usable bundle");
        *tone = HCT_BAD;
    }
}

void hc_fo_refuse_full(cfw_result_t r, char *out, int cap, int *tone)
{
    snprintf(out, cap, "refused: %s", cfw_result_str(r));
    *tone = HCT_WARN;
}

// A firmware image goes into the menu after the same read that starts it; it has no part hashes to check (D2: the
// bitstream is compared with the flash file at every start).
static cor_progress_t g_verify_cb;
static void *g_verify_ctx;
void hc_fo_set_verify_progress(cor_progress_t cb, void *ctx)
{
    g_verify_cb = cb;
    g_verify_ctx = ctx;
}

bool hc_fo_add_full(const HcFoEnv &e, const char *path, const char *name, uint32_t size, const char *old_name)
{
    if (!cfw_is_name(path)) {
        // a large .cor: the full SHA-256 check of its parts runs here, once (T115 section 7); a start trusts the entry
        static CorInfo lci;
        FileSource ls(path);
        const char *why = "cannot read the package";
        e.busy(e.ctx, "checking the package (SHA-256)...");
        if (!ls.ok() || cor_probe(ls, lci) != COR_ERR_LARGE || !cor_large_verify(ls, lci, &why, g_verify_cb, g_verify_ctx)) {
            char t[120];
            snprintf(t, sizeof(t), "refused: %s", why);
            note(e, t, HCT_BAD);
            return false;
        }
    }
    char sha[65] = "";                                         // T271 D7: a .cfw / .ue2 stores the SHA-256 of its bitstream in the entry (a large .cor's manifest has it); a read that fails leaves it to the quiet pass
    if (cfw_is_name(path)) {
        e.busy(e.ctx, "reading the bitstream (SHA-256)...");
        if (!hc_bitsha_file(path, sha)) {
            sha[0] = 0;
        }
    }
    return add_entry(e, name, path, sha, size, 0, "firmware", old_name);
}

void hc_fo_browse_add(const HcFoEnv &e, const char *path, bool full, cfw_result_t bcw_res, const CfwInfo &bcw, cor_result_t bci_res, const CorInfo &bci)
{
    char t[160];
    int tone;
    if (full) {
        if (bcw_res != CFW_OK) {
            hc_fo_refuse_full(bcw_res, t, sizeof(t), &tone);
            note(e, t, tone);
        } else {
            // T254: the name the firmware gives itself, else the .bit header's. D7: an entry of this file that still has the .bit header's
            // name (the one A gave before T254) takes the new name; a name the person gave stays (D6)
            hc_fo_add_full(e, path, cfw_title(bcw), bcw.file_size, bcw.name);
        }
        return;
    }
    hc_fo_refuse(bci_res, bci, t, sizeof(t), &tone);              // T284: a .cor that is no large core is a partial core of 0.3.x (COR_ERR_PARTIAL) or no bundle at all
    note(e, t, tone);
}

// R in the menu: the full check of the selected entry again (what F3 does for a file), storing size, mtime and header digest anew.
// This is how an entry marked "changed" is accepted again; the file is not searched for, it is the one in the entry.
void hc_fo_recheck(const HcFoEnv &e, int sel)
{
    const BootCfg &cfg = hc_cfg();
    if (sel < 0 || sel >= cfg.n) {
        return;
    }
    char path[sizeof(cfg.e[0].path)], name[sizeof(cfg.e[0].name)], t[160];
    int tone;
    strcpy(path, cfg.e[sel].path);
    strcpy(name, cfg.e[sel].name);
    if (hc_is_full(path)) {                              // a .cfw or a large .cor (cfw_probe reads both)
        static CfwInfo cw;
        FileSource s(path);
        cfw_result_t r = s.ok() ? cfw_probe(s, cfw_host_idcode(), cw) : CFW_ERR_IO;
        if (r != CFW_OK) {
            hc_fo_refuse_full(r, t, sizeof(t), &tone);
            note(e, t, tone);
        } else {
            hc_fo_add_full(e, path, name, cw.file_size);
        }
        return;
    }
    FileSource s(path);
    CorInfo ci;
    cor_result_t r = s.ok() ? cor_probe(s, ci) : COR_ERR_IO;
    hc_fo_refuse(r, ci, t, sizeof(t), &tone);                     // T284: no row of this kind is added or checked again
    note(e, t, tone);
}

// ---- Cores and ROMs -----------------------------------------------------------------------------------------------------------

void hc_fo_cores_delete(const HcFlowEnv &e, const CmReport &rep, CmDelete *out, char *msg, int cap, int *tone)
{
    cm_delete(*hostfs_fo(), rep, out);
    char sz[24];
    ui_size_text(sz, sizeof(sz), out->bytes);
    hcf::flog(e, "[host] cores and ROMs: deleted %d, failed %d, refused %d", out->deleted, out->failed, out->refused);
    *tone = out->failed || out->refused ? HCT_WARN : HCT_OK;
    snprintf(msg, cap, "Deleted %d entries (%s)%s.", out->deleted, sz, out->failed || out->refused ? ", some could not be deleted" : "");
}
