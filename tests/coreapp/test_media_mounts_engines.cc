// T180 D2 and D5 for every core (docs/specs/done/T180-media-housekeeping.md, scenarios S2, S3 and S8): the cores whose media engine has a mount state of its own - the Apple IIe
// (D1 D2 S7.1 S7.2), the Atari (D1-D4, the cartridge, a .xex boot disk), the CPC (A B Tape), the Spectrum (Tape), the drive library of the VC-20, the C128, the C264 and the C64
// (Drive A, read/write, read only, unlinked) with the cartridge ports of the C64 and the C264, the NES, the SNES and the Neo Geo (the game, a .neo file or a ROM set folder) -
// keep their mounts in the core's .cfg ("Persist medium mounts"), mount them again in boot_start BEFORE the core is released, leave a slot whose medium is gone empty with a note,
// and take a named media set in and out with one write-back first and exactly one reset. The descriptors and their operations are the real ones; the machines are models of the
// register blocks (FakeIo, the drive model, the C64 model). A "restart" is a new application run on the same files: new context, new settings read from the .cfg, boot_start.
#include <functional>
#include <memory>
#include <string>
#include <vector>
#include "check.h"
#include "c64_model.h"
#include "boot.h"
#include "cores.h"
#include "settings.h"
#include "ops_glue.h"
#ifndef MME_OWN_APP          // stands on the shared app's cores; the VIC-20's app is its own build (run.sh vc20app) with its core only
#include "c64_cart.h"
#endif
#ifndef MME_NO_DRIVE
#include "drive_model.h"
#include "disk_build.h"
#endif
#include "menutree.h"
#include "mediamounts.h"
#include "engines.h"
#ifndef MME_OWN_APP          // stands on the shared app's cores; the VIC-20's app is its own build (run.sh vc20app) with its core only
#include "c64_regs.h"
#endif
#ifndef MME_NO_DRIVE
#include "d1541_drive.h"
#endif

const CoreDesc *const core_table[] = { 0 };            // the shared unit's profile is the cartridge port's stub core below, which is no table entry

typedef std::vector<uint8_t> Bytes;

// ---- the machines ------------------------------------------------------------------------------------------------------------------------
#ifdef MME_NO_DRIVE
struct GIo : FakeIo { };                              // the Spectrum, the CPC and the NES have no drive behind a window
#else
struct GIo : FakeIo {                                    // a register file, the arrays and a drive behind the drive window
    DriveModel dm;
    DRIVE_IO_FORWARD(dm)
};
#endif


#ifndef MME_OWN_APP          // stands on the shared app's cores; the VIC-20's app is its own build (run.sh vc20app) with its core only
// The cartridge port of a C64 core (T239.3 P1-8: the C64 core is TRX64-Ultimate's; this stub core has the one slot "Cartridge" the library c64_cart.cc serves, on the C64 model): the reset's hold and
// release, the end of the SID player's cartridge with it, and the slot's three calls into the library.
static int cart_init(CoreCtx *c, char *, int) { c->io->mode_reset(true); c64_cart_player_end(c); return 0; }
static int cart_release(CoreCtx *c, char *, int) { c->io->mode_reset(false); return 0; }
static const char *const cart_slot_names[] = { "Cartridge" };
static const char *cart_slot_spec(CoreCtx *, int) { return c64_cart_active() && c64_cart_path()[0] ? c64_cart_path() : 0; }
static int cart_slot_mount(CoreCtx *c, int, const char *spec, char *msg, int msglen) { return c64_cart_run(c, spec, msg, msglen) ? 1 : 0; }
static int cart_slot_eject(CoreCtx *c, int, char *msg, int msglen) { return c64_cart_remove(c, msg, msglen) ? 1 : 0; }
static const MountSlots cart_slots = { 1, cart_slot_names, cart_slot_spec, cart_slot_mount, cart_slot_eject };
static CoreDesc make_cart_core()
{
    CoreDesc d;
    memset(&d, 0, sizeof(d));
    strcpy(d.id, "CRT_");
    d.cor_name = "Cartridge Port";
    d.title = "Cartridge Port";
    d.short_title = "CRT";
    d.folder = "cartport";
    d.store = "cartport";
    d.init = cart_init;
    d.release = cart_release;
    d.reset_ms = 1;
    d.mount_slots = &cart_slots;
    return d;
}
static CoreDesc g_cart_core = make_cart_core();
#endif

// ---- what a core's profile says --------------------------------------------------------------------------------------------------------
struct Run;
struct Case {
    std::string key;                                     // the slot's word in the .cfg: "Mount D1"
    std::string a, b;                                    // two media for the slot (files made by the profile's world)
    std::string pre;                                     // what the stored text starts with besides the path ("ro ", "xex ")
    bool drops = false;                                  // a replacement whose file cannot be read to the end has already let the old medium go
    std::function<int(Run &, const std::string &, char *, int)> mount;      // the engine's own operation, as the menu calls it
    std::function<int(Run &, char *, int)> eject;        // ... null: the slot's own eject
};
struct Watch { std::function<uint32_t(CoreIo *)> read; uint32_t want; const char *what; };
struct Prof {
    std::string name, cfg;
    const CoreDesc *base;
    bool cart = false;                                   // the cartridge port of the C64 library: its state lives in the application, so a run that ends removes it
    bool game = false;                                   // the cartridge is the program: without one the start waits for it
    std::function<CoreIo *()> make_io;
    std::function<void(FakeFs &)> world;
    std::function<void(Run &)> prep;
    std::vector<Case> cases;
    std::vector<Watch> watch;                            // sampled at the first release, with the `a` media mounted
};

// what the core saw when the application released it, and the hooks of the run (the descriptor is a copy: the original hold and release run inside the counting ones)
static core_hook_t g_init, g_release;
static int g_holds, g_releases;
static std::vector<std::string> g_rel_specs;
static std::vector<uint32_t> g_rel_watch;
static const std::vector<Watch> *g_watch;
static bool g_flush_fail;
static int g_flush_calls;
static int w_init(CoreCtx *c, char *m, int n) { g_holds++; return g_init ? g_init(c, m, n) : 0; }
static int w_release(CoreCtx *c, char *m, int n)
{
    if (g_releases++ == 0) {
        g_rel_specs.clear();
        for (int i = 0; i < mounts_slots(c); i++) {
            const char *s = mounts_slot_spec(c, i);
            g_rel_specs.push_back(s ? s : "(empty)");
        }
        g_rel_watch.clear();
        for (const Watch &w : *g_watch) g_rel_watch.push_back(w.read(c->io));
    }
    return g_release ? g_release(c, m, n) : 0;
}
static int fake_flush(CoreCtx *, char *msg, int n)
{
    g_flush_calls++;
    if (g_flush_fail) { snprintf(msg, n, "forced: the medium refuses the write-back"); return 1; }
    return 0;
}
static bool fake_pending(CoreCtx *) { return false; }

struct Ui : BootUi {
    int n = 0;
    void message(const char *, const char *, bool) { }
    void clear() { }
    void tick() { if (++n > 50) { printf("FAIL boot_start was still waiting after %d passes\n", n); exit(1); } }
};

struct Run {
    FakeFs &fs;
    const Prof &p;
    std::unique_ptr<CoreIo> io;
    CoreDesc desc;
    Setting items[SETTINGS_MAX];
    CoreCtx c;
    Settings *st = 0;
    Ui ui;
    Run(FakeFs &f, const Prof &prof, bool fake_hooks = false) : fs(f), p(prof)
    {
        io.reset(p.make_io());
        memset(&c, 0, sizeof(c));
        const char *why = persist_extend(p.base, &desc, items);
        if (why) { printf("FAIL persist_extend: %s\n", why); g_fails++; }
        desc.nroms = 0;
        desc.romset = 0;
        desc.cold_start = 0;
        desc.reset_ms = 1;
        g_init = desc.init;
        g_release = desc.release;
        desc.init = w_init;
        desc.release = w_release;
        if (fake_hooks) {
            desc.media_flush = fake_flush;
            desc.media_pending = fake_pending;
        }
        g_watch = &p.watch;
        g_holds = g_releases = 0;
        g_rel_specs.clear();
        c.desc = &desc;
        c.io = io.get();
        c.fs = &fs;
        st = new Settings(desc.settings, desc.nsettings, desc.store, &fs, p.cfg.c_str(), 0);
        st->load();
        c.settings = st;
        snprintf(c.cfg_path, sizeof(c.cfg_path), "%s", p.cfg.c_str());
        c.mount_changed = mounts_engine_changed;
        if (p.prep) p.prep(*this);
    }
    ~Run()
    {
#ifndef MME_OWN_APP
        if (p.cart) {                                     // the cartridge port of the C64 keeps its state in the application: a start again has none
            char m[160];
            c.mount_changed = 0;
            c.media_restoring = true;
            c64_cart_remove(&c, m, sizeof(m));
        }
#endif
        delete st;
    }
    BootResult boot() { return boot_start(&c, &ui); }
    int set(const char *key, const char *value)
    {
        OpIn in[2] = { in_str("key", key), in_str("value", value) };
        OpResult res;
        return ops_call(&c, "settings.set", in, 2, &res);
    }
    int op(const char *name, const OpIn *in, int n, char *msg = 0, int msglen = 0)
    {
        OpResult res;
        int rc = ops_call(&c, name, in, n, &res);
        if (msg) snprintf(msg, msglen, "%s", res.msg);
        return rc;
    }
    std::string spec(int i) { const char *s = mounts_slot_spec(&c, i); return s ? s : "(empty)"; }
    std::string cfg() { return fs.text(p.cfg); }
};

static bool has(const std::string &text, const std::string &s) { return text.find(s) != std::string::npos; }
static int count(const std::string &text, const char *s)
{
    int n = 0;
    for (size_t k = text.find(s); k != std::string::npos; k = text.find(s, k + 1)) n++;
    return n;
}

// ---- the media ----------------------------------------------------------------------------------------------------------------------
static Bytes patt(uint32_t seed, size_t n)
{
    Bytes v(n);
    uint32_t x = seed * 2654435761u + 1;
    for (size_t i = 0; i < n; i++) { x = x * 1664525u + 1013904223u; v[i] = (uint8_t)(x >> 24); }
    return v;
}
static Bytes cdt() { return Bytes{ 'Z', 'X', 'T', 'a', 'p', 'e', '!', 0x1A, 1, 20, 0x12, 100, 0, 5, 0, 0x20, 0xE8, 0x03, 0x12, 200, 0, 2, 0 }; }
#ifndef MME_NO_DRIVE          // the Spectrum's app has no drive: no disk image, no 1541 library
static Bytes d64(const char *name)
{
    Disk d(false);
    (void)name;
    return d.img;
}
#endif
#ifndef MME_OWN_APP          // stands on the shared app's cores; the VIC-20's app is its own build (run.sh vc20app) with its core only
static void crt_chip(Bytes &b, uint16_t load, uint16_t size, uint8_t fill)
{
    const char *sig = "CHIP";
    b.insert(b.end(), sig, sig + 4);
    uint32_t len = 16u + size;
    b.push_back((uint8_t)(len >> 24)); b.push_back((uint8_t)(len >> 16)); b.push_back((uint8_t)(len >> 8)); b.push_back((uint8_t)len);
    b.push_back(0); b.push_back(0); b.push_back(0); b.push_back(0);
    b.push_back((uint8_t)(load >> 8)); b.push_back((uint8_t)load); b.push_back((uint8_t)(size >> 8)); b.push_back((uint8_t)size);
    for (int i = 0; i < size; i++) b.push_back((uint8_t)(fill + i));
}
static Bytes crt8(uint8_t fill)                         // an 8 KB cartridge (EXROM 0, GAME 1): CART_TYPE 0x41
{
    Bytes b;
    const char *sig = "C64 CARTRIDGE   ";
    b.insert(b.end(), sig, sig + 16);
    b.push_back(0); b.push_back(0); b.push_back(0); b.push_back(0x40);
    b.push_back(1); b.push_back(0); b.push_back(0); b.push_back(0);
    b.push_back(0); b.push_back(1);
    b.resize(0x40, 0);
    crt_chip(b, 0x8000, 0x2000, fill);
    return b;
}

#endif
// ---- operations as the menu calls them --------------------------------------------------------------------------------------------------
static int mount_op(Run &r, const char *op, const std::vector<OpIn> &in, char *msg, int n) { return r.op(op, in.data(), (int)in.size(), msg, n) ? 1 : 0; }
static Case tape_case(const char *pfx, const char *ext)
{
    Case k;
    k.key = "Mount Tape";
    k.drops = true;
    k.a = std::string("/usb0/a.") + ext;
    k.b = std::string("/usb0/b.") + ext;
    std::string ins = std::string(pfx) + ".tape_insert", ej = std::string(pfx) + ".tape_eject";
    k.mount = [ins](Run &r, const std::string &path, char *m, int n) { return mount_op(r, ins.c_str(), { in_str("path", path.c_str()), in_int("play", 0) }, m, n); };
    k.eject = [ej](Run &r, char *m, int n) { return mount_op(r, ej.c_str(), {}, m, n); };
    return k;
}
#ifndef MME_NO_DRIVE          // the Spectrum's app has no drive: no disk image, no 1541 library
static Case cbm_drive()
{
    Case k;
    k.key = "Mount Drive A";
    k.drops = true;
    k.a = "/usb0/a.d64";
    k.b = "/usb0/b.d64";
    k.mount = [](Run &r, const std::string &path, char *m, int n) { return mount_op(r, "drive.mount", { in_str("slot", "iec:drive_a"), in_str("path", path.c_str()), in_str("mode", "rw") }, m, n); };
    k.eject = [](Run &r, char *m, int n) { return mount_op(r, "drive.eject", { in_str("slot", "iec:drive_a") }, m, n); };
    return k;
}
#endif
#ifdef MME_GAME
static Case game_case(const char *run_op, const char *a, const char *b)
{
    Case k;
    k.key = "Mount Cartridge";
    k.drops = true;
    k.a = a;
    k.b = b;
    std::string op = run_op;
    k.mount = [op](Run &r, const std::string &path, char *m, int n) { return mount_op(r, op.c_str(), { in_str("path", path.c_str()) }, m, n); };
    return k;                                            // no eject operation: the slot's own
}
#endif

static std::vector<Prof> profiles()
{
    std::vector<Prof> v;
#if !defined(MME_NO_DRIVE) && defined(MME_OWN_APP)   // the Commodore cores with the drive library are apps of their own: the shared app has none left
    // ---- the Commodore cores with the drive library: the VC-20, the C128, the C264 (with the cartridge image)
        Prof p;
        p.cfg = std::string("/usb0/cores/") + p.name + "/" + p.name + ".cfg";
        p.base = d;
        p.make_io = [] { return (CoreIo *)new GIo; };
        p.world = [](FakeFs &fs) {
            fs.put("/usb0/a.d64", d64("A")); fs.put("/usb0/b.d64", d64("B"));
            fs.put("/usb0/a.bin", patt(1, 16384)); fs.put("/usb0/b.bin", patt(2, 32768));
        };
        p.cases = { cbm_drive() };
        if (k == 2) {
        }
        v.push_back(p);
    }
#endif
#ifndef MME_OWN_APP          // stands on the shared app's cores; the VIC-20's app is its own build (run.sh vc20app) with its core only
    {   // ---- the cartridge port of the C64 library (c64_cart.cc), on the C64 model
        Prof p;
        p.name = "c64cart"; p.cfg = "/usb0/cores/cartport/cartport.cfg"; p.base = &g_cart_core; p.cart = true;
        p.make_io = [] { return (CoreIo *)new C64Model; };
        p.world = [](FakeFs &fs) { fs.put("/usb0/a.crt", crt8(0x10)); fs.put("/usb0/b.crt", crt8(0x20)); };
        Case cart;
        cart.key = "Mount Cartridge";
        cart.drops = true;
        cart.a = "/usb0/a.crt";
        cart.b = "/usb0/b.crt";
        cart.mount = [](Run &r, const std::string &path, char *m, int n) { ((C64Model *)r.io.get())->stop(true); int rc = r.c.desc->mount_slots->mount(&r.c, 0, path.c_str(), m, n); ((C64Model *)r.io.get())->stop(false); return rc; };
        cart.eject = [](Run &r, char *m, int n) { ((C64Model *)r.io.get())->stop(true); int rc = r.c.desc->mount_slots->eject(&r.c, 0, m, n); ((C64Model *)r.io.get())->stop(false); return rc; };
        p.cases.push_back(cart);
        p.watch = { { [](CoreIo *io) { return (uint32_t)io->cart_rd(C64_CARTREG_TYPE); }, 0x41, "the cartridge type set before the release" } };
        v.push_back(p);
    }
#endif
    return v;
}

// ---- the menu: the item in F5 (Storage) and the two rows in the media tab (F5) -------------------------------------------------------------------------
static bool tree_has(const MenuTree &t, const char *area, EntryKind kind, const char *label)
{
    for (int a = 0; a < t.nareas; a++) {
        if (strcmp(t.a[a].key, area)) continue;
        for (int b = 0; b < t.a[a].ntabs; b++) {
            const MenuTab &tb = t.a[a].tabs[b];
            for (int i = tb.first; i < tb.first + tb.count; i++) {
                if (t.e[i].kind == kind && !strcmp(t.e[i].label, label)) return true;
            }
        }
    }
    return false;
}

static void menu_rows(const Prof &p)
{
    FakeFs fs;
    Run r(fs, p);
    static MenuTree t;
    menu_build(&r.desc, &t, true, r.c.merge);
    bool persist = false;
    for (int i = 0; i < r.desc.nsettings; i++) persist |= persist_is_generic(r.desc.settings[i]);
    CHECK(persist);                                                          // the item is a setting of the core
    // the row: the generic item stands on F7 (the app's Storage settings, T212 D1/D6) in every core (the application's own items follow the core's settings, as the board builds them); its label is its key
    CHECK(tree_has(t, "F7", EK_SETTING, PERSIST_KEY));
    CHECK(!tree_has(t, "F6", EK_SETTING, PERSIST_KEY) && !tree_has(t, "F8", EK_SETTING, PERSIST_KEY));
    // T205 D1: the configs are on Home (the Summary tab is gone), in every core
    CHECK(tree_has(t, "F1", EK_SAVE_SET, "Save as config..."));
    CHECK(tree_has(t, "F1", EK_LOAD_SET, "Load config..."));
    CHECK(!tree_has(t, "F5", EK_SAVE_SET, "Save as config..."));
    CHECK(!tree_has(t, "F8", EK_SAVE_SET, "Save as config..."));
}

// ---- S2 -------------------------------------------------------------------------------------------------------------------------------------
static void s2_persist(const Prof &p)
{
    char msg[240];
    FakeFs fs;
    p.world(fs);
    {
        Run a(fs, p);
        CHECK_EQ(a.set(PERSIST_KEY, "Yes"), OPE_OK);
        BootResult br = a.boot();
        CHECK_EQ(br, p.game ? BOOT_WAITING_PROGRAM : BOOT_RUNNING);
        for (const Case &k : p.cases) {
            CHECK_EQ(k.mount(a, k.a, msg, sizeof(msg)), 0);
            if (strstr(msg, "forced")) break;
        }
        std::string cfg = a.cfg();
        CHECK(has(cfg, "Persist medium mounts=Yes"));
        for (const Case &k : p.cases) CHECK(has(cfg, k.key + "=" + k.pre + k.a));
        CHECK_EQ(count(cfg, "Mount "), (int)p.cases.size());
        // a replacement is stored as it happens (D1: one store, the new medium); the slot reads the new path
        for (size_t i = 0; i < p.cases.size(); i++) {
            const Case &k = p.cases[i];
            CHECK_EQ(k.mount(a, k.b, msg, sizeof(msg)), 0);
            std::string cfg2 = a.cfg();
            CHECK(has(cfg2, k.key + "=" + k.pre + k.b));
            CHECK(!has(cfg2, k.key + "=" + k.pre + k.a));
        }
        CHECK_EQ(count(a.cfg(), "Mount "), (int)p.cases.size());
        // an eject is stored (the key goes) and the next mount of `a` brings it back
        for (size_t i = 0; i < p.cases.size(); i++) {
            const Case &k = p.cases[i];
            int rc = k.eject ? k.eject(a, msg, sizeof(msg)) : p.base->mount_slots->eject(&a.c, (int)i, msg, sizeof(msg));
            CHECK_EQ(rc, 0);
            CHECK(!has(a.cfg(), k.key + "="));
            CHECK_STR(a.spec((int)i).c_str(), "(empty)");
            CHECK_EQ(k.mount(a, k.a, msg, sizeof(msg)), 0);
            CHECK(has(a.cfg(), k.key + "=" + k.pre + k.a));
        }
    }
    {   // the next start: nothing mounted before the start; mounted again when the core is released
        Run b(fs, p);
        for (size_t i = 0; i < p.cases.size(); i++) CHECK_STR(b.spec((int)i).c_str(), "(empty)");
        BootResult br = b.boot();
        CHECK_EQ(br, BOOT_RUNNING);
        CHECK_EQ(g_releases, 1);
        for (size_t i = 0; i < p.cases.size(); i++) {
            const Case &k = p.cases[i];
            std::string want = k.pre + k.a;
            CHECK_STR(b.spec((int)i).c_str(), want.c_str());
            CHECK_STR(i < g_rel_specs.size() ? g_rel_specs[i].c_str() : "(none)", want.c_str());          // there at the first cycle: mounted BEFORE the release
        }
        for (size_t i = 0; i < p.watch.size(); i++) {
            CHECK_EQ(i < g_rel_watch.size() ? g_rel_watch[i] : 0xFFFFu, p.watch[i].want);
            if (i < g_rel_watch.size() && g_rel_watch[i] != p.watch[i].want) printf("  (%s)\n", p.watch[i].what);
        }
        CHECK(!b.c.notice_pending);
        CHECK(b.c.started);
    }
    {   // persist off (the default): nothing stored, nothing mounted
        FakeFs fs2;
        p.world(fs2);
        {
            Run a(fs2, p);
            a.boot();
            for (const Case &k : p.cases) CHECK_EQ(k.mount(a, k.a, msg, sizeof(msg)), 0);
            CHECK(!has(a.cfg(), "Mount "));
        }
        {
            Run b(fs2, p);
            BootResult br = b.boot();
            CHECK_EQ(br, p.game ? BOOT_WAITING_PROGRAM : BOOT_RUNNING);
            for (size_t i = 0; i < p.cases.size(); i++) CHECK_STR(b.spec((int)i).c_str(), "(empty)");
            // switched on later: what is mounted now is stored at once; switched off: gone again
            for (const Case &k : p.cases) CHECK_EQ(k.mount(b, k.a, msg, sizeof(msg)), 0);
            CHECK_EQ(b.set(PERSIST_KEY, "Yes"), OPE_OK);
            CHECK_EQ(count(b.cfg(), "Mount "), (int)p.cases.size());
            CHECK_EQ(b.set(PERSIST_KEY, "No"), OPE_OK);
            CHECK(!has(b.cfg(), "Mount "));
            CHECK(has(b.cfg(), "Persist medium mounts=No"));
        }
        {   // keys in the file with the item off (an older file, an edit): they do not act
            std::string txt = std::string("[") + p.base->store + "]\n";
            for (const Case &k : p.cases) txt += k.key + "=" + k.pre + k.a + "\n";
            fs2.put_text(p.cfg, txt);
            Run c(fs2, p);
            BootResult br = c.boot();
            CHECK_EQ(br, p.game ? BOOT_WAITING_PROGRAM : BOOT_RUNNING);
            for (size_t i = 0; i < p.cases.size(); i++) CHECK_STR(c.spec((int)i).c_str(), "(empty)");
            CHECK(!c.c.notice_pending);
        }
    }
    printf("S2 %s: %d slot(s) stored, restored before the release, replaced, ejected\n", p.name.c_str(), (int)p.cases.size());
}

// ---- S3 -------------------------------------------------------------------------------------------------------------------------------------
static void s3_missing(const Prof &p)
{
    char msg[240];
    FakeFs fs;
    p.world(fs);
    {
        Run a(fs, p);
        a.set(PERSIST_KEY, "Yes");
        a.boot();
        for (const Case &k : p.cases) CHECK_EQ(k.mount(a, k.a, msg, sizeof(msg)), 0);
    }
    for (const Case &k : p.cases) fs.files.erase(lower(k.a));                // every stored medium is gone
    {
        Run b(fs, p);
        BootResult br = b.boot();
        CHECK_EQ(br, p.game ? BOOT_WAITING_PROGRAM : BOOT_RUNNING);
        CHECK_EQ(g_releases, p.game ? 0 : 1);                               // the core started (a game core waits for its program, as at a first start)
        for (size_t i = 0; i < p.cases.size(); i++) CHECK_STR(b.spec((int)i).c_str(), "(empty)");
        CHECK(b.c.notice_pending);                                           // the note, shown when the menu opens
        CHECK(strstr(b.c.notice, "Stored media not mounted") != 0);
        for (const Case &k : p.cases) CHECK(strstr(b.c.notice, k.key.c_str() + 6) != 0);        // it names the slots
        std::string cfg = b.cfg();                                           // nothing was forgotten: the stick may come back
        for (const Case &k : p.cases) CHECK(has(cfg, k.key + "=" + k.pre + k.a));
        // an eject of an empty slot is the person's word: its key goes, the others stay; a mount by hand in one slot leaves the other keys
        for (size_t i = 0; i < p.cases.size(); i++) {
            const Case &k = p.cases[i];
            int rc = k.eject ? k.eject(b, msg, sizeof(msg)) : p.base->mount_slots->eject(&b.c, (int)i, msg, sizeof(msg));
            CHECK_EQ(rc, 0);
            CHECK(!has(b.cfg(), k.key + "="));
            for (size_t j = i + 1; j < p.cases.size(); j++) CHECK(has(b.cfg(), p.cases[j].key + "=" + p.cases[j].pre + p.cases[j].a));
        }
        CHECK(!has(b.cfg(), "Mount "));
        const Case &k0 = p.cases[0];
        CHECK_EQ(k0.mount(b, k0.b, msg, sizeof(msg)), 0);
        CHECK(has(b.cfg(), k0.key + "=" + k0.pre + k0.b));
    }
    printf("S3 %s: every medium gone: the slots empty with a note, %s, the keys kept\n", p.name.c_str(), p.game ? "the start waits for a program" : "the core released once");
}

// a replacement that fails after the old medium has gone leaves the slot empty: that is stored too (the file is read to the end after the old one is let go)
static void s2_failed_replace(const Prof &p)
{
    char msg[240];
    for (size_t i = 0; i < p.cases.size(); i++) {
        const Case &k = p.cases[i];
        if (!k.drops) continue;
        FakeFs fs;
        p.world(fs);
        Run a(fs, p);
        a.set(PERSIST_KEY, "Yes");
        a.boot();
        bool found = false;
        for (int budget = 0; budget < 24 && !found; budget++) {
            fs.read_budget = -1;
            CHECK_EQ(k.mount(a, k.a, msg, sizeof(msg)), 0);
            CHECK(has(a.cfg(), k.key + "=" + k.pre + k.a));
            fs.read_budget = budget;
            int rc = k.mount(a, k.b, msg, sizeof(msg));
            fs.read_budget = -1;
            if (rc != 0 && a.spec((int)i) == "(empty)") {
                found = true;
                CHECK(!has(a.cfg(), k.key + "="));                          // the slot is empty and the next start does not bring the old medium back
            }
        }
        CHECK(found);
        printf("S2 %s: a replacement that failed after the old medium went leaves %s empty and stored as such\n", p.name.c_str(), k.key.c_str() + 6);
    }
}

// ---- S8 -------------------------------------------------------------------------------------------------------------------------------------
static void s8_sets(const Prof &p)
{
    char msg[240];
    FakeFs fs;
    p.world(fs);
    std::string setdir = p.cfg.substr(0, p.cfg.rfind('/')) + "/configs";
    Run a(fs, p);
    a.set(PERSIST_KEY, "Yes");
    a.boot();
    // the set: every slot mounted but the last (it stays empty in the set)
    size_t nset = p.cases.size() > 1 ? p.cases.size() - 1 : p.cases.size();
    for (size_t i = 0; i < nset; i++) CHECK_EQ(p.cases[i].mount(a, p.cases[i].a, msg, sizeof(msg)), 0);
    OpIn nm = in_str("name", "Set One");
    CHECK_EQ(a.op("config.save", &nm, 1, msg, sizeof(msg)), OPE_OK);
    std::string set = fs.text(setdir + "/Set One.cfg");
    CHECK_EQ(count(set, "Mount "), (int)nset);
    for (size_t i = 0; i < nset; i++) CHECK(has(set, p.cases[i].key + "=" + p.cases[i].pre + p.cases[i].a));
    CHECK_STR(ops_state(&a.c, "config.count"), "1");
    // change every slot
    for (size_t i = 0; i < p.cases.size(); i++) CHECK_EQ(p.cases[i].mount(a, p.cases[i].b, msg, sizeof(msg)), 0);
    int releases = g_releases;
    {   // T366 D4: under a host that starts the core again, the config's name goes there and nothing of this run changes: no slot, no reset
        static std::string asked;
        asked.clear();
        a.c.restart_core = [](CoreCtx *, const char *config, char *, int) { asked = config; return 0; };
        const std::string before = a.spec(0);
        CHECK_EQ(a.op("config.load", &nm, 1, msg, sizeof(msg)), OPE_OK);
        CHECK_STR(asked.c_str(), "Set One");
        CHECK_STR(a.spec(0).c_str(), before.c_str());
        CHECK_EQ(g_releases, releases);
        OpIn none = in_str("name", "No such");
        asked.clear();
        CHECK_EQ(a.op("config.load", &none, 1, msg, sizeof(msg)), OPE_FAILED);          // a config that is not there restarts nothing
        CHECK(asked.empty());
        // T366 D5: Restart Core with what is in the slots now: the host is asked with the config of the run (none), and the file for the next start names every medium
        static std::string noted, kept_at;
        static FakeFs *kfs;
        kfs = &fs;
        const std::string folder = p.cfg.substr(0, p.cfg.rfind('/'));
        snprintf(a.c.cor_path, sizeof(a.c.cor_path), "%s.cor", folder.c_str());
        kept_at = folder + "/restart.cfg";
        a.c.restart_core = [](CoreCtx *, const char *config, char *m, int n) { asked = config; asked += "|"; noted = kfs->text(kept_at); snprintf(m, n, "no loader"); return 1; };
        CHECK_EQ(a.op("machine.restart", 0, 0, msg, sizeof(msg)), OPE_FAILED);          // a restart that comes back: nothing is left behind
        CHECK_STR(asked.c_str(), (std::string(a.c.config) + "|").c_str());
        for (size_t i = 0; i < p.cases.size(); i++) CHECK(has(noted, p.cases[i].key + "=" + a.spec((int)i)));
        CHECK(!fs.files.count(kept_at));
        CHECK_EQ(g_releases, releases);
        if (p.base->window_media) {   // a disk of the core itself (win_mount_ro) has no path of its own to note: it does not stop the restart, its slot is empty afterwards
            const std::string own = a.spec(0);
            CHECK_EQ(win_mount_ro(&a.c, 0, own.c_str(), msg, sizeof(msg)), 0);
            noted.clear();
            CHECK_EQ(a.op("machine.restart", 0, 0, msg, sizeof(msg)), OPE_FAILED);
            CHECK_STR(msg, "no loader");                                                // the host was asked
            CHECK(!has(noted, p.cases[0].key + "="));
            CHECK_EQ(p.cases[0].mount(a, p.cases[0].b, msg, sizeof(msg)), 0);
            releases = g_releases;
        }
        a.c.restart_core = 0;
        // the start that answers it: the slots get what the file names (the settings store empty slots by now), and the file is gone; a start that is no answer drops it
        std::vector<std::string> want;
        for (size_t i = 0; i < p.cases.size(); i++) want.push_back(a.spec((int)i));
        const bool ready = a.c.mounts_ready;
        for (int again = -1; again <= 1; again++) {
            for (size_t i = 0; i < p.cases.size(); i++) CHECK_EQ(p.cases[i].eject ? p.cases[i].eject(a, msg, sizeof(msg)) : p.base->mount_slots->eject(&a.c, (int)i, msg, sizeof(msg)), 0);
            fs.put_text(kept_at.c_str(), noted.c_str());
            a.c.start_again = again;
            mounts_restore(&a.c, 0);
            CHECK(!fs.files.count(kept_at));
            for (size_t i = 0; i < p.cases.size(); i++) CHECK_STR(a.spec((int)i).c_str(), again ? want[i].c_str() : "(empty)");
        }
        {   // the file is there and cannot be read: nothing is mounted, and it is said
            fs.put_text(kept_at.c_str(), std::string(200000, 'x').c_str());
            a.c.start_again = 1;
            a.c.notice[0] = 0;
            mounts_restore(&a.c, 0);
            CHECK(has(a.c.notice, "could not be read"));
            fs.files.erase(kept_at);
            a.c.notice[0] = 0;
            a.c.notice_pending = false;
        }
        a.c.mounts_ready = ready;
        a.c.start_again = 0;
        releases = g_releases;
    }
    CHECK_EQ(a.op("config.load", &nm, 1, msg, sizeof(msg)), OPE_OK);
    for (size_t i = 0; i < p.cases.size(); i++) {
        std::string want = i < nset ? p.cases[i].pre + p.cases[i].a : std::string("(empty)");
        CHECK_STR(a.spec((int)i).c_str(), want.c_str());                     // as saved; what the set leaves empty is unmounted
    }
    if (p.game && nset == p.cases.size()) CHECK(strstr(msg, "core reset") != 0);
    CHECK_EQ(g_releases - releases, p.game && nset < p.cases.size() ? 0 : 1);   // the core was reset, once
    std::string cfg = fs.text(setdir + "/Set One.cfg");                      // T198 D5: the run keeps its mounts in the config it loaded; the core's own .cfg is not written
    for (size_t i = 0; i < p.cases.size(); i++) {
        if (i < nset) CHECK(has(cfg, p.cases[i].key + "=" + p.cases[i].pre + p.cases[i].a)); else CHECK(!has(cfg, p.cases[i].key + "="));
    }
    // a set naming a medium that is not there: that slot is empty with a note, the rest is mounted, the core resets
    if (nset > 1) {
        nm = in_str("name", "Set Two");                                       // the run is in "Set One" (D5): its mounts go into that file, so the state to come back to is another name
        CHECK_EQ(a.op("config.save", &nm, 1, msg, sizeof(msg)), OPE_OK);
        for (size_t i = 0; i < p.cases.size(); i++) CHECK_EQ(p.cases[i].mount(a, p.cases[i].b, msg, sizeof(msg)), 0);
        fs.files.erase(lower(p.cases[0].a));
        releases = g_releases;
        CHECK_EQ(a.op("config.load", &nm, 1, msg, sizeof(msg)), OPE_OK);
        CHECK(strstr(msg, "Left empty") && strstr(msg, p.cases[0].key.c_str() + 6));
        CHECK_STR(a.spec(0).c_str(), "(empty)");                              // not what it held before (b)
        for (size_t i = 1; i < nset; i++) CHECK_STR(a.spec((int)i).c_str(), (p.cases[i].pre + p.cases[i].a).c_str());
        CHECK_EQ(g_releases - releases, 1);
        fs.put(p.cases[0].a, Bytes());                                        // (the file is not needed again; the next part makes its own world)
    }
    // no such set
    OpIn none = in_str("name", "Nope");
    CHECK_EQ(a.op("config.load", &none, 1, msg, sizeof(msg)), OPE_FAILED);
    CHECK(strstr(msg, "Nope") != 0);
    printf("S8 %s: a set of %d medi%s saved, loaded as saved with %d reset(s), a missing medium left empty\n", p.name.c_str(), (int)nset, nset == 1 ? "um" : "a", 1);
}

// a write-back that fails: nothing is changed and the core is not reset (the engines' hook is the descriptor's media_flush)
static void s8_writeback(const Prof &p)
{
    char msg[240];
    FakeFs fs;
    p.world(fs);
    Run a(fs, p, true);
    a.set(PERSIST_KEY, "Yes");
    a.boot();
    for (const Case &k : p.cases) CHECK_EQ(k.mount(a, k.a, msg, sizeof(msg)), 0);
    OpIn nm = in_str("name", "Set Two");
    CHECK_EQ(a.op("config.save", &nm, 1, msg, sizeof(msg)), OPE_OK);
    for (const Case &k : p.cases) CHECK_EQ(k.mount(a, k.b, msg, sizeof(msg)), 0);
    int releases = g_releases;
    g_flush_fail = true;
    g_flush_calls = 0;
    CHECK_EQ(a.op("config.load", &nm, 1, msg, sizeof(msg)), OPE_FAILED);
    g_flush_fail = false;
    CHECK(g_flush_calls >= 1);                                               // the engines' write-back was asked first
    CHECK(strstr(msg, "forced") != 0);
    for (size_t i = 0; i < p.cases.size(); i++) CHECK_STR(a.spec((int)i).c_str(), (p.cases[i].pre + p.cases[i].b).c_str());   // nothing changed
    CHECK_EQ(g_releases - releases, 0);                                      // and no reset
    CHECK_EQ(a.op("config.load", &nm, 1, msg, sizeof(msg)), OPE_OK);       // the medium is back: the same call goes through
    for (size_t i = 0; i < p.cases.size(); i++) CHECK_STR(a.spec((int)i).c_str(), (p.cases[i].pre + p.cases[i].a).c_str());
    printf("S8 %s: a refused write-back keeps every slot and does not reset\n", p.name.c_str());
}

// ---- what is particular to an engine ---------------------------------------------------------------------------------------------------------
static const Prof &prof(const std::vector<Prof> &v, const char *name)
{
    for (const Prof &p : v) if (p.name == name) return p;
    printf("FAIL no profile %s\n", name);
    exit(1);
}

// the Atari's .xex boot disk lives in D1 under its own word; an ATR mounted over it takes it away again
#ifndef MME_NO_DRIVE          // the Spectrum's app has no drive
static void drive_modes(const Prof &p)
{
    char msg[240];
    for (const char *mode : { "ro", "unlinked" }) {
        FakeFs fs;
        p.world(fs);
        std::string want = std::string(mode) + " /usb0/a.d64";
        {
            Run a(fs, p);
            a.set(PERSIST_KEY, "Yes");
            a.boot();
            CHECK_EQ(a.op("drive.mount", std::vector<OpIn>{ in_str("slot", "iec:drive_a"), in_str("path", "/usb0/a.d64"), in_str("mode", mode) }.data(), 3, msg, sizeof(msg)), OPE_OK);
            CHECK_STR(a.spec(0).c_str(), want.c_str());
            CHECK(has(a.cfg(), "Mount Drive A=" + want));
        }
        {
            Run b(fs, p);
            b.boot();
            CHECK_EQ(g_releases, 1);
            CHECK_STR(b.spec(0).c_str(), want.c_str());
            CHECK_STR(g_rel_specs.empty() ? "(none)" : g_rel_specs[0].c_str(), want.c_str());
            CbmDrive *d = (CbmDrive *)b.c.drive;
            CHECK(d != 0);
            CHECK_EQ(d ? d->mount_mode() : -1, !strcmp(mode, "ro") ? MM_RO : MM_UNLINKED);
        }
    }
    printf("%s: read only and unlinked disks come back in their mode\n", p.name.c_str());
}
#endif

// the CPC 464 has no drive: stored disks stay unmounted with a note, the tape comes back
#ifdef MME_GAME
// a game core's set that leaves the cartridge empty: nothing to run, no reset, the message says so
static void game_empty_set(const Prof &p)
{
    char msg[240];
    FakeFs fs;
    p.world(fs);
    Run a(fs, p);
    a.set(PERSIST_KEY, "Yes");
    a.boot();
    OpIn empty = in_str("name", "Empty");
    CHECK_EQ(a.op("config.save", &empty, 1, msg, sizeof(msg)), OPE_OK);       // nothing mounted: an empty set
    CHECK_EQ(count(fs.text(p.cfg.substr(0, p.cfg.rfind('/')) + "/configs/Empty.cfg"), "Mount "), 0);
    CHECK_EQ(p.cases[0].mount(a, p.cases[0].a, msg, sizeof(msg)), 0);
    CHECK(a.c.program_loaded);
    int releases = g_releases;
    CHECK_EQ(a.op("config.load", &empty, 1, msg, sizeof(msg)), OPE_OK);
    CHECK(!a.c.program_loaded);
    CHECK_STR(a.spec(0).c_str(), "(empty)");
    CHECK(strstr(msg, "no program") != 0);
    CHECK_EQ(g_releases - releases, 0);
    CHECK(!has(fs.text(p.cfg.substr(0, p.cfg.rfind('/')) + "/configs/Empty.cfg"), "Mount Cartridge"));   // D5: the run is in the config now
    CHECK(has(a.cfg(), "Mount Cartridge"));                                   // D4: the core's own .cfg is as it was
    printf("%s: a set with no cartridge leaves the core waiting for a program\n", p.name.c_str());
}

#endif
int main()
{
    setvbuf(stdout, 0, _IONBF, 0);
    std::vector<Prof> profs = profiles();
    for (const Prof &p : profs) {
        menu_rows(p);
        s2_persist(p);
        s2_failed_replace(p);
        s3_missing(p);
        s8_sets(p);
        s8_writeback(p);
#ifdef MME_GAME
        if (p.game) game_empty_set(p);
#endif
    }
    DONE("test_media_mounts_engines");
}
