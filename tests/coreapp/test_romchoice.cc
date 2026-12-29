// T311 (docs/specs/done/T311-rom-choice.md, S1-S10): a person chooses which ROM file a core loads per ROM role. The descriptor, the settings, the ROM scan, the start, the operations
// settings.set and machine.cold_reset are the real ones; the machine is a fixture whose put operations record the bytes they were given (a file's fill byte tells which file it was).
#include <string>
#include <vector>
#include "hostos.h"
#include "check.h"
#include "fakes.h"
#include "bootroms.h"
#include "settings.h"
#include "ops_glue.h"
#include "romfind.h"
#include "romsum.h"
#include "menutree.h"

const CoreDesc *const core_table[] = { 0 };

static int g_holds, g_releases, g_put_a, g_put_b, g_put_c;
static int g_last_a = -1, g_last_b = -1;                 // the fill byte of the file each role was last given
static int fx_init(CoreCtx *, char *, int) { g_holds++; return 0; }
static int fx_release(CoreCtx *, char *, int) { g_releases++; return 0; }

// role A: "System ROM", 3 sizes like the SuperCPU's, with a content check (the first byte is not 0xEE); role B: "Char ROM", 4096; role C: a part of an image (never a row)
static bool check_a(const uint8_t *d, uint32_t) { return d[0] != 0xEE; }
static int op_put_a(CoreCtx *, const OpArgs &a, OpOut &) { g_put_a++; g_last_a = a.p(0)[0]; return 0; }
static int op_put_b(CoreCtx *, const OpArgs &a, OpOut &) { g_put_b++; g_last_b = a.p(0)[0]; return 0; }
static const ArgSpec blob_arg[] = { ARG_BLOB("data") };
static void contribute(OpRegistry &r)
{
    r.contributor("fx");
    r.add_op("fx.put_a", blob_arg, 1, op_put_a);
    r.add_op("fx.put_b", blob_arg, 1, op_put_b);
}

static const RomSpec roms[] = {
    { "System ROM", { "sys.rom", "system.rom", 0 }, { 131072, 65536, 0 }, true, check_a, "fx.put_a" },
    { "Char ROM",   { "char.bin", 0 },              { 4096, 0 },          true, 0,       "fx.put_b" },
};

static CoreDesc make()
{
    CoreDesc d;
    memset(&d, 0, sizeof(d));
    strcpy(d.id, "FXR_");
    d.cor_name = d.title = "Fixture";
    d.short_title = "FXR";
    d.folder = d.store = "fxr";
    d.init = fx_init;
    d.release = fx_release;
    d.reset_ms = 1;
    d.register_ops = contribute;
    d.roms = roms;
    d.nroms = 2;
    return d;
}

struct Ui : BootUi {
    void message(const char *, const char *, bool) { }
    void clear() { }
    void tick() { printf("FAIL boot_start waits for a ROM\n"); exit(1); }
};

static const char *CFG = "/usb0/cores/fxr/fxr.cfg";
static const char *DIR = "/usb0/cores/fxr/roms/";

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
        const char *why = rom_choice_extend(&base, &desc, items);
        CHECK(!why);
        c.desc = &desc;
        c.io = &io;
        c.fs = &fs;
        snprintf(c.cor_path, sizeof(c.cor_path), "/usb0/cores/fxr.cor");
        snprintf(c.cfg_path, sizeof(c.cfg_path), "%s", CFG);
        st = new Settings(desc.settings, desc.nsettings, desc.store, &fs, CFG, 0);
        st->load();
        c.settings = st;
        g_holds = g_releases = g_put_a = g_put_b = g_put_c = 0;
        g_last_a = g_last_b = -1;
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
    int set(const char *key, const char *value, char *msg = 0, int msglen = 0)
    {
        OpIn in[2] = { in_str("key", key), in_str("value", value) };
        return op("settings.set", in, 2, msg, msglen);
    }
    const char *get(const char *key)
    {
        OpIn in = in_str("key", key);
        static char m[200];
        op("settings.get", &in, 1, m, sizeof(m));
        return m;
    }
    int row_of(const char *role)
    {
        for (int i = 0; i < desc.nsettings; i++) {
            if (rom_choice_is(desc.settings[i]) && !strcmp(desc.settings[i].label, role)) {
                return i;
            }
        }
        return -1;
    }
};

static void files(FakeFs &fs)
{
    fs.put_size(std::string(DIR) + "sys.rom", 131072, 0x01);                  // Auto's pick: the first known name
    fs.put_size(std::string(DIR) + "sys-v1.40.rom", 131072, 0x02);
    fs.put_size(std::string(DIR) + "Alpha_Release_Candidate.rom", 65536, 0x03);
    fs.put_size(std::string(DIR) + "wrongsize.rom", 100000, 0x04);
    fs.put_size(std::string(DIR) + "bad.rom", 131072, 0xEE);                  // fails the role's content check
    fs.put_size(std::string(DIR) + "char.bin", 4096, 0x10);
    fs.put_size(std::string(DIR) + "char-alt.bin", 4096, 0x11);
    fs.put_size(std::string(DIR) + "notes.txt", 100, 0x00);
}

int main()
{
    setvbuf(stdout, 0, _IONBF, 0);
    char msg[240];
    const CoreDesc base = make();

    {   // S1: one row per role that has a put operation, named by its role, a text with the empty default; the part of an image and a role without put operation have none
        static const RomSpec with_part[] = {
            { "Image", { "img.rom", 0 }, { 8192, 0 }, true, 0, "fx.put_a" },
            { "Image part", { "part.rom", 0 }, { 4096, 0 }, false, 0, 0, 0, false, 1, 0 },
            { "No op", { "x.rom", 0 }, { 4096, 0 }, false, 0, 0 },
        };
        CoreDesc d = make();
        d.roms = with_part;
        d.nroms = 3;
        CoreDesc out;
        Setting store[SETTINGS_MAX];
        CHECK(!rom_choice_extend(&d, &out, store));
        CHECK_EQ(out.nsettings, 1);
        CHECK_STR(out.settings[0].label, "Image");
        CHECK_STR(out.settings[0].key, "ROM Image");
        CHECK(rom_choice_is(out.settings[0]));
        CHECK_EQ(out.settings[0].kind, 1);
        CHECK_STR(out.settings[0].values[0], "");
        CHECK_STR(out.settings[0].values[1], "Auto");
        CHECK_EQ(rom_choice_spec(&out, out.settings[0]), 0);
        FakeFs fs;
        Run r(fs, base);
        CHECK_EQ(r.desc.nsettings, 2);
        CHECK(r.row_of("System ROM") >= 0 && r.row_of("Char ROM") >= 0);
        CHECK_EQ(rom_choice_spec(&r.desc, r.desc.settings[r.row_of("Char ROM")]), 1);
        CoreDesc none = make();
        none.nroms = 0;
        CHECK(!rom_choice_extend(&none, &out, store));
        CHECK_EQ(out.nsettings, 0);                                           // a core without ROMs gets no row
    }

    {   // UX R3: in the machine's tab the ROM rows stand last, after one heading "ROMs"; the machine's own rows stay above, without a heading of their own
        static const char *const speed_values[] = { "1 MHz", "20 MHz" };
        Setting machine[SETTINGS_MAX];
        memset(machine, 0, sizeof(machine));
        machine[0].key = "Speed";
        machine[0].label = "Speed";
        machine[0].values = speed_values;
        machine[0].nvalues = 2;
        CoreDesc d = make();
        d.settings = machine;
        d.nsettings = 1;
        CoreDesc out;
        Setting store[SETTINGS_MAX];
        CHECK(!rom_choice_extend(&d, &out, store));
        static MenuTree t;
        menu_build(&out, &t, false);
        int head = -1, first_rom = -1, speed = -1, last_machine = -1, nrom = 0, nhead = 0;
        for (int i = 0; i < t.n; i++) {
            const MenuEntry &e = t.e[i];
            if (e.kind == EK_HEADING && !strcmp(e.label, "ROMs")) {
                head = i;
                nhead++;
            } else if (e.kind == EK_SETTING && rom_choice_is(out.settings[e.index])) {
                first_rom = first_rom < 0 ? i : first_rom;
                nrom++;
            } else if (e.kind == EK_SETTING && !strcmp(out.settings[e.index].key, "Speed")) {
                speed = i;
            }
            if (e.kind == EK_SETTING && !rom_choice_is(out.settings[e.index])) {
                last_machine = i;
            }
        }
        CHECK_EQ(nhead, 1);
        CHECK_EQ(nrom, 2);
        CHECK(speed >= 0 && speed < head);
        CHECK_EQ(first_rom, head + 1);                                        // the rows follow the heading at once
        CHECK(last_machine < head);                                           // no machine row after it
        CHECK(t.e[head - 1].kind != EK_HEADING);                              // the machine rows carry no heading of their own
    }

    {   // S2: the list of a role: every file of the core's roms folder of one of the role's sizes, under any name, sorted, each once; Auto is the first row of the pick list
        FakeFs fs;
        files(fs);
        fs.put_size("/sd/roms/fxr/other.rom", 131072, 0x09);                      // the old places are not listed when the core has its own folder
        RomCand cand[16];
        int n = rom_candidates(&fs, "fxr", roms[0], 0, "/usb0/cores/fxr/roms", cand, 16);
        CHECK_EQ(n, 4);
        CHECK_STR(cand[0].name, "Alpha_Release_Candidate.rom");
        CHECK_STR(cand[1].name, "bad.rom");
        CHECK_STR(cand[2].name, "sys-v1.40.rom");
        CHECK_STR(cand[3].name, "sys.rom");
        CHECK_EQ(cand[0].size, 65536);
        CHECK_EQ(rom_candidates(&fs, "fxr", roms[1], 0, "/usb0/cores/fxr/roms", cand, 16), 2);   // char.bin, char-alt.bin
        CHECK_EQ(rom_candidates(&fs, "fxr", roms[0], 0, "/usb0/cores/fxr/roms", cand, 2), 2);    // at most max
        CHECK_EQ(rom_candidates(&fs, "fxr", roms[0], 0, 0, cand, 16), 1);                        // a developer start: the roots' folders ("/sd/roms/fxr")
        Run r(fs, base);
        const char *t = rom_choice_list(&r.c, r.row_of("System ROM"), true);
        CHECK(!strncmp(t, "\tAuto\n", 6));                                       // Auto first: the empty value
        CHECK(strstr(t, "\nsys.rom\tsys.rom\t128K\n") != 0);
        CHECK(strstr(t, "wrongsize.rom") == 0 && strstr(t, "notes.txt") == 0);
        fs.put_size(std::string(DIR) + "a-very-long-name-of-a-rom-file-to-cut-in-the-middle.rom", 131072, 0x0A);
        t = rom_choice_list(&r.c, r.row_of("System ROM"), true);
        CHECK(strstr(t, "a-very-long-name-of-a-rom-file-to-cut-in-the-middle.rom\ta-very-long-name-of-...cut-in-the-middle.rom\t") != 0);   // the value keeps the whole name, the label is cut in the middle
    }

    {   // S3: Auto is the default and searches as today: the first known name; the start puts those files
        FakeFs fs;
        files(fs);
        Run r(fs, base);
        CHECK_STR(r.get("ROM System ROM"), "");
        CHECK_EQ(r.boot(), BOOT_RUNNING);
        CHECK_EQ(g_put_a, 1);
        CHECK_EQ(g_last_a, 0x01);
        CHECK_EQ(g_last_b, 0x10);
        char m[400];
        RomResult res[ROMS_MAX];
        CHECK_EQ(rom_scan_chosen(&r.c, res, m, sizeof(m)), ROM_FOUND);
        CHECK(!res[0].chosen && !res[0].fell[0]);
        char w[120];
        CHECK(!rom_choice_warning(&r.desc, w, sizeof(w)));
    }

    {   // S4, S5: a choice is used at the start, by the same scan the status reads; it is kept in the core's settings file and read again by a new session
        FakeFs fs;
        files(fs);
        {
            Run r(fs, base);
            CHECK_EQ(r.set("ROM System ROM", "sys-v1.40.rom"), OPE_OK);        // not started: no reset, the start reads it
            CHECK_EQ(g_releases, 0);
            CHECK_EQ(r.set("ROM Char ROM", "Char-Alt.bin"), OPE_OK);           // the name is looked up without case
            CHECK_EQ(r.boot(), BOOT_RUNNING);
            CHECK_EQ(g_last_a, 0x02);
            CHECK_EQ(g_last_b, 0x11);
            RomResult res[ROMS_MAX];
            char m[400];
            CHECK_EQ(rom_scan_chosen(&r.c, res, m, sizeof(m)), ROM_FOUND);     // what the F8 status and the flash check read
            CHECK(res[0].chosen);
            CHECK_STR(res[0].hit.name, "sys-v1.40.rom");
            CHECK_STR(res[1].hit.name, "char-alt.bin");
        }
        Run again(fs, base);                                                   // a new session: the .cfg is read
        CHECK_STR(again.get("ROM System ROM"), "sys-v1.40.rom");
        CHECK_STR(again.get("ROM Char ROM"), "Char-Alt.bin");
        CHECK_EQ(again.boot(), BOOT_RUNNING);
        CHECK_EQ(g_last_a, 0x02);
        CHECK_EQ(g_last_b, 0x11);
        CHECK_EQ(again.set("ROM System ROM", " "), OPE_OK);                    // a blank text is Auto again (the pick list's Auto row)
        CHECK_EQ(g_last_a, 0x01);                                              // and it acted at once (S8)
    }

    {   // S6: a chosen file that is gone falls back to Auto at load; the role says so (amber row, ROMs status); the core is never held for it
        FakeFs fs;
        files(fs);
        Run r(fs, base);
        CHECK_EQ(r.set("ROM System ROM", "sys-v1.40.rom"), OPE_OK);
        fs.remove((std::string(DIR) + "sys-v1.40.rom").c_str());
        CHECK_EQ(r.boot(), BOOT_RUNNING);
        CHECK_EQ(g_last_a, 0x01);                                              // Auto's file
        char m[400];
        RomResult res[ROMS_MAX];
        CHECK_EQ(rom_scan_chosen(&r.c, res, m, sizeof(m)), ROM_FOUND);
        CHECK(!res[0].chosen);
        CHECK_STR(res[0].fell, "chosen file missing, Auto used");
        CHECK_STR(rom_choice_note(&r.desc, r.desc.settings[r.row_of("System ROM")]), "chosen file missing, Auto used");
        CHECK_STR(rom_choice_note(&r.desc, r.desc.settings[r.row_of("Char ROM")]), "");
        char w[120];
        CHECK(rom_choice_warning(&r.desc, w, sizeof(w)));
        CHECK_STR(w, "System ROM: chosen file missing, Auto used");
        CHECK_STR(r.get("ROM System ROM"), "sys-v1.40.rom");                   // the choice itself stays: the file comes back, the choice works again
        fs.put_size(std::string(DIR) + "sys-v1.40.rom", 131072, 0x02);
        CHECK_EQ(rom_scan_chosen(&r.c, res, m, sizeof(m)), ROM_FOUND);
        CHECK(res[0].chosen);
        CHECK_STR(res[0].fell, "");
        CHECK(!rom_choice_warning(&r.desc, w, sizeof(w)));
    }

    {   // S7: the role's size and its check apply to the chosen file too; a refused file is Auto's fall back with the reason, never a held core
        FakeFs fs;
        files(fs);
        Run r(fs, base);
        RomResult res[ROMS_MAX];
        char m[400];
        CHECK_EQ(r.set("ROM System ROM", "wrongsize.rom"), OPE_OK);
        CHECK_EQ(rom_scan_chosen(&r.c, res, m, sizeof(m)), ROM_FOUND);
        CHECK_STR(res[0].fell, "chosen file has the wrong size, Auto used");
        CHECK_STR(res[0].hit.name, "sys.rom");
        CHECK_EQ(r.set("ROM System ROM", "bad.rom"), OPE_OK);
        CHECK_EQ(rom_scan_chosen(&r.c, res, m, sizeof(m)), ROM_FOUND);
        CHECK_STR(res[0].fell, "chosen file is not a System ROM image, Auto used");
        CHECK(!res[0].chosen);
        CHECK_EQ(r.set("ROM System ROM", "Alpha_Release_Candidate.rom"), OPE_OK);   // of the role's second size, passes the check
        CHECK_EQ(rom_scan_chosen(&r.c, res, m, sizeof(m)), ROM_FOUND);
        CHECK(res[0].chosen);
        CHECK_EQ(res[0].hit.size, 65536);
        CHECK_STR(res[0].fell, "");
    }

    {   // S8: a new choice acts at once: the role's put operation gets the chosen file and the machine is held, reset and released; the core is not loaded again (no init beyond the hold)
        FakeFs fs;
        files(fs);
        Run r(fs, base);
        CHECK_EQ(r.boot(), BOOT_RUNNING);
        CHECK_EQ(g_last_a, 0x01);
        const int holds = g_holds, rel = g_releases, pa = g_put_a, pb = g_put_b;
        const uint32_t gen = boot_rom_generation();
        CHECK_EQ(r.set("ROM System ROM", "sys-v1.40.rom", msg, sizeof(msg)), OPE_OK);
        CHECK_EQ(g_last_a, 0x02);
        CHECK_EQ(g_put_a - pa, 1);
        CHECK_EQ(g_holds - holds, 1);                                          // held once for the reload,
        CHECK_EQ(g_releases - rel, 1);                                         // released once: the reset
        CHECK(boot_rom_generation() != gen);
        CHECK(r.c.started);
        CHECK_EQ(g_put_b - pb, 1);                                             // as at the start, every role goes in again (the machine starts from the ROMs)
        const int rel2 = g_releases, pa2 = g_put_a;
        CHECK_EQ(r.set("ROM System ROM", "sys-v1.40.rom"), OPE_OK);            // the same choice again: nothing to do
        CHECK_EQ(g_releases - rel2, 0);
        CHECK_EQ(g_put_a - pa2, 0);
        CHECK_EQ(r.set("ROM Char ROM", "char-alt.bin"), OPE_OK);               // another role: its own file goes in
        CHECK_EQ(g_last_b, 0x11);
        CHECK_EQ(g_last_a, 0x02);                                              // and the first role keeps its choice through the reload
        CHECK_EQ(g_releases - rel2, 1);
        // a chosen file the machine refuses on put (the role's operation fails) is told, the choice stays
        CHECK_EQ(r.set("ROM System ROM", "bad.rom", msg, sizeof(msg)), OPE_OK);   // refused by the check: Auto, the reason in the message
        CHECK(strstr(msg, "chosen file is not a System ROM image, Auto used") != 0);
        CHECK_EQ(g_last_a, 0x01);
    }

    {   // S9: a role that is required and has neither a chosen file nor an Auto file is missing as before: the choice never hides it
        FakeFs fs;
        fs.put_size(std::string(DIR) + "char.bin", 4096, 0x10);
        fs.put_size(std::string(DIR) + "elsewhere.rom", 131072, 0x05);
        Run r(fs, base);
        CHECK_EQ(r.set("ROM System ROM", "elsewhere.rom"), OPE_OK);
        RomResult res[ROMS_MAX];
        char m[400];
        CHECK_EQ(rom_scan_chosen(&r.c, res, m, sizeof(m)), ROM_FOUND);          // a file of any name is allowed when it is chosen
        CHECK(res[0].chosen);
        CHECK_STR(res[0].hit.name, "elsewhere.rom");
        CHECK_EQ(r.set("ROM System ROM", "gone.rom"), OPE_OK);
        CHECK_EQ(rom_scan_chosen(&r.c, res, m, sizeof(m)), ROM_MISSING);        // no Auto file either
        CHECK(strstr(m, "sys.rom") != 0);
    }

    {   // T378 S2, S4: a known dump (record 11) is named in the machine and in the list; a file that is not listed loads as before and has no version
        FakeFs fs;
        files(fs);
        uint8_t img[131072];
        RomSum sums[3];
        memset(sums, 0, sizeof(sums));
        static const struct { uint8_t fill, rom; uint32_t size; const char *label; } dump[3] = {
            { 0x02, 0, 131072, "1.40" }, { 0x10, 1, 4096, "901460-03 PAL" }, { 0x03, 1, 65536, "for another role" } };
        for (int i = 0; i < 3; i++) {
            memset(img, dump[i].fill, dump[i].size);
            Sha1 h;
            sha1_begin(&h);
            sha1_add(&h, img, dump[i].size);
            sha1_end(&h, sums[i].sha1);
            sums[i].rom = dump[i].rom;
            snprintf(sums[i].label, sizeof(sums[i].label), "%s", dump[i].label);
        }
        CoreDesc d = make();
        d.rom_sums = sums;
        d.nrom_sums = 3;
        Run r(fs, d);
        const Setting &sys = r.desc.settings[r.row_of("System ROM")], &chr = r.desc.settings[r.row_of("Char ROM")];
        CHECK_EQ(r.boot(), BOOT_RUNNING);
        CHECK_EQ(g_last_a, 0x01);                                              // sys.rom is no known dump: it is loaded all the same
        CHECK_STR(rom_version(&r.desc, &sys), "");
        CHECK_STR(rom_version(&r.desc, &chr), "901460-03 PAL");
        CHECK_STR(rom_version(&r.desc, 0), "");                                // no ROM set
        std::string t = rom_choice_list(&r.c, r.row_of("System ROM"), true);
        CHECK(t.find("sys-v1.40.rom\tsys-v1.40.rom\t1.40  128K\n") != std::string::npos);
        CHECK(t.find("sys.rom\tsys.rom\t128K\n") != std::string::npos);
        CHECK(t.find("\t64K\n") != std::string::npos && t.find("another role") == std::string::npos);
        t = rom_choice_list(&r.c, r.row_of("Char ROM"), true);
        CHECK(t.find("char.bin\tchar.bin\t901460-03 PAL  4K\n") != std::string::npos && t.find("char-alt.bin\tchar-alt.bin\t4K\n") != std::string::npos);
        CHECK_EQ(r.set("ROM System ROM", "sys-v1.40.rom"), OPE_OK);
        CHECK_STR(rom_version(&r.desc, &sys), "1.40");
        CHECK_EQ(r.set("ROM Char ROM", "char-alt.bin"), OPE_OK);
        CHECK_EQ(g_last_b, 0x11);
        CHECK_STR(rom_version(&r.desc, &chr), "");
    }

    DONE("romchoice");
}
