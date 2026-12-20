// T312 (docs/specs/T312-load-progress-sdk.md): a file action with `job = true` runs as the menu's job, on the made-up core TEST with a type ".gba" whose action "Play" is a job.
// S1 RETURN on Play in the Library starts the job: nothing is called yet; each tick calls the operation once with its file while it answers `more` (CoreCtx::job_step set); the
//    row says "Loading <file>" with the percentage at its right and the bar under it (D5), the status line "<- cancels"; the last chunk closes the menu (closes_menu).
// S2 the media slot whose `mount` names Play: "Mount from Library..." and RETURN on the file run the same job.
// S4 <- between two chunks: the next call carries CoreCtx::job_cancel, the job ends with "Cancelled: Play" and the menu stays open; <- before the first chunk calls nothing.
// S5 the action without `job` on the same file runs at once, in one call, as before.
//    A full executor queue (second review 3): the job's call did not run, the next pass makes it again, the load completes. A handler's own OPE_BUSY (third review 2)
//    ends the job red with its reason and is not called again.
// S3a (D6) "Load config..." on a core whose slot loads in steps runs as the menu's job (config.load_job): the same row and status, the config's message and the close at the
//    end; <- ends it as "Cancelled: Load config" (review 8; the reason in brackets when there is one, second review 6: "(the menu closed)", "(no progress)"), also when the
//    slot takes the cancel a call late (review 5); a core that needs a program and has none after the load keeps the menu open (review 5); a menu closed during the load
//    (review 2b), a full executor queue (review 2a) and a config.load from another door while the job runs (review 2c) leave nothing stuck; config.load_job from another
//    door is refused, with the menu closed and with the person's job waiting, and that job goes on (second review 1); so is a call that runs while the menu's call has
//    CoreCtx::menu_op up (queued right behind it) without the job's token (third review 3). Each check refuses on its own: the menu closed, no call of the menu under
//    way (both with the newest token), a wrong token that is not 0 with both up (fourth review 4).
// desc_check (review 7): `job` on the action, not with show, never on an inner action.
// Self-review: S2 a library that takes the cancel one call late (it clears the flag, loads one more chunk, lets go in the next call) still ends as "Cancelled: Play",
//    and the status keeps "Cancelling ..." meanwhile; S4 the menu closes while Play's load is half in: the next write-back pass (mounts_pass) calls Play with the cancel
//    until it lets go, and the menu opened again ends the job as "Cancelled: Play (the menu closed)" without a call (with the menu open, or before the job's first call,
//    the pass calls nothing); the job's end closes run_action's pend bracket: a first call that finds its /Online file still being fetched makes Play pending and the
//    menu runs it again, a cancel before the first chunk takes the flag and runs nothing again; a restore cancelled at the start leaves a core that needs a program at
//    its Library.
// Final review: A2 an operation that ignores <- and keeps answering `more` is called STEP_STALL_MAX times after it, then the job ends as "Cancelled: Play (no answer to the
//    cancel)" and the menu takes keys again. A3 config.save and config.load are refused from Play's start (before its first call) to its end. A6 a config load whose
//    cancel cannot empty the slot ends red with the eject's reason. A7 a call that fails after <- does not make Play pending. A8 only the first call's fetch flag makes Play
//    pending (an /Online open on another task later does not). A9 a slot that ignores <- but moves its progress is stopped after STEP_STALL_MAX calls with the cancel.
//    B2 the restore cancelled at the start is the real start (config_start, boot_start) and the config's file keeps its key. The menu closed before Play's first call
//    ends the job without a call.
#include <string>
#include "check.h"
#include "fakes.h"
#include "test_core.h"
#include "menuctl.h"
#include "settings.h"
#include "keyboard.h"
#include "ops_glue.h"
#include "core_hooks.h"
#include "desc_check.h"
#include "hostos.h"
#include "boot.h"
#include "mediamounts.h"
#include <atomic>
#include <thread>
#include <vector>

static int g_calls, g_step_calls, g_plain, g_chunk;
static const int CHUNKS = 3;
static bool g_cancel_seen;
static std::string g_file, g_loaded;
static int g_late;                                                   // self-review S2: the next n calls that see the cancel take it a call late (clear it, one more chunk)
static bool g_late_pending;                                          // such a cancel was read: the next call lets go, with CoreCtx::job_cancel down
static bool g_fetch_last;                                            // a file below /Online still being fetched was opened during the last chunk (on another task: not Play's own file)
static bool g_fetch_first;                                           // final review A8: the first call finds its file still being fetched (CoreFs::file_loading) and fails
static bool g_fetch_more;                                            // final review A7: the first call opens a file still being fetched and answers `more` all the same
static bool g_deaf;                                                  // final review A2: <- is read and ignored, and every call answers `more`
static bool g_fail_cancel;                                           // final review A7: the call that reads <- fails

// the core's stepped load (newdisk.cc is the pattern of a stepped operation of the app's own code: it reads CoreCtx::job_step and job_cancel)
static int op_load(CoreCtx *c, const OpArgs &a, OpOut &o)
{
    g_calls++;
    g_file = a.s(0);
    if (c->job_step) {
        g_step_calls++;
        if (g_deaf) {
            c->job_cancel = false;
            g_chunk++;
            o.more = true;
            return OPE_OK;
        }
        if (g_fail_cancel && c->job_cancel) {
            c->job_cancel = false;
            snprintf(o.msg, o.msglen, "the card was removed");
            return OPE_FAILED;
        }
        if (g_fetch_first) {                                         // as an operation whose file below /Online is not there yet: FakeFs::open of its loading_path
            g_fetch_first = false;
            ((FakeFs *)c->fs)->fl_ = true;
            snprintf(o.msg, o.msglen, "the file is not there yet");
            return OPE_FAILED;
        }
        if (g_late_pending) {                                        // the cancel read a call ago: the partial load goes now
            g_late_pending = false;
            g_cancel_seen = true;
            g_chunk = 0;
            g_loaded.clear();
            return OPE_OK;
        }
        if (c->job_cancel && g_late > 0) {                           // read (so cleared) and taken only in the next call: one more chunk first
            g_late--;
            c->job_cancel = false;
            g_late_pending = true;
        } else if (c->job_cancel) {                                  // <-: the partial load goes, the slot is empty
            c->job_cancel = false;
            g_cancel_seen = true;
            g_chunk = 0;
            g_loaded.clear();
            return OPE_OK;
        }
        g_chunk++;
        c->job_pct = g_chunk * 100 / CHUNKS;
        if (g_chunk == 1 && g_fetch_more) {
            ((FakeFs *)c->fs)->fl_ = true;
        }
        if (g_chunk < CHUNKS) {
            o.more = true;
            return OPE_OK;
        }
        g_chunk = 0;
        if (g_fetch_last) {
            ((FakeFs *)c->fs)->fl_ = true;                           // as FakeFs::open of its loading_path does
        }
    }
    g_loaded = a.s(0);
    return OPE_OK;
}
static int op_plain(CoreCtx *, const OpArgs &a, OpOut &) { g_plain++; g_file = a.s(0); return OPE_OK; }
static int g_busy_calls;
static int op_busy(CoreCtx *, const OpArgs &, OpOut &o) { g_busy_calls++; snprintf(o.msg, o.msglen, "the drive is busy"); return OPE_BUSY; }   // a handler's own OPE_BUSY
static std::atomic<int> g_gate;                                      // an operation that holds the executor until the test lets it go (a full queue)
static int op_gate(CoreCtx *, const OpArgs &, OpOut &) { while (!g_gate.load()) { std::this_thread::sleep_for(std::chrono::milliseconds(1)); } return OPE_OK; }
static const char *slot_state(CoreCtx *) { return g_loaded.empty() ? 0 : g_loaded.c_str(); }
static const ArgSpec path_arg[] = { ARG_PATH("path") };
static const OpBind path_bind[] = { B_FILE("path") };
static FileAction acts[2];
static FileType fts[1];
static MediaSlot media[1];
static void contribute(OpRegistry &r)
{
    testcore::contribute(r);
    r.add_op("lj.load", path_arg, 1, op_load);
    r.add_op("lj.plain", path_arg, 1, op_plain);
    r.add_op("lj.busy", path_arg, 1, op_busy);
    r.add_op("lj.gate", 0, 0, op_gate);
    r.add_state("lj.slot", slot_state);
}

struct MHost : MenuHost {
    void info(int, char *o, int) { o[0] = 0; }
    bool return_to_host(char *m, int n) { snprintf(m, n, "no"); return false; }
};

struct Rig {
    FakeIo io; FakeFs fs; CoreCtx c; Settings *st; CoreDesc d; MHost host; MenuCtl *m;
    Rig()
    {
        memset(acts, 0, sizeof(acts));
        acts[0].label = "Play"; acts[0].op = "lj.load"; acts[0].bind = path_bind; acts[0].nbind = 1; acts[0].closes_menu = true;
        acts[0].job = true;                                          // what `job = true` of a [[filetype.action]] reads back as (descrec.cc, flag bit 3)
        acts[1].label = "Plain"; acts[1].op = "lj.plain"; acts[1].bind = path_bind; acts[1].nbind = 1;
        memset(fts, 0, sizeof(fts));
        fts[0].ext = ".gba"; fts[0].actions = acts; fts[0].nactions = 2;
        memset(media, 0, sizeof(media));
        media[0].name = "Cartridge"; media[0].state = "lj.slot"; media[0].exts = ".gba"; media[0].mount = "Play";
        memset(&c, 0, sizeof(c));
        d = testcore::desc;
        d.filetypes = fts; d.nfiletypes = 1;
        d.media = media; d.nmedia = 1;
        d.register_ops = contribute;
        c.desc = &d; c.io = &io; c.fs = &fs; c.started = true;
        st = new Settings(d.settings, d.nsettings, d.store, &fs, "/sd/cores/loadjob.cfg", 0);
        st->load();
        c.settings = st;
        fs.put_size("/usb0/games/big.gba", 4096);
        m = new MenuCtl(&c, &host);
        m->open();
    }
    std::string left(int i) { char l[200], r[100]; bool a; m->row(i, l, 200, r, 100, &a); return l; }
    std::string right(int i) { char l[200], r[100]; bool a; m->row(i, l, 200, r, 100, &a); return r; }
    std::string sub(int i) { char l[200], r[100], s[200]; bool a; m->row(i, l, 200, r, 100, &a, s, 200); return s; }
    int find_row(const char *s) { for (int i = 0; i < m->rows(); i++) if (left(i) == s) return i; return -1; }
    bool go_to(const char *s)
    {
        int r = find_row(s);
        if (r < 0) { printf("FAIL no row %s\n", s); g_fails++; return false; }
        while (m->selected() > r) m->key(KEY_UP);
        while (m->selected() < r) m->key(KEY_DOWN);
        return true;
    }
    // the sheet of big.gba in /usb0/games
    void sheet()
    {
        m->key(KEY_F3);
        for (int i = 0; i < 8 && strcmp(m->title(), "/"); i++) m->key(KEY_LEFT);
        CHECK_STR(m->title(), "/");
        if (go_to("usb0/")) m->key(KEY_RETURN);
        if (go_to("games/")) m->key(KEY_RETURN);
        if (go_to("big.gba")) m->key(KEY_RETURN);
        CHECK(m->chooser());
    }
};

// ---- T312 S3a, D6: "Load config..." as the menu's job, on a core whose one slot loads in steps (MountSlots::steps, as a hooks library's do): the real config.load_job
// (mediamounts.cc) behind the real menu; the slot loads in g_cchunks chunks while CoreCtx::job_step is set and lets go of its partial load on CoreCtx::job_cancel.
static std::string g_cart;
static int g_cchunks = 3, g_cchunk, g_cmounts, g_cignore;
static bool g_ccancel_seen;
static bool g_cstuck;                                                // the slot answers SLOT_MORE and reports no progress until it is cancelled
static const char *cs_spec(CoreCtx *, int) { return g_cart.empty() ? 0 : g_cart.c_str(); }
static int cs_mount(CoreCtx *c, int, const char *spec, char *, int)
{
    g_cmounts++;
    if (c->job_step) {
        if (g_cstuck && !c->job_cancel) {
            return SLOT_MORE;
        }
        if (c->job_cancel && g_cignore > 0) {
            c->job_cancel = false;                                   // read and not taken: one more chunk (review 5)
            g_cignore--;
        } else if (c->job_cancel) {
            c->job_cancel = false;
            g_ccancel_seen = true;
            g_cchunk = 0;
            g_cart.clear();
            return 0;
        }
        if (g_cchunk == 0) {
            g_cart.clear();                                          // the old medium is let go first
        }
        g_cchunk++;
        c->job_pct = g_cchunk * 100 / g_cchunks;
        if (g_cchunk < g_cchunks) {
            return SLOT_MORE;
        }
        g_cchunk = 0;
    }
    g_cart = spec;
    return 0;
}
static bool g_ceject_fail;                                           // final review A6: the slot cannot be emptied
static int cs_eject(CoreCtx *, int, char *m, int n)
{
    if (g_ceject_fail) {
        snprintf(m, n, "the cartridge is locked");
        return 1;
    }
    g_cart.clear();
    return 0;
}
static const char *const cs_names[1] = { "Cart" };
static MountSlots cslots = { 1, cs_names, cs_spec, cs_mount, cs_eject, true };
static std::atomic<int> g_probe_step;                                // what an operation queued ahead of the menu's call saw of CoreCtx::job_step (-1: it did not run)
static int op_probe(CoreCtx *c, const OpArgs &, OpOut &) { g_probe_step = c->job_step ? 1 : 0; return OPE_OK; }
static void contribute_cfg(OpRegistry &r)
{
    testcore::contribute(r);
    r.add_op("lj.gate", 0, 0, op_gate);
    r.add_op("lj.probe", 0, 0, op_probe);
}

struct CRig {
    FakeIo io; FakeFs fs; CoreCtx c; Settings *st; CoreDesc d; MHost host; MenuCtl *m;
    CRig()
    {
        memset(&c, 0, sizeof(c));
        d = testcore::desc;
        d.mount_slots = &cslots;
        d.register_ops = contribute_cfg;
        d.reset_ms = 1;
        c.desc = &d; c.io = &io; c.fs = &fs; c.started = true;
        c.menu_open = true;                                          // the run loop sets it while the menu is on the screen: the job runs only then
        c.mounts_ready = true;
        c.program_loaded = true;
        snprintf(c.cfg_path, sizeof(c.cfg_path), "/sd/cores/cfgjob.cfg");
        st = new Settings(d.settings, d.nsettings, d.store, &fs, "/sd/cores/cfgjob.cfg", 0);
        st->load();
        c.settings = st;
        fs.put_text("/sd/cores/configs/Big.cfg", "[Test Settings]\nMount Cart=/usb0/games/big.gba\n");
        g_cart = "/usb0/games/old.gba";
        g_cchunk = g_cmounts = g_cignore = 0;
        g_cchunks = 3;
        g_ccancel_seen = g_cstuck = g_ceject_fail = false;
        m = new MenuCtl(&c, &host);
        m->open();
    }
    std::string left(int i) { char l[200], r[100]; bool a; m->row(i, l, 200, r, 100, &a); return l; }
    std::string right(int i) { char l[200], r[100]; bool a; m->row(i, l, 200, r, 100, &a); return r; }
    std::string sub(int i) { char l[200], r[100], s[200]; bool a; m->row(i, l, 200, r, 100, &a, s, 200); return s; }
    bool go_to(const char *s)
    {
        for (int i = 0; i < m->rows(); i++) {
            if (left(i) == s) {
                while (m->selected() > i) m->key(KEY_UP);
                while (m->selected() < i) m->key(KEY_DOWN);
                return true;
            }
        }
        printf("FAIL no row %s\n", s);
        g_fails++;
        return false;
    }
    // F1 Home, "Load config...", RETURN on Big
    void pick_big()
    {
        m->key(KEY_F1);
        if (go_to("Load config...")) m->key(KEY_RETURN);
        CHECK(m->picking());
        CHECK_EQ(m->key(KEY_RETURN), MenuCtl::R_REDRAW);             // not R_CLOSE: the job closes the menu when the load is in
    }
};

// The boot screen of a restore whose first key read is <- (BootUi::keys)
struct CancelUi : BootUi {
    int reads = 0;
    void message(const char *, const char *, bool) { }
    void clear() { }
    void tick() { }
    void keys(bool *leave, bool *cancel) { reads++; *leave = false; *cancel = true; }
};

// review 7: desc_check takes `job` on a [[filetype.action]] (the Rig's "Play"), refuses it with show, and refuses it on every inner action (a file inside a disk image)
static void desc_check_tests()
{
    Rig r;
    CHECK(desc_check(&r.d) == 0);
    FileAction inner[1];
    memset(inner, 0, sizeof(inner));
    inner[0].label = "Run"; inner[0].op = "lj.plain"; inner[0].bind = path_bind; inner[0].nbind = 1;
    fts[0].inner_ext = ".prg"; fts[0].inner = inner; fts[0].ninner = 1;
    CHECK(desc_check(&r.d) == 0);                                    // the contrast: the same inner action without job
    inner[0].job = true;
    const char *why = desc_check(&r.d);
    CHECK(why != 0 && strstr(why, "inner action \"Run\" is a job") != 0);
    inner[0].job = false;
    fts[0].inner_ext = 0; fts[0].inner = 0; fts[0].ninner = 0;
    acts[0].show = true;                                             // a job shows no text
    why = desc_check(&r.d);
    CHECK(why != 0 && strstr(why, "\"Play\" is a job") != 0);
    acts[0].show = false;
}

static void config_job_tests()
{
    {   // S3a: the pick starts the job; each tick is one chunk; the row, the bar and the status line as for Play (D5); the config's message and the close at the end
        CRig r;
        r.pick_big();
        CHECK(r.m->busy());
        CHECK_EQ(g_cmounts, 0);                                      // the tick calls config.load_job
        CHECK_STR(r.m->title(), "Load config");                      // the page keeps the action's label as its title (section 4)
        CHECK_STR(r.m->status(), "<- cancels");
        CHECK_STR(r.left(0).c_str(), "Loading Big");                 // nothing reported yet: the config's name
        CHECK(r.m->tick());
        CHECK_EQ(g_cmounts, 1);
        CHECK_STR(r.left(0).c_str(), "Loading big.gba");             // the path in the config's spec (config_load_job sets job_path)
        CHECK_STR(r.right(0).c_str(), "33%");
        CHECK_STR(r.sub(0).c_str(), "[######--------------]");
        CHECK_STR(r.m->status(), "<- cancels");
        CHECK(r.c.media_restoring && !r.c.mounts_ready);             // held from the first chunk to the last
        r.m->tick();
        CHECK_EQ(r.m->progress(), 66);
        CHECK(!r.m->take_pump_close());
        r.m->tick();
        CHECK(!r.m->busy());
        CHECK_EQ(g_cmounts, 3);
        CHECK_STR(g_cart.c_str(), "/usb0/games/big.gba");
        CHECK_STR(r.c.config, "Big");
        CHECK(!r.c.media_restoring && r.c.mounts_ready);
        CHECK(strstr(r.m->status(), "Config \"Big\" loaded: 1 medium, core reset") != 0);
        CHECK(!r.m->status_bad());
        CHECK(r.m->take_pump_close());                               // the core was reset: the menu closes
    }
    {   // S4: <- between two chunks: "Cancelled: Load config" with the reason (review 8), the slot empty, no close, the config not taken over
        CRig r;
        r.pick_big();
        r.m->tick();
        CHECK_EQ(r.m->key(KEY_ESCAPE), MenuCtl::R_REDRAW);
        r.m->tick();
        CHECK(!r.m->busy());
        CHECK(g_ccancel_seen);
        CHECK(g_cart.empty());
        CHECK_STR(r.m->status(), "Cancelled: Load config");           // second review 6: one short line; <- needs no reason, the details are on the console
        CHECK(!r.m->take_pump_close());
        CHECK_STR(r.c.config, "");
        CHECK(!r.c.media_restoring && r.c.mounts_ready);
        CHECK(!r.c.job_cancel && !r.c.job_step);
    }
    {   // review 5: the cancel the slot reads in one call and takes only in the next (CoreCtx::job_cancel is down by then): still "Cancelled", still no close
        CRig r;
        r.pick_big();
        r.m->tick();
        r.m->key(KEY_ESCAPE);
        g_cignore = 1;
        r.m->tick();                                                 // read, not taken: one more chunk, `more`
        CHECK(r.m->busy());
        CHECK(!r.c.job_cancel);
        r.m->tick();                                                 // config.load_job carries its cancel on: the slot lets go now
        CHECK(!r.m->busy());
        CHECK(g_ccancel_seen && g_cart.empty());
        CHECK_STR(r.m->status(), "Cancelled: Load config");
        CHECK(!r.m->take_pump_close());
        CHECK_STR(r.c.config, "");
    }
    {   // review 5: a core that needs a program and has none after the load: the menu does not close onto the held machine (closable)
        CRig r;
        r.d.needs_program = ".gba";                                   // the program's extension (desc.h)
        r.c.program_loaded = false;
        r.pick_big();
        while (r.m->busy() && g_cmounts < 10) r.m->tick();
        CHECK(!r.m->busy());
        CHECK(strstr(r.m->status(), "no program: the core waits for one") != 0);
        CHECK(!r.m->take_pump_close());
    }
    {   // review 2b: the menu closes while the job's load waits (a library's exit_to_machine): the next writeback.poll drops the load through its cancel path; the menu opened
        // again ends the job as cancelled, with the reason, and does not close
        CRig r;
        r.pick_big();
        r.m->tick();
        r.c.menu_open = false;
        mounts_pass(&r.c);                                           // writeback.poll
        CHECK(g_ccancel_seen && g_cart.empty());
        CHECK(!r.c.media_restoring && r.c.mounts_ready);
        r.c.menu_open = true;
        r.m->open();
        r.m->tick();
        CHECK(!r.m->busy());
        CHECK_STR(r.m->status(), "Cancelled: Load config (the menu closed)");
        CHECK(!r.m->take_pump_close());
        CHECK_EQ(g_cmounts, 2);                                      // the chunk and the call with the cancel; the job's last call mounts nothing
    }
    {   // review 2a: the executor's queue is full when a tick calls config.load_job: the job goes on at the next pass, nothing is stuck, the load completes
        CRig r;
        HostOs os;
        CoreLock lock(&os);
        Executor ex(&os, &lock, ops_of(&r.c), &r.c);
        CHECK(ex.start("exec", 0, 1 << 16));
        r.c.exec = &ex;
        r.pick_big();
        CHECK(r.m->tick());
        CHECK_EQ(r.m->progress(), 33);
        g_gate = 0;
        std::vector<std::thread> callers;
        for (int i = 0; i < EXEC_SLOTS; i++) {
            callers.emplace_back([&r] { OpResult rr; ops_call(&r.c, "lj.gate", 0, 0, &rr); });
            for (int w = 0; w < 1500 && ex.queued() < i + 1; w++) { std::this_thread::sleep_for(std::chrono::milliseconds(1)); }
        }
        CHECK_EQ(ex.queued(), EXEC_SLOTS);
        CHECK(!r.m->tick());                                         // OPE_BUSY: config.load_job did not run
        CHECK(r.m->busy());
        CHECK_EQ(g_cmounts, 1);
        CHECK_STR(r.m->status(), "<- cancels");
        CHECK(r.c.media_restoring);                                  // the load still waits
        g_gate = 1;
        for (auto &t : callers) { t.join(); }
        while (r.m->busy() && g_cmounts < 10) r.m->tick();
        CHECK_EQ(g_cmounts, 3);                                      // the next call went on where the load waited
        CHECK_STR(g_cart.c_str(), "/usb0/games/big.gba");
        CHECK_STR(r.c.config, "Big");
        CHECK(r.m->take_pump_close());
        r.c.exec = 0;
        ex.stop();
        os.join_all();
    }
    {   // review 2c: a config.load from another door (REST) while the menu's job steps: refused while the job's load waits, and never stepped itself
        CRig r;
        r.pick_big();
        r.m->tick();
        OpResult rr;
        OpIn in[1] = { in_str("name", "Big") };
        r.c.job_step = true;                                         // as MenuCtl::tick has it around the call of a file action's or a task's job (not a config's, second review 5)
        CHECK_EQ(ops_call(&r.c, "config.load", in, 1, &rr), OPE_FAILED);
        CHECK(strstr(rr.msg, "is being loaded") != 0);
        r.c.job_step = false;
        CHECK_EQ(g_cmounts, 1);
        while (r.m->busy() && g_cmounts < 10) r.m->tick();
        CHECK_EQ(g_cmounts, 3);
        CHECK_STR(r.c.config, "Big");
        g_cmounts = 0;
        r.c.job_step = true;
        CHECK_EQ(ops_call(&r.c, "config.load", in, 1, &rr), OPE_OK);  // nothing waits: one call, one mount, no `more`
        r.c.job_step = false;
        CHECK(!rr.more);
        CHECK_EQ(g_cmounts, 1);
        CHECK(!r.c.media_restoring && r.c.mounts_ready);
    }
    {   // second review 5: the tick does not raise CoreCtx::job_step for config.load_job (it raises it for its own slots), so an operation queued on the executor ahead
        // of the menu's call does not run stepped
        CRig r;
        HostOs os;
        CoreLock lock(&os);
        Executor ex(&os, &lock, ops_of(&r.c), &r.c);
        CHECK(ex.start("exec", 0, 1 << 16));
        r.c.exec = &ex;
        r.pick_big();
        g_gate = 0;
        g_probe_step = -1;
        std::thread gate([&r] { OpResult rr; ops_call(&r.c, "lj.gate", 0, 0, &rr); });         // holds the executor
        for (int w = 0; w < 1500 && ex.queued() < 1; w++) { std::this_thread::sleep_for(std::chrono::milliseconds(1)); }
        std::thread probe([&r] { OpResult rr; ops_call(&r.c, "lj.probe", 0, 0, &rr); });      // a REST call, queued first
        for (int w = 0; w < 1500 && ex.queued() < 2; w++) { std::this_thread::sleep_for(std::chrono::milliseconds(1)); }
        std::thread menu([&r] { r.m->tick(); });                                                // the menu's call, queued behind it
        for (int w = 0; w < 1500 && ex.queued() < 3; w++) { std::this_thread::sleep_for(std::chrono::milliseconds(1)); }
        CHECK_EQ(ex.queued(), 3);
        g_gate = 1;
        gate.join();
        probe.join();
        menu.join();
        CHECK_EQ(g_probe_step.load(), 0);
        CHECK_EQ(g_cmounts, 1);                                      // and the slot was stepped all the same
        CHECK_EQ(r.m->progress(), 33);
        CHECK(!r.c.job_step);
        while (r.m->busy() && g_cmounts < 10) r.m->tick();           // the load ends here: its state is the base's and outlives the rig
        CHECK_EQ(g_cmounts, 3);
        r.c.exec = 0;
        ex.stop();
        os.join_all();
    }
    {   // second review 1: config.load_job from another door (POST /v1/ops, the remote UI's op intent, a library): with the menu closed it is refused and touches nothing.
        // Fourth review 4: every call carries the newest token, so only the guard of the menu (CoreCtx::menu_open, CoreCtx::menu_op) refuses it; then a wrong token
        // with both up
        CRig r;
        r.c.menu_open = false;
        const int32_t tok = config_job_token(&r.c);                  // the newest token: config.load_job takes no other
        CHECK(tok != 0);
        OpResult rr;
        OpIn in[3] = { in_str("name", "Big"), in_int("next", 0), in_int("token", tok) };
        CHECK_EQ(ops_call(&r.c, CONFIG_JOB_OP, in, 3, &rr), OPE_FAILED);          // the menu closed, no call of the menu under way
        CHECK_STR(rr.msg, "config.load_job is the menu's job; use config.load");
        CHECK(!rr.more);
        r.c.menu_op++;                                               // a call of the menu under way (as MenuOpScope has it), the menu closed: refused by CoreCtx::menu_open
        CHECK_EQ(ops_call(&r.c, CONFIG_JOB_OP, in, 3, &rr), OPE_FAILED);
        r.c.menu_op--;
        r.c.menu_open = true;                                        // the menu open, no call of the menu under way: refused by CoreCtx::menu_op
        CHECK_EQ(ops_call(&r.c, CONFIG_JOB_OP, in, 3, &rr), OPE_FAILED);
        r.c.menu_op++;                                               // both up, a token that is not 0 and not the job's: refused by the token
        in[2] = in_int("token", tok == 1 ? 2 : 1);
        CHECK_EQ(ops_call(&r.c, CONFIG_JOB_OP, in, 3, &rr), OPE_FAILED);
        CHECK_STR(rr.msg, "config.load_job is the menu's job; use config.load");
        r.c.menu_op--;
        CHECK_EQ(g_cmounts, 0);
        CHECK_STR(g_cart.c_str(), "/usb0/games/old.gba");            // the old cartridge is not let go
        CHECK(!r.c.media_restoring && r.c.mounts_ready);
        CHECK_STR(r.c.config, "");
        r.pick_big();                                                // the contrast: the same call made by the menu's own job goes through
        r.m->tick();
        CHECK_EQ(g_cmounts, 1);
        CHECK(r.m->busy());
        while (r.m->busy() && g_cmounts < 10) r.m->tick();
        CHECK_STR(r.c.config, "Big");
    }
    {   // second review 1: the menu is open and the person's job waits; a first call from another door (no call of the menu under way) is refused, the job goes on
        CRig r;
        r.pick_big();
        r.m->tick();
        CHECK_EQ(g_cmounts, 1);
        OpResult rr;
        OpIn in[3] = { in_str("name", "Big"), in_int("next", 0), in_int("token", 0) };
        CHECK_EQ(ops_call(&r.c, CONFIG_JOB_OP, in, 3, &rr), OPE_FAILED);
        CHECK(strstr(rr.msg, "the menu's job") != 0);
        in[1] = in_int("next", 1);                                   // nor can another door take the job's next chunk
        CHECK_EQ(ops_call(&r.c, CONFIG_JOB_OP, in, 3, &rr), OPE_FAILED);
        CHECK_EQ(g_cmounts, 1);
        CHECK(!g_ccancel_seen);
        CHECK(r.c.media_restoring && !r.c.mounts_ready);             // the person's load still waits
        r.m->tick();
        CHECK_EQ(r.m->progress(), 66);
        r.m->tick();
        CHECK(!r.m->busy());
        CHECK_EQ(g_cmounts, 3);
        CHECK_STR(g_cart.c_str(), "/usb0/games/big.gba");
        CHECK_STR(r.c.config, "Big");
        CHECK(r.m->take_pump_close());
    }
    {   // third review 3: a call queued on the executor right behind the menu's own runs while CoreCtx::menu_op is still up (the executor runs at the UI's priority and
        // takes the next request before ~MenuOpScope), the menu open: without the job's token it is refused, first or next, and the person's load goes on
        CRig r;
        r.pick_big();
        r.m->tick();
        CHECK_EQ(g_cmounts, 1);
        r.c.menu_op++;                                               // as MenuOpScope has it while that call runs
        OpResult rr;
        OpIn in[3] = { in_str("name", "Big"), in_int("next", 0), in_int("token", 0) };
        CHECK_EQ(ops_call(&r.c, CONFIG_JOB_OP, in, 3, &rr), OPE_FAILED);
        CHECK_STR(rr.msg, "config.load_job is the menu's job; use config.load");
        in[1] = in_int("next", 1);
        CHECK_EQ(ops_call(&r.c, CONFIG_JOB_OP, in, 3, &rr), OPE_FAILED);
        CHECK_EQ(ops_call(&r.c, CONFIG_JOB_OP, in, 2, &rr), OPE_ARG);   // no token at all: the registry refuses, the handler does not run
        CHECK(strstr(rr.msg, "\"token\" is missing") != 0);
        r.c.menu_op--;
        CHECK_EQ(g_cmounts, 1);
        CHECK(!g_ccancel_seen);
        CHECK(r.c.media_restoring && !r.c.mounts_ready);             // the person's load still waits
        CHECK(r.m->busy());
        r.m->tick();                                                 // the menu's own call carries the token
        CHECK_EQ(r.m->progress(), 66);
        r.m->tick();
        CHECK(!r.m->busy());
        CHECK_EQ(g_cmounts, 3);
        CHECK_STR(g_cart.c_str(), "/usb0/games/big.gba");
        CHECK_STR(r.c.config, "Big");
        CHECK(r.m->take_pump_close());
    }
    {   // second review 6: a slot that makes no progress is cancelled by the base (review 13); the status names the reason in one short line
        CRig r;
        g_cstuck = true;
        r.pick_big();
        while (r.m->busy() && g_cmounts < 600) r.m->tick();
        CHECK(!r.m->busy());
        CHECK_EQ(g_cmounts, 257);                                    // 256 answers without progress (the first counts, as at the start), then the call with the cancel
        CHECK(g_ccancel_seen && g_cart.empty());
        CHECK_STR(r.m->status(), "Cancelled: Load config (no progress)");
        CHECK(!r.m->take_pump_close());
        CHECK_STR(r.c.config, "");
        g_cstuck = false;
    }
    {   // S4, D4 (self-review S5; final review B2): the start with the config Big (config_start, the settings read from its file, boot_start): <- cancels the restore
        // of its stored program; the slot stays empty, so a core that needs a program has none (test_needs_program_hooks: BOOT_WAITING_PROGRAM, held), the menu opens at
        // its Library, and the config's file keeps its key (after a write-back pass too)
        CRig r;
        r.d.needs_program = "Choose a .gba file in Library (F3)";
        r.d.nroms = 0;                                               // no ROM to wait for: boot_start goes straight to the settings and the mounts
        r.c.program_loaded = false;
        r.c.started = false;
        r.c.mounts_ready = false;
        config_start(&r.c, "Big");                                   // as the host's hand-over page names it (T198 D7)
        CHECK_STR(r.c.config, "Big");
        CHECK_STR(r.c.settings_path, "/sd/cores/configs/Big.cfg");
        Settings *cs = new Settings(r.d.settings, r.d.nsettings, r.d.store, &r.fs, r.c.settings_path, 0);     // the settings of the run are the config's file (run.cc)
        cs->load();
        r.c.settings = cs;
        g_cart.clear();
        CancelUi ui;
        CHECK_EQ(boot_start(&r.c, &ui), BOOT_WAITING_PROGRAM);
        CHECK_EQ(ui.reads, 1);
        CHECK_EQ(g_cmounts, 2);                                      // the first chunk, then the call that lets go
        CHECK(g_ccancel_seen && g_cart.empty());
        CHECK(!r.c.program_loaded && !r.c.started);
        CHECK(r.c.notice_pending && strstr(r.c.notice, "Cart: /usb0/games/big.gba (cancelled)") != 0);
        CHECK(r.c.mounts_ready && !r.c.job_step && !r.c.job_cancel);
        CHECK(r.fs.text("/sd/cores/configs/Big.cfg").find("Mount Cart=/usb0/games/big.gba") != std::string::npos);
        mounts_pass(&r.c);                                           // writeback.poll
        CHECK(r.fs.text("/sd/cores/configs/Big.cfg").find("Mount Cart=/usb0/games/big.gba") != std::string::npos);
        r.m->open();
        CHECK(r.m->browsing());                                      // MenuCtl::open: a core that waits for a program opens in the browser
        r.c.settings = r.st;
        delete cs;
        r.c.config[0] = 0;
    }
    {   // final review A6: the slot finishes its load after <- (it ignores two cancels) and cannot be emptied: the job ends red with the eject's reason, as a slot the config
        // cannot let go does (config_slot_done); the config is not taken over
        CRig r;
        r.pick_big();
        r.m->tick();
        r.m->key(KEY_ESCAPE);
        g_cignore = 2;
        g_ceject_fail = true;
        while (r.m->busy() && g_cmounts < 10) r.m->tick();
        CHECK(!r.m->busy());
        CHECK_EQ(g_cmounts, 3);
        CHECK_STR(g_cart.c_str(), "/usb0/games/big.gba");            // the slot keeps the medium
        CHECK_STR(r.m->status(), "the cartridge is locked");
        CHECK(r.m->status_bad());
        CHECK(!r.m->take_pump_close());
        CHECK_STR(r.c.config, "");
        CHECK(!r.c.media_restoring && r.c.mounts_ready);
        g_ceject_fail = false;
    }
    {   // final review A9: a slot that reads <- and ignores it, but moves its percentage on every few chunks, is stopped all the same: after <- every SLOT_MORE answer counts
        CRig r;
        g_cchunks = 1000;                                            // the percentage moves every 10 chunks: progress, so no stall before <-
        r.pick_big();
        r.m->tick();
        r.m->key(KEY_ESCAPE);
        g_cignore = 100000;
        while (r.m->busy() && g_cmounts < 2000) r.m->tick();
        CHECK(!r.m->busy());
        CHECK_EQ(g_cmounts, 1 + STEP_STALL_MAX);                     // the first chunk, then 256 calls with the cancel
        CHECK_STR(r.m->status(), "Cancelled: Load config");
        CHECK(g_cart.empty());
        CHECK_STR(r.c.config, "");
        g_cignore = 0;
        g_cchunks = 3;
    }
}

int main()
{
    setvbuf(stdout, 0, _IONBF, 0);
    // ---- S1: Play in the Library
    {
        Rig r;
        r.sheet();
        CHECK(r.go_to("Play"));
        CHECK_EQ(r.m->key(KEY_RETURN), MenuCtl::R_REDRAW);           // not R_CLOSE: the job closes the menu when the load is in
        CHECK(r.m->busy());
        CHECK_EQ(g_calls, 0);                                        // the menu's tick calls the operation, one chunk at a time
        CHECK_STR(r.m->status(), "<- cancels");                      // D5: the cancel key stands in the status line
        CHECK_STR(r.left(0).c_str(), "Loading big.gba");
        CHECK_STR(r.right(0).c_str(), "0%");
        CHECK_STR(r.sub(0).c_str(), "[--------------------]");      // the bar alone, no "<- cancels" in the progress text
        CHECK_EQ(r.m->key('a'), MenuCtl::R_NONE);                    // keys wait while it works
        CHECK(r.m->tick());
        CHECK_EQ(g_calls, 1);
        CHECK_STR(g_file.c_str(), "/usb0/games/big.gba");
        CHECK(r.m->busy());
        CHECK_EQ(r.m->progress(), 33);
        CHECK_STR(r.left(0).c_str(), "Loading big.gba");
        CHECK_STR(r.right(0).c_str(), "33%");
        CHECK_STR(r.sub(0).c_str(), "[######--------------]");
        CHECK_STR(r.m->status(), "<- cancels");
        CHECK(!r.m->take_pump_close());
        r.m->tick();
        CHECK_EQ(r.m->progress(), 66);
        CHECK(r.m->busy());
        r.m->tick();                                                 // the last chunk: no `more`
        CHECK_EQ(g_calls, 3);
        CHECK_EQ(g_step_calls, 3);                                   // every call was a step (CoreCtx::job_step)
        CHECK(!r.m->busy());
        CHECK(!r.c.job_step);
        CHECK_STR(g_loaded.c_str(), "/usb0/games/big.gba");
        CHECK_STR(r.m->status(), "Play: big.gba");                   // as the action without job says it
        CHECK(!r.m->status_bad());
        CHECK(r.m->take_pump_close());                               // closes_menu: the menu closes once the load is in
    }
    // ---- S4: <- between two chunks, and before the first
    {
        Rig r;
        g_calls = g_step_calls = g_chunk = 0;
        g_cancel_seen = false;
        g_loaded.clear();
        r.sheet();
        CHECK(r.go_to("Play"));
        r.m->key(KEY_RETURN);
        r.m->tick();
        CHECK(r.m->busy());
        CHECK_EQ(r.m->key(KEY_ESCAPE), MenuCtl::R_REDRAW);
        CHECK(r.m->busy());                                          // dropped by the next tick, which calls the operation with the cancel
        r.m->tick();
        CHECK(!r.m->busy());
        CHECK_EQ(g_calls, 2);
        CHECK(g_cancel_seen);
        CHECK(g_loaded.empty());                                     // D4: the slot is empty
        CHECK_STR(r.m->status(), "Cancelled: Play");
        CHECK(!r.m->take_pump_close());                              // no close after a cancel
        CHECK(!r.c.job_cancel);
        g_calls = 0;
        r.sheet();
        CHECK(r.go_to("Play"));
        r.m->key(KEY_RETURN);
        CHECK_EQ(r.m->key(KEY_ESCAPE), MenuCtl::R_REDRAW);
        r.m->tick();
        CHECK(!r.m->busy());
        CHECK_EQ(g_calls, 0);                                        // nothing was called
        CHECK_STR(r.m->status(), "Cancelled: Play");
        CHECK(!r.m->take_pump_close());
    }
    // ---- S5: the action without job runs at once, in one call
    {
        Rig r;
        g_calls = g_plain = 0;
        r.sheet();
        CHECK(r.go_to("Plain"));
        r.m->key(KEY_RETURN);
        CHECK(!r.m->busy());
        CHECK_EQ(g_plain, 1);
        CHECK_EQ(g_calls, 0);
        CHECK_STR(r.m->status(), "Plain: big.gba");
    }
    // ---- S2: the slot's "Mount from Library..." runs Play, and so the same job
    {
        Rig r;
        g_calls = g_step_calls = g_chunk = 0;
        g_loaded.clear();
        r.m->key(KEY_F1);
        CHECK(r.go_to("Cartridge"));
        r.m->key(KEY_RETURN);                                        // the page of the slot
        CHECK(r.go_to("Mount from Library..."));
        r.m->key(KEY_RETURN);                                        // the Library, listing .gba
        for (int i = 0; i < 8 && strcmp(r.m->title(), "/"); i++) r.m->key(KEY_LEFT);
        if (r.go_to("usb0/")) r.m->key(KEY_RETURN);
        if (r.go_to("games/")) r.m->key(KEY_RETURN);
        CHECK(r.go_to("big.gba"));
        r.m->key(KEY_RETURN);                                        // RETURN runs the slot's mount action
        CHECK(r.m->busy());
        CHECK_STR(r.left(0).c_str(), "Loading big.gba");
        while (r.m->busy() && g_calls < 10) r.m->tick();
        CHECK_EQ(g_calls, 3);
        CHECK_EQ(g_step_calls, 3);
        CHECK_STR(g_loaded.c_str(), "/usb0/games/big.gba");
        CHECK(r.m->take_pump_close());
    }
    // ---- second review 3: the executor's queue is full when a tick calls Play's operation: the handler did not run, the next pass calls again, the load completes (before,
    // the job ended red and the library kept its partial load)
    {
        Rig r;
        g_calls = g_step_calls = g_chunk = 0;
        g_loaded.clear();
        HostOs os;
        CoreLock lock(&os);
        Executor ex(&os, &lock, ops_of(&r.c), &r.c);
        CHECK(ex.start("exec", 0, 1 << 16));
        r.c.exec = &ex;
        r.sheet();
        CHECK(r.go_to("Play"));
        r.m->key(KEY_RETURN);
        CHECK(r.m->tick());
        CHECK_EQ(g_calls, 1);
        g_gate = 0;
        std::vector<std::thread> callers;
        for (int i = 0; i < EXEC_SLOTS; i++) {
            callers.emplace_back([&r] { OpResult rr; ops_call(&r.c, "lj.gate", 0, 0, &rr); });
            for (int w = 0; w < 1500 && ex.queued() < i + 1; w++) { std::this_thread::sleep_for(std::chrono::milliseconds(1)); }
        }
        CHECK_EQ(ex.queued(), EXEC_SLOTS);
        CHECK(!r.m->tick());                                         // OPE_BUSY: Play's operation did not run
        CHECK(r.m->busy());
        CHECK_EQ(g_calls, 1);
        CHECK_STR(r.m->status(), "<- cancels");
        CHECK(!r.m->status_bad());
        g_gate = 1;
        for (auto &t : callers) { t.join(); }
        while (r.m->busy() && g_calls < 10) r.m->tick();
        CHECK_EQ(g_calls, 3);                                        // the next call went on where the load was
        CHECK_EQ(g_step_calls, 3);
        CHECK_STR(g_loaded.c_str(), "/usb0/games/big.gba");
        CHECK_STR(r.m->status(), "Play: big.gba");
        CHECK(r.m->take_pump_close());
        r.c.exec = 0;
        ex.stop();
        os.join_all();
    }
    // ---- third review 2: a job's handler that answers OPE_BUSY itself (a refusal, as app.open's) ends the job red with its reason and is not called again; only the
    // executor's own full queue (OpResult::queue_full) is made again. Without an executor (the registry's call) and through the executor's queue.
    for (int with_exec = 0; with_exec < 2; with_exec++) {
        Rig r;
        g_busy_calls = 0;
        HostOs os;
        CoreLock lock(&os);
        Executor ex(&os, &lock, ops_of(&r.c), &r.c);
        if (with_exec) {
            CHECK(ex.start("exec", 0, 1 << 16));
            r.c.exec = &ex;
        }
        acts[0].op = "lj.busy";                                      // Play's operation refuses with OPE_BUSY
        r.sheet();
        CHECK(r.go_to("Play"));
        r.m->key(KEY_RETURN);
        CHECK(r.m->busy());
        CHECK(r.m->tick());
        CHECK_EQ(g_busy_calls, 1);
        CHECK(!r.m->busy());
        CHECK_STR(r.m->status(), "the drive is busy");
        CHECK(r.m->status_bad());
        CHECK(!r.m->take_pump_close());
        CHECK(!r.m->tick());                                         // the job is over: nothing is called again
        CHECK_EQ(g_busy_calls, 1);
        if (with_exec) {
            r.c.exec = 0;
            ex.stop();
            os.join_all();
        }
    }
    // ---- self-review S2: a cancel the operation takes one call late: still "Cancelled: Play", no close; the status says "Cancelling ..." until the job ends
    {
        Rig r;
        g_calls = g_step_calls = g_chunk = 0;
        g_cancel_seen = g_late_pending = false;
        g_loaded.clear();
        r.sheet();
        CHECK(r.go_to("Play"));
        r.m->key(KEY_RETURN);
        r.m->tick();
        CHECK_EQ(r.m->key(KEY_ESCAPE), MenuCtl::R_REDRAW);
        g_late = 1;
        r.m->tick();                                                 // the flag read and cleared, one more chunk, `more`
        CHECK(r.m->busy());
        CHECK(!r.c.job_cancel);
        CHECK_STR(r.m->status(), "Cancelling ...");                  // not "<- cancels": <- was pressed
        r.m->tick();                                                 // lets go now; CoreCtx::job_cancel is down in this call
        CHECK(!r.m->busy());
        CHECK_EQ(g_calls, 3);
        CHECK(g_cancel_seen && g_loaded.empty());
        CHECK_STR(r.m->status(), "Cancelled: Play");
        CHECK(!r.m->take_pump_close());
        g_late = 0;
    }
    // ---- self-review S4: the menu closes while Play's load is half in
    {
        Rig r;
        g_calls = g_step_calls = g_chunk = 0;
        g_cancel_seen = false;
        g_loaded.clear();
        r.c.menu_open = true;
        r.sheet();
        CHECK(r.go_to("Play"));
        r.m->key(KEY_RETURN);
        r.m->tick();
        CHECK_EQ(g_calls, 1);
        mounts_pass(&r.c);                                           // the contrast: with the menu open the pass calls nothing
        CHECK_EQ(g_calls, 1);
        r.c.menu_open = false;                                       // a library's exit_to_machine
        mounts_pass(&r.c);                                           // writeback.poll
        CHECK_EQ(g_calls, 2);
        CHECK(g_cancel_seen && g_loaded.empty());                    // Play was called with the cancel and let go
        CHECK(!r.c.job_step && !r.c.job_cancel);
        mounts_pass(&r.c);                                           // once
        CHECK_EQ(g_calls, 2);
        r.c.menu_open = true;
        r.m->open();
        CHECK(r.m->busy());
        CHECK(r.m->tick());
        CHECK(!r.m->busy());
        CHECK_EQ(g_calls, 2);                                        // the job's end makes no call
        CHECK_STR(r.m->status(), "Cancelled: Play (the menu closed)");
        CHECK(!r.m->take_pump_close());
        r.sheet();                                                   // a job whose first call has not run when the menu closes: nothing is half in, the pass calls nothing
        CHECK(r.go_to("Play"));                                      // and ends the job (final review A3: noted from its start): the menu opened again says so
        r.m->key(KEY_RETURN);
        r.c.menu_open = false;
        mounts_pass(&r.c);
        CHECK_EQ(g_calls, 2);
        r.c.menu_open = true;
        r.m->open();
        CHECK(r.m->tick());
        CHECK(!r.m->busy());
        CHECK_EQ(g_calls, 2);
        CHECK_STR(r.m->status(), "Cancelled: Play (the menu closed)");
        r.sheet();                                                   // Play again runs to its end
        CHECK(r.go_to("Play"));
        r.m->key(KEY_RETURN);
        while (r.m->busy() && g_calls < 10) r.m->tick();
        CHECK_EQ(g_calls, 5);
        CHECK_STR(g_loaded.c_str(), "/usb0/games/big.gba");
        CHECK(r.m->take_pump_close());
        r.c.menu_open = false;
        mounts_pass(&r.c);                                           // the job is over: nothing noted any more
        CHECK_EQ(g_calls, 5);
    }
    // ---- self-review, final review A8: the end of Play's job closes run_action's pend bracket. Its first call finds its file still being fetched (an /Online file)
    // and fails: Play is pending and the menu runs it again
    {
        Rig r;
        g_calls = g_step_calls = g_chunk = 0;
        g_loaded.clear();
        g_fetch_first = true;
        r.sheet();
        CHECK(r.go_to("Play"));
        r.m->key(KEY_RETURN);
        CHECK(r.m->tick());
        CHECK(!r.m->busy());
        CHECK_EQ(g_calls, 1);
        CHECK_STR(r.m->status(), "Downloading the file: open it again in a moment");   // the action waits for its file
        CHECK(!r.m->take_pump_close());
        CHECK(!r.fs.fl_);                                            // the flag is taken
        r.io.t += 400;
        r.m->pump(true);                                             // pend_tick runs Play again: a new job
        CHECK(r.m->busy());
        while (r.m->busy() && g_calls < 10) r.m->tick();
        CHECK_EQ(g_calls, 4);
        CHECK_STR(r.m->status(), "Play: big.gba");
        CHECK(r.m->take_pump_close());
    }
    {   // final review A8: an /Online file opened on another task while Play's job loads (the flag goes up during its last chunk) is not Play's: the load ends, the menu
        // closes, nothing is run again
        Rig r;
        g_calls = g_step_calls = g_chunk = 0;
        g_loaded.clear();
        g_fetch_last = true;
        r.sheet();
        CHECK(r.go_to("Play"));
        r.m->key(KEY_RETURN);
        while (r.m->busy() && g_calls < 10) r.m->tick();
        g_fetch_last = false;
        CHECK_EQ(g_calls, 3);
        CHECK_STR(r.m->status(), "Play: big.gba");
        CHECK(r.m->take_pump_close());
        CHECK(!r.fs.fl_);                                            // taken at the job's end all the same
        r.io.t += 400;
        r.m->pump(true);
        CHECK(!r.m->busy());
        CHECK_EQ(g_calls, 3);
    }
    {   // final review A7: the first call opened a file still being fetched and answered `more`; <-, and the next call fails: the job ends red and Play is not run again
        Rig r;
        g_calls = g_step_calls = g_chunk = 0;
        g_loaded.clear();
        g_fetch_more = true;
        r.sheet();
        CHECK(r.go_to("Play"));
        r.m->key(KEY_RETURN);
        r.m->tick();
        g_fetch_more = false;
        CHECK(r.m->busy());
        r.m->key(KEY_ESCAPE);
        g_fail_cancel = true;
        r.m->tick();
        g_fail_cancel = false;
        CHECK(!r.m->busy());
        CHECK_EQ(g_calls, 2);
        CHECK_STR(r.m->status(), "the card was removed");
        CHECK(r.m->status_bad());
        CHECK(!r.m->action_pending());
        r.io.t += 400;
        r.m->pump(true);
        CHECK(!r.m->busy());
        CHECK_EQ(g_calls, 2);                                        // not run again
        g_chunk = 0;
    }
    {   // final review A2: Play reads <- and ignores it, and answers `more` on every call: after STEP_STALL_MAX calls since <- the job ends, the menu stays open and takes
        // keys again (KS_BUSY swallowed every key, the Menu key too)
        Rig r;
        g_calls = g_step_calls = g_chunk = 0;
        g_loaded.clear();
        g_deaf = true;
        r.sheet();
        CHECK(r.go_to("Play"));
        r.m->key(KEY_RETURN);
        r.m->tick();
        CHECK_EQ(r.m->key(KEY_MENU), MenuCtl::R_NONE);               // busy: no key leaves
        r.m->key(KEY_ESCAPE);
        while (r.m->busy() && g_calls < 1000) r.m->tick();
        g_deaf = false;
        CHECK(!r.m->busy());
        CHECK_EQ(g_calls, 1 + STEP_STALL_MAX);
        CHECK_STR(r.m->status(), "Cancelled: Play (no answer to the cancel)");
        CHECK(!r.m->take_pump_close());
        CHECK(!r.c.job_cancel && !r.c.job_step);
        CHECK(r.m->key(KEY_F1) != MenuCtl::R_NONE);                  // keys work again
        r.io.t += 400;
        r.m->pump(true);
        CHECK(!r.m->busy());
        CHECK_EQ(g_calls, 1 + STEP_STALL_MAX);
        g_chunk = 0;
    }
    {   // final review A3: from Play's start (before its first call) to its end, config.save and config.load from another door are refused: the slot is half in, or will
        // be; after the end the same save goes through
        Rig r;
        g_calls = g_step_calls = g_chunk = 0;
        g_loaded.clear();
        r.c.menu_open = true;                                        // the run loop's flag while the menu is on the screen (a closed menu would end the job)
        snprintf(r.c.cfg_path, sizeof(r.c.cfg_path), "/sd/cores/loadjob.cfg");
        r.fs.put_text("/sd/cores/configs/Other.cfg", "[Test Settings]\n");
        r.sheet();
        CHECK(r.go_to("Play"));
        r.m->key(KEY_RETURN);
        OpResult rr;
        OpIn save[1] = { in_str("name", "Mid") }, load[1] = { in_str("name", "Other") };
        CHECK_EQ(ops_call(&r.c, "config.save", save, 1, &rr), OPE_FAILED);        // before the first call
        CHECK_STR(rr.msg, "big.gba is being loaded. Save when it is in, or cancel it.");
        r.m->tick();
        CHECK_EQ(ops_call(&r.c, "config.save", save, 1, &rr), OPE_FAILED);        // half in
        CHECK_EQ(ops_call(&r.c, "config.load", load, 1, &rr), OPE_FAILED);
        CHECK_STR(rr.msg, "big.gba is being loaded. Wait until it is in, or cancel it.");
        CHECK(!r.fs.has("/sd/cores/configs/Mid.cfg"));
        CHECK_STR(r.c.config, "");
        while (r.m->busy() && g_calls < 10) r.m->tick();
        CHECK_EQ(g_calls, 3);
        CHECK_STR(g_loaded.c_str(), "/usb0/games/big.gba");
        CHECK_EQ(ops_call(&r.c, "config.save", save, 1, &rr), OPE_OK);            // the contrast: the job is over
        CHECK(r.fs.has("/sd/cores/configs/Mid.cfg"));
    }
    {   // <- before the first chunk: the job's end takes the flag of a file being fetched (pend_end) and runs nothing again
        Rig r;
        g_calls = g_step_calls = g_chunk = 0;
        r.sheet();
        CHECK(r.go_to("Play"));
        r.m->key(KEY_RETURN);
        r.fs.fl_ = true;                                             // a file below /Online began to be fetched since the job started
        r.m->key(KEY_ESCAPE);
        r.m->tick();
        CHECK(!r.m->busy());
        CHECK_STR(r.m->status(), "Cancelled: Play");
        CHECK(!r.fs.fl_);
        r.io.t += 400;
        r.m->pump(true);
        CHECK(!r.m->busy());
        CHECK_EQ(g_calls, 0);
    }
    config_job_tests();
    desc_check_tests();
    DONE("test_loadjob");
}
