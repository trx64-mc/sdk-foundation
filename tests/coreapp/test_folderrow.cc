// SDK 0.8.2: three additions a core with a shared folder and hard disks uses, on the made-up core TEST.
// P1 the picker of a folder setting has "Create folder here": the name is typed in the picker's place, the folder is made in the folder shown and opened, "[ use this folder ]" takes it;
//    <- at the name goes back to the picker; an empty name makes nothing; in the list of the media and on a read only medium the row is off and says why.
// P2 win_mount_ro: the file is opened read only, a track the machine writes never reaches it, the slot stores nothing; win_mount on the same file is as before.
// P3 sec_set_rdb_chain: the Rigid Disk Block of a unit with a mounted unit behind it is read without RDBFF_LAST and RDBFF_LASTTID and with a right checksum; the file, the last unit, other
//    blocks and a core that did not ask for it keep every byte.
#include <string>
#include "check.h"
#include "fakes.h"
#include "test_core.h"
#include "menuctl.h"
#include "settings.h"
#include "keyboard.h"
#include "winslot.h"
#include "sectors.h"
#include "filemgr.h"

static std::string g_folder;
static int op_folder(CoreCtx *c, const OpArgs &, OpOut &) { g_folder = c->settings->text(0); return OPE_OK; }
static const ArgSpec any_arg[] = { ARG_INT("value", -2000, 2000) };
static void contribute(OpRegistry &r)
{
    testcore::contribute(r);
    r.add_op("fr.folder", any_arg, 1, op_folder);
}
static const char *const folder_text[] = { " ", "Not set" };
static const WindowMediaSpec win = { "DF", 2, 0x900000, 0xE0000, 901120, 0x100, 0x10, 5632, 160, 0x1F0, 0x1F1, 0x1F2, 0x1F3, 1000, 5000 };
static const SectorMediaSpec sec = { "HD", 3, 0x180, 8, 0x0C, 0x01, 0x1A0, 0x1A4, 0x1A8, 0x700000, 1000, 0xF0 };
struct MHost : MenuHost {
    void info(int, char *o, int) { o[0] = 0; }
    bool return_to_host(char *m, int n) { snprintf(m, n, "no"); return false; }
};

struct Rig {
    FakeIo io; FakeFs fs; CoreCtx c; Settings *st; CoreDesc d; Setting s[1]; MHost host; MenuCtl *m;
    Rig()
    {
        memset(s, 0, sizeof(s));
        s[0].key = "Shared folder"; s[0].values = folder_text; s[0].nvalues = 2; s[0].when = WHEN_LIVE; s[0].apply = "fr.folder"; s[0].base = 40; s[0].kind = 4;
        memset(&c, 0, sizeof(c));
        d = testcore::desc;
        d.settings = s; d.nsettings = 1;
        d.window_media = &win; d.sector_media = &sec;
        d.register_ops = contribute;
        io.ddr.resize(32u << 20);
        c.desc = &d; c.io = &io; c.fs = &fs; c.started = true;
        st = new Settings(d.settings, d.nsettings, d.store, &fs, "/sd/cores/folderrow.cfg", 0);
        st->load();
        c.settings = st;
        fs.put_size("/usb0/games/one.adf", 901120);
        m = new MenuCtl(&c, &host);
        m->open();
    }
    std::string left(int i, bool *on = 0) { char l[200], r[100]; bool a = true; m->row(i, l, 200, r, 100, &a); if (on) *on = a; return l; }
    std::string right(int i) { char l[200], r[100]; bool a; m->row(i, l, 200, r, 100, &a); return r; }
    bool go_to(const char *n)
    {
        for (int i = 0; i < m->rows(); i++) {
            if (left(i) == n) {
                while (m->selected() > i) m->key(KEY_UP);
                while (m->selected() < i) m->key(KEY_DOWN);
                return true;
            }
        }
        printf("FAIL no row %s\n", n);
        g_fails++;
        return false;
    }
    void type(const char *t) { while (*t) m->key(*t++); }
    void picker()                                             // the folder row's picker, at the list of the media
    {
        m->key(KEY_F5);
        CHECK(go_to("Shared folder"));
        m->key(KEY_RETURN);
        for (int i = 0; i < 6; i++) m->key(KEY_LEFT);
        CHECK_STR(left(0).c_str(), "Open a medium first");
    }
};

static void test_picker()
{
    Rig r;
    bool on = true;
    r.picker();
    CHECK_STR(r.left(2, &on).c_str(), "Create folder here");
    CHECK(!on);
    r.m->key(KEY_DOWN); r.m->key(KEY_DOWN);
    r.m->key(KEY_RETURN);
    CHECK(r.m->status_bad() && !r.m->entering());             // the list of the media is no folder
    CHECK(r.go_to("usb0/"));
    r.m->key(KEY_RETURN);
    CHECK_STR(r.left(0).c_str(), "[ use this folder ]");
    CHECK_STR(r.left(1).c_str(), "No folder");
    CHECK_STR(r.left(2, &on).c_str(), "Create folder here");
    CHECK(on);
    CHECK_STR(r.left(3).c_str(), "..");
    CHECK_STR(r.left(4).c_str(), "games/");
    CHECK(r.go_to("Create folder here"));
    CHECK_EQ(r.m->key(KEY_RETURN), MenuCtl::R_REDRAW);
    CHECK(r.m->entering());
    CHECK_EQ(r.m->rows(), 1);
    CHECK_EQ(r.m->selected(), 0);
    CHECK_STR(r.left(0).c_str(), "New folder");
    r.type("Ab");
    CHECK(r.right(0).find("Ab") == 0);
    r.m->key(KEY_ESCAPE);                                     // back to the picker, nothing made
    CHECK(!r.m->entering() && r.m->rows() == 5 && !r.fs.is_dir("/usb0/Ab"));
    r.m->key(KEY_RETURN);
    r.m->key(KEY_RETURN);                                     // an empty name makes nothing
    CHECK(!r.m->entering() && r.m->rows() == 5);
    snprintf(r.c.media_dir, sizeof(r.c.media_dir), "/sd/elsewhere");
    r.m->key(KEY_RETURN);
    r.type("Amiga share");
    r.m->key(KEY_RETURN);
    CHECK(!r.m->entering() && !r.m->status_bad());
    CHECK(r.fs.is_dir("/usb0/Amiga share"));
    CHECK_STR(r.c.media_dir, "/sd/elsewhere");                 // the media folder is as it was
    CHECK_EQ(r.m->selected(), 0);
    CHECK_STR(r.left(0).c_str(), "[ use this folder ]");
    CHECK_EQ(r.m->rows(), 4);                                 // the new folder is open and empty: the three choices and ".."
    r.m->key(KEY_RETURN);
    CHECK_STR(g_folder.c_str(), "/usb0/Amiga share");
    CHECK_STR(r.st->text(0), "/usb0/Amiga share");
    r.picker();
    CHECK(r.go_to("usb0/"));
    r.m->key(KEY_RETURN);
    CHECK(r.go_to("Create folder here"));
    r.m->key(KEY_RETURN);
    r.type("one");
    r.m->key(KEY_F3);                                         // a page key while the name is typed: the picker is gone with it
    CHECK(!r.m->entering() && !r.fs.is_dir("/usb0/one"));
    r.picker();
    CHECK(r.go_to("usb0/"));
    r.m->key(KEY_RETURN);
    r.fs.mut_budget = 0;                                      // the medium refuses: the picker stays where it was and says why
    CHECK(r.go_to("Create folder here"));
    r.m->key(KEY_RETURN);
    r.type("two");
    r.m->key(KEY_RETURN);
    CHECK(r.m->status_bad() && r.left(0) == "[ use this folder ]" && !r.fs.is_dir("/usb0/two"));
    r.m->key(KEY_UP);
    r.m->key(KEY_RETURN);                                     // "No folder"
    CHECK_STR(g_folder.c_str(), " ");
}

static void test_read_only_disk()
{
    Rig r;
    char msg[200] = "";
    const std::string p = "/usb0/games/one.adf";
    const std::vector<uint8_t> was = r.fs.files[p];
    CHECK_EQ(win_mount_ro(&r.c, 1, p.c_str(), msg, sizeof(msg)), 0);
    CHECK_STR(win_name(&r.c, 1), "one.adf (read only)");
    CHECK_EQ(r.io.regs[0x110], 1);
    CHECK_STR(win_all().slot[1].spec, "");
    r.io.ddr[win.base + win.stride + 5] = 0x11;
    win_mark_dirty(&r.c, 1, 0);
    CHECK(!win_pending(&r.c) && win_flush_all(&r.c, msg, sizeof(msg)));
    CHECK_EQ(win_eject(&r.c, 1, msg, sizeof(msg)), 0);
    CHECK(r.fs.files[p] == was);
    CHECK_EQ(win_mount(&r.c, 1, p.c_str(), msg, sizeof(msg)), 0);
    CHECK_STR(win_all().slot[1].spec, p.c_str());
    r.io.ddr[win.base + win.stride + 5] = 0x22;
    win_mark_dirty(&r.c, 1, 0);
    CHECK_EQ(win_eject(&r.c, 1, msg, sizeof(msg)), 0);
    CHECK_EQ(r.fs.files[p][5], 0x22);
}

static uint32_t be(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
static void put(uint8_t *p, uint32_t v) { p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v; }
static uint32_t sum(const uint8_t *p) { uint32_t s = 0; for (int i = 0; i < 64; i++) s += be(p + 4 * i); return s; }
static std::vector<uint8_t> rdb_image(uint32_t flags)
{
    std::vector<uint8_t> f(64 * 512, 0);
    memcpy(&f[0], "RDSK", 4);
    put(&f[4], 64); put(&f[12], 7); put(&f[16], 512); put(&f[20], flags); put(&f[24], 0xFFFFFFFF);
    put(&f[8], 0u - sum(&f[0]));
    f[20 * 512] = 'R'; f[20 * 512 + 1] = 'D'; f[20 * 512 + 2] = 'S'; f[20 * 512 + 3] = 'K'; f[20 * 512 + 23] = 7;    // past the blocks an RDB can be in
    return f;
}
static const uint8_t *read_sector(Rig &r, int u, uint32_t lba)
{
    r.io.regs[0x1A0] = (uint8_t)(1 | u << 2);
    put(&r.io.regs[0x1A4], 0);
    r.io.regs[0x1A4] = (uint8_t)lba;
    CHECK_EQ(sec_service(&r.c, 1), 1);
    r.io.regs[0x1A0] = 0;
    return &r.io.ddr[sec.stage_off];
}
static void test_rdb()
{
    Rig r;
    char msg[200] = "";
    r.fs.put("/usb0/a.hdf", rdb_image(7));
    r.fs.put("/usb0/b.hdf", rdb_image(7));
    const std::vector<uint8_t> was = r.fs.files["/usb0/a.hdf"];
    CHECK_EQ(sec_mount(&r.c, 0, "/usb0/a.hdf", msg, sizeof(msg)), 0);
    CHECK_EQ(sec_mount(&r.c, 1, "/usb0/b.hdf", msg, sizeof(msg)), 0);
    CHECK(!memcmp(read_sector(r, 0, 0), &was[0], 512));        // not asked for
    sec_set_rdb_chain(true);
    const uint8_t *p = read_sector(r, 0, 0);
    CHECK_EQ(be(p + 20), 2);                                   // the flag of the LUNs stays
    CHECK_EQ(sum(p), 0);
    CHECK(!memcmp(read_sector(r, 1, 0), &was[0], 512));        // the last disk
    CHECK(!memcmp(read_sector(r, 0, 20), &was[20 * 512], 512));
    CHECK_EQ(sec_eject(&r.c, 1, msg, sizeof(msg)), 0);
    CHECK(!memcmp(read_sector(r, 0, 0), &was[0], 512));        // nothing behind it any more
    CHECK_EQ(sec_eject(&r.c, 0, msg, sizeof(msg)), 0);
    CHECK(r.fs.files["/usb0/a.hdf"] == was);
    sec_set_rdb_chain(false);
}

// T403 S9, S10: one level up the cursor is on what was left: a folder, a disk image, a folder that is still loading (the Library) and the folder selector of a setting.
static void no_say(void *, const char *, bool) { }
static bool not_shown(void *) { return false; }
static const char *at(const FileMgr &f) { return f.sel < f.nlist ? f.list[f.sel].name : ""; }
static void test_up()
{
    static const FileType image[] = { { ".d64", 0, 0 } };
    FakeFs fs;
    for (int i = 0; i < 40; i++) {
        char p[64];
        snprintf(p, sizeof(p), "/usb0/games/d%02d/x.bin", i);
        fs.put_size(p, 10);
    }
    fs.put_size("/usb0/games/disk.d64", 174848);
    CoreDesc d = testcore::desc;
    d.filetypes = image;
    CoreCtx c;
    memset(&c, 0, sizeof(c));
    c.desc = &d;
    c.fs = &fs;
    FileMgr f(&c, FileMgr::Port{ 0, no_say, not_shown });
    strcpy(f.path, "/usb0/games");
    f.load_dir();
    f.enter_dir("d29");
    f.parent_dir();
    CHECK_STR(f.path, "/usb0/games");
    CHECK_STR(at(f), "d29");
    f.parent_dir();
    CHECK_STR(at(f), "games");
    f.parent_dir();                                           // from the top of a medium to the media
    CHECK_STR(f.path, "/");
    CHECK_STR(at(f), "usb0");
    strcpy(f.path, "/usb0/games/disk.d64");                   // inside a disk image
    f.image_ft = 0;
    f.load_dir();
    f.enter_dir("..");
    CHECK_STR(at(f), "disk.d64");
    strcpy(f.path, "/usb0/games/d29");                        // the parent is fetched by a job: the name is kept until the list is there
    f.load_dir();
    fs.slow_dir = "/usb0/games";
    fs.slow_n = 2;
    f.parent_dir();
    CHECK(f.loading);
    f.relist();
    CHECK(f.loading);
    f.relist();
    CHECK(!f.loading);
    CHECK_STR(at(f), "d29");
    fs.slow_dir.clear();
    strcpy(f.path, "/usb0/games/gone");                       // S10: not in the list any more: the first row
    f.load_dir();
    f.parent_dir();
    CHECK_STR(at(f), "..");

    Rig r;                                                    // the selector of a folder setting
    r.picker();
    CHECK(r.go_to("usb0/"));
    r.m->key(KEY_RETURN);
    CHECK(r.go_to("games/"));
    r.m->key(KEY_RETURN);
    r.m->key(KEY_LEFT);
    CHECK_STR(r.left(r.m->selected()).c_str(), "games/");
    r.m->key(KEY_LEFT);
    CHECK_STR(r.left(r.m->selected()).c_str(), "usb0/");
}

int main()
{
    setvbuf(stdout, 0, _IONBF, 0);
    test_picker();
    test_read_only_disk();
    test_rdb();
    test_up();
    DONE("test_folderrow");
}
