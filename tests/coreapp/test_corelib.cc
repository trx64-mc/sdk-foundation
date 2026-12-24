// T239.3 base 3.3, a core whose code is a library (core_hooks.h, docs/dev/boundary-trx64u-handover.md "The core's code in its library"). The record names the library (section 1, hooks);
// the base takes the table "corehooks" of THAT library, at exact major 1, from the slot table (libslot.h), and calls the members where boot.cc and engines.cc call the descriptor's. The
// library is a model: a native register function linked through LibLoader::link (base 4.0 loads no library file; the slot table of this unit declares the export, as a TOML B does), so
// the loader, the services of api (io, settings, ctx), the account of the library and the base's own paths (boot_start, boot_cold_reset, boot_warm_reset, boot_restart, mounts_restore, mounts_pass) are the real ones.
//   (1) the record: tools/descrec.py writes `hooks`, descrec.cc reads it with the same limits, descrec_core accepts the [mount] section and leaves the control hooks to the library;
//   (2) the first reset (boot_start, after the libraries are loaded): init sees api->io and the settings group filled; the hooks run in the order of the descriptor's; a hook runs on the
//       library's account; (3) the mount slots: the spec buffer is the base's, 0 is empty, -1 is refused, a restore sets CTX_MEDIA_RESTORING, a self change is notified and stored,
//       media_source answers, eject empties; (4) a missing library, a library without the export, the export at another major.
//   (5) T312: a slot loaded in steps (SLOT_MORE while ctx.job_step() is true): the restore at the start with a screen (S3) shows "Loading" with the file and the percentage and
//       takes <- (S4, D4: the slot is empty, the note says so), and stops a library that makes no progress (review 13), but not one whose percentage starts again or whose
//       path changes (second review 2); a config loaded as the menu's job (S3a, D6, config_load_job) answers `more` until the last chunk (its write-back before the slots
//       does not run stepped, third review 5), a cancel leaves the slot empty and
//       the settings as they were and stores nothing (D7), a load whose menu closed or whose job ended is dropped through the cancel path (review 2), config.save is refused
//       while a load waits (second review 4); config.load is one call whatever c->job_step says (S5, review 2c), and a SLOT_MORE the base did not ask for is a failure.
//       Self-review: a library built against base 4.1 (its table ends before CoreHooks::slot_steps) or one that leaves slot_steps 0 is never stepped (S1); a restore
//       cancelled at the start drops the library's mark of the slot, so the stored key stays after the next writeback.poll (S3); a slot the library finished anyway
//       after the cancel is ejected; a cancelled config load leaves the core's own .cfg as it was with Persist On and Off (D7), also through a write-back pass while it
//       waits; boot_cancel_key (D4). Final review A9: a restore whose library ignores <- but moves its progress stops after STEP_STALL_MAX calls with the cancel.
//       Controls mme_step_config_cancel, mme_cfg_cancel_stores, mme_cfg_cancel_marks, mme_cfg_save_waits, mme_step_cancel_marks, mme_cfg_begin_ready,
//       mme_cfg_cancel_ready (tests/coreapp/run.sh).
//
//   test_corelib FIXTURE_DIR
#include <string>
#include <strings.h>
#include <vector>
#include <stdio.h>
#include "check.h"
#include "fakes.h"
#include "boot.h"
#include "libload.h"
#include "libapi.h"
#include "libslot.h"
#include "descrec.h"
#include "core_hooks.h"
#include "hookhost.h"
#include "hooklib.h"
#include "mediamounts.h"
#include "svc_ctx.h"
#include "svc_settings.h"
#include "ops.h"
#include "ops_glue.h"
#include "exec.h"
#include "keyboard.h"

static std::string g_dir;

// ---- the model library: what its hooks saw, in order
static std::vector<std::string> g_log;
static const LibApi *g_api;
static LibLoader *g_ld;
static int g_handle = -1;
static bool g_init_io, g_init_settings, g_init_persist;
static uint32_t g_init_state;
static int g_blocks_in_init = -1;
static std::string g_slot[2];                       // what the engine holds in D1 and Cart
static bool g_pending, g_flush_fail, g_refuse_next;
static uint32_t g_state_at_mount;
static const char *const g_names[2] = { "D1", "Cart" };
// T312: a load in chunks while the base steps the call (ctx.job_step())
static int g_chunks;                                // > 0: slot_mount loads in that many chunks while job_step() is true, else in one call
static int g_chunk;                                 // the chunks of the load under way
static int g_step_calls;                            // calls that saw job_step() true
static bool g_cancel_seen;                          // a call saw job_cancelled() true and let go
static bool g_more_always;                          // answers SLOT_MORE whatever job_step() says (a library that breaks the contract)
static int g_ignore_cancel;                         // the next n calls that see job_cancelled() load their chunk all the same (they clear the flag)
static bool g_notify_letgo;                         // the first chunk marks the slot (ctx.mount_notify) when it lets go of the old medium
static int g_prog_mode;                             // second review 2: 600 answers whose progress is no new maximum: 1 the percentage starts again every 100 answers,
                                                    // 2 the percentage stays at 100 and the path names a new phase every 200 answers; final review A9: 3 the percentage moves on
                                                    // every answer, SLOT_MORE for ever, the cancel read and ignored
static uint32_t g_state_in_step;
static bool g_step_off_mount;                       // third review 5, fourth review 2: a hook other than slot_mount (media_pending, media_flush, init, release, slot_eject) saw job_step() true

static int h_init(char *msg, int n)
{
    g_log.push_back("init");
    g_step_off_mount = g_step_off_mount || (g_api->ctx && g_api->ctx->job_step());
    g_init_io = g_api->io != 0 && g_api->io->rd != 0;
    g_init_settings = g_api->settings != 0 && g_api->settings->find != 0;
    g_init_persist = g_init_settings && g_api->settings->find(PERSIST_KEY) >= 0;
    g_init_state = g_api->ctx ? g_api->ctx->state() : 0;
    void *p = g_api->mem->malloc(24);                  // goes to the library's account while the hook runs (LibLoader::Scope); the model keeps it
    (void)p;
    g_blocks_in_init = g_ld->account_blocks(g_handle);
    (void)msg; (void)n;
    return 0;
}
static int h_release(char *, int) { g_log.push_back("release"); g_step_off_mount = g_step_off_mount || (g_api->ctx && g_api->ctx->job_step()); return 0; }
static int h_warm(char *, int) { g_log.push_back("warm_reset"); return 0; }
static int h_cold(char *msg, int n)
{
    g_log.push_back("cold_start");
    snprintf(msg, n, "ignored when it is done");
    return 0;
}
static int h_flush(char *msg, int n)
{
    g_log.push_back("media_flush");
    g_step_off_mount = g_step_off_mount || g_api->ctx->job_step();
    if (g_flush_fail) {
        snprintf(msg, n, "the card refuses the write-back");
        return 1;
    }
    g_pending = false;
    return 0;
}
static bool h_pending(void) { g_log.push_back("media_pending"); g_step_off_mount = g_step_off_mount || g_api->ctx->job_step(); return g_pending; }
static int h_spec(int slot, char *buf, int n)
{
    if (slot < 0 || slot > 1) {
        return -1;
    }
    const std::string &s = g_slot[slot];
    if ((int)s.size() > n - 1) {
        return -1;                                     // does not fit
    }
    memcpy(buf, s.c_str(), s.size() + 1);
    return (int)s.size();
}
static int h_mount(int slot, const char *spec, char *msg, int n)
{
    g_log.push_back(std::string("slot_mount ") + g_names[slot] + " " + spec);
    g_state_at_mount = g_api->ctx->state();
    if (g_refuse_next) {
        g_refuse_next = false;
        snprintf(msg, n, "no such medium");
        return 1;
    }
    if (g_more_always) {
        return SLOT_MORE;
    }
    if (g_api->ctx->job_step()) {
        g_step_calls++;
        g_state_in_step = g_api->ctx->state();
    }
    if (g_prog_mode == 3 && g_api->ctx->job_step()) {
        g_api->ctx->job_cancelled();                     // read (so cleared) and ignored
        g_chunk++;
        g_api->ctx->job_progress(g_chunk % 100, 0);
        return SLOT_MORE;
    }
    if (g_prog_mode && g_api->ctx->job_step()) {
        if (g_api->ctx->job_cancelled()) {
            g_cancel_seen = true;
            g_chunk = 0;
            g_slot[slot].clear();
            return 0;
        }
        g_chunk++;
        if (g_prog_mode == 1) {
            g_api->ctx->job_progress(g_chunk % 100, 0);              // a second file, a second phase: the percentage from 0 again
        } else {
            char phase[16];
            snprintf(phase, sizeof(phase), "phase%d", g_chunk / 200);
            g_api->ctx->job_progress(100, phase);                    // the file is in, the library works on and names what it does
        }
        if (g_chunk < 600) {
            return SLOT_MORE;
        }
        g_chunk = 0;
        g_slot[slot] = spec;
        return 0;
    }
    if (g_chunks > 0 && g_api->ctx->job_step()) {
        const bool cancel = g_api->ctx->job_cancelled();
        if (cancel && g_ignore_cancel > 0) {
            g_ignore_cancel--;                             // read (so cleared) and not taken: one more chunk
        } else if (cancel) {                               // <-: the partial load goes, the slot is empty
            g_cancel_seen = true;
            g_chunk = 0;
            g_slot[slot].clear();
            return 0;
        }
        if (g_chunk == 0) {
            g_slot[slot].clear();                          // the old medium is let go first
            if (g_notify_letgo) {
                g_api->ctx->mount_notify(g_names[slot]);
            }
        }
        g_chunk++;
        g_api->ctx->job_progress(g_chunk * 100 / g_chunks, 0);
        if (g_chunk < g_chunks) {
            return SLOT_MORE;
        }
        g_chunk = 0;
    }
    g_slot[slot] = spec;
    return 0;
}
static int h_eject(int slot, char *msg, int n)
{
    g_log.push_back(std::string("slot_eject ") + g_names[slot]);
    g_step_off_mount = g_step_off_mount || g_api->ctx->job_step();
    (void)msg; (void)n;
    g_slot[slot].clear();
    return 0;
}
static CoreHooks g_table;
static uint32_t g_major = 1;
static void make_table(bool slots = true)
{
    memset(&g_table, 0, sizeof(g_table));
    g_table.size = sizeof(g_table);
    g_table.init = h_init;
    g_table.release = h_release;
    g_table.warm_reset = h_warm;
    g_table.cold_start = h_cold;
    g_table.media_flush = h_flush;
    g_table.media_pending = h_pending;
    if (slots) {
        g_table.slot_spec = h_spec;
        g_table.slot_mount = h_mount;
        g_table.slot_eject = h_eject;
        g_table.slot_steps = 1;                                 // T312: base 4.2, the library's slot_mount loads in steps (h_mount does while job_step() is true)
    }
}

// The slots of this unit's "TOML B" (libslot.h): the table of "cmodel" and "cmajor2" is what lib_register delivered at start (g_libslot_bound, written by LibLoader::link).
static const void *cmodel_table(void) { return g_libslot_bound[0]; }
static const void *cmajor2_table(void) { return g_libslot_bound[1]; }
const void *media_table(void);                      // T354 step 2: the media block's table (media_block.cc), where the restore at the start and the media source ask for it
const LibSlot g_libslot[] = {
    { "cmodel", "corehooks", 1, cmodel_table, 1 },
    { "cmajor2", "corehooks", 2, cmajor2_table, 1 },
    { "media", "media", 1, media_table, 0 },
};
const unsigned g_libslot_n = 3;
const void *g_libslot_bound[3];

static std::string g_in;                            // T333: the key and joystick calls of api->io as the host saw them (section 7)

struct Host : LibHost {
    void *alloc(uint32_t n) override { return malloc(n); }
    void release(void *p) override { free(p); }
    uint32_t addr_of(const void *p) override { return (uint32_t)(uintptr_t)p; }
    void sync_code(void *, uint32_t) override { }
    bool has_capability(const char *) override { return false; }
    const char *core_name() override { return "Model Core"; }
    int call_register(const Entry &, const LibApi *, LibRecord *) override { return 0; }     // nothing is loaded from a file: the libraries are linked
    // T333 (base 4.4): what the base forwards from api->io (the board: restinput.cc's REST sources)
    bool keys_tap(const uint8_t m[8], bool restore, uint8_t hold, uint8_t gap) override
    {
        g_in += "tap " + std::to_string(m ? m[1] : 0) + " " + std::to_string(restore ? 1 : 0) + " " + std::to_string(hold) + " " + std::to_string(gap) + ";";
        return true;
    }
    void keys_press(const uint8_t m[8]) override { g_in += "press " + std::to_string(m[1]) + ";"; }
    void keys_release(const uint8_t m[8]) override { g_in += "release " + std::to_string(m[1]) + ";"; }
    void keys_release_all() override { g_in += "release_all;"; }
    void joy_set(int port, uint8_t pressed) override { g_in += "joy " + std::to_string(port) + " " + std::to_string(pressed) + ";"; }
    void joy_release_all() override { g_in += "joy_release_all;"; }
    bool input_held(uint8_t m[8], bool *restore, uint8_t joy[2]) override
    {
        g_in += "held;";
        memset(m, 0, 8);
        m[1] = 0x04;
        *restore = true;
        joy[0] = 0;
        joy[1] = 0x11;
        return true;
    }
};

// the register functions of the model libraries, as the TOML B names them (LibLoader::link calls them)
static int reg_cmodel(const LibApi *api, LibRecord *rec)
{
    g_api = api;
    static LibExportDecl l1[1];                                              // the record points into this for as long as the library is linked
    l1[0] = LibExportDecl{ "corehooks", g_major, &g_table, (uint32_t)sizeof(g_table) };
    rec->export_list = l1;
    rec->nexport_list = 1;
    return 0;
}
static int reg_cmajor2(const LibApi *, LibRecord *rec)
{
    static LibExportDecl l2[1];
    l2[0] = LibExportDecl{ "corehooks", 2u, &g_table, (uint32_t)sizeof(g_table) };
    rec->export_list = l2;
    rec->nexport_list = 1;
    return 0;
}
static int reg_cnohooks(const LibApi *, LibRecord *) { return 0; }          // a library that exports nothing

static int link_lib(LibLoader &ld, const char *name, int (*reg)(const LibApi *, LibRecord *), char *err, int errlen)
{
    return ld.link(name, reg, U2A3_BUDGET_NONE, U2A3_BUDGET_NONE, 0, 0, err, errlen);
}

struct FileSource : LibSource {
    std::vector<uint8_t> d;
    explicit FileSource(const std::string &name)
    {
        std::string p = g_dir + "/" + name;
        FILE *f = fopen(p.c_str(), "rb");
        if (!f) {
            printf("FAIL cannot open %s\n", p.c_str());
            g_fails++;
            return;
        }
        uint8_t b[4096];
        size_t n;
        while ((n = fread(b, 1, sizeof(b), f)) > 0) {
            d.insert(d.end(), b, b + n);
        }
        fclose(f);
    }
    uint32_t size() override { return (uint32_t)d.size(); }
    bool read(uint32_t off, void *dst, uint32_t n) override
    {
        if (off > d.size() || n > d.size() - off) {
            return false;
        }
        memcpy(dst, d.data() + off, n);
        return true;
    }
};

typedef std::vector<uint8_t> Bytes;
static Bytes slurp(const std::string &name)
{
    FileSource s(name);
    return s.d;
}
static int parse(const Bytes &b, DescRecord *d, char *why, int n)
{
    uint8_t *exact = new uint8_t[b.size()];                // the record is read in place and kept
    memcpy(exact, b.data(), b.size());
    return descrec_parse(exact, (uint32_t)b.size(), d, why, n);
}

struct Ui : BootUi {
    int n = 0;
    void message(const char *, const char *, bool) { }
    void clear() { }
    void tick() { if (++n > 50) { printf("FAIL boot_start was still waiting after %d passes\n", n); exit(1); } }
};

// T312: the boot screen of a stepped restore: what it showed, how often it rendered, and a <- from the given render on
struct StepUi : BootUi {
    std::vector<std::string> shown;
    int ticks = 0, clears = 0, key_reads = 0, cancel_at = -1, max_ticks = 50;
    void message(const char *title, const char *text, bool) { shown.push_back(std::string(title) + "|" + text); }
    void clear() { clears++; }
    void tick() { if (++ticks > max_ticks) { printf("FAIL the restore was still loading after %d renders\n", ticks); exit(1); } }
    void keys(bool *leave, bool *cancel) { key_reads++; *leave = false; *cancel = cancel_at >= 0 && ticks >= cancel_at; }
};

static int count_of(const std::string &what)
{
    int n = 0;
    for (size_t i = 0; i < g_log.size(); i++) {
        n += g_log[i] == what;
    }
    return n;
}

static std::string joined()
{
    std::string s;
    for (size_t i = 0; i < g_log.size(); i++) {
        s += (i ? "," : "") + g_log[i];
    }
    return s;
}

// a run: the context, the loader with the model library, the descriptor made of the record and bound to the library
// An OsPort that only counts the lock: the core lock's owner and the calls media_source makes (it reads an engine's slot under the lock, and never takes it twice on one task)
struct CountOs : OsPort {
    int locks = 0, unlocks = 0;
    void *mutex_new() { return this; }
    void lock(void *) { locks++; }
    void unlock(void *) { unlocks++; }
    void *sem_new() { return this; }
    void give(void *) { }
    bool take(void *, uint32_t) { return true; }
    bool task_new(const char *, void (*)(void *), void *, int, uint32_t) { return false; }
    void *self() { return this; }
    uint32_t now_ms() { return 0; }
    void sleep_ms(uint32_t) { }
};

static const Setting *g_extra_rows;                                   // T323: rows the next Run adds to the descriptor's settings
static int g_extra_n;

struct Run {
    FakeFs fs;
    FakeIo io;
    Host host;
    OpRegistry reg;
    LibLoader ld;
    CoreCtx c;
    DescRecord *rec;
    CoreDesc rd, d;
    Setting items[SETTINGS_MAX];
    Setting rows[SETTINGS_MAX];
    Settings *st = 0;
    int bind_rc = 0;
    char bind_why[200];
    const char *bind_err = 0;
    Run(const char *cfg, const char *recfile = "desc.rec") : ld(&host, &reg, U2A_BASE_MINOR)
    {
        char why[240];
        rec = new DescRecord;
        CHECK_EQ(parse(slurp(recfile), rec, why, sizeof(why)), 0);
        CHECK_EQ(descrec_core(rec, 0, &rd, why, sizeof(why)), 0);
        const char *pe = persist_extend(&rd, &d, items);                  // "Persist medium mounts", as the application adds it for a core that has slots
        CHECK(pe == 0);
        d.reset_ms = 1;
        if (g_extra_n) {
            memcpy(rows, d.settings, sizeof(Setting) * d.nsettings);
            memcpy(rows + d.nsettings, g_extra_rows, sizeof(Setting) * g_extra_n);
            d.settings = rows;
            d.nsettings += g_extra_n;
        }
        memset(&c, 0, sizeof(c));
        c.desc = &d;
        c.io = &io;
        c.fs = &fs;
        if (cfg) {
            fs.put_text("/sd/cores/modelcore.cfg", cfg);
        }
        st = new Settings(d.settings, d.nsettings, d.store, &fs, "/sd/cores/modelcore.cfg", 0);
        st->load();
        c.settings = st;
        snprintf(c.cfg_path, sizeof(c.cfg_path), "/sd/cores/modelcore.cfg");
        c.started = false;
        g_ld = &ld;
        ld.add_services();
        ld.set_ctx(&c);
        char err[LIB_ERR_MAX];
        CHECK_EQ(link_lib(ld, "cmodel", reg_cmodel, err, LIB_ERR_MAX), LIB_OK);
        g_handle = ld.handle_of("cmodel");
        CHECK(g_handle >= 0);
        g_log.clear();
    }
    int attach()
    {
        bind_rc = hooks_attach_lib(&ld, d.hooks_lib, bind_why, sizeof(bind_why));
        bind_err = hooks_bind(&d);
        return bind_rc;
    }
};

int main(int argc, char **argv)
{
    setvbuf(stdout, 0, _IONBF, 0);
    CHECK(argc == 2);
    g_dir = argv[1];
    char why[240];

    // ---- (1) the record
    {
        DescRecord *r = new DescRecord;
        CHECK_EQ(parse(slurp("desc.rec"), r, why, sizeof(why)), 0);
        CHECK(r->has_core && r->sec && r->sec->ident.hooks);
        CHECK_STR(r->sec->ident.hooks, "cmodel");
        CoreDesc d;
        CHECK_EQ(descrec_core(r, 0, &d, why, sizeof(why)), 0);           // no compiled-in code at all: the [mount] list and the control hooks come with the library
        CHECK_STR(d.hooks_lib, "cmodel");
        CHECK(d.init == 0 && d.release == 0 && d.warm_reset == 0 && d.cold_start == 0 && d.media_flush == 0 && d.media_pending == 0);
        CHECK(d.mount_slots != 0 && d.mount_slots->n == 2);
        CHECK_STR(d.mount_slots->names[0], "D1");
        CHECK_STR(d.mount_slots->names[1], "Cart");
        CHECK(d.mount_slots->spec == 0 && d.mount_slots->mount == 0 && d.mount_slots->eject == 0);   // put in by hooks_bind, once the library is there

        DescRecord *n = new DescRecord;                                   // the same record without the key: a [mount] list needs compiled-in code, as before
        CHECK_EQ(parse(slurp("desc_nohooks.rec"), n, why, sizeof(why)), 0);
        CHECK(n->sec->ident.hooks == 0);
        CoreDesc nd;
        CHECK_EQ(descrec_core(n, 0, &nd, why, sizeof(why)), -1);
        CHECK(strstr(why, "mount slots") != 0);
        CHECK(nd.hooks_lib == 0);

        DescRecord *nr = new DescRecord;                                  // T354 D16: [core] no_ultimate_rest is bit 6 of the flags and CoreDesc::no_ultimate_rest; no other flag comes with it
        CHECK_EQ(parse(slurp("desc_norest.rec"), nr, why, sizeof(why)), 0);
        CoreDesc nrd;
        CHECK_EQ(descrec_core(nr, 0, &nrd, why, sizeof(why)), 0);
        CHECK_EQ(nr->sec->ident.flags, 64u);
        CHECK(nrd.no_ultimate_rest && !nrd.own_volume && !nrd.no_tone);
        CHECK(!d.no_ultimate_rest);                                       // the record without the flag: the routes are the default

        DescRecord *l = new DescRecord;                                   // 15 characters are the longest name
        CHECK_EQ(parse(slurp("desc_long.rec"), l, why, sizeof(why)), 0);
        CHECK_STR(l->sec->ident.hooks, "0123456789abcde");
        const char *bad[2] = { "desc_upper.rec", "desc_empty.rec" };       // a name of capitals, an empty one
        for (int i = 0; i < 2; i++) {
            DescRecord *b = new DescRecord;
            CHECK(parse(slurp(bad[i]), b, why, sizeof(why)) != 0);
            CHECK(strstr(why, "hooks library") != 0);
        }
    }

    // ---- (2) the first reset at power-on: the libraries are loaded, then boot_start. init sees api->io and the settings
    {
        make_table();
        Run r("[Model Core Settings]\nPersist medium mounts=Yes\nMount D1=/usb0/a.d64\n");
        CHECK_EQ(r.attach(), 0);
        CHECK(r.bind_err == 0);
        CHECK(hooks_present());
        CHECK(r.d.init != 0 && r.d.release != 0 && r.d.warm_reset != 0 && r.d.cold_start != 0 && r.d.media_flush != 0 && r.d.media_pending != 0);
        CHECK(r.d.mount_slots != 0 && r.d.mount_slots->spec && r.d.mount_slots->mount && r.d.mount_slots->eject);
        CHECK_EQ(mounts_slots(&r.c), 2);
        char nm[16];
        mounts_slot_name(&r.c, 1, nm, sizeof(nm));
        CHECK_STR(nm, "Cart");
        Ui ui;
        CHECK_EQ(boot_start(&r.c, &ui), BOOT_RUNNING);
        CHECK(g_init_io && g_init_settings && g_init_persist);              // the groups are there when the first init runs
        CHECK_EQ(g_init_state & CTX_MEDIA_RESTORING, 0u);
        CHECK_EQ(g_blocks_in_init, 1);                                      // the block of the hook is on the library's account ...
        CHECK_EQ(r.ld.account_blocks(-1), 0);                               // ... and on nobody's
        // the persisted mount is restored between init and release, and the library is told that the base restores
        CHECK_STR(joined().c_str(), "init,slot_mount D1 /usb0/a.d64,release");
        CHECK((g_state_at_mount & CTX_MEDIA_RESTORING) != 0);
        CHECK_STR(g_slot[0].c_str(), "/usb0/a.d64");
        CHECK(r.c.started);
        CHECK(!r.c.media_restoring);

        // ---- (3) the slots: media_source by name, the spec buffer is the base's, a self change is notified and stored, a refusal keeps the slot, eject empties
        char buf[64], msg[200];
        const SvcCtx *cx = g_api->ctx;
        CHECK(cx->media_source("D1", buf, sizeof(buf)));
        CHECK_STR(buf, "/usb0/a.d64");
        CHECK(!cx->media_source("Cart", buf, sizeof(buf)));                  // length 0: empty
        CHECK(!cx->media_source("Nope", buf, sizeof(buf)));
        {                                                                    // the engine's slot_spec is Task: lock: read under the core lock, taken by media_source unless this task holds it
            CountOs os;
            CoreLock lk(&os);
            r.c.lock = &lk;
            CHECK(cx->media_source("D1", buf, sizeof(buf)) && !strcmp(buf, "/usb0/a.d64"));
            CHECK_EQ(os.locks, 1);
            CHECK_EQ(os.unlocks, 1);
            CHECK(!lk.mine());
            lk.lock();                                                       // a handler or a hook that holds it already: no second take (the lock is not recursive)
            CHECK(lk.mine());
            CHECK(cx->media_source("D1", buf, sizeof(buf)) && !strcmp(buf, "/usb0/a.d64"));
            CHECK_EQ(os.locks, 2);
            lk.unlock();
            CHECK_EQ(os.unlocks, 2);
            CHECK(!cx->media_source("Cart", buf, sizeof(buf)));              // an empty slot gives the lock back too
            CHECK_EQ(os.locks, 3);
            CHECK_EQ(os.unlocks, 3);
            r.c.lock = 0;
        }
        // T262 P2: ctx.ask_list is the base's list of choices for a library: only the request is stored, the menu shows the list when the operation has returned
        CHECK(cx->size >= offsetof(SvcCtx, ask_list) + sizeof(cx->ask_list) && cx->ask_list);
        r.c.want_prompt.kind = 0;
        cx->ask_list("lib.pick", 4, "Pick a year", "lib.years");              // outside a call of the menu (a job, a REST call): nothing is asked
        CHECK_EQ(r.c.want_prompt.kind, 0);
        r.c.menu_op = 1;                                                     // inside an operation the menu called
        cx->ask_list("lib.pick", 4, "Pick a year", "lib.years");
        CHECK_EQ(r.c.want_prompt.kind, 3);
        CHECK_EQ(r.c.want_prompt.phase, 4);
        CHECK_STR(r.c.want_prompt.op, "lib.pick");
        CHECK_STR(r.c.want_prompt.prompt, "Pick a year");
        CHECK_STR(r.c.want_prompt.src, "lib.years");
        r.c.want_prompt.kind = 0;
        cx->ask_list("", 1, "x", "y");                                       // no operation to call again: nothing is asked
        cx->ask_list("lib.pick", 1, "x", "");                                // no rows: nothing is asked
        CHECK_EQ(r.c.want_prompt.kind, 0);
        r.c.menu_op = 0;
        // T262 D4 finding 12: ctx.browse_at / browse_sheet store the folder, the file and the screen for the menu; only inside an operation the menu called, only for "/medium/.../name"
        CHECK(cx->size >= offsetof(SvcCtx, browse_sheet) + sizeof(cx->browse_sheet) && cx->browse_at && cx->browse_sheet);
        memset(r.c.lib.want_dir, 0, sizeof(r.c.lib.want_dir)); r.c.lib.want_name[0] = 0; r.c.lib.want_sheet = false; r.c.want_screen[0] = 0;
        CHECK(!cx->browse_at("/usb0/games/a.d64"));                          // outside a call of the menu: refused
        CHECK(r.c.want_screen[0] == 0);
        r.c.menu_op = 1;
        CHECK(!cx->browse_at("a.d64") && !cx->browse_at("/usb0/games/") && !cx->browse_at(0));
        CHECK(cx->browse_at("/usb0/games/a.d64"));
        CHECK_STR(r.c.lib.want_dir, "/usb0/games"); CHECK_STR(r.c.lib.want_name, "a.d64"); CHECK(!r.c.lib.want_sheet); CHECK_STR(r.c.want_screen, "F3/browse");
        CHECK(cx->browse_sheet("/x"));
        CHECK_STR(r.c.lib.want_dir, "/"); CHECK_STR(r.c.lib.want_name, "x"); CHECK(r.c.lib.want_sheet);
        {   // the folder and the name are measured each against its own buffer (finding 3): a whole path longer than the folder's buffer is fine
            const std::string d150 = "/" + std::string(149, 'd'), n100(100, 'n');
            CHECK(cx->browse_at((d150 + "/" + n100).c_str()));
            CHECK_STR(r.c.lib.want_dir, d150.c_str()); CHECK_STR(r.c.lib.want_name, n100.c_str());
            CHECK(cx->browse_at(("/" + std::string(198, 'd') + "/" + std::string(255, 'n')).c_str()));      // 199 and 255: the most the buffers hold
            CHECK_EQ(strlen(r.c.lib.want_dir), 199u); CHECK_EQ(strlen(r.c.lib.want_name), 255u);
            CHECK(!cx->browse_at(("/" + std::string(199, 'd') + "/n").c_str()));                           // a folder of 200: refused
            CHECK(!cx->browse_at(("/d/" + std::string(256, 'n')).c_str()));                                // a name of 256: refused
        }
        r.c.menu_op = 0;
        r.c.lib.want_sheet = false; r.c.lib.want_name[0] = 0; r.c.want_screen[0] = 0; r.c.lib.want_dir[0] = 0;
        g_slot[1] = "ro /usb0/g.crt";                                        // the engine changes by its own doing
        cx->mount_notify("Cart");
        CHECK_EQ(r.c.mounts_dirty[1], 1);
        mounts_pass(&r.c);
        char val[Settings::MOUNT_VAL_LEN];
        CHECK(r.st->mount_get("Mount Cart", val, sizeof(val)));
        CHECK_STR(val, "ro /usb0/g.crt");
        CHECK(cx->media_source("Cart", buf, sizeof(buf)));
        CHECK_STR(buf, "ro /usb0/g.crt");
        const char *s0 = r.d.mount_slots->spec(&r.c, 0), *s1 = r.d.mount_slots->spec(&r.c, 1);
        CHECK(s0 == s1);                                                     // one buffer, the base's, valid until the next call
        CHECK_STR(s1, "ro /usb0/g.crt");
        g_slot[0] = std::string(250, 'x');                                   // does not fit the base's buffer: -1, the slot reads as empty
        CHECK(r.d.mount_slots->spec(&r.c, 0) == 0);
        CHECK(mounts_slot_spec(&r.c, 0) == 0);
        g_slot[0] = "/usb0/a.d64";
        g_log.clear();
        g_refuse_next = true;
        CHECK_EQ(r.d.mount_slots->mount(&r.c, 0, "/usb0/b.d64", msg, sizeof(msg)), 1);
        CHECK_STR(msg, "no such medium");
        CHECK_STR(g_slot[0].c_str(), "/usb0/a.d64");                         // the slot that cannot take the medium keeps what it held
        CHECK_EQ(r.d.mount_slots->mount(&r.c, 0, "/usb0/b.d64", msg, sizeof(msg)), 0);
        CHECK_STR(g_slot[0].c_str(), "/usb0/b.d64");
        CHECK_EQ(g_state_at_mount & CTX_MEDIA_RESTORING, 0u);                // an ordinary mount is not a restore
        CHECK_EQ(r.d.mount_slots->eject(&r.c, 0, msg, sizeof(msg)), 0);
        CHECK(r.d.mount_slots->spec(&r.c, 0) == 0);
        CHECK(!cx->media_source("D1", buf, sizeof(buf)));
        CHECK_STR(joined().c_str(), "slot_mount D1 /usb0/b.d64,slot_mount D1 /usb0/b.d64,slot_eject D1");

        // ---- (2b) the resets: the write-back first (media_pending, media_flush), then the hook of the reset
        char rm[200];
        g_pending = true;
        g_log.clear();
        CHECK_EQ(boot_warm_reset(&r.c, rm, sizeof(rm)), 0);
        CHECK_STR(joined().c_str(), "media_pending,media_flush,warm_reset");
        CHECK(!g_pending);
        g_log.clear();
        g_pending = true;
        g_flush_fail = true;                                                 // a write-back that fails stops the reset and says why: no warm_reset
        CHECK(boot_warm_reset(&r.c, rm, sizeof(rm)) != 0);
        CHECK_STR(rm, "the card refuses the write-back");
        CHECK_STR(joined().c_str(), "media_pending,media_flush");
        g_flush_fail = false;
        g_pending = false;
        g_log.clear();
        CHECK_EQ(boot_cold_reset(&r.c, rm, sizeof(rm)), 0);
        CHECK_STR(joined().c_str(), "media_pending,media_flush,init,release");
        g_log.clear();
        CHECK_EQ(boot_restart(&r.c, rm, sizeof(rm)), 0);
        CHECK_STR(joined().c_str(), "media_pending,media_flush,cold_start,init,release");
        hooks_detach();
    }

    // ---- (2c) a table without warm_reset, cold_start and the media members: those descriptor members are null, a warm reset is a cold one, the control hooks are still the library's
    {
        make_table();
        g_table.warm_reset = 0;
        g_table.cold_start = 0;
        g_table.media_flush = 0;
        g_table.media_pending = 0;
        g_table.release = 0;
        Run r(0);
        CHECK_EQ(r.attach(), 0);
        CHECK(r.d.warm_reset == 0 && r.d.cold_start == 0 && r.d.media_flush == 0 && r.d.media_pending == 0);
        CHECK(r.d.init != 0 && r.d.release != 0);                            // boot.cc calls both without a test
        char rm[200];
        g_log.clear();
        CHECK_EQ(boot_warm_reset(&r.c, rm, sizeof(rm)), 0);
        CHECK_STR(joined().c_str(), "init");                                 // the cold reset: hold, release (a null member does nothing)
        hooks_detach();
    }

    // ---- (4) what is not there: the library is not loaded, it has no export, the export is of another major, the table has no slot members
    {
        make_table();
        Run r(0);
        char w[200];
        CHECK_EQ(hooks_attach_lib(&r.ld, "other", w, sizeof(w)), -1);
        CHECK(strstr(w, "\"other\"") && strstr(w, "does not export corehooks at major 1"));    // a library the app is not linked with has no slot
        CHECK(!hooks_present());
        const char *err = hooks_bind(&r.d);                                  // no table: the control hooks are bound to do nothing, the slots are gone, the answer says why
        CHECK(err != 0 && strstr(err, "no table of hooks"));
        CHECK(r.d.init != 0 && r.d.release != 0 && r.d.mount_slots == 0);
        char err2[LIB_ERR_MAX];
        CHECK_EQ(link_lib(r.ld, "cnohooks", reg_cnohooks, err2, LIB_ERR_MAX), LIB_OK);
        CHECK_EQ(hooks_attach_lib(&r.ld, "cnohooks", w, sizeof(w)), -1);
        CHECK(strstr(w, "does not export corehooks at major 1"));
        CHECK_EQ(link_lib(r.ld, "cmajor2", reg_cmajor2, err2, LIB_ERR_MAX), LIB_OK);
        CHECK(g_libslot_bound[1] != 0);                                      // lib_register delivered its table at the slot its TOML B declared
        CHECK_EQ(hooks_attach_lib(&r.ld, "cmajor2", w, sizeof(w)), -1);      // the export is there, at major 2: not ours
        CHECK(strstr(w, "does not export corehooks at major 1"));
        CHECK(!hooks_present());
    }
    {
        make_table(false);                                                   // a table with the control members but no slot_spec, slot_mount, slot_eject
        Run r(0);
        CHECK_EQ(r.attach(), 0);
        CHECK(r.bind_err != 0 && strstr(r.bind_err, "slot_spec"));
        CHECK(r.d.mount_slots == 0);                                         // "a row that does nothing is a defect": no slot rows
        CHECK(r.d.init != 0);
        hooks_detach();
    }
    {
        make_table(false);                                                   // the slots go, so does "Persist medium mounts" that the record's [mount] names brought (it does nothing without a slot)
        Run r(0);
        auto has_persist_in = [](const Setting *v, int n) { for (int i = 0; i < n; i++) { if (!strcasecmp(v[i].key, PERSIST_KEY)) return true; } return false; };
        auto has_persist = [&](const CoreDesc &x) { return has_persist_in(x.settings, x.nsettings); };
        const int before = r.d.nsettings;
        const Setting *own = r.d.settings;
        CHECK(has_persist(r.d));                                             // persist_extend put it there, from the record's [mount] names
        CHECK_EQ(r.attach(), 0);
        CHECK(r.d.mount_slots == 0 && !mounts_have_slots(&r.d));
        CHECK(!has_persist(r.d) && r.d.nsettings == before - 1);
        CHECK(own != r.d.settings && has_persist_in(own, before));            // the array persist_extend filled is not written, the descriptor got a copy
        hooks_detach();
    }
    {
        make_table();                                                        // a descriptor with no hooks_lib is not touched
        CoreDesc plain;
        memset(&plain, 0, sizeof(plain));
        CHECK(hooks_bind(&plain) == 0 && plain.init == 0 && plain.mount_slots == 0);
    }
    // ---- (5) T312: a slot loaded in steps
    {   // S3: the restore at the start with a screen steps the library's slot_mount; the boot screen says "Loading", the file, the percentage, and <- cancels
        make_table();
        g_chunks = 3;
        g_chunk = g_step_calls = 0;
        Run r("[Model Core Settings]\nPersist medium mounts=Yes\nMount Cart=/usb0/games/big.gba\n");
        CHECK_EQ(r.attach(), 0);
        CHECK(r.d.mount_slots->steps);                                       // a library's slots may step; an engine compiled into the app does not (desc.h)
        g_slot[1].clear();
        StepUi ui;
        CHECK_EQ(boot_start(&r.c, &ui), BOOT_RUNNING);
        CHECK_EQ(count_of("slot_mount Cart /usb0/games/big.gba"), 3);        // three chunks, the same slot and spec each time
        CHECK_EQ(g_step_calls, 3);
        CHECK((g_state_in_step & CTX_MEDIA_RESTORING) != 0);
        CHECK_STR(g_slot[1].c_str(), "/usb0/games/big.gba");
        CHECK_EQ((int)ui.shown.size(), 2);                                   // between two calls: after the first and the second chunk
        if (ui.shown.size() == 2) {
            CHECK_STR(ui.shown[0].c_str(), "Loading|big.gba: 33%\n\n<- cancels");
            CHECK_STR(ui.shown[1].c_str(), "Loading|big.gba: 66%\n\n<- cancels");
        }
        CHECK_EQ(ui.ticks, 2);                                               // the board renders between two calls
        CHECK_EQ(ui.key_reads, 2);
        CHECK_EQ(ui.clears, 1);
        CHECK(!r.c.job_step && !r.c.job_cancel && r.c.job_pct == 0 && !r.c.job_path[0]);    // nothing of the restore is left for the menu's next job
        CHECK(!r.c.notice_pending);
        CHECK(r.c.started && !r.c.media_restoring);
        hooks_detach();
    }
    {   // S4, D4: <- after the first chunk: the next call carries the cancel, the library lets go, the slot stays empty, the note says so, the stored key stays
        make_table();
        g_chunks = 3;
        g_chunk = g_step_calls = 0;
        g_cancel_seen = false;
        Run r("[Model Core Settings]\nPersist medium mounts=Yes\nMount Cart=/usb0/games/big.gba\n");
        CHECK_EQ(r.attach(), 0);
        g_slot[1].clear();
        StepUi ui;
        ui.cancel_at = 1;
        CHECK_EQ(boot_start(&r.c, &ui), BOOT_RUNNING);
        CHECK(g_cancel_seen);
        CHECK_EQ(count_of("slot_mount Cart /usb0/games/big.gba"), 2);        // the chunk, then the call that lets go
        CHECK(g_slot[1].empty());
        CHECK_EQ((int)ui.shown.size(), 1);
        CHECK_EQ(ui.clears, 1);
        CHECK(r.c.notice_pending && strstr(r.c.notice, "Cart: not mounted (cancelled)") != 0);
        char val[Settings::MOUNT_VAL_LEN];
        CHECK(r.st->mount_get("Mount Cart", val, sizeof(val)) && !strcmp(val, "/usb0/games/big.gba"));     // the next start tries again, as for a medium that is missing
        CHECK(!r.c.job_step && !r.c.job_cancel);
        hooks_detach();
    }
    {   // S5: no screen (a restore without a ui): one call without job_step, as before; a SLOT_MORE the base did not ask for is a failure
        make_table();
        g_chunks = 3;
        g_chunk = g_step_calls = 0;
        Run r("[Model Core Settings]\nPersist medium mounts=Yes\nMount Cart=/usb0/games/big.gba\n");
        CHECK_EQ(r.attach(), 0);
        g_slot[1].clear();
        g_log.clear();
        mounts_restore(&r.c, 0);
        CHECK_STR(joined().c_str(), "slot_mount Cart /usb0/games/big.gba");
        CHECK_EQ(g_step_calls, 0);
        CHECK_STR(g_slot[1].c_str(), "/usb0/games/big.gba");
        char msg[200];
        g_more_always = true;
        CHECK_EQ(r.d.mount_slots->mount(&r.c, 1, "/usb0/x.gba", msg, sizeof(msg)), 1);
        r.c.job_step = true;
        CHECK_EQ(r.d.mount_slots->mount(&r.c, 1, "/usb0/x.gba", msg, sizeof(msg)), SLOT_MORE);
        r.c.job_step = false;
        g_more_always = false;
        hooks_detach();
    }
    {   // review 13: a library that answers SLOT_MORE for ever with no progress, and ignores the cancel too: the restore cancels it after STEP_STALL_MAX answers, stops after as
        // many again, ejects the slot and starts; the note says why
        make_table();
        g_chunks = 0;
        Run r("[Model Core Settings]\nPersist medium mounts=Yes\nMount Cart=/usb0/games/big.gba\n");
        CHECK_EQ(r.attach(), 0);
        g_slot[1] = "/usb0/games/big.gba";                                  // what h_spec reports: the base ejects it at the end
        g_more_always = true;
        StepUi ui;
        ui.max_ticks = 600;
        g_log.clear();
        CHECK_EQ(boot_start(&r.c, &ui), BOOT_RUNNING);
        g_more_always = false;
        CHECK_EQ(count_of("slot_mount Cart /usb0/games/big.gba"), 512);        // 256 without progress, then 256 that carry the cancel, then no call
        CHECK_EQ(count_of("slot_eject Cart"), 1);
        CHECK(g_slot[1].empty());
        CHECK(r.c.notice_pending && strstr(r.c.notice, "Cart: not mounted (stopped: no progress)") != 0);
        CHECK(!r.c.job_step && !r.c.job_cancel);
        CHECK(r.c.started && !r.c.media_restoring);
        hooks_detach();
    }
    {   // final review A9: <- after the first chunk, and the library ignores the cancel but moves its percentage on every answer: from the cancel on every answer counts, so
        // the restore stops after STEP_STALL_MAX calls with the cancel (before, progress started the count again and it never ended); the slot is noted as cancelled
        make_table();
        g_chunks = 0;
        g_chunk = 0;
        Run r("[Model Core Settings]\nPersist medium mounts=Yes\nMount Cart=/usb0/games/big.gba\n");
        CHECK_EQ(r.attach(), 0);
        g_slot[1].clear();
        g_prog_mode = 3;
        StepUi ui;
        ui.cancel_at = 1;
        ui.max_ticks = 600;
        g_log.clear();
        CHECK_EQ(boot_start(&r.c, &ui), BOOT_RUNNING);
        g_prog_mode = 0;
        CHECK_EQ(count_of("slot_mount Cart /usb0/games/big.gba"), 1 + STEP_STALL_MAX);    // the first chunk, then 256 calls with the cancel, then no call
        CHECK(r.c.notice_pending && strstr(r.c.notice, "Cart: not mounted (cancelled)") != 0);
        CHECK(!r.c.job_step && !r.c.job_cancel);
        CHECK(r.c.started && !r.c.media_restoring);
        hooks_detach();
    }
    {   // second review 2: a restore whose percentage starts again every 100 answers (a second file, a phase) is progress, not a stall: 600 answers, more than 256 of them
        // without a new maximum, and the slot is loaded
        make_table();
        g_chunks = 0;
        g_chunk = 0;
        g_cancel_seen = false;
        Run r("[Model Core Settings]\nPersist medium mounts=Yes\nMount Cart=/usb0/games/big.gba\n");
        CHECK_EQ(r.attach(), 0);
        g_slot[1].clear();
        g_prog_mode = 1;
        StepUi ui;
        ui.max_ticks = 700;
        g_log.clear();
        CHECK_EQ(boot_start(&r.c, &ui), BOOT_RUNNING);
        g_prog_mode = 0;
        CHECK_EQ(count_of("slot_mount Cart /usb0/games/big.gba"), 600);
        CHECK(!g_cancel_seen);
        CHECK_EQ(count_of("slot_eject Cart"), 0);
        CHECK_STR(g_slot[1].c_str(), "/usb0/games/big.gba");
        CHECK(!r.c.notice_pending);
        CHECK(!r.c.job_step && !r.c.job_cancel && r.c.job_pct == 0 && !r.c.job_path[0]);
        hooks_detach();
    }
    {   // S3a, D6: Load config as the menu's job (config_load_job, the operation config.load_job; the menu is open): `more` until the last chunk, then the settings and the reset
        make_table();
        g_chunks = 3;
        g_chunk = g_step_calls = 0;
        g_cancel_seen = false;
        Run r("[Model Core Settings]\nPersist medium mounts=Yes\n");
        CHECK_EQ(r.attach(), 0);
        g_slot[0].clear();
        g_slot[1].clear();
        Ui ui;
        CHECK_EQ(boot_start(&r.c, &ui), BOOT_RUNNING);
        r.c.menu_open = true;                                                // the menu's job runs only while the menu is open
        r.fs.put_text("/sd/cores/configs/Big.cfg", "[Model Core Settings]\nMount Cart=/usb0/games/big2.gba\n");
        r.fs.put_text("/sd/cores/configs/Two.cfg", "[Model Core Settings]\nMount D1=/usb0/d.d64\nMount Cart=/usb0/c.gba\n");
        r.fs.put_text("/sd/cores/configs/B.cfg", "[Model Core Settings]\nMount Cart=/usb0/b.gba\n");
        char msg[300];
        bool more = false, cancelled = false;
        g_log.clear();
        g_step_off_mount = false;
        CHECK_EQ(config_load_job(&r.c, "Big", false, msg, sizeof(msg), &more, &cancelled), 0);
        CHECK(more && !cancelled);
        CHECK_EQ(count_of("media_flush"), 1);                                // the write-back before the slots (T180 D4)
        CHECK(!g_step_off_mount);                                            // third review 5: it does not run stepped, only the slot's mount does
        CHECK_EQ(g_step_calls, 1);                                           // the job steps the slot: job_step() is true inside it, whoever calls
        CHECK(!r.c.job_step);                                                // and is put back after the call
        CHECK_EQ(r.c.job_pct, 33);
        CHECK_STR(r.c.job_path, "/usb0/games/big2.gba");                     // the menu's row says "Loading big2.gba" until the library names its own path
        CHECK(r.c.media_restoring && !r.c.mounts_ready);                     // held from the first call to the last
        CHECK_STR(r.c.config, "");
        CHECK_EQ(config_load(&r.c, "Big", msg, sizeof(msg)), 1);             // config.load (REST, a key) while the job's load waits: refused
        CHECK(strstr(msg, "is being loaded") != 0);
        CHECK_EQ(config_save(&r.c, "Mid", msg, sizeof(msg)), 1);             // second review 4: config.save (REST) while the load waits: refused, no file with the half-loaded slot
        CHECK(strstr(msg, "is being loaded") != 0 && strstr(msg, "Save when it is in") != 0);
        CHECK(!r.fs.has("/sd/cores/configs/Mid.cfg"));
        r.c.job_step = true;                                                 // review 2c: the menu's tick has set the flag for its own call when a queued config.load runs
        CHECK_EQ(config_load(&r.c, "Two", msg, sizeof(msg)), 1);             // refused too, and nothing of the waiting load moved
        r.c.job_step = false;
        CHECK_EQ(count_of("slot_mount Cart /usb0/games/big2.gba"), 1);
        CHECK_EQ(config_load_job(&r.c, "Big", true, msg, sizeof(msg), &more, &cancelled), 0);
        CHECK(more);
        CHECK_EQ(r.c.job_pct, 66);
        g_step_off_mount = false;
        CHECK_EQ(config_load_job(&r.c, "Big", true, msg, sizeof(msg), &more, &cancelled), 0);
        CHECK(!more && !cancelled);
        CHECK(strstr(msg, "Config \"Big\" loaded: 1 medium, core reset") != 0);
        CHECK_EQ(count_of("slot_mount Cart /usb0/games/big2.gba"), 3);
        CHECK_EQ(count_of("init"), 1);                                       // one reset, after the last chunk
        CHECK_EQ(count_of("media_flush"), 2);                                // and its write-back (boot_cold_reset: flush_first)
        CHECK(!g_step_off_mount);                                            // fourth review 2: the reset after the last chunk, its write-back too, does not run stepped
        CHECK(!r.c.job_step);
        CHECK_STR(g_slot[1].c_str(), "/usb0/games/big2.gba");
        CHECK_STR(r.c.config, "Big");
        CHECK(!r.c.media_restoring && r.c.mounts_ready);
        CHECK_EQ(config_save(&r.c, "Mid", msg, sizeof(msg)), 0);             // the contrast: nothing waits, the same save goes through and holds the loaded slot
        CHECK(strstr(r.fs.text("/sd/cores/configs/Mid.cfg").c_str(), "Mount Cart=/usb0/games/big2.gba") != 0);
        // D4: <- while D1 loads: D1 stays empty, Cart is not touched, the config is not taken over and nothing is reset
        g_log.clear();
        CHECK_EQ(config_load_job(&r.c, "Two", false, msg, sizeof(msg), &more, &cancelled), 0);
        CHECK(more);
        r.c.job_cancel = true;                                               // MenuCtl: MI_BUSY_CANCEL, then the next tick calls again
        CHECK_EQ(config_load_job(&r.c, "Two", true, msg, sizeof(msg), &more, &cancelled), 0);
        CHECK(!more && cancelled);
        CHECK(g_cancel_seen);
        CHECK(!r.c.job_cancel);
        CHECK_STR(msg, "");                                                  // second review 6: the reason only, and <- needs none (the details are on the console)
        CHECK(g_slot[0].empty());
        CHECK_STR(g_slot[1].c_str(), "/usb0/games/big2.gba");
        CHECK_STR(r.c.config, "Big");
        CHECK_EQ(count_of("init"), 0);
        CHECK_EQ(count_of("slot_mount Cart /usb0/c.gba"), 0);
        CHECK(!r.c.media_restoring && r.c.mounts_ready);
        // review 5: the cancel asked in one call and taken by the library only in the next (it loaded one more chunk first) still ends as cancelled
        g_log.clear();
        g_cancel_seen = false;
        CHECK_EQ(config_load_job(&r.c, "Two", false, msg, sizeof(msg), &more, &cancelled), 0);
        CHECK(more);
        r.c.job_cancel = true;
        g_ignore_cancel = 1;                                                 // the library clears the flag and loads its chunk anyway
        CHECK_EQ(config_load_job(&r.c, "Two", true, msg, sizeof(msg), &more, &cancelled), 0);
        CHECK(more && !cancelled && !r.c.job_cancel);                        // CoreCtx::job_cancel is down: the menu could not see the cancel from it
        CHECK_EQ(config_load_job(&r.c, "Two", true, msg, sizeof(msg), &more, &cancelled), 0);
        CHECK(!more && cancelled);
        CHECK(g_cancel_seen && g_slot[0].empty());
        CHECK_STR(r.c.config, "Big");
        // D7 (Alex, 2026-12-16): the run is bound to Big.cfg (Cart = big2.gba, Persist with it); B's load lets go of big2.gba at its first chunk (the library marks the slot,
        // mount_notify) and is cancelled: Big.cfg still names big2.gba, after the next writeback.poll too
        g_log.clear();
        g_cancel_seen = false;
        g_notify_letgo = true;
        CHECK_EQ(config_load_job(&r.c, "B", false, msg, sizeof(msg), &more, &cancelled), 0);
        CHECK(more);
        CHECK(g_slot[1].empty());                                            // big2.gba is let go
        r.c.job_cancel = true;
        CHECK_EQ(config_load_job(&r.c, "B", true, msg, sizeof(msg), &more, &cancelled), 0);
        CHECK(!more && cancelled && g_cancel_seen);
        g_notify_letgo = false;
        CHECK(g_slot[1].empty());                                            // D4: the slot stays empty in the running machine
        mounts_pass(&r.c);                                                   // writeback.poll
        CHECK(strstr(r.fs.text("/sd/cores/configs/Big.cfg").c_str(), "Mount Cart=/usb0/games/big2.gba") != 0);
        CHECK_STR(r.c.config, "Big");
        // the slot back for what follows
        CHECK_EQ(r.d.mount_slots->mount(&r.c, 1, "/usb0/games/big2.gba", msg, sizeof(msg)), 0);
        // review 2b: the menu closes while the job's load waits (a library's exit_to_machine): the next writeback.poll drops it through the cancel path (the library lets
        // go, nothing is stored); the job's next call, with the menu open again, answers cancelled with the reason; config.load works again
        g_log.clear();
        g_cancel_seen = false;
        CHECK_EQ(config_load_job(&r.c, "B", false, msg, sizeof(msg), &more, &cancelled), 0);
        CHECK(more);
        r.c.menu_open = false;
        mounts_pass(&r.c);
        CHECK(g_cancel_seen);
        CHECK(!r.c.media_restoring && r.c.mounts_ready);
        CHECK(!r.c.job_step && !r.c.job_cancel);
        CHECK(strstr(r.fs.text("/sd/cores/configs/Big.cfg").c_str(), "Mount Cart=/usb0/games/big2.gba") != 0);
        r.c.menu_open = true;
        CHECK_EQ(config_load_job(&r.c, "B", true, msg, sizeof(msg), &more, &cancelled), 0);
        CHECK(!more && cancelled);
        CHECK_STR(msg, "the menu closed");
        CHECK_EQ(count_of("slot_mount Cart /usb0/b.gba"), 2);                // the chunk, then the call with the cancel: no call after the drop
        // review 2a: the job ended without its last call (a failed tick): config_load_abandon, and the next pass drops the load
        g_cancel_seen = false;
        CHECK_EQ(config_load_job(&r.c, "B", false, msg, sizeof(msg), &more, &cancelled), 0);
        CHECK(more);
        config_load_abandon(&r.c);
        mounts_pass(&r.c);
        CHECK(g_cancel_seen && !r.c.media_restoring && r.c.mounts_ready);
        CHECK_EQ(config_load(&r.c, "Big", msg, sizeof(msg)), 0);             // nothing waits: config.load runs
        // a first call of a new job while the old job's load still waits: that load is cancelled first, the new one starts
        g_log.clear();
        g_cancel_seen = false;
        CHECK_EQ(config_load_job(&r.c, "B", false, msg, sizeof(msg), &more, &cancelled), 0);
        CHECK(more);
        CHECK_EQ(config_load_job(&r.c, "Two", false, msg, sizeof(msg), &more, &cancelled), 0);
        CHECK(g_cancel_seen);
        CHECK(more);                                                         // Two's D1, its first chunk
        CHECK_EQ(count_of("slot_mount D1 /usb0/d.d64"), 1);
        r.c.job_cancel = true;
        CHECK_EQ(config_load_job(&r.c, "Two", true, msg, sizeof(msg), &more, &cancelled), 0);
        CHECK(cancelled);
        // review 2c: config.load while the menu's tick has c->job_step set for a job of its own: one call per slot, the library never sees job_step()
        CHECK_EQ(r.d.mount_slots->mount(&r.c, 0, "/usb0/d.d64", msg, sizeof(msg)), 0);
        g_log.clear();
        g_step_calls = 0;
        r.c.job_step = true;
        CHECK_EQ(config_load(&r.c, "Two", msg, sizeof(msg)), 0);
        CHECK(r.c.job_step);                                                 // the menu's flag is put back
        r.c.job_step = false;
        CHECK_EQ(g_step_calls, 0);
        CHECK_EQ(count_of("slot_mount D1 /usb0/d.d64"), 1);
        CHECK_EQ(count_of("slot_mount Cart /usb0/c.gba"), 1);
        CHECK_STR(r.c.config, "Two");
        CHECK(!r.c.media_restoring && r.c.mounts_ready);
        // fourth review 2: a first call whose slots all load in it (one chunk): done at once; only the slot's mount ran stepped, not the write-back before it, the
        // eject of D1 (Big names no D1) nor the reset after it
        g_chunks = 1;
        g_log.clear();
        g_step_calls = 0;
        g_step_off_mount = false;
        CHECK_EQ(config_load_job(&r.c, "Big", false, msg, sizeof(msg), &more, &cancelled), 0);
        CHECK(!more && !cancelled);
        CHECK(strstr(msg, "Config \"Big\" loaded: 1 medium, core reset") != 0);
        CHECK_EQ(g_step_calls, 1);                                           // the slot's mount was stepped
        CHECK_EQ(count_of("slot_eject D1"), 1);
        CHECK_EQ(count_of("media_flush"), 2);                                // the write-back before the slots and the reset's
        CHECK_EQ(count_of("init"), 1);
        CHECK(!g_step_off_mount);
        CHECK(!r.c.job_step);
        CHECK_STR(g_slot[1].c_str(), "/usb0/games/big2.gba");
        CHECK_STR(r.c.config, "Big");
        hooks_detach();
        g_chunks = 0;
    }
    {   // second review 2: a config job whose slot stays at 100 % and names a new phase in the path every 200 answers is progress, not a stall: 600 answers, the config loads
        make_table();
        g_chunks = 0;
        g_chunk = 0;
        g_cancel_seen = false;
        Run r("[Model Core Settings]\nPersist medium mounts=Yes\n");
        CHECK_EQ(r.attach(), 0);
        g_slot[0].clear();
        g_slot[1].clear();
        Ui ui;
        CHECK_EQ(boot_start(&r.c, &ui), BOOT_RUNNING);
        r.c.menu_open = true;
        r.fs.put_text("/sd/cores/configs/Big.cfg", "[Model Core Settings]\nMount Cart=/usb0/games/big2.gba\n");
        g_prog_mode = 2;
        g_log.clear();
        char msg[300];
        bool more = false, cancelled = false;
        CHECK_EQ(config_load_job(&r.c, "Big", false, msg, sizeof(msg), &more, &cancelled), 0);
        int calls = 1;
        while (more && calls < 1000) {
            CHECK_EQ(config_load_job(&r.c, "Big", true, msg, sizeof(msg), &more, &cancelled), 0);
            calls++;
        }
        g_prog_mode = 0;
        CHECK_EQ(calls, 600);
        CHECK(!cancelled && !g_cancel_seen);
        CHECK(strstr(msg, "Config \"Big\" loaded: 1 medium, core reset") != 0);
        CHECK_STR(g_slot[1].c_str(), "/usb0/games/big2.gba");
        CHECK_STR(r.c.config, "Big");
        hooks_detach();
    }
    // ---- (5) T312, self-review
    {   // D4: the keys that cancel a stepped load on the boot screen: the C64's left arrow and the USB keyboard's ESC, no other (RUN/STOP, the board's leave key, is none)
        CHECK(boot_cancel_key(KEY_ESCAPE));
        CHECK(boot_cancel_key(0x60));
        CHECK(!boot_cancel_key(KEY_BREAK));
        CHECK(!boot_cancel_key(KEY_RETURN));
        CHECK(!boot_cancel_key('a'));
        CHECK(!boot_cancel_key(KEY_F10));
    }
    {   // S1: a library built against base 4.1 has a table that ends before slot_steps: its slots do not step, slot_mount never sees job_step() true, neither in the
        // restore with a screen nor in a config job, and each mount is one call. The table's bytes past its size are not read (slot_steps set there all the same).
        make_table();
        g_table.size = (uint32_t)offsetof(CoreHooks, slot_steps);
        g_table.slot_steps = 1;
        g_chunks = 3;
        g_chunk = g_step_calls = 0;
        Run r("[Model Core Settings]\nPersist medium mounts=Yes\nMount Cart=/usb0/games/big.gba\n");
        CHECK_EQ(r.attach(), 0);
        CHECK(r.d.mount_slots && !r.d.mount_slots->steps);
        g_slot[1].clear();
        StepUi ui;
        CHECK_EQ(boot_start(&r.c, &ui), BOOT_RUNNING);
        CHECK_EQ(count_of("slot_mount Cart /usb0/games/big.gba"), 1);
        CHECK_EQ(g_step_calls, 0);
        CHECK(ui.shown.empty());
        CHECK_STR(g_slot[1].c_str(), "/usb0/games/big.gba");
        r.c.menu_open = true;
        r.fs.put_text("/sd/cores/configs/Big.cfg", "[Model Core Settings]\nMount Cart=/usb0/games/big2.gba\n");
        char msg[300];
        bool more = false, cancelled = false;
        CHECK_EQ(config_load_job(&r.c, "Big", false, msg, sizeof(msg), &more, &cancelled), 0);
        CHECK(!more && !cancelled);                                          // one call: the slot does not step, config_mount leaves job_step down
        CHECK_EQ(g_step_calls, 0);
        CHECK_STR(g_slot[1].c_str(), "/usb0/games/big2.gba");
        hooks_detach();
        make_table();                                                        // a table of base 4.2 that leaves slot_steps 0: no steps either
        g_table.slot_steps = 0;
        Run r2("[Model Core Settings]\nPersist medium mounts=Yes\n");
        CHECK_EQ(r2.attach(), 0);
        CHECK(r2.d.mount_slots && !r2.d.mount_slots->steps);
        hooks_detach();
        g_chunks = 0;
    }
    {   // S3 (self-review): <- at the start after the library marked the slot (ctx.mount_notify when it let go of the old medium): the cancel drops the mark, so the first
        // writeback.poll after the start stores nothing and the stored key stays (S4: the next start tries again)
        make_table();
        g_chunks = 3;
        g_chunk = g_step_calls = 0;
        g_cancel_seen = false;
        g_notify_letgo = true;
        Run r("[Model Core Settings]\nPersist medium mounts=Yes\nMount Cart=/usb0/games/big.gba\n");
        CHECK_EQ(r.attach(), 0);
        g_slot[1].clear();
        StepUi ui;
        ui.cancel_at = 1;
        CHECK_EQ(boot_start(&r.c, &ui), BOOT_RUNNING);
        g_notify_letgo = false;
        CHECK(g_cancel_seen && g_slot[1].empty());
        CHECK(r.c.mounts_ready);
        mounts_pass(&r.c);                                                   // writeback.poll
        CHECK(strstr(r.fs.text("/sd/cores/modelcore.cfg").c_str(), "Mount Cart=/usb0/games/big.gba") != 0);
        char val[Settings::MOUNT_VAL_LEN];
        CHECK(r.st->mount_get("Mount Cart", val, sizeof(val)) && !strcmp(val, "/usb0/games/big.gba"));
        hooks_detach();
        g_chunks = 0;
    }
    {   // D7 with the run bound to the core's own .cfg (no config loaded), Persist On: a config load that waits stores nothing, through a write-back pass between two chunks
        // too (mounts_ready is down while it waits), and its cancel leaves the .cfg as it was; the slot the library finished anyway after the cancel is ejected (D4)
        make_table();
        g_chunks = 3;
        g_chunk = g_step_calls = 0;
        g_cancel_seen = false;
        Run r("[Model Core Settings]\nPersist medium mounts=Yes\nMount Cart=/usb0/old.gba\n");
        CHECK_EQ(r.attach(), 0);
        g_slot[0].clear();
        g_slot[1].clear();
        g_chunks = 0;                                                        // the start mounts old.gba in one call
        Ui ui;
        CHECK_EQ(boot_start(&r.c, &ui), BOOT_RUNNING);
        CHECK_STR(g_slot[1].c_str(), "/usb0/old.gba");
        CHECK_STR(r.c.config, "");
        r.c.menu_open = true;
        r.fs.put_text("/sd/cores/configs/B.cfg", "[Model Core Settings]\nMount Cart=/usb0/b.gba\n");
        const std::string before = r.fs.text("/sd/cores/modelcore.cfg");
        g_chunks = 3;
        g_notify_letgo = true;
        char msg[300];
        bool more = false, cancelled = false;
        CHECK_EQ(config_load_job(&r.c, "B", false, msg, sizeof(msg), &more, &cancelled), 0);
        CHECK(more && g_slot[1].empty());                                    // old.gba is let go and the slot marked
        g_notify_letgo = false;
        mounts_pass(&r.c);                                                   // a write-back pass while the load waits (the menu open: nothing is dropped)
        CHECK(r.c.media_restoring);
        CHECK_STR(r.fs.text("/sd/cores/modelcore.cfg").c_str(), before.c_str());
        r.c.job_cancel = true;
        g_ignore_cancel = 2;                                                 // the library takes neither cancel and finishes the load
        g_log.clear();
        CHECK_EQ(config_load_job(&r.c, "B", true, msg, sizeof(msg), &more, &cancelled), 0);
        CHECK(more && !cancelled);
        CHECK_EQ(config_load_job(&r.c, "B", true, msg, sizeof(msg), &more, &cancelled), 0);
        CHECK(!more && cancelled);
        CHECK(!g_cancel_seen);
        CHECK_EQ(count_of("slot_eject Cart"), 1);                            // config_cancelled ejects what the library finished anyway
        CHECK(g_slot[1].empty());
        CHECK(!r.c.media_restoring && r.c.mounts_ready);
        mounts_pass(&r.c);
        CHECK_STR(r.fs.text("/sd/cores/modelcore.cfg").c_str(), before.c_str());
        CHECK_STR(r.c.config, "");
        hooks_detach();
        g_chunks = 0;
        g_ignore_cancel = 0;
    }
    {   // D7 (self-review): the cancel drops only the marks of the slots the load went through. D1 was ejected by the library's own doing before the load (marked, not yet
        // stored); the config names no D1 and the slot is empty, so the load does not touch it: the next pass after the cancel stores D1's change, and Cart's key stays
        make_table();
        g_chunks = 0;
        g_chunk = g_step_calls = 0;
        g_cancel_seen = false;
        Run r("[Model Core Settings]\nPersist medium mounts=Yes\nMount D1=/usb0/d.d64\nMount Cart=/usb0/old.gba\n");
        CHECK_EQ(r.attach(), 0);
        g_slot[0].clear();
        g_slot[1].clear();
        Ui ui;
        CHECK_EQ(boot_start(&r.c, &ui), BOOT_RUNNING);
        CHECK_STR(g_slot[0].c_str(), "/usb0/d.d64");
        g_slot[0].clear();                                                   // the library lets go of D1 by itself
        g_api->ctx->mount_notify("D1");
        CHECK_EQ(r.c.mounts_dirty[0], 1);
        r.c.menu_open = true;
        r.fs.put_text("/sd/cores/configs/B.cfg", "[Model Core Settings]\nMount Cart=/usb0/b.gba\n");
        g_chunks = 3;
        g_notify_letgo = true;
        char msg[300];
        bool more = false, cancelled = false;
        CHECK_EQ(config_load_job(&r.c, "B", false, msg, sizeof(msg), &more, &cancelled), 0);
        CHECK(more);
        g_notify_letgo = false;
        r.c.job_cancel = true;
        CHECK_EQ(config_load_job(&r.c, "B", true, msg, sizeof(msg), &more, &cancelled), 0);
        CHECK(!more && cancelled && g_cancel_seen);
        CHECK_EQ(r.c.mounts_dirty[0], 1);
        CHECK_EQ(r.c.mounts_dirty[1], 0);
        mounts_pass(&r.c);
        const std::string cfg = r.fs.text("/sd/cores/modelcore.cfg");
        CHECK(cfg.find("Mount D1=") == std::string::npos);                   // D1's own change is stored
        CHECK(cfg.find("Mount Cart=/usb0/old.gba") != std::string::npos);    // the load's is not
        hooks_detach();
        g_chunks = 0;
    }
    {   // D7, Persist Off (the person's choice in the .cfg, with a key an earlier run with Persist On left): the cancelled config load leaves the .cfg as it was
        make_table();
        g_chunks = 0;
        g_chunk = g_step_calls = 0;
        g_cancel_seen = false;
        Run r("[Model Core Settings]\nPersist medium mounts=No\nMount Cart=/usb0/old.gba\n");
        CHECK_EQ(r.attach(), 0);
        g_slot[0].clear();
        g_slot[1].clear();
        Ui ui;
        CHECK_EQ(boot_start(&r.c, &ui), BOOT_RUNNING);
        CHECK(g_slot[1].empty());                                            // Off: nothing is restored
        char msg[300];
        CHECK_EQ(r.d.mount_slots->mount(&r.c, 1, "/usb0/now.gba", msg, sizeof(msg)), 0);
        r.c.menu_open = true;
        r.fs.put_text("/sd/cores/configs/B.cfg", "[Model Core Settings]\nMount Cart=/usb0/b.gba\n");
        const std::string before = r.fs.text("/sd/cores/modelcore.cfg");
        g_chunks = 3;
        g_notify_letgo = true;
        bool more = false, cancelled = false;
        CHECK_EQ(config_load_job(&r.c, "B", false, msg, sizeof(msg), &more, &cancelled), 0);
        CHECK(more);
        g_notify_letgo = false;
        r.c.job_cancel = true;
        CHECK_EQ(config_load_job(&r.c, "B", true, msg, sizeof(msg), &more, &cancelled), 0);
        CHECK(!more && cancelled && g_cancel_seen);
        mounts_pass(&r.c);
        CHECK_STR(r.fs.text("/sd/cores/modelcore.cfg").c_str(), before.c_str());
        CHECK_STR(r.c.config, "");
        hooks_detach();
        g_chunks = 0;
    }
    // ---- (6) T323: a library's apply of a file row keeps the path with api->settings->set_text (S1 to S4)
    {
        static const char *const none[1] = { "" };
        static const char *const ab[2] = { "A", "B" };
        Setting rows[3];
        memset(rows, 0, sizeof(rows));
        rows[0].key = "Model ROM"; rows[0].values = none; rows[0].nvalues = 1; rows[0].when = WHEN_LIVE; rows[0].apply = "model.rom"; rows[0].kind = 3;
        rows[1].key = "Model Mode"; rows[1].values = ab; rows[1].nvalues = 2;
        rows[2].key = "Model Name"; rows[2].values = none; rows[2].nvalues = 1; rows[2].kind = 1; rows[2].base = 40;
        g_extra_rows = rows;
        g_extra_n = 3;
        make_table();
        Run r("[Model Core Settings]\nModel Mode=B\n");
        g_extra_rows = 0;
        g_extra_n = 0;
        CHECK_EQ(r.attach(), 0);
        CHECK(g_api->settings->size > offsetof(SvcSettings, set_text) && g_api->settings->set_text != 0);
        static int applied, last_ok, ix_rom, ix_mode, ix_name;
        applied = last_ok = 0;
        ix_rom = g_api->settings->find("Model ROM");
        ix_mode = g_api->settings->find("Model Mode");
        ix_name = g_api->settings->find("Model Name");
        CHECK(ix_rom >= 0 && ix_mode >= 0 && ix_name >= 0);
        static const ArgSpec rom_args[] = { ARG_PATH("path") };
        ops_of(&r.c)->add_op("model.rom", rom_args, 1, [](CoreCtx *, const OpArgs &a, OpOut &) -> int {
            applied++;
            last_ok = g_api->settings->set_text(ix_rom, a.s(0)) ? 1 : 0;
            return OPE_OK;
        });
        // S1: the base calls the apply with the picked path (as the menu, REST settings.set and a staged .cfg do); the apply keeps it
        OpIn in = in_str("path", "/usb0/roms/model.rom");
        OpResult res;
        CHECK_EQ(ops_call_direct(&r.c, "model.rom", &in, 1, &res), OPE_OK);
        CHECK_EQ(applied, 1);                                                // the write did not call the apply again
        CHECK_EQ(last_ok, 1);
        CHECK_STR(g_api->settings->text(ix_rom), "/usb0/roms/model.rom");
        CHECK_STR(r.st->text(ix_rom), "/usb0/roms/model.rom");
        CHECK_EQ(g_api->settings->layer(ix_rom), 2);
        // S2: a list setting, a bad index, a null text, a text that does not fit: false and nothing changed
        const int mode_before = g_api->settings->value(ix_mode);
        CHECK(!g_api->settings->set_text(ix_mode, "A"));
        CHECK_EQ(g_api->settings->value(ix_mode), mode_before);
        CHECK(!g_api->settings->set_text(-1, "x"));
        CHECK(!g_api->settings->set_text(r.st->count(), "x"));
        CHECK(!g_api->settings->set_text(ix_rom, 0));
        CHECK_STR(g_api->settings->text(ix_rom), "/usb0/roms/model.rom");
        std::string longt(128, 'x');
        CHECK(!g_api->settings->set_text(ix_rom, longt.c_str()));
        CHECK_STR(g_api->settings->text(ix_rom), "/usb0/roms/model.rom");
        std::string fit(127, 'y');
        CHECK(g_api->settings->set_text(ix_name, fit.c_str()));              // the longest text that fits; a plain text row takes it too
        CHECK_STR(g_api->settings->text(ix_name), fit.c_str());
        CHECK(g_api->settings->set_text(ix_name, "Model"));
        // S3: the path is in the .cfg the base wrote and comes back from it at the next start
        CHECK(r.fs.text("/sd/cores/modelcore.cfg").find("Model ROM=/usb0/roms/model.rom") != std::string::npos);
        Settings again(r.d.settings, r.d.nsettings, r.d.store, &r.fs, "/sd/cores/modelcore.cfg", 0);
        again.load();
        CHECK_STR(again.text(ix_rom), "/usb0/roms/model.rom");
        CHECK_STR(again.text(ix_name), "Model");
        CHECK_EQ(again.value(ix_mode), 1);
        hooks_detach();
    }
    // ---- (7) T333: the key and joystick members of base 4.4 at the end of api->io, found with SVC_HAS, reach the host the loader runs on (S6)
    {
        make_table();
        Run r(0);
        const SvcIo *io = g_api->io;
        CHECK(io != 0);
        CHECK(SVC_HAS(io, keys_tap) && SVC_HAS(io, keys_press) && SVC_HAS(io, keys_release) && SVC_HAS(io, keys_release_all) && SVC_HAS(io, joy_set) &&
              SVC_HAS(io, joy_release_all) && SVC_HAS(io, input_held));
        CHECK_EQ(io->size, (uint32_t)sizeof(SvcIo));
        CHECK_EQ(offsetof(SvcIo, keys_tap), offsetof(SvcIo, window) + sizeof(io->window));    // appended after window: every member of 4.3 keeps its place
        SvcIo older = *io;
        older.size = (uint32_t)offsetof(SvcIo, keys_tap);                    // the table of a base before 4.4 ends at window: a library sees no member and calls none
        CHECK(!SVC_HAS(&older, keys_tap) && !SVC_HAS(&older, input_held) && SVC_HAS(&older, window));
        g_in.clear();
        uint8_t m[8] = { 0, 0x04, 0, 0, 0, 0, 0, 0 };                        // a: input_api.h's row 1, col 2
        CHECK(io->keys_tap(m, true, 3, 4));
        io->keys_press(m);
        io->keys_release(m);
        io->keys_release_all();
        io->joy_set(2, 0x11);
        io->joy_release_all();
        uint8_t hm[8];
        bool rs = false;
        uint8_t joy[2] = { 0, 0 };
        CHECK(io->input_held(hm, &rs, joy));
        CHECK_STR(g_in.c_str(), "tap 4 1 3 4;press 4;release 4;release_all;joy 2 17;joy_release_all;held;");
        CHECK_EQ(hm[1], 0x04); CHECK(rs); CHECK_EQ(joy[1], 0x11);
        hooks_detach();
    }
    if (!g_fails) {
        printf("test_corelib: %d checks\n", g_checks);
    }
    return g_fails ? 1 : 0;
}
