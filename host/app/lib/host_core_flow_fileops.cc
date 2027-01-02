// The File Browser's file operations as the core runs them (host_core_flow_fileops.h). The text of every note is the old hostui.cc's, word for word.
#include "host_core_flow_fileops.h"
#include "corerepair.h"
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
#include "fobatch.h"
#include "webfile.h"
#include "returnguard.h"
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
    bool marked;                                // T393 D3: the list is the browser's marks
    char src[200];                              // the file (of a list: the first one)
    char back[160];                             // the folder the browser comes back to
    int bsel;                                   // ... and the row
    FoPlan rp;                                  // a copy or move that waits for the answer "replace the file that is there?"
    bool rp_pending;
    bool reg;                                   // T271: the copy that waits is the registering of a .txp (its note says which cores offer the patch)
    bool roms, mc;                           // T373: the pick is the folder of the ROM import
};
Pick pk;
FoNames pk_names;                               // T393 D3: the names the pick takes along, of the folder pk.back

char fo_label[56];                              // the file the progress line speaks of
const HcFoEnv *fo_env;                          // the operation that runs (the progress callback has no other way to its environment)
HcPage *fo_page;                                // a copy or move that is a job: its page, the bar is drawn there
int fo_line;                                    // ... and the line of the page that says "copying" (below "File 2 of 7" and the name)

void note(const HcFoEnv &e, const char *text, int tone) { e.base->note(e.base->ctx, text, tone); }
const char *base_of(const char *p) { return hcf::base_of(p); }
void join_path(char *out, int n, const char *dir, const char *name) { snprintf(out, n, "%s%s%s", dir, strcmp(dir, "/") ? "/" : "", name); }
void dir_of(char *out, int n, const char *path)
{
    snprintf(out, (size_t)n, "%s", path);
    char *sl = strrchr(out, '/');
    if (sl) {
        sl[sl == out ? 1 : 0] = 0;
    }
}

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
        hp_line(fo_page, fo_line, HCT_MUTED, what);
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

// The copy of a .txp into the patches folder (the registering, T271); every other copy, move and delete of the browser is the job's list (T393 D4).
bool reg_copy(const HcFoEnv &e, const FoPlan &plan, bool replace, HcPage *page = 0)
{
    Scope flow_(e, "copy", base_of(plan.src));
    snprintf(fo_label, sizeof(fo_label), "%s", base_of(plan.src));
    fo_env = &e;
    fo_page = page;
    fo_line = 0;
    const FoResult r = fo_copy(*hostfs_fo(), plan, replace, e.buf, e.buf_size, fo_progress, 0);
    fo_env = 0;
    fo_page = 0;
    core_touched(plan.dst);
    hcf::flog(*e.base, "[host] copy %s -> %s: %s", plan.src, plan.dst, fo_text(r));
    if (r != FO_OK) {
        fo_say(e, r, &plan);
        return false;
    }
    hc_cfgov_forget();                                    // T271: a file that came into a patches folder changes what the Config menus offer
    reg_report(e, plan.dst, "Registered");
    return true;
}

// T412: `path` was deleted by the person: a .cor takes its version before and its record along, any other file nothing
void cor_deleted(const HcFoEnv &e, const char *path)
{
    FoStat st;
    if (!hostfs_fo()->stat(path, &st) && !core_rests_remove(*hostfs_fo(), path)) {
        hcf::flog(*e.base, "[host] delete %s: its version before could not be deleted", path);
    }
}

struct {                                        // what the next hc_fo_job does
    int kind;                                   // FbKind
    char from[FO_PATH_MAX], to[FO_PATH_MAX], as[256];
    bool marked;                                // the list is the browser's marks: what is left out stays marked
    char reg[FO_PATH_MAX];                      // the .txp that hc_fo_register_next named instead
    char app[FO_PATH_MAX];                      // ... or the application file of hc_fo_app_next (T324 D16)
} next_job;
FoNames next_names;

void job_next(int kind, const char *from, const char *to, const char *as, const FoNames &names, bool marked)
{
    next_job.kind = kind;
    snprintf(next_job.from, sizeof(next_job.from), "%s", from);
    snprintf(next_job.to, sizeof(next_job.to), "%s", to);
    snprintf(next_job.as, sizeof(next_job.as), "%s", as);
    next_job.marked = marked;
    next_job.reg[0] = 0;
    next_job.app[0] = 0;
    next_names.set(names);
}

#define UP_BELOW_WHY "An upload goes into that folder now; wait for it."      // webfs_rename's sentence

// A list of one, or of many, looked at before anything is changed.
bool load(FoBatch &b, int kind, const char *from, const char *to, const char *as, const FoNames &names)
{
    b.begin(kind, from, to, as);
    for (int i = 0; i < names.count(); i++) {
        if (!b.add(names.at(i))) {
            return false;
        }
    }
    if (!b.scan(*hostfs_fo(), hostfs_page_all)) {       // T393: with the hidden files
        return false;
    }
    for (int i = 0; kind != FB_COPY && i < b.items(); i++) {
        char p[FO_PATH_MAX];
        b.item_path(i, p, sizeof(p));
        if (webfile_up_below(p)) {                      // T393: what the web page writes into is neither moved nor deleted
            b.refuse(i, UP_BELOW_WHY);
        }
    }
    return true;
}

// Why a list cannot be done at all: the refusal of its first name.
void check_why(FoBatch &b, char *out, int n)
{
    if (!b.items()) {
        snprintf(out, (size_t)n, "Not enough memory for this list. Nothing was changed.");
        return;
    }
    b.refusal(out, n);
}

// Why the first one was left out, as a sentence; `named`: with its name in front (a list).
void batch_why(const FoBatch &b, char *out, int n, bool named)
{
    char t[160] = "";
    FoResult r = b.first;
    if (b.first_text) {
        snprintf(t, sizeof(t), "%s", b.first_text);
    } else if (r != FO_OK) {
        fo_text_of(r, b.first_plan.src[0] ? &b.first_plan : 0, t, sizeof(t));
        named = named && !(r == FO_ERR_NOROOM && b.first_plan.src[0]) && r != FO_CANCELLED;      // "No room for x" names it already
    }
    snprintf(out, (size_t)n, "%s%s%s", named ? b.first_name : "", named ? ": " : "", t);
}

int register_plan(const HcFoEnv &e, const char *path, FoPlan *plan, char *ask, int an, bool *ok);
enum { REG_DONE, REG_COPY, REG_ASK };                    // register_plan: refused or there already (the note says it); to be copied; a patch of that file name is registered: `ask` says so

class FilesJob : public HcJob {
public:
    explicit FilesJob(const HcFoEnv &en) : HcJob(*en.base), e(en), marked(next_job.marked), kind_(next_job.kind)
    {
        snprintf(reg, sizeof(reg), "%s", next_job.reg);
        next_job.reg[0] = 0;
        snprintf(app, sizeof(app), "%s", next_job.app);
        next_job.app[0] = 0;
        snprintf(from, sizeof(from), "%s", next_job.from);
        snprintf(to, sizeof(to), "%s", next_job.to);
        snprintf(as, sizeof(as), "%s", next_job.as);
        names.set(next_names);
        memset(hit, 0, sizeof(hit));
    }

protected:
    bool run() override
    {
        HJ_BEGIN();
        if (app[0]) {                                                // T324 D16
            state = HCJ_RUNNING;
            HJ_YIELD();
            k = app_look();
            if (k == APP_DONE) {
                return finish(ok);
            }
            if (k == APP_ASK) {
                state = HCJ_ASKING;
                app_ask();
                guard.open(env.now(env.ctx));
                do {
                    HJ_WAIT_KEY(k);
                    k = answering(k, false);
                } while (k != KEY_RETURN && k != KEY_ESCAPE && k != KEY_BREAK && k != KEY_LEFT);
                if (k != KEY_RETURN) {
                    note(e, "Not done. Nothing was changed.", HCT_MUTED);
                    return finish(false);
                }
            }
            state = HCJ_RUNNING;
            app_copy();
            return finish(ok);
        }
        if (reg[0]) {
            state = HCJ_RUNNING;
            HJ_YIELD();
            k = register_plan(e, reg, &plan, q, sizeof(q), &ok);
            if (k == REG_DONE) {
                return finish(ok);
            }
            if (k == REG_ASK) {
                state = HCJ_ASKING;
                hp_page(&pg, HCT_WARN, "Register a patch");
                snprintf(pg.ask, sizeof(pg.ask), "%s Replace it?", q);
                question(plan.dst);
                snprintf(pg.hint, sizeof(pg.hint), "RETURN yes    <- no");
                hp_yesno(&pg, "Write over it", KEY_RETURN);
                hcf::draw(env, pg);
                guard.open(env.now(env.ctx));
                do {
                    HJ_WAIT_KEY(k);
                    k = answering(k, false);
                } while (k != KEY_RETURN && k != KEY_ESCAPE && k != KEY_BREAK && k != KEY_LEFT);
                if (k != KEY_RETURN) {
                    note(e, "Not done. Nothing was changed.", HCT_MUTED);
                    return finish(false);
                }
                k = REG_ASK;
            }
            state = HCJ_RUNNING;
            snprintf(t, sizeof(t), "Copying %s", base_of(plan.src));
            hp_page(&pg, HCT_HOST, t);
            snprintf(pg.hint, sizeof(pg.hint), "<- or RUN/STOP cancels");
            ok = reg_copy(e, plan, k == REG_ASK, &pg);
            hostapi_fs_touched();                                    // F3 reads its folder again
            return finish(ok);
        }
        state = HCJ_RUNNING;
        if (names.count() == 1) {
            snprintf(t, sizeof(t), "%s %s", doing(), names.at(0));
        } else {
            snprintf(t, sizeof(t), "%s %d marked", doing(), names.count());
        }
        hp_page(&pg, HCT_HOST, t);
        snprintf(pg.hint, sizeof(pg.hint), "<- or RUN/STOP cancels");
        if (!load(b, kind_, from, to, as, names)) {
            note(e, "Not enough memory for this list. Nothing was changed.", HCT_BAD);
            return finish(false);
        }
        for (;;) {
            k = step();
            if (k == FB_DONE) {
                break;
            }
            if (k == FB_ASK) {
                state = HCJ_ASKING;
                ask();
                guard.open(env.now(env.ctx));
                do {
                    HJ_WAIT_KEY(k);
                    k = answering(k, !b.one_file());
                } while (k != KEY_RETURN && k != KEY_ESCAPE && k != KEY_BREAK && k != KEY_LEFT && (b.one_file() || (k != 'a' && k != 'A' && k != 'n' && k != 'N')));
                state = HCJ_RUNNING;
                if (b.one_file()) {
                    b.answer(k == KEY_RETURN ? FB_YES : FB_NO);
                } else if (k == KEY_ESCAPE || k == KEY_BREAK) {
                    b.stop();
                } else {
                    b.answer(k == KEY_RETURN ? FB_YES : k == 'a' || k == 'A' ? FB_ALL : FB_NO);
                }
                hp_page(&pg, HCT_HOST, t);
                snprintf(pg.hint, sizeof(pg.hint), "<- or RUN/STOP cancels");
                continue;
            }
            k = poll_key_nowait();                                   // between two files; during one the progress callback listens
            if (k == KEY_ESCAPE || k == KEY_BREAK) {
                b.stop();
            }
            HJ_YIELD();
        }
        ok = report();
        return finish(ok);
        HJ_END();
    }

private:
    enum { APP_DONE, APP_COPY, APP_ASK };
    // T324 D16: the file is looked at and the apps folder made; a refusal is the note.
    int app_look(void)
    {
        ok = false;
        q[0] = 0;
        if (!hc_app_add || !hc_app_add->plan(app, &ap, q, sizeof(q))) {
            note(e, q[0] ? q : "The applications are not ready.", HCT_WARN);
            return APP_DONE;
        }
        FoFs &ffs = *hostfs_fo();
        FoStat st;
        char up[FO_PATH_MAX];
        dir_of(up, sizeof(up), ap.dir);
        if ((!ffs.stat(up, &st) && !ffs.make_dir(up)) || (!ffs.stat(ap.dir, &st) && !ffs.make_dir(ap.dir))) {
            note(e, "Not added: the apps folder could not be made.", HCT_BAD);
            return APP_DONE;
        }
        const FoResult r = fo_plan(ffs, app, ap.dir, false, &plan, ap.as);
        if (r == FO_ERR_SAME) {
            char t[80];
            snprintf(t, sizeof(t), "%s is in the apps folder already.", ap.name);
            note(e, t, HCT_OK);
            ok = true;
            return APP_DONE;
        }
        if (r != FO_OK && r != FO_EXISTS) {
            fo_say(e, r, &plan);
            return APP_DONE;
        }
        return r == FO_EXISTS ? APP_ASK : APP_COPY;
    }
    void app_ask(void)
    {
        hp_page(&pg, HCT_WARN, "Add to apps");
        snprintf(pg.ask, sizeof(pg.ask), "%s %u.%u is there already. Replace it with %u.%u?", ap.name, (unsigned)(ap.old_ver >> 16), (unsigned)(ap.old_ver & 0xFFFF),
                 (unsigned)(ap.ver >> 16), (unsigned)(ap.ver & 0xFFFF));
        question(plan.dst);
        snprintf(pg.hint, sizeof(pg.hint), "RETURN yes    <- no");
        hp_yesno(&pg, "Write over it", KEY_RETURN);
        hcf::draw(env, pg);
    }
    void app_copy(void)
    {
        char t[200];
        snprintf(t, sizeof(t), "Adding %s", ap.name);
        hp_page(&pg, HCT_HOST, t);
        snprintf(pg.hint, sizeof(pg.hint), "<- or RUN/STOP cancels");
        snprintf(fo_label, sizeof(fo_label), "%s", base_of(plan.src));
        fo_env = &e;
        fo_page = &pg;
        fo_line = 0;
        const FoResult r = fo_copy(*hostfs_fo(), plan, plan.exists, e.buf, e.buf_size, fo_progress, 0);
        fo_env = 0;
        fo_page = 0;
        hcf::flog(*e.base, "[host] add application %s -> %s: %s", plan.src, plan.dst, fo_text(r));
        ok = r == FO_OK;
        if (ok) {
            t[0] = 0;
            hc_app_add->done(ap, plan.dst, t, sizeof(t));
            note(e, t, HCT_OK);
        } else {
            fo_say(e, r, &plan);
        }
        hostapi_fs_touched();                                        // F3 reads its folder again
    }
    // T324 D16: a typed-ahead or held RETURN (or A) of the board does not answer a question (returnguard.h): 0 for such a key
    int answering(int key, bool all)
    {
        const bool yes = key == KEY_RETURN || (all && (key == 'a' || key == 'A'));
        const bool no = key == KEY_ESCAPE || key == KEY_BREAK || key == KEY_LEFT || (all && (key == 'n' || key == 'N'));
        return !hostapi_key_local() || guard.pass(env.now(env.ctx), yes, no) ? key : 0;
    }
    const char *doing(void) const { return kind_ == FB_DELETE ? "Deleting" : kind_ == FB_MOVE ? "Moving" : "Copying"; }
    void question(const char *path)
    {
        hp_line(&pg, 0, HCT_WARN, pg.ask);
        hp_line(&pg, 1, HCT_MUTED, strlen(path) < sizeof(pg.line[1]) ? path : path + strlen(path) + 1 - sizeof(pg.line[1]));
    }
    // D5: a file is there already. A list of one file asks as before; a list (or a folder) has All, and No leaves this file out.
    void ask(void)
    {
        hp_page(&pg, HCT_WARN, kind_ == FB_MOVE ? "Move" : "Copy");
        snprintf(pg.ask, sizeof(pg.ask), "%s is there already. Write over it?", base_of(b.ask_path()));
        question(b.ask_path());
        if (b.one_file()) {
            snprintf(pg.hint, sizeof(pg.hint), "RETURN yes    <- no");
            hp_yesno(&pg, "Write over it", KEY_RETURN);
        } else {
            snprintf(pg.hint, sizeof(pg.hint), "RETURN yes    A all    N no    <- stops");
            pg.nchoice = 0;
            hp_choice(&pg, "yes", "Yes", KEY_RETURN);
            hp_choice(&pg, "no", "No", 'n');
            hp_choice(&pg, "all", "All", 'a');
        }
        hcf::draw(env, pg);
    }
    // One step of the engine: at most one file.
    int step(void)
    {
        const FbHooks h = { this, on_file, on_progress, on_did };
        fo_env = &e;
        fo_page = &pg;
        const int r = b.step(*hostfs_fo(), e.buf, e.buf_size, h);
        fo_env = 0;
        fo_page = 0;
        return r;
    }
    ReturnGuard guard;
    static int on_progress(void *, int phase, uint64_t done, uint64_t total) { return fo_progress(0, phase, done, total); }
    static void on_file(void *c, int k, int n, const char *name)          // D6: one progress page
    {
        FilesJob &j = *(FilesJob *)c;
        snprintf(fo_label, sizeof(fo_label), "%s", name);
        fo_line = 0;
        if (n > 1) {
            char t[40];
            snprintf(t, sizeof(t), "File %d of %d", k, n);
            hp_line(&j.pg, 0, HCT_INK, t);
            hp_line(&j.pg, 1, HCT_MUTED, fo_label);
            fo_line = 2;
        }
        const uint32_t now = j.e.base->now(j.e.base->ctx);
        if (j.kind_ == FB_DELETE && (k == 1 || now - j.drawn >= 150)) {
            j.drawn = now;
            hcf::draw(*j.e.base, j.pg, false);
        }
    }
    static void on_did(void *c, const char *src, const char *dst, bool folder, bool ok_)
    {
        FilesJob &j = *(FilesJob *)c;
        if (dst) {
            core_touched(dst);                              // T319 S4: a .cor copied or moved in (or replaced), and the one a move or delete took away: the core table hears it,
        }                                                   // also after a failure (a part may have been written or removed)
        if (j.kind_ != FB_COPY) {
            core_touched(src);
        }
        if (folder || hc_txp_under(src) || (dst && hc_txp_under(dst))) {
            hc_cfgov_forget();                              // T271: a file that came into or left a patches folder changes what the Config menus offer
        }
        if (ok_ && j.kind_ != FB_COPY) {
            fb_refs(hc_cfg(), src, folder, j.hit);
        }
        if (ok_ && !folder && j.kind_ == FB_DELETE && hc_txp_under(src) && strlen(base_of(src)) <= HC_TXP_FILE_MAX) {
            hc_txp_gone(base_of(src));
        }
    }
    // D7: one line at the end. A list of one says what it said before.
    bool report(void)
    {
        for (int i = 0; kind_ == FB_DELETE && i < b.items(); i++) {    // at the end, not per file: the version before can be on the list itself
            if (!b.item_dir(i) && !b.failed.has(b.name_of_item(i))) {
                char p[FO_PATH_MAX];
                b.item_path(i, p, sizeof(p));
                cor_deleted(e, p);
            }
        }
        const char *verb = kind_ == FB_DELETE ? "deleted" : kind_ == FB_MOVE ? "moved" : "copied";
        int nref = 0;
        for (int i = 0; i < BOOT_MAX; i++) {
            if (hit[i]) {
                e.mark(e.ctx, i);                           // the menu shows them as missing, as for any file that is gone
                nref++;
            }
        }
        hcf::flog(*e.base, "[host] %s %s/%s%s -> %s: %d done, %d left", kind_ == FB_DELETE ? "delete" : kind_ == FB_MOVE ? "move" : "copy", from,
                  names.count() ? names.at(0) : "", names.count() > 1 ? " and more" : "", to[0] ? to : "-", b.done, b.left);
        if (marked && e.batch_end) {
            e.batch_end(e.ctx, from, &b.failed);
        }
        hostapi_fs_touched();                                        // F3 reads its folder again
        char out[220], why[180];
        int tone = HCT_OK;
        const bool one = names.count() == 1;
        if (b.left == 0) {
            if (one && kind_ == FB_DELETE) {
                snprintf(out, sizeof(out), "Deleted %s", names.at(0));
            } else if (one && kind_ == FB_MOVE) {
                snprintf(out, sizeof(out), "Moved %s to %s", names.at(0), to);
            } else if (one) {
                snprintf(out, sizeof(out), "Copied %s to %s (read back, SHA-256 equal)", names.at(0), to);
            } else {
                snprintf(out, sizeof(out), "%d %s", b.done, verb);
            }
        } else if (one && !b.done && b.cancelled) {
            snprintf(out, sizeof(out), "Cancelled. The source is untouched; no half copy is left.");
            tone = HCT_MUTED;
        } else if (b.one_file() && !b.done && b.first == FO_OK && b.first_text && !strcmp(b.first_text, "It is there already.")) {
            snprintf(out, sizeof(out), "Not done. Nothing was changed.");
            tone = HCT_MUTED;
        } else if (one && !b.done) {
            batch_why(b, out, sizeof(out), false);
            const FoResult r = b.first;
            tone = b.first_text || r == FO_ERR_NOROOM || r == FO_ERR_SAME || r == FO_ERR_NOTDIR || r == FO_ERR_DIR_NOTEMPTY ? HCT_WARN : HCT_BAD;
        } else {
            batch_why(b, why, sizeof(why), true);
            if (b.cancelled) {
                snprintf(out, sizeof(out), "Cancelled. %d %s, %d left where they were; no half file.", b.done, verb, b.left);
            } else {
                snprintf(out, sizeof(out), "%d %s, %d left out: %s", b.done, verb, b.left, why);
            }
            tone = HCT_WARN;
        }
        if (nref) {
            const size_t l = strlen(out);
            if (kind_ == FB_MOVE) {
                snprintf(out + l, sizeof(out) - l, "%s %d menu entr%s now point%s at a file that is not there.", l && out[l - 1] == '.' ? "" : ".", nref, nref == 1 ? "y" : "ies",
                         nref == 1 ? "s" : "");
            } else {
                snprintf(out + l, sizeof(out) - l, "%s %d menu entr%s now show%s as missing.", l && out[l - 1] == '.' ? "" : ".", nref, nref == 1 ? "y" : "ies", nref == 1 ? "s" : "");
            }
            tone = HCT_WARN;
        }
        note(e, out, tone);
        return b.left == 0;
    }

    const HcFoEnv &e;
    FoBatch b;
    FoNames names;
    FoPlan plan;                                 // the registering's, and app.add's
    char app[FO_PATH_MAX];                       // T324 D16: the application file app.add copies
    HcAppPlan ap;
    bool marked;
    int kind_;
    int k;
    uint32_t drawn = 0;
    bool hit[BOOT_MAX];
    char t[72], q[160], reg[FO_PATH_MAX], from[FO_PATH_MAX], to[FO_PATH_MAX], as[256];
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

bool hc_fo_pick_start(const HcFoEnv &e, bool move, bool at_media, const char *sel_path, const char *bpath, int bsel, const FoNames *marks)
{
    const bool list = marks && marks->count();
    if (at_media || (!sel_path && !list)) {
        note(e, move ? "Select a file to move" : "Select a file to copy", HCT_WARN);
        return false;
    }
    if (!list) {
        if (const char *why = fb_refuse(sel_path, move ? FB_MOVE : FB_COPY)) {
            note(e, why, HCT_WARN);
            return false;
        }
    }
    if (list) {                                 // D3: the names and the source folder go with the pick: the browser may change folders
        pk_names.set(*marks);
        join_path(pk.src, sizeof(pk.src), bpath, pk_names.at(0));
    } else {
        pk_names.clear();
        pk_names.add(base_of(sel_path));
        snprintf(pk.src, sizeof(pk.src), "%s", sel_path);
    }
    snprintf(pk.back, sizeof(pk.back), "%s", bpath);
    pk.bsel = bsel;
    pk.move = move;
    pk.marked = list;
    pk.reg = false;
    pk.roms = pk.mc = false;
    return true;
}

// The board's copy and move into the folder `dir`: the pick's list (D4). False: refused, the note says why and the pick stays. True: the pick has ended and hc_fo_job does it
// (it asks when a file is there).
bool hc_fo_copy_to(const HcFoEnv &e, bool move, const char *src, const char *dir)
{
    const int kind = move ? FB_MOVE : FB_COPY;
    pk.move = move;
    char from[FO_PATH_MAX], dst[260];
    dir_of(from, sizeof(from), src);
    FoStat st;
    if ((pk_names.count() <= 1 || strcmp(src, pk.src)) && !(hostfs_fo()->stat(src, &st) && st.dir)) {       // one file: what stands against it is said now, and the pick goes on
        join_path(dst, sizeof(dst), dir, base_of(src));
        if (hostown(dst, false)) {                              // nor does a copy or a move put another file in the place of one of the host's own
            note(e, HOSTOWN_WHY, HCT_WARN);
            return false;
        }
        FoPlan plan;
        const FoResult r = fo_plan(*hostfs_fo(), src, dir, move, &plan);
        if (r != FO_OK && r != FO_EXISTS) {
            fo_say(e, r, &plan);
            return false;
        }
    }
    FoNames one;
    one.add(base_of(src));
    const FoNames &names = pk_names.count() && !strcmp(src, pk.src) ? pk_names : one;       // the pick's list only for the pick's own file
    static FoBatch check;
    if (!load(check, kind, from, dir, "", names) || !check.doable()) {
        char why[180];
        check_why(check, why, sizeof(why));
        note(e, why, HCT_WARN);
        return false;
    }
    job_next(kind, from, dir, "", names, pk.marked);
    e.pick_end(e.ctx);
    return true;
}

const char *hc_fo_paths(bool move, const char *from, const char *to, char *why, int n, bool *gone)
{
    *gone = false;
    const int kind = move ? FB_MOVE : FB_COPY;
    const char *w = fb_refuse(from, kind);
    if (w || hostown(to, false)) {
        return w ? w : HOSTOWN_WHY;
    }
    if (move && webfile_up_below(from)) {
        return UP_BELOW_WHY;
    }
    char dir[FO_PATH_MAX], src[FO_PATH_MAX];
    if (strlen(to) >= sizeof(dir)) {
        return "The target's path is too long.";
    }
    dir_of(dir, sizeof(dir), to);
    dir_of(src, sizeof(src), from);
    FoNames one;
    one.add(base_of(from));
    FoStat st;
    if (hostfs_fo()->stat(from, &st) && st.dir) {               // T393 D9: a folder with everything in it
        FoStat ds;
        static FoBatch check;
        if (!hostfs_fo()->stat(dir, &ds) || !ds.dir) {
            *gone = true;
            snprintf(why, (size_t)n, "%s", fo_text(FO_ERR_NOTDIR));
            return why;
        }
        if (!load(check, kind, src, dir, base_of(to), one) || !check.doable()) {
            check_why(check, why, n);
            return why;
        }
    } else {
        FoPlan plan;
        const FoResult r = fo_plan(*hostfs_fo(), from, dir, move, &plan, base_of(to));
        if (r != FO_OK && r != FO_EXISTS) {
            *gone = r == FO_ERR_NOSRC || r == FO_ERR_NOTDIR;
            fo_text_of(r, &plan, why, n);
            return why;
        }
    }
    job_next(kind, src, dir, base_of(to), one, false);
    return 0;
}

void hc_fo_register_next(const char *path)
{
    snprintf(next_job.reg, sizeof(next_job.reg), "%s", path);
    next_job.app[0] = 0;
    next_names.clear();
}

void hc_fo_app_next(const char *path)
{
    snprintf(next_job.app, sizeof(next_job.app), "%s", path);
    next_job.reg[0] = 0;
    next_names.clear();
}

const HcAppAdd *hc_app_add;

HcJob *hc_fo_job(const HcFoEnv &e) { return new FilesJob(e); }

void hc_fo_pick_roms_start(const char *bpath, int bsel)
{
    pk.src[0] = 0;
    snprintf(pk.back, sizeof(pk.back), "%s", bpath);
    pk.bsel = bsel;
    pk.move = pk.reg = pk.marked = false;
    pk_names.clear();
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
const FoNames *hc_fo_pick_marks(void) { return pk.marked ? &pk_names : 0; }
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
        note(e, "Cannot register: make a MultiCore folder in F8 first.", HCT_BAD);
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
    reg_copy(e, plan, false);
    pk.reg = false;
}
void hc_fo_replace_drop(void) { pk.rp_pending = false; }       // the screen drops the question, then runs the answer: pk.reg (a registering) stays until that run ends
void hc_fo_replace_run(const HcFoEnv &e)
{
    reg_copy(e, pk.rp, true);
    pk.reg = false;
}

// ---- delete -------------------------------------------------------------------------------------------------------------------

int hc_fo_delete_check(const HcFoRow &row, char *path, int cap, const char **warn, bool look)
{
    *warn = 0;
    if (!row.valid || !strcmp(row.name, "..")) {
        return 1;
    }
    if (row.cut) {
        *warn = HOSTFS_NAME_CUT;
        return 2;
    }
    join_path(path, cap, row.dir, row.name);
    if (const char *why = fb_refuse(path, FB_DELETE)) {
        *warn = why;
        return 2;
    }
    if (look && hc_fo_delete_folder(row, path)) {                 // T393 D9: the whole folder is looked at first
        FoNames one;
        one.add(row.name);
        char ask[160];
        return hc_fo_delete_list(row.dir, one, true, ask, sizeof(ask), warn);
    }
    return 0;
}

bool hc_fo_delete_folder(const HcFoRow &row, const char *path) { return row.is_dir && hostfs_fo()->dir_entries(path) != 0; }

int hc_fo_delete_list(const char *dir, const FoNames &names, bool again, char *ask, int cap, const char **warn)
{
    static FoBatch check;
    static char why[180];
    *warn = 0;
    if (!load(check, FB_DELETE, dir, "", "", names) || !check.doable()) {
        check_why(check, why, sizeof(why));
        *warn = why;
        return 2;
    }
    fb_delete_question(check, hc_cfg(), again, ask, cap);
    bool before = false;
    for (int i = 0; i < check.items() && !before; i++) {
        char p[FO_PATH_MAX];
        check.item_path(i, p, sizeof(p));
        before = !check.item_dir(i) && core_has_before(*hostfs_fo(), p);
    }
    static const char say[] = " A version before goes too.", last[] = " Other keys cancel.";
    const size_t l = strlen(ask);
    if (before && l + sizeof(say) <= (size_t)cap) {              // T412 S7: in front of the board's last words
        const size_t tail = again && l >= sizeof(last) - 1 ? sizeof(last) - 1 : 0;
        memmove(ask + l - tail + sizeof(say) - 1, ask + l - tail, tail + 1);
        memcpy(ask + l - tail, say, sizeof(say) - 1);
    }
    return 0;
}

void hc_fo_delete_next(const char *dir, const FoNames &names, bool marked) { job_next(FB_DELETE, dir, "", "", names, marked); }

void hc_fo_delete_arm_text(const HcFoRow &row, const char *path, char *t, int cap)
{
    if (hc_fo_delete_folder(row, path)) {
        FoNames one;
        one.add(row.name);
        const char *warn;
        if (hc_fo_delete_list(row.dir, one, true, t, cap, &warn)) {
            snprintf(t, cap, "%s", warn);
        }
        return;
    }
    int idx[BOOT_MAX];
    int nref = row.is_dir ? 0 : fo_boot_refs(hc_cfg(), path, idx, BOOT_MAX);
    char uses[128] = "", en[32] = "", nm[64];
    if (nref) {
        fb_entry_name(hc_cfg().e[idx[0]].name, en, sizeof(en));
    }
    if (nref == 1) {
        snprintf(uses, sizeof(uses), " Menu entry %s points at this file.", en);
    } else if (nref > 1) {
        snprintf(uses, sizeof(uses), " %d menu entries point at this file (%s, ...).", nref, en);
    }
    if (!row.is_dir && core_has_before(*hostfs_fo(), path)) {    // T412 S7
        strcat(uses, " Its version before goes too.");
    }
    // the last words must be there: the name gives way
    fb_tail(row.name, cap - 1 - (int)strlen("DEL again deletes . Other keys cancel.") - (int)strlen(uses), nm, sizeof(nm));
    snprintf(t, cap, "DEL again deletes %s.%s Other keys cancel.", nm, uses);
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
    if (!row.is_dir) {
        cor_deleted(e, path);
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
