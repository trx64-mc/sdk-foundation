// T298 (docs/specs/T298-needs-program-hooks-core.md, S1-S8): a hooks core (CoreDesc::hooks_lib) that declares needs_program starts once its program slot holds a program. The slot's three
// calls and the operations that fill and empty it are the fixture's, as a library's are; the descriptor, the start, the configs and the operations are the real ones. S6: a core with its
// own code (no hooks library) sets program_loaded itself and the base leaves the flag alone.
// T312 (S4, D4; self-review S5): a stored program whose slot loads in steps, cancelled with <- at the start, leaves the core held (BOOT_WAITING_PROGRAM) and the stored key in place.
// T312 final review: A1 Play's operation in steps on a held core syncs the program slot after its last chunk only: no release, no Mount key while the load is half in.
//   A4 a config load cancelled after it filled the program slot of a core that never started releases it once and stores nothing (D7). A5 while a config load waits an
//   operation that changes a slot (a file action's, a media slot's eject) is refused, another runs, and an apply of "Persist medium mounts" stores after the load.
#include <string>
#include <vector>
#include <unistd.h>
#include "hostos.h"
#include "check.h"
#include "fakes.h"
#include "boot.h"
#include "settings.h"
#include "ops_glue.h"
#include "mediamounts.h"
#include "core_hooks.h"

const CoreDesc *const core_table[] = { 0 };

// T354 D16 (T333 D7): what REST and a library hold on keys and joystick lines goes at a reset, once, at the operation (boot.cc), with the REST routes in the image or not. The unit counts the
// calls of the kernel's release (restinput.cc on the board); the weak stub of board_stubs.cc does nothing.
static int g_input_released;
void restinput_release_all(void) { g_input_released++; }

static std::string g_slot[2];
static int g_holds, g_releases, g_spec_calls;
static int fx_init(CoreCtx *c, char *, int) { g_holds++; c->io->mode_reset(true); return 0; }
static int fx_release(CoreCtx *c, char *, int) { g_releases++; c->io->mode_reset(false); return 0; }
static const char *const names1[] = { "Cartridge" };
static const char *const names2[] = { "Cartridge", "Disk" };
static const char *fx_spec(CoreCtx *, int i) { g_spec_calls++; return g_slot[i].empty() ? 0 : g_slot[i].c_str(); }
static int fx_mount(CoreCtx *c, int i, const char *spec, char *, int) { g_slot[i] = spec; mount_notify(c, i); return 0; }
static int fx_eject(CoreCtx *c, int i, char *, int) { g_slot[i].clear(); mount_notify(c, i); return 0; }
static const MountSlots slots1 = { 1, names1, fx_spec, fx_mount, fx_eject };
// T312: a slot that loads in three chunks while c->job_step is set and lets go of its partial load on c->job_cancel (as a hooks library's slot_mount with slot_steps)
static int g_chunk;
static bool g_step_cancelled;
static int fx_mount_step(CoreCtx *c, int i, const char *spec, char *, int)
{
    if (c->job_step) {
        if (c->job_cancel) {
            c->job_cancel = false;
            g_step_cancelled = true;
            g_chunk = 0;
            g_slot[i].clear();
            return 0;
        }
        if (g_chunk++ == 0) {
            g_slot[i].clear();
        }
        c->job_pct = g_chunk * 100 / 3;
        if (g_chunk < 3) {
            return SLOT_MORE;
        }
        g_chunk = 0;
    }
    g_slot[i] = spec;
    return 0;
}
static const MountSlots slots_step = { 1, names1, fx_spec, fx_mount_step, fx_eject, true };
static const MountSlots slots2 = { 2, names2, fx_spec, fx_mount, fx_eject };
// final review A4, A5: the Cartridge (the program) in one call, the Disk in three chunks while c->job_step is set
static int fx_mount_disk(CoreCtx *c, int i, const char *spec, char *m, int n) { return i == 1 ? fx_mount_step(c, i, spec, m, n) : fx_mount(c, i, spec, m, n); }
static const MountSlots slots_disk = { 2, names2, fx_spec, fx_mount_disk, fx_eject, true };
static const MediaSlot media_cart[] = { { "Cartridge", "fx.cart", 0, 0, 0, 0, ".gb,.gbc", "Run", 0, 0 } };
static const MediaSlot media_other[] = { { "Disk", "fx.disk", 0, 0, 0, 0, ".dsk", "Mount", 0, 0 } };
static const MediaSlot media_both[] = { { "Cartridge", "fx.cart", "fx.off", 0, 0, 0, ".gb,.gbc", "Run", 0, 0 }, { "Disk", "fx.disk", 0, 0, 0, 0, ".dsk", "Mount", 0, 0 } };
static const OpBind run_bind[] = { B_FILE("path") };
static const FileAction run_act[] = { { "Run", "fx.run", run_bind, 1, true } };
static const FileType gb_type[] = { { ".gb", run_act, 1 } };

static int op_run(CoreCtx *c, const OpArgs &a, OpOut &) { return fx_mount(c, 0, a.s(0), 0, 0); }       // the file action's operation: it fills the slot and tells the base
static int op_nop(CoreCtx *, const OpArgs &, OpOut &) { return 0; }
static int op_off(CoreCtx *c, const OpArgs &, OpOut &) { return fx_eject(c, 0, 0, 0); }
// final review A1: Play as the menu's job (`job = true`): three chunks while c->job_step is set. It fills the slot from the first chunk on, as a library whose slot_spec
// tells a load half in would (core_hooks.h asks 0 until the last chunk): the base must not take the slot for a program before the last chunk all the same
static int g_play_chunk;
static int op_play(CoreCtx *c, const OpArgs &a, OpOut &o)
{
    if (!c->job_step) {
        return fx_mount(c, 0, a.s(0), 0, 0);
    }
    if (g_play_chunk++ == 0) {
        g_slot[0] = a.s(0);
        c->mounts_dirty[0] = 1;                       // a hooks library marks the slot (libsvc.cc mount_notify): stored at the next write-back pass, none runs here
    }
    c->job_pct = g_play_chunk * 100 / 3;
    if (g_play_chunk < 3) {
        o.more = true;
        return 0;
    }
    g_play_chunk = 0;
    return 0;
}
static const char *st_cart(CoreCtx *) { return 0; }
static const ArgSpec run_args[] = { ARG_PATH("path") };
static void contribute(OpRegistry &r)
{
    r.contributor("fx");
    r.add_op("fx.run", run_args, 1, op_run);
    r.add_op("fx.play", run_args, 1, op_play);
    r.add_op("fx.off", 0, 0, op_off);
    r.add_op("fx.nop", 0, 0, op_nop);
    r.add_state("fx.cart", st_cart);
    r.add_state("fx.disk", st_cart);
}

static CoreDesc make(bool hooks, bool needs, const MountSlots *ms, const MediaSlot *media)
{
    CoreDesc d;
    memset(&d, 0, sizeof(d));
    strcpy(d.id, "FXG_");
    d.cor_name = d.title = "Fixture";
    d.short_title = "FXG";
    d.folder = d.store = "fxg";
    d.init = fx_init;
    d.release = fx_release;
    d.reset_ms = 1;
    d.register_ops = contribute;
    d.mount_slots = ms;
    d.media = media;
    d.nmedia = 1;
    d.hooks_lib = hooks ? "fx" : 0;
    d.needs_program = needs ? "Choose a .gb file in Library (F3)" : 0;
    d.program_ext = needs ? ".gb" : 0;
    return d;
}

struct Ui : BootUi {
    void message(const char *, const char *, bool) { }
    void clear() { }
    void tick() { printf("FAIL boot_start waits for a ROM\n"); exit(1); }
};

// The boot screen of a stepped restore whose first key read is <- (BootUi::keys)
struct CancelUi : BootUi {
    int reads = 0;
    void message(const char *, const char *, bool) { }
    void clear() { }
    void tick() { }
    void keys(bool *leave, bool *cancel) { reads++; *leave = false; *cancel = true; }
};

struct Run {
    FakeFs &fs;
    FakeIo io;
    CoreDesc desc;
    Setting items[SETTINGS_MAX];
    CoreCtx c;
    Settings *st;
    Ui ui;
    Run(FakeFs &f, const CoreDesc &base) : fs(f)
    {
        memset(&c, 0, sizeof(c));
        const char *why = persist_extend(&base, &desc, items);
        CHECK(!why);
        c.desc = &desc;
        c.io = &io;
        c.fs = &fs;
        st = new Settings(desc.settings, desc.nsettings, desc.store, &fs, "/usb0/cores/fxg/fxg.cfg", 0);
        st->load();
        c.settings = st;
        snprintf(c.cfg_path, sizeof(c.cfg_path), "/usb0/cores/fxg/fxg.cfg");
        c.mount_changed = mounts_engine_changed;
        g_holds = g_releases = 0;
    }
    ~Run() { delete st; }
    BootResult boot() { return boot_start(&c, &ui); }
    int op(const char *name, const OpIn *in, int n, char *msg = 0, int msglen = 0)
    {
        OpResult res;
        int rc = ops_call(&c, name, in, n, &res);
        if (msg) snprintf(msg, msglen, "%s", res.msg);
        return rc;
    }
    int run_file(const char *path) { OpIn in = in_str("path", path); return op("fx.run", &in, 1); }
    int set(const char *key, const char *value)
    {
        OpIn in[2] = { in_str("key", key), in_str("value", value) };
        return op("settings.set", in, 2);
    }
    bool closable() const { return !(c.desc->needs_program && !c.program_loaded); }       // a COPY of MenuCtl::closable (menuctl.cc:344), not a call of it: no MenuCtl is built in this unit, so a change there is not seen here
};

// What fn prints to the console (stdout), for the one line S8 promises.
template <class F> static std::string console(F fn)
{
    fflush(stdout);
    int saved = dup(1);
    FILE *f = tmpfile();
    dup2(fileno(f), 1);
    fn();
    fflush(stdout);
    dup2(saved, 1);
    close(saved);
    std::string out;
    char buf[256];
    rewind(f);
    for (size_t n; (n = fread(buf, 1, sizeof(buf), f)) > 0;) {
        out.append(buf, n);
    }
    fclose(f);
    return out;
}

int main()
{
    setvbuf(stdout, 0, _IONBF, 0);
    char msg[240];
    const CoreDesc hooks = make(true, true, &slots1, media_cart);

    {   // S1, S2, S5: held, a program arrives by an operation, is ejected, comes again
        g_slot[0].clear();
        FakeFs fs;
        Run r(fs, hooks);
        CHECK_EQ(r.boot(), BOOT_WAITING_PROGRAM);
        CHECK(!r.c.program_loaded);
        CHECK(!r.c.started);
        CHECK(!r.closable());
        CHECK_STR(r.c.desc->needs_program, "Choose a .gb file in Library (F3)");           // the status text of the menu (MenuCtl::open_menu sets it from this member); no MenuCtl is built here
        CHECK_EQ(g_releases, 0);
        CHECK_EQ(r.run_file("/usb0/a.gb"), OPE_OK);
        CHECK(r.c.program_loaded);
        CHECK(r.c.started);
        CHECK(r.closable());
        CHECK_EQ(g_releases, 1);
        const int in0 = g_input_released;
        CHECK_EQ(r.op("machine.cold_reset", 0, 0), OPE_OK);                             // a reset is allowed now, and releases once more
        CHECK_EQ(g_releases, 2);
        CHECK_EQ(g_input_released, in0 + 1);                                            // T354 D16: and lets go of the input REST and a library hold, once
        int holds = g_holds;
        CHECK_EQ(r.op("fx.off", 0, 0), OPE_OK);
        CHECK(!r.c.program_loaded);
        CHECK(r.c.started);                                                             // as the NES's eject leaves it: held, not "not started"
        CHECK_EQ(g_holds - holds, 1);
        CHECK(!r.closable());
        const int in1 = g_input_released;
        CHECK(r.op("machine.cold_reset", 0, 0, msg, sizeof(msg)) != OPE_OK);            // need_program refuses
        CHECK_EQ(g_releases, 2);
        CHECK_EQ(g_input_released, in1);                                                // a reset that did not run lets go of nothing
        CHECK_EQ(r.run_file("/usb0/b.gb"), OPE_OK);
        CHECK(r.c.program_loaded);
        CHECK_EQ(g_releases, 3);
        const int in2 = g_input_released;
        CHECK_EQ(r.op("machine.warm_reset", 0, 0), OPE_OK);                             // the fixture has no warm hook: the warm reset runs the cold one, and lets go once, not twice
        CHECK_EQ(g_input_released, in2 + 1);
        CHECK_EQ(g_releases, 4);
        g_releases--;                                                                   // the count below goes on as before this check
        CHECK_EQ(r.run_file("/usb0/c.gb"), OPE_OK);                                     // another program while one runs: the library's own business, no second start
        CHECK_EQ(g_releases, 3);
        printf("needs_program_hooks: S1 S2 S5 held, started by the mount, held again by the eject, started again\n");
    }
    {   // S3: a stored program starts the core running
        g_slot[0].clear();
        FakeFs fs;
        {
            Run a(fs, hooks);
            a.set(PERSIST_KEY, "Yes");
            CHECK_EQ(a.boot(), BOOT_WAITING_PROGRAM);
            CHECK_EQ(a.run_file("/usb0/a.gb"), OPE_OK);
            CHECK_EQ(g_releases, 1);
            CHECK(fs.text("/usb0/cores/fxg/fxg.cfg").find("Mount Cartridge=/usb0/a.gb") != std::string::npos);
        }
        g_slot[0].clear();                                                              // the library of a new run starts with an empty slot
        Run b(fs, hooks);
        CHECK_EQ(b.boot(), BOOT_RUNNING);
        CHECK(b.c.program_loaded);
        CHECK_EQ(g_releases, 1);
        CHECK_STR(g_slot[0].c_str(), "/usb0/a.gb");
        printf("needs_program_hooks: S3 a stored program starts the core once\n");
    }
    {   // T312 S4, D4: the stored program loads in steps at the start and <- cancels it: the slot stays empty, so the core is held (not started, the menu cannot close
        // and opens at its Library: test_loadjob), and the stored key stays for the next start
        g_slot[0].clear();
        FakeFs fs;
        {
            Run a(fs, hooks);
            a.set(PERSIST_KEY, "Yes");
            CHECK_EQ(a.boot(), BOOT_WAITING_PROGRAM);
            CHECK_EQ(a.run_file("/usb0/a.gb"), OPE_OK);
        }
        g_slot[0].clear();
        g_chunk = 0;
        g_step_cancelled = false;
        const CoreDesc stepping = make(true, true, &slots_step, media_cart);
        Run b(fs, stepping);
        CancelUi ui;
        CHECK_EQ(boot_start(&b.c, &ui), BOOT_WAITING_PROGRAM);
        CHECK_EQ(ui.reads, 1);
        CHECK(g_step_cancelled);
        CHECK(g_slot[0].empty());
        CHECK(!b.c.program_loaded);
        CHECK(!b.c.started);
        CHECK(!b.closable());
        CHECK_EQ(g_releases, 0);
        CHECK(b.c.notice_pending && strstr(b.c.notice, "Cartridge: not mounted (cancelled)") != 0);
        CHECK(fs.text("/usb0/cores/fxg/fxg.cfg").find("Mount Cartridge=/usb0/a.gb") != std::string::npos);
        printf("needs_program_hooks: T312 a stepped restore cancelled at the start leaves the core held\n");
    }
    {   // T312 final review A1: Play's operation in three chunks on a core held for its program (the menu's tick sets c->job_step around each call): OpRegistry::run syncs
        // the program slot only when the operation answers done, so the first two chunks release nothing and write no Mount key into the .cfg (Persist on)
        g_slot[0].clear();
        g_play_chunk = 0;
        FakeFs fs;
        Run r(fs, hooks);
        r.set(PERSIST_KEY, "Yes");
        CHECK_EQ(r.boot(), BOOT_WAITING_PROGRAM);
        OpIn in = in_str("path", "/usb0/a.gb");
        OpResult res;
        r.c.job_step = true;
        for (int k = 1; k < 3; k++) {
            CHECK_EQ(ops_call(&r.c, "fx.play", &in, 1, &res), OPE_OK);
            CHECK(res.more);
            CHECK_STR(g_slot[0].c_str(), "/usb0/a.gb");                             // the slot names the file from the first chunk on
            CHECK_EQ(g_releases, 0);
            CHECK(!r.c.started && !r.c.program_loaded);
            CHECK(fs.text("/usb0/cores/fxg/fxg.cfg").find("Mount Cartridge=") == std::string::npos);
        }
        CHECK_EQ(ops_call(&r.c, "fx.play", &in, 1, &res), OPE_OK);                    // the last chunk
        r.c.job_step = false;
        CHECK(!res.more);
        CHECK_EQ(g_releases, 1);                                                        // once, after the last chunk
        CHECK(r.c.started && r.c.program_loaded);
        CHECK(fs.text("/usb0/cores/fxg/fxg.cfg").find("Mount Cartridge=/usb0/a.gb") != std::string::npos);
        printf("needs_program_hooks: T312 A1 Play in steps starts the held core after its last chunk only\n");
    }
    {   // T312 final review A4: a config job fills the Cartridge (the program) and is cancelled while the Disk loads, on a core that never started: the cancel releases the
        // core once (before, the program was noted and nobody released it: the menu closed onto a held machine), and stores nothing (D7)
        g_slot[0].clear();
        g_slot[1].clear();
        g_chunk = 0;
        g_step_cancelled = false;
        FakeFs fs;
        CoreDesc two = make(true, true, &slots_disk, media_both);
        two.nmedia = 2;
        Run r(fs, two);
        r.set(PERSIST_KEY, "Yes");
        CHECK_EQ(r.boot(), BOOT_WAITING_PROGRAM);
        fs.put_text("/usb0/cores/fxg/configs/Two.cfg", "[Fixture Settings]\nMount Cartridge=/usb0/a.gb\nMount Disk=/usb0/x.dsk\n");
        const std::string before = fs.text("/usb0/cores/fxg/fxg.cfg");
        r.c.menu_open = true;                                                           // config.load_job is the menu's job: the menu open, its call under way, its token
        r.c.menu_op++;
        OpIn in[3] = { in_str("name", "Two"), in_int("next", 0), in_int("token", config_job_token(&r.c)) };
        OpResult res;
        CHECK_EQ(ops_call(&r.c, CONFIG_JOB_OP, in, 3, &res), OPE_OK);
        CHECK(res.more);
        CHECK_STR(g_slot[0].c_str(), "/usb0/a.gb");                                     // the program is in, the Disk half
        CHECK_EQ(g_releases, 0);
        r.c.job_cancel = true;                                                          // <-
        in[1] = in_int("next", 1);
        CHECK_EQ(ops_call(&r.c, CONFIG_JOB_OP, in, 3, &res), OPE_OK);
        r.c.menu_op--;
        CHECK(!res.more && res.ndata == 1 && res.data[0] == CONFIG_JOB_CANCELLED);
        CHECK(g_step_cancelled && g_slot[1].empty());
        CHECK(r.c.program_loaded && r.c.started);
        CHECK_EQ(g_releases, 1);
        CHECK(r.closable());
        CHECK_STR(fs.text("/usb0/cores/fxg/fxg.cfg").c_str(), before.c_str());          // D7: nothing stored, also by the settings of the release
        mounts_pass(&r.c);                                                              // writeback.poll
        CHECK_STR(fs.text("/usb0/cores/fxg/fxg.cfg").c_str(), before.c_str());
        printf("needs_program_hooks: T312 A4 a cancelled config load that filled the program starts the core and stores nothing\n");
    }
    {   // T312 final review A5: while the config job's load waits, an operation that changes a slot is refused (the file action's, the media slot's eject), another one
        // runs; an apply of "Persist medium mounts" stores nothing then and stores after the load (here after its cancel, at the next write-back pass)
        g_slot[0].clear();
        g_slot[1].clear();
        g_chunk = 0;
        g_step_cancelled = false;
        FakeFs fs;
        CoreDesc two = make(true, true, &slots_disk, media_both);
        two.nmedia = 2;
        two.filetypes = gb_type;
        two.nfiletypes = 1;
        Run r(fs, two);
        CHECK_EQ(r.boot(), BOOT_WAITING_PROGRAM);
        CHECK(r.c.op_gate != 0);                                                        // boot_start wires the gate
        fs.put_text("/usb0/cores/fxg/configs/Two.cfg", "[Fixture Settings]\nMount Cartridge=/usb0/a.gb\nMount Disk=/usb0/x.dsk\n");
        r.c.menu_open = true;
        r.c.menu_op++;
        OpIn in[3] = { in_str("name", "Two"), in_int("next", 0), in_int("token", config_job_token(&r.c)) };
        OpResult res;
        CHECK_EQ(ops_call(&r.c, CONFIG_JOB_OP, in, 3, &res), OPE_OK);
        r.c.menu_op--;
        CHECK(res.more);
        CHECK_EQ(r.run_file("/usb0/b.gb"), OPE_FAILED);                                 // POST /v1/ops fx.run: the file action's operation
        CHECK_STR(g_slot[0].c_str(), "/usb0/a.gb");
        CHECK_EQ(r.op("fx.off", 0, 0, msg, sizeof(msg)), OPE_FAILED);                   // the Cartridge's eject
        CHECK_STR(msg, "The config \"Two\" is being loaded. Wait until it is in, or cancel it.");
        CHECK_STR(g_slot[0].c_str(), "/usb0/a.gb");
        CHECK_EQ(r.op("fx.nop", 0, 0), OPE_OK);                                         // the contrast: an operation that changes no slot runs
        CHECK_EQ(r.set(PERSIST_KEY, "Yes"), OPE_OK);                                    // the apply: the setting is stored, the mounts wait for the load
        CHECK(fs.text("/usb0/cores/fxg/fxg.cfg").find("Persist medium mounts=Yes") != std::string::npos);
        CHECK(fs.text("/usb0/cores/fxg/fxg.cfg").find("Mount ") == std::string::npos);
        r.c.menu_op++;
        r.c.job_cancel = true;
        in[1] = in_int("next", 1);
        CHECK_EQ(ops_call(&r.c, CONFIG_JOB_OP, in, 3, &res), OPE_OK);
        r.c.menu_op--;
        CHECK(!res.more && res.ndata == 1 && res.data[0] == CONFIG_JOB_CANCELLED);
        CHECK(fs.text("/usb0/cores/fxg/fxg.cfg").find("Mount ") == std::string::npos);  // D7: the cancel stores nothing
        mounts_pass(&r.c);                                                              // the apply's store, after the load
        const std::string cfg = fs.text("/usb0/cores/fxg/fxg.cfg");
        CHECK(cfg.find("Mount Cartridge=/usb0/a.gb") != std::string::npos);
        CHECK(cfg.find("Mount Disk=") == std::string::npos);                            // the cancelled slot is empty
        CHECK_EQ(r.run_file("/usb0/b.gb"), OPE_OK);                                     // nothing waits: the file action runs again
        CHECK_STR(g_slot[0].c_str(), "/usb0/b.gb");
        printf("needs_program_hooks: T312 A5 no slot changes while a config load waits, the Persist store after it\n");
    }
    {   // S4: a config with a program resets into it, a config without one waits
        g_slot[0].clear();
        FakeFs fs;
        Run a(fs, hooks);
        a.set(PERSIST_KEY, "Yes");
        a.boot();
        OpIn empty = in_str("name", "Empty"), game = in_str("name", "Game");
        CHECK_EQ(a.op("config.save", &empty, 1, msg, sizeof(msg)), OPE_OK);
        CHECK_EQ(a.run_file("/usb0/a.gb"), OPE_OK);
        CHECK_EQ(a.op("config.save", &game, 1, msg, sizeof(msg)), OPE_OK);
        int holds = g_holds, rel = g_releases;
        CHECK_EQ(a.op("config.load", &empty, 1, msg, sizeof(msg)), OPE_OK);
        CHECK(!a.c.program_loaded);
        CHECK(strstr(msg, "no program") != 0);
        CHECK_EQ(g_releases - rel, 0);
        CHECK_EQ(g_holds - holds, 1);                                                   // the emptied slot holds the machine
        CHECK(!a.closable());
        rel = g_releases;
        CHECK_EQ(a.op("config.load", &game, 1, msg, sizeof(msg)), OPE_OK);
        CHECK(a.c.program_loaded);
        CHECK_STR(g_slot[0].c_str(), "/usb0/a.gb");
        CHECK_EQ(g_releases - rel, 1);                                                  // one reset, the config's
        CHECK(strstr(msg, "core reset") != 0);
        printf("needs_program_hooks: S4 a config with a program starts, one without waits\n");
    }
    {   // S6: a core with its own code sets the flag itself: a filled slot does not make it true
        g_slot[0] = "/usb0/a.gb";
        FakeFs fs;
        const CoreDesc own = make(false, true, &slots1, media_cart);
        Run r(fs, own);
        CHECK_EQ(r.boot(), BOOT_WAITING_PROGRAM);
        CHECK(!r.c.program_loaded);
        CHECK_EQ(r.run_file("/usb0/b.gb"), OPE_OK);
        CHECK(!r.c.program_loaded);
        CHECK_EQ(g_releases, 0);
        r.c.program_loaded = true;                                                      // the core's own doing (nes_run) ...
        CHECK_EQ(r.op("fx.off", 0, 0), OPE_OK);
        CHECK(r.c.program_loaded);                                                      // ... and the base does not take it back
        printf("needs_program_hooks: S6 a core with its own code keeps its flag\n");
    }
    {   // S7: a hooks core without needs_program is not asked about its slot
        g_slot[0].clear();
        FakeFs fs;
        const CoreDesc plain = make(true, false, &slots1, media_cart);
        Run r(fs, plain);
        CHECK_EQ(r.boot(), BOOT_RUNNING);
        int calls = g_spec_calls;
        CHECK_EQ(r.run_file("/usb0/a.gb"), OPE_OK);
        CHECK_EQ(r.op("fx.off", 0, 0), OPE_OK);
        CHECK_EQ(g_spec_calls, calls);
        CHECK(!r.c.program_loaded);
        CHECK_EQ(g_releases, 1);
        printf("needs_program_hooks: S7 no needs_program, no sync\n");
    }
    {   // M2: an operation on a task without the core lock (a direct key row on the menu task) does not call slot_spec or init; the next locked operation catches the change
        g_slot[0].clear();
        FakeFs fs;
        HostOs os;
        CoreLock lock(&os);
        Run r(fs, hooks);
        CHECK_EQ(r.boot(), BOOT_WAITING_PROGRAM);
        r.c.lock = &lock;
        int calls = g_spec_calls;
        CHECK_EQ(r.run_file("/usb0/a.gb"), OPE_OK);                                     // lock set, not held by this task
        CHECK_EQ(g_spec_calls, calls);
        CHECK(!r.c.program_loaded);
        CHECK_EQ(g_releases, 0);
        lock.lock();
        CHECK_EQ(r.op("fx.nop", 0, 0), OPE_OK);                                         // the next locked operation
        lock.unlock();
        CHECK(r.c.program_loaded);
        CHECK_EQ(g_releases, 1);
        printf("needs_program_hooks: M2 no slot call without the core lock, caught by the next locked operation\n");
    }
    {   // a restore or a config's mounts (media_restoring) do not pre-set the flag: a nested eject in a config load leaves it to the load
        g_slot[0] = "/usb0/a.gb";
        FakeFs fs;
        Run r(fs, hooks);
        r.c.started = true;
        r.c.media_restoring = true;
        program_sync(&r.c);
        CHECK(!r.c.program_loaded);
        CHECK_EQ(g_releases, 0);
        r.c.media_restoring = false;
        program_sync_flag(&r.c);
        CHECK(r.c.program_loaded);
        CHECK_EQ(g_releases, 0);
        printf("needs_program_hooks: the flag waits for the end of a restore\n");
    }
    {   // S8: several slots and none named by a media entry that takes the program type: held as before; one slot and no media entry for it: slot 0
        g_slot[0].clear();
        g_slot[1].clear();
        FakeFs fs;
        const CoreDesc lost = make(true, true, &slots2, media_other);
        Run r(fs, lost);
        std::string said = console([&] { CHECK_EQ(r.boot(), BOOT_WAITING_PROGRAM); });
        CHECK(said.find("needs_program: no [mount] slot takes .gb") != std::string::npos);
        said = console([&] { CHECK_EQ(r.run_file("/usb0/a.gb"), OPE_OK); });
        CHECK(said.find("no [mount] slot") == std::string::npos);                       // once
        {   // a hooks core with needs_program and no [mount] slots at all (hooks_bind removes an incomplete table): held, the same line
            FakeFs fs0;
            const CoreDesc none = make(true, true, 0, media_cart);
            Run z(fs0, none);
            said = console([&] { CHECK_EQ(z.boot(), BOOT_WAITING_PROGRAM); });
            CHECK(said.find("needs_program: no [mount] slot takes .gb") != std::string::npos);
            CHECK(!z.c.program_loaded);
        }
        CHECK(!r.c.program_loaded);
        CHECK_EQ(g_releases, 0);
        g_slot[0].clear();
        const CoreDesc two = make(true, true, &slots2, media_cart);                     // the media entry names slot 0 ...
        Run t(fs, two);
        CHECK_EQ(t.boot(), BOOT_WAITING_PROGRAM);
        g_slot[1] = "/usb0/x.dsk";                                                      // ... so a filled slot 1 is not the program
        CHECK_EQ(t.run_file("/usb0/a.gb"), OPE_OK);
        CHECK(t.c.program_loaded);
        CHECK_EQ(g_releases, 1);
        const CoreDesc one = make(true, true, &slots1, media_other);                    // one slot: it is the program's
        g_slot[0].clear();
        Run u(fs, one);
        CHECK_EQ(u.boot(), BOOT_WAITING_PROGRAM);
        CHECK_EQ(u.run_file("/usb0/a.gb"), OPE_OK);
        CHECK(u.c.program_loaded);
        printf("needs_program_hooks: S8 the program slot is the one the media entry names, or the only one\n");
    }
    DONE("needs_program_hooks");
}
