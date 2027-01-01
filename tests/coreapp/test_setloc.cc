// T358 D2, D4: the settings block (coreapp/src/setloc.h): where each file lies, the pointer, the states of the medium, the safe save. Happy path and the contract of this step:
// with no pointer every path is the one the code named before the block (the flash), nothing is opened to find out.
#include "check.h"
#include "setloc.h"
#include "fsif.h"
#include "flashhealth.h"      // T358 item 6: the compaction names the secret and the recovery copy by their flash paths
#include <map>
#include <vector>
#include <set>
#include <string>

int setloc_tu_state(void);
int setloc_tu_medium(void);
const char *setloc_tu_root(void);

// T358 review F5: the pointer ends with its check line; a fixture that wants a pointer that checks out seals its text like the writer does
static std::string sealed(const std::string &body)
{
    char t[1024];
    const int n = setloc_pointer_seal(body.data(), (int)body.size(), t, (int)sizeof(t));
    return std::string(t, (size_t)n);
}

struct MemIo : SetIo {
    std::map<std::string, std::string> f;
    bool lossy = false, root_there = true;
    int opens = 0, writes = 0;
    int read(const char *path, char *buf, int max) override
    {
        opens++;
        auto i = f.find(path);
        if (i == f.end()) return -1;
        if ((int)i->second.size() > max) return -2;
        memcpy(buf, i->second.data(), i->second.size());
        return (int)i->second.size();
    }
    int read_at(const char *path, uint32_t off, void *buf, int n) override
    {
        auto i = f.find(path);
        if (i == f.end() || off + n > i->second.size()) return -1;
        memcpy(buf, i->second.data() + off, (size_t)n);
        return n;
    }
    bool write(const char *dir, const char *name, const void *buf, int len) override
    {
        writes++;
        std::string d = std::string(buf ? (const char *)buf : "", (size_t)len);
        if (lossy && len > 0) d[0] ^= 1;
        f[std::string(dir) + "/" + name] = d;
        return true;
    }
    std::set<std::string> have;                       // strict mode: only these paths (and files in f) exist; empty: everything does, as root_there says
    std::map<std::string, uint32_t> drives;           // drive name -> serial, the media in the drives
    int waits = 0;
    int appear_after = -1;                            // a drive that comes in after this many waits: appear_name with appear_serial
    std::string appear_name;
    uint32_t appear_serial = 0;
    bool exists(const char *p) override { return have.empty() ? root_there : (have.count(p) || f.count(p)); }
    std::map<std::string, uint32_t> mib;              // drive name -> size in MiB
    uint32_t drive_mib(const char *d) override { auto i = mib.find(d); return i == mib.end() ? 0 : i->second; }
    bool drive_ready(const char *d, uint32_t *s) override { auto i = drives.find(d); if (i == drives.end()) return false; *s = i->second; return true; }
    void wait_ms(uint32_t) override { if (++waits == appear_after) { drives[appear_name] = appear_serial; have.insert("/" + appear_name); } }
    bool remove(const char *p) override { return f.erase(p) > 0; }
    bool rename_fails = false;
    bool rename(const char *a, const char *b) override
    {
        auto i = f.find(a);
        if (rename_fails || i == f.end() || f.count(b)) return false;
        f[b] = i->second;
        f.erase(a);
        return true;
    }
};

int main()
{
    // no pointer: flash, and the paths are the ones every file had before the block
    CHECK(setloc_medium() == SETM_FLASH && setloc_mc_medium() == SETM_FLASH && setloc_state() == SETS_UNKNOWN);
    struct { SetFile f; const char *path; } was[] = {
        { SETF_HOST_CFG, "/Flash/trx/host.cfg" }, { SETF_BOOT_CFG, "/Flash/boot.cfg" }, { SETF_BOOT_STATE, "/Flash/trx/boot.state" }, { SETF_MENU_CFG, "/Flash/trx/menu.cfg" },
        { SETF_MENU_NEW, "/Flash/trx/menu.new" }, { SETF_MENU_BAK, "/Flash/trx/menu.bak" }, { SETF_MENU_ROWS, "/Flash/menu.rows" }, { SETF_MENU_SNAP, "/Flash/menu.snap" },
        { SETF_NETDRIVES_CFG, "/Flash/trx/netdrives.cfg" }, { SETF_NETDRIVES_PW, "/Flash/trx/netdrives.pw" }, { SETF_REG_SOURCES, "/Flash/trx/registries.txt" },
        { SETF_REG_INDEX, "/Flash/trx/registry.idx" }, { SETF_CORE_TABLE, "/Flash/trx/cores.tbl" }, { SETF_TLS_SESSIONS, "/Flash/trx/tls.sessions" }, { SETF_TXP_CFG, "/Flash/trx/txp.cfg" },
        { SETF_SEESAW_STATE, "/Flash/trx/seesaw.state" }, { SETF_API_TOKEN, "/Flash/trx/ui.token" }, { SETF_API_TOKEN_NEW, "/Flash/trx/ui.new" }, { SETF_WIZ_FLOW, "/Flash/trx/wizardFlow.toml" },
        { SETF_WIZ_UPDATE, "/Flash/trx/updateFlow.toml" }, { SETF_RECOVERY_APP, "/Flash/trx/hostrecovery.app" }, { SETF_RECOVERY_NEW, "/Flash/trx/hostrecovery.new" },
        { SETF_RECOVERY_STAMP, "/Flash/trx/hostrecovery.stm" }, { SETF_REGISTRY_APP, "/Flash/trx/registry.u2a" }, { SETF_NETDRIVES_APP, "/Flash/trx/netdrives.u2a" },
    };
    for (auto &w : was) CHECK_STR(SetPath(w.f).path, w.path);
    CHECK(!fs_flash_exception(SetPath(SETF_BOOT_CFG).path));                      // base 4.6 (T358 D10): a core writes no boot.cfg, fsif.h has no exception for it
    CHECK_STR(SETLOC_RECOVERY_APP, "/Flash/trx/hostrecovery.app");
    CHECK_STR(SETLOC_REGISTRY_APP, SetPath(SETF_REGISTRY_APP).path);
    CHECK_STR(SETLOC_NETDRIVES_APP, SetPath(SETF_NETDRIVES_APP).path);
    CHECK_STR(SetPath(SETF_HOST_CFG).dir, "/Flash/trx");
    CHECK_STR(SetPath(SETF_BOOT_CFG).dir, "/Flash");
    CHECK_STR(SetPath(SETF_HOST_CFG).name, "host.cfg");
    CHECK_STR(setloc_cpath(SETF_MENU_CFG), "/Flash/trx/menu.cfg");
    char b[96];
    CHECK(setloc_tour_path("menu", b, sizeof(b)) && !strcmp(b, "/Flash/trx/tours/menu.toml"));
    CHECK(setloc_is(SETF_MENU_CFG, "/FLASH/TRX/MENU.CFG") && !setloc_is(SETF_MENU_CFG, "/Flash/trx/menu.new"));
    // the table: no name twice in one folder
    for (int i = 0; i < SETF_COUNT; i++)
        for (int j = i + 1; j < SETF_COUNT; j++)
            CHECK(strcmp(SetPath((SetFile)i).path, SetPath((SetFile)j).path) != 0);

    // the pointer's text: the MultiCore folder's medium, the choice, the serial
    SetMedium mc = SETM_FLASH;
    bool in_mc = false;
    uint32_t serial = 0;
    char rfolder[SETLOC_FOLDER_MAX] = "";
    CHECK(setloc_parse_pointer("multicore=usb\nsettings=multicore\nserial=1a2B3c4D\n", 49, &mc, &in_mc, &serial) && mc == SETM_USB && in_mc && serial == 0x1A2B3C4Du);
    mc = SETM_FLASH; in_mc = true; serial = 7;
    CHECK(setloc_parse_pointer("  Settings=FLASH \r\n", 18, &mc, &in_mc, &serial) && mc == SETM_FLASH && !in_mc && serial == 7);
    mc = SETM_SD;
    CHECK(!setloc_parse_pointer("multicore=floppy\nserial=xyz\nsettings=sd\nnonsense\n", 48, &mc, &in_mc, &serial) && mc == SETM_SD && serial == 7);
    CHECK(!setloc_parse_pointer("", 0, &mc, &in_mc, &serial));
    CHECK(setloc_format_pointer(SETM_FLASH, false, 0, b, sizeof(b)) > 0 && !strcmp(b, "settings=flash\n"));
    CHECK(setloc_format_pointer(SETM_USB, true, 0x1A2B3C4Du, b, sizeof(b)) > 0 && !strcmp(b, "multicore=usb\nsettings=multicore\nserial=1A2B3C4D\n"));
    MemIo io;
    SetMedium rm;
    bool rin;
    uint32_t rser;
    setloc_read_pointer(io, &rm, &rin, &rser);
    CHECK(rm == SETM_FLASH && !rin && rser == 0);                                 // absent: flash, today's search
    io.f["/Flash/trx/settings.ptr"] = sealed("multicore=sd\nsettings=multicore\nserial=0000BEEF\n");
    setloc_read_pointer(io, &rm, &rin, &rser);
    CHECK(rm == SETM_SD && rin && rser == 0xBEEF);
    setloc_set_pointer(SETM_USB, false, 5);                                       // a medium named, the settings still in the flash: nothing moves
    CHECK(setloc_medium() == SETM_FLASH && setloc_mc_medium() == SETM_USB && setloc_serial() == 5);
    CHECK_STR(SetPath(SETF_HOST_CFG).path, "/Flash/trx/host.cfg");
    setloc_set_pointer(SETM_FLASH, true, 0);                                      // the choice with no medium named is the flash too
    CHECK(setloc_medium() == SETM_FLASH);
    setloc_set_pointer(SETM_FLASH, false, 0);

    // the states
    CHECK(setloc_state_of(SETM_FLASH, false, true) == SETS_UNKNOWN);              // the flash is never "missing"
    CHECK(setloc_state_of(SETM_SD, false, false) == SETS_UNKNOWN && setloc_state_of(SETM_SD, false, true) == SETS_MISSING && setloc_state_of(SETM_USB, true, false) == SETS_THERE);

    // load and save on the flash: nothing needs a probe; the save reads back
    io = MemIo();
    CHECK(setloc_load(io, SETF_HOST_CFG, b, sizeof(b)) == -1);
    CHECK(setloc_save(io, SETF_HOST_CFG, "[Video]\nMode=720p\n", 18) && io.f["/Flash/trx/host.cfg"] == "[Video]\nMode=720p\n");
    CHECK(setloc_load(io, SETF_HOST_CFG, b, sizeof(b)) == 18);
    CHECK(setloc_save(io, SETF_BOOT_CFG, "", 0) && io.f.count("/Flash/boot.cfg"));
    io.lossy = true;
    CHECK(!setloc_save(io, SETF_HOST_CFG, "abcdef", 6));                          // a medium that did not keep it: a failed save
    io.lossy = false;
    std::string big(1000, 'x');
    CHECK(setloc_save(io, SETF_NETDRIVES_CFG, big.data(), (int)big.size()));      // more than one chunk read back
    CHECK(setloc_probe(io, true) == SETS_THERE && setloc_state() == SETS_THERE);
    io.root_there = false;
    CHECK(setloc_probe(io, true) == SETS_UNKNOWN);

    // a card: the MOVE files follow, the STAY files do not; a missing card writes nothing
    setloc_set_pointer(SETM_SD, true, 0xBEEF);
    CHECK(setloc_state() == SETS_UNKNOWN && setloc_mc_medium() == SETM_SD);
    CHECK_STR(SetPath(SETF_HOST_CFG).path, "/?no-medium/host.cfg");                // F2: not found yet: no path, whoever asks
    setloc_set_state(SETS_THERE);
    CHECK_STR(SetPath(SETF_HOST_CFG).path, "/SD/trx/host.cfg");
    CHECK_STR(SetPath(SETF_BOOT_CFG).path, "/SD/trx/boot.cfg");
    CHECK_STR(SetPath(SETF_TLS_SESSIONS).path, "/SD/trx/tls.sessions");           // the secrets move too (Alex, D5)
    CHECK_STR(SetPath(SETF_RECOVERY_APP).path, "/Flash/trx/hostrecovery.app");    // the rescue stays
    CHECK_STR(SetPath(SETF_POINTER).path, "/Flash/trx/settings.ptr");
    CHECK_STR(SetPath(SETF_REGISTRY_APP).path, "/Flash/trx/registry.u2a");
    CHECK(setloc_tour_path("menu", b, sizeof(b)) && !strcmp(b, "/SD/trx/tours/menu.toml"));
    io = MemIo();
    io.root_there = false;
    CHECK(setloc_probe(io, true) == SETS_MISSING);
    CHECK(setloc_load(io, SETF_HOST_CFG, b, sizeof(b)) == -2);                    // "not readable", never "not there": the first start is not believed
    CHECK(!setloc_save(io, SETF_HOST_CFG, "x", 1) && io.writes == 0 && io.f.empty());
    CHECK(setloc_save(io, SETF_RECOVERY_STAMP, "1 2", 3) && io.f.count("/Flash/trx/hostrecovery.stm"));   // a STAY file is not the card's
    io.root_there = true;
    CHECK(setloc_probe(io, true) == SETS_THERE);
    CHECK(setloc_save(io, SETF_HOST_CFG, "x", 1) && io.f["/SD/trx/host.cfg"] == "x" && setloc_load(io, SETF_HOST_CFG, b, sizeof(b)) == 1);
    setloc_set_pointer(SETM_FLASH, false, 0);
    CHECK_STR(SetPath(SETF_HOST_CFG).path, "/Flash/trx/host.cfg");

    // item 6: flashhealth drops "/trx/tls.sessions" from a compaction by its path in the flash volume. With the settings in the flash the block's path is that file (the rule holds as before); with them
    // on a card or stick the path is on that medium, a volume the compaction never walks: the keys are not on the flash drive at all, nothing to drop.
    CHECK_STR(SetPath(SETF_TLS_SESSIONS).path, SETLOC_FLASH FH_PATH_SECRET);
    CHECK_STR(SetPath(SETF_RECOVERY_APP).path, SETLOC_FLASH FH_PATH_REC);
    CHECK_STR(SetPath(SETF_RECOVERY_STAMP).path, SETLOC_FLASH FH_PATH_RSTAMP);
    setloc_set_pointer(SETM_SD, true, 1);
    setloc_set_state(SETS_THERE);
    CHECK(strcmp(SetPath(SETF_TLS_SESSIONS).path, SETLOC_FLASH FH_PATH_SECRET) != 0 && !strncmp(SetPath(SETF_TLS_SESSIONS).path, "/SD/", 4));
    CHECK_STR(SetPath(SETF_RECOVERY_APP).path, SETLOC_FLASH FH_PATH_REC);                              // the rescue copy never leaves the flash
    setloc_set_pointer(SETM_FLASH, false, 0);

    // ---- T358 B step 2: the folder (D12), the medium found by its serial (D8, D13), the start (S8, S9) ----
    setloc_set_pointer(SETM_FLASH, false, 0);
    CHECK(setloc_parse_pointer("multicore=sd\nfolder=/MultiCore\n", 32, &mc, &in_mc, &serial, rfolder) && !strcmp(rfolder, "/MultiCore"));
    rfolder[0] = 0;
    CHECK(!setloc_parse_pointer("folder=MultiCore\nfolder=/a//b\nfolder=/\nfolder=/x:y\nfolder=/a/../b\nfolder=/a/\nfolder=/ a\n", 78, &mc, &in_mc, &serial, rfolder) && !rfolder[0]);   // no folder: no slash first, an empty part, a character no name has, ".."
    {   // D16: any depth, long names, spaces
        const char *deep = "multicore=sd\nsettings=multicore\nfolder=/TRX64/My Cores/set 2\n";
        CHECK(setloc_parse_pointer(deep, (int)strlen(deep), &mc, &in_mc, &serial, rfolder) && !strcmp(rfolder, "/TRX64/My Cores/set 2"));
        char longf[SETLOC_FOLDER_MAX + 8];
        memset(longf, 'a', sizeof(longf)); longf[0] = '/'; longf[SETLOC_FOLDER_MAX] = 0;           // one character too many
        CHECK(setloc_folder_ok(longf, (int)strlen(longf)) == 2);
        longf[SETLOC_FOLDER_MAX - 1] = 0;
        CHECK(setloc_folder_ok(longf, (int)strlen(longf)) == 0);
        CHECK(setloc_folder_ok("/a/b/c/d/e", 10) == 0 && setloc_folder_ok("a", 1) == 1 && setloc_folder_ok("/a//b", 5) == 3 && setloc_folder_ok("/a*b", 4) == 4 && setloc_folder_ok("/a/ b", 5) == 3);
        CHECK(setloc_cores_prefix("/TRX64/My Cores/set 2/cores/x.cor") == -1);       // before the pointer holds it
    }
    CHECK(setloc_format_pointer(SETM_USB, true, 0x1234u, b, sizeof(b), "/MultiCore") > 0 && !strcmp(b, "multicore=usb\nsettings=multicore\nserial=00001234\nfolder=/MultiCore\n"));
    {
        // a pointer with the folder, the stick in USB1 (it was USB0 when the installer ran): the settings follow the serial, not the name
        MemIo m;
        m.f["/Flash/trx/settings.ptr"] = sealed("multicore=usb\nsettings=multicore\nserial=CAFE0001\nfolder=/MultiCore\n");
        m.drives["USB0"] = 0x11111111u;
        m.drives["USB1"] = 0xCAFE0001u;
        m.have = { "/USB0", "/USB1", "/USB1/MultiCore/trx", "/USB1/MultiCore/cores" };
        CHECK(setloc_start(m, 0) == SETS_THERE && setloc_state() == SETS_THERE);
        CHECK_STR(SetPath(SETF_HOST_CFG).path, "/USB1/MultiCore/trx/host.cfg");
        CHECK_STR(SetPath(SETF_TLS_SESSIONS).path, "/USB1/MultiCore/trx/tls.sessions");
        CHECK_STR(SetPath(SETF_REG_INDEX).path, "/USB1/MultiCore/caches/registry.idx");                   // T407 E1: the caches folder, not trx
        CHECK_STR(SetPath(SETF_CORE_TABLE).path, "/USB1/MultiCore/caches/cores.tbl");
        {   // settings in the flash, the folder on the stick: the caches stay on the stick
            const std::string whole_ptr = m.f["/Flash/trx/settings.ptr"];
            m.f["/Flash/trx/settings.ptr"] = sealed("multicore=usb\nsettings=flash\nserial=CAFE0001\nfolder=/MultiCore\n");
            CHECK(setloc_start(m, 0) == SETS_THERE);
            CHECK_STR(SetPath(SETF_HOST_CFG).path, "/Flash/trx/host.cfg");
            CHECK_STR(SetPath(SETF_CORE_TABLE).path, "/USB1/MultiCore/caches/cores.tbl");
            m.f["/Flash/trx/settings.ptr"] = whole_ptr;
            CHECK(setloc_start(m, 0) == SETS_THERE);
        }
        CHECK_STR(SetPath(SETF_RECOVERY_APP).path, "/Flash/trx/hostrecovery.app");
        CHECK_STR(setloc_root(SETM_USB), "/USB1");
        char d[2][SETLOC_PATH_MAX];
        CHECK(setloc_cores_dirs(m, "/USB1", d) == 1 && !strcmp(d[0], "/USB1/MultiCore/cores"));            // the pointer decides
        m.have.insert("/USB1/cores");
        CHECK(setloc_cores_dirs(m, "/USB1", d) == 1 && !strcmp(d[0], "/USB1/MultiCore/cores"));            // ... also when the root layout's folder is there too
        CHECK(setloc_cores_dirs(m, "/USB0", d) == 1 && !strcmp(d[0], "/USB0/cores"));                      // another drive: nothing there, the root layout's
        m.have.insert("/USB0/MultiCore/cores");
        CHECK(setloc_cores_dirs(m, "/USB0", d) == 1 && !strcmp(d[0], "/USB0/MultiCore/cores"));
        m.have.insert("/USB0/cores");
        CHECK(setloc_cores_dirs(m, "/USB0", d) == 2 && !strcmp(d[0], "/USB0/cores") && !strcmp(d[1], "/USB0/MultiCore/cores"));   // both are searched, nothing is hidden
        // T358 D12: the text rule the core table and the F5 client key by: the folder part of a path below a drive (the pointer's folder is one of them)
        CHECK(setloc_cores_prefix("/cores/x.cor") == 0 && setloc_cores_prefix("/cores") == 0 && setloc_cores_prefix("/MultiCore/cores/x.cor") == 10 && setloc_cores_prefix("/MULTICORE/CORES") == 10);
        CHECK(setloc_cores_prefix("/coresx") < 0 && setloc_cores_prefix("/Games/cores/x.cor") < 0 && setloc_cores_prefix("/MultiCore/cores2/x.cor") < 0 && setloc_cores_prefix("") < 0);
        CHECK(setloc_notice()[0] == 0);
        CHECK(setloc_tu_state() == SETS_THERE && setloc_tu_medium() == SETM_USB && !strcmp(setloc_tu_root(), "/USB1"));   // another translation unit sees the same pointer and state
        // the stick gets another port: found again, the paths follow
        m.drives.erase("USB1");
        m.drives["USB0"] = 0xCAFE0001u;
        CHECK(setloc_start(m, 0) == SETS_THERE && !strcmp(setloc_root(SETM_USB), "/USB0"));
        // a stick with serial 0 in the pointer: the kind decides
        m.f["/Flash/trx/settings.ptr"] = sealed("multicore=usb\nsettings=multicore\nserial=00000000\n");
        m.drives["USB0"] = 0;
        CHECK(setloc_start(m, 0) == SETS_THERE && !strcmp(setloc_root(SETM_USB), "/USB0"));
        // two media with the same serial: ambiguous, nothing written, a notice that says so (D13)
        m.f["/Flash/trx/settings.ptr"] = sealed("multicore=usb\nsettings=multicore\nserial=0000ABCD\n");
        m.drives["USB0"] = 0xABCDu;
        m.drives["USB1"] = 0xABCDu;
        CHECK(setloc_start(m, 0) == SETS_AMBIGUOUS);
        int w = m.writes;
        CHECK(!setloc_save(m, SETF_HOST_CFG, "x", 1) && m.writes == w && setloc_load(m, SETF_HOST_CFG, b, sizeof(b)) == -2);
        CHECK(strstr(setloc_notice(), "Two media have your serial number"));
        CHECK_STR(SetPath(SETF_HOST_CFG).path, "/?no-medium/host.cfg");                                      // no drive found: a path that is no path (F2), never USB0
        // the card by its serial; the same card moved to the stick's place does not exist, a card with another serial is another medium
        MemIo c;
        c.f["/Flash/trx/settings.ptr"] = sealed("multicore=sd\nsettings=multicore\nserial=00C0FFEE\n");
        c.drives["SD"] = 0x00C0FFEEu;
        c.have = { "/SD", "/SD/trx" };
        CHECK(setloc_start(c, 0) == SETS_THERE);
        CHECK_STR(SetPath(SETF_HOST_CFG).path, "/SD/trx/host.cfg");
        CHECK(setloc_save(c, SETF_HOST_CFG, "ab", 2) && c.f["/SD/trx/host.cfg"] == "ab");
        c.drives["SD"] = 0x12345678u;
        CHECK(setloc_start(c, 0) == SETS_MISSING);
        CHECK(setloc_load(c, SETF_HOST_CFG, b, sizeof(b)) == -2 && !setloc_save(c, SETF_HOST_CFG, "no", 2) && c.f["/SD/trx/host.cfg"] == "ab");
        CHECK(strstr(setloc_notice(), "SD card with your settings is missing") && strstr(setloc_notice(), "nothing saved") && strlen(setloc_notice()) <= 90);
        c.drives["SD"] = 0x00C0FFEEu;                                                                     // put back: taken up without a restart (poll), the file read again
        CHECK(setloc_poll(c) && setloc_state() == SETS_THERE && setloc_load(c, SETF_HOST_CFG, b, sizeof(b)) == 2 && !setloc_poll(c));
        // the medium comes in while the start waits (a stick enumerates in the background): found within the limit, not after it
        MemIo u;
        u.f["/Flash/trx/settings.ptr"] = sealed("multicore=usb\nsettings=multicore\nserial=00000099\n");
        u.appear_after = 3; u.appear_name = "USB1"; u.appear_serial = 0x99;
        u.have = { "/Flash" };
        CHECK(setloc_start(u, SETLOC_WAIT_USB_MS) == SETS_THERE && u.waits == 3 && !strcmp(setloc_root(SETM_USB), "/USB1"));
        MemIo n;
        n.f["/Flash/trx/settings.ptr"] = sealed("multicore=usb\nsettings=flash\nserial=00000099\n");
        n.have = { "/Flash" };
        CHECK(setloc_start(n, 500) == SETS_MISSING && n.waits == 5);                                      // the wait ends at its limit, then it is missing
        CHECK(setloc_medium() == SETM_FLASH && strstr(setloc_notice(), "MultiCore folder is missing"));  // the settings stay in the flash: they load, only the cores are missing
        CHECK(setloc_load(n, SETF_HOST_CFG, b, sizeof(b)) == -1);
        // T351: only the MultiCore folder is on the stick, and a key (C= held for the menu) ended the wait: no news in the first seconds, and no word of a restart when it comes
        CHECK(setloc_notice_early(3000) && !setloc_notice_early(SETLOC_FOLDER_GRACE_MS));
        n.drives["USB0"] = 0x99; n.have.insert("/USB0");
        CHECK(setloc_poll(n) && !setloc_notice_early(3000) && !setloc_notice()[0] && !strstr(setloc_late_notice(), "Restart"));
        // no pointer: nothing is asked beyond the one open of the pointer file, no wait, no drive
        MemIo z;
        z.have = { "/Flash" };
        CHECK(setloc_start(z) == SETS_THERE && z.opens == 2 && z.waits == 0 && setloc_medium() == SETM_FLASH && !setloc_notice()[0]);
        CHECK_STR(SetPath(SETF_HOST_CFG).path, "/Flash/trx/host.cfg");
        // D14: an existing installation on its way to /MultiCore (the pointer is the old one, no folder): the state between the two renames is not a missing installation
        MemIo r;
        r.f["/Flash/trx/settings.ptr"] = sealed("multicore=sd\nsettings=multicore\nserial=00000005\n");
        r.drives["SD"] = 5;
        r.have = { "/SD", "/SD/trx", "/SD/MultiCore", "/SD/MultiCore/cores" };                            // cores renamed already, trx still in the root
        CHECK(setloc_start(r, 0) == SETS_THERE);
        CHECK_STR(SetPath(SETF_HOST_CFG).path, "/SD/trx/host.cfg");
        char d2[2][SETLOC_PATH_MAX];
        CHECK(setloc_cores_dirs(r, "/SD", d2) == 1 && !strcmp(d2[0], "/SD/MultiCore/cores"));
        r.have = { "/SD", "/SD/cores", "/SD/MultiCore", "/SD/MultiCore/trx" };                            // the other order: trx renamed, cores still in the root
        CHECK(setloc_start(r, 0) == SETS_THERE);
        CHECK_STR(SetPath(SETF_HOST_CFG).path, "/SD/MultiCore/trx/host.cfg");
        CHECK(setloc_cores_dirs(r, "/SD", d2) == 1 && !strcmp(d2[0], "/SD/cores"));
        r.have.insert("/SD/MultiCore/cores");                                                              // both renamed, pointer not yet written
        CHECK(setloc_cores_dirs(r, "/SD", d2) == 2);
        r.f["/Flash/trx/settings.ptr"] = sealed("multicore=sd\nsettings=multicore\nserial=00000005\nfolder=/MultiCore\n");   // the pointer written: it decides
        CHECK(setloc_start(r, 0) == SETS_THERE && setloc_cores_dirs(r, "/SD", d2) == 1 && !strcmp(d2[0], "/SD/MultiCore/cores"));
        r.have = { "/SD", "/SD/trx", "/SD/cores" };                                                        // a plain existing installation: root layout
        r.f["/Flash/trx/settings.ptr"] = sealed("multicore=sd\nsettings=multicore\nserial=00000005\n");
        CHECK(setloc_start(r, 0) == SETS_THERE && !strcmp(SetPath(SETF_HOST_CFG).path, "/SD/trx/host.cfg") && setloc_cores_dirs(r, "/SD", d2) == 1 && !strcmp(d2[0], "/SD/cores"));
    }
    // D13: two media with the same serial number: the question, the pick, what is remembered (the drive and the size), and when the question comes again
    {
        MemIo m;
        m.f["/Flash/trx/settings.ptr"] = sealed("multicore=usb\nsettings=multicore\nserial=00000077\n");
        m.have = { "/Flash", "/USB0", "/USB1" };
        m.drives["USB0"] = 0x77; m.drives["USB1"] = 0x77; m.mib["USB0"] = 7400; m.mib["USB1"] = 14900;
        CHECK(setloc_start(m, 0) == SETS_AMBIGUOUS && setloc_global().namb == 2);
        const char *q = setloc_menu_text('\n');
        CHECK(strstr(q, "Two media have the serial number of your settings.\n") && strstr(q, "Press 1 or 2.\n1  USB0, 7.7 GB    2  USB1, 15.6 GB"));
        CHECK(strstr(setloc_menu_text(' '), "press 1 for USB0 (7.7 GB) or 2 for USB1 (15.6 GB)") && !strcmp(setloc_notice(), setloc_menu_text(' ')));
        CHECK(!setloc_save(m, SETF_HOST_CFG, "x", 1) && setloc_load(m, SETF_HOST_CFG, b, sizeof(b)) == -2);            // asked, not answered: nothing is read, nothing is written
        char pt[160];
        CHECK(!setloc_pick(2, pt, sizeof(pt)) && setloc_pick(1, pt, sizeof(pt)) && strstr(pt, "pick=USB1:3A34\n") && strstr(pt, "serial=00000077\n"));
        CHECK(setloc_global().pick[0] == 0 && !setloc_global().picked);                                                  // F5: asking for the text changed nothing in memory
        setloc_pick_commit(1);                                                                                           // after the write landed
        CHECK_STR(setloc_menu_text('\n'), "Your answer is remembered.\nRestart to use it.");
        CHECK(!setloc_poll(m));                                                                                          // asked and answered: nothing is read under the person, the next start takes the pointer
        CHECK(setloc_find_medium(m, true) == SETS_THERE && !strcmp(setloc_root(SETM_USB), "/USB1"));                     // the pick is what the block finds
        m.f["/Flash/trx/settings.ptr"] = sealed(pt);                                                                            // and after a restart: the pointer holds it
        CHECK(setloc_start(m, 0) == SETS_THERE && !strcmp(setloc_root(SETM_USB), "/USB1") && !strcmp(setloc_global().pick, "USB1") && setloc_global().pick_mib == 14900);
        std::swap(m.mib["USB0"], m.mib["USB1"]);                                                                         // the sticks swapped ports: neither matches drive and size, the question comes again
        CHECK(setloc_start(m, 0) == SETS_AMBIGUOUS);
        std::swap(m.mib["USB0"], m.mib["USB1"]);
        m.mib["USB1"] = 14901;                                                                                          // the stick of the pick is another size now (reformatted, or another medium): asked again
        CHECK(setloc_start(m, 0) == SETS_AMBIGUOUS);
        m.mib["USB1"] = 14900;
        m.mib["USB0"] = 14900;                                                                                          // true clones (same size): the drive decides, as it did then
        CHECK(setloc_start(m, 0) == SETS_THERE && !strcmp(setloc_root(SETM_USB), "/USB1"));
        m.drives.erase("USB0");                                                                                         // one of them taken out: the serial alone finds the other, pick or no pick
        CHECK(setloc_start(m, 0) == SETS_THERE && !strcmp(setloc_root(SETM_USB), "/USB1"));
        m.drives.erase("USB1"); m.drives["USB0"] = 0x77;
        CHECK(setloc_start(m, 0) == SETS_THERE && !strcmp(setloc_root(SETM_USB), "/USB0"));
        // the text of a missing medium: the boot menu is there, the words are the same for the page and for every note
        MemIo g;
        g.f["/Flash/trx/settings.ptr"] = sealed("multicore=sd\nsettings=multicore\nserial=00C0FFEE\n"); g.have = { "/Flash" };
        CHECK(setloc_start(g, 0) == SETS_MISSING);
        CHECK_STR(setloc_menu_text('\n'), "The boot menu is on the SD card, and the card is missing.\nPut it in and restart.");
        CHECK_STR(setloc_menu_text(' '), "The boot menu is on the SD card, and the card is missing. Put it in and restart.");
        g.f["/Flash/trx/settings.ptr"] = sealed("multicore=usb\nsettings=flash\nserial=00C0FFEE\n");
        CHECK(setloc_start(g, 0) == SETS_MISSING);
        CHECK_STR(setloc_menu_text(' '), "The MultiCore folder is on the USB stick, and the stick is missing. Put it in and restart.");
    }
    // D13, S9: the host's wait for a stick at power-on, with a picture and a countdown; it is the same loop the board runs (fm_setio.cc), the waits are counted, not slept
    {
        struct Ui : SetWaitUi {
            int begins = 0, ends = 0, ticks = 0, key_at = -1;
            uint32_t first_left = 0, last_left = 0, limit = 0;
            void begin(uint32_t l) override { begins++; limit = l; }
            bool tick(uint32_t left) override { if (!ticks) first_left = left; last_left = left; return ++ticks == key_at; }
            void end() override { ends++; }
        };
        const char *ptr = "multicore=usb\nsettings=multicore\nserial=00000099\n";
        {   // the stick is there at the first look: no picture, no wait, no tick
            MemIo m; m.f["/Flash/trx/settings.ptr"] = sealed(ptr); m.have = { "/Flash", "/USB0" }; m.drives["USB0"] = 0x99;
            Ui ui;
            setloc_start_pointer(m);
            CHECK(setloc_start_wait_ui(m, &ui) == SETS_THERE && ui.begins == 0 && ui.ticks == 0 && ui.ends == 0 && m.waits == 0);
        }
        {   // it comes after 3.2 s: the line was up, the countdown ran from 15 s, the wait ended when it came
            MemIo m; m.f["/Flash/trx/settings.ptr"] = sealed(ptr); m.have = { "/Flash" };
            m.appear_after = 32; m.appear_name = "USB1"; m.appear_serial = 0x99;
            Ui ui;
            setloc_start_pointer(m);
            CHECK(setloc_start_wait_ui(m, &ui) == SETS_THERE && ui.begins == 1 && ui.ends == 1 && ui.limit == 15000 && ui.first_left == 15000 && m.waits == 42 && ui.ticks == 42);       // 3.2 s, then the 1 s that a twin gets
        }
        {   // a twin with the same serial comes within that second: asked, not decided by who was first
            struct Twin : MemIo { int at = 0; void wait_ms(uint32_t ms) override { MemIo::wait_ms(ms); if (waits == at) { drives["USB1"] = 0x99; have.insert("/USB1"); } } } tm;
            tm.f["/Flash/trx/settings.ptr"] = sealed(ptr); tm.have = { "/Flash" }; tm.appear_after = 32; tm.appear_name = "USB0"; tm.appear_serial = 0x99; tm.at = 36;
            Ui ui;
            setloc_start_pointer(tm);
            CHECK(setloc_start_wait_ui(tm, &ui) == SETS_AMBIGUOUS && ui.ends == 1 && setloc_global().namb == 2);
        }
        {   // it never comes: 15 s in all (150 steps of 100 ms), then missing; the notice names the stick
            MemIo m; m.f["/Flash/trx/settings.ptr"] = sealed(ptr); m.have = { "/Flash" };
            Ui ui;
            setloc_start_pointer(m);
            CHECK(setloc_start_wait_ui(m, &ui) == SETS_MISSING && ui.begins == 1 && ui.ends == 1 && m.waits == 150 && ui.ticks == 150 && ui.last_left == 100);
            CHECK(strstr(setloc_notice(), "USB stick with your settings is missing") != 0);
            char bb[16];
            CHECK(setloc_load(m, SETF_HOST_CFG, bb, sizeof(bb)) == -2 && !setloc_save(m, SETF_HOST_CFG, "x", 1));    // nothing is read, nothing is written: the menu, never a half start
        }
        {   // a key at 4 s: the wait ends there, the menu comes with the notice (the stick is missing now)
            MemIo m; m.f["/Flash/trx/settings.ptr"] = sealed(ptr); m.have = { "/Flash" };
            Ui ui; ui.key_at = 41;
            setloc_start_pointer(m);
            CHECK(setloc_start_wait_ui(m, &ui) == SETS_MISSING && ui.ends == 1 && m.waits == 40 && setloc_notice()[0]);
        }
        {   // the card: the plain short wait, no picture, whatever the caller passes; there at once: no time
            MemIo m; m.f["/Flash/trx/settings.ptr"] = sealed("multicore=sd\nsettings=multicore\nserial=00C0FFEE\n"); m.have = { "/Flash" };
            m.drives["SD"] = 0xC0FFEE; m.have.insert("/SD");
            Ui ui;
            setloc_start_pointer(m);
            CHECK(setloc_start_wait_ui(m, &ui) == SETS_THERE && ui.begins == 0 && m.waits == 0);
            MemIo n; n.f["/Flash/trx/settings.ptr"] = sealed("multicore=sd\nsettings=multicore\nserial=00C0FFEE\n"); n.have = { "/Flash" };
            Ui ui2;
            setloc_start_pointer(n);
            CHECK(setloc_start_wait_ui(n, &ui2) == SETS_MISSING && ui2.begins == 0 && n.waits == SETLOC_WAIT_SD_MS / SETLOC_WAIT_STEP_MS);   // 2 s at most, no countdown
        }
        {   // no pointer: nothing is asked of the medium at all
            MemIo m; m.have = { "/Flash" };
            Ui ui;
            setloc_start_pointer(m);
            CHECK(setloc_start_wait_ui(m, &ui) == SETS_THERE && ui.begins == 0 && m.waits == 0);
        }
    }

    {   // D15 (#504): a card with three partitions, only the last usable: the pointer's serial is that partition's, the root is /SD/Part2; everything below it is the same as on a plain card
        struct VolIo : MemIo {
            std::vector<SetVolume> v;
            int volumes(SetVolume *o, int max) override { int n = 0; for (auto &x : v) if (n < max) o[n++] = x; return n; }
        };
        auto vol = [](const char *n, uint32_t ser, uint32_t mib) { SetVolume x; memset(&x, 0, sizeof(x)); snprintf(x.name, sizeof(x.name), "%s", n); x.serial = ser; x.mib = mib; return x; };
        VolIo m; m.have = { "/Flash", "/SD/Part2", "/SD/Part2/TRX64/cores", "/SD/Part2/TRX64/My Cores/cores" };
        m.v = { vol("SD/Part2", 0xAAAA0003u, 1000), vol("USB1", 0x0000CAFEu, 3000) };
        m.f["/Flash/trx/settings.ptr"] = sealed("multicore=sd\nsettings=multicore\nserial=AAAA0003\nfolder=/TRX64\n");
        setloc_set_pointer(SETM_FLASH, false, 0);
        setloc_start_pointer(m);
        CHECK(setloc_start(m, 0) == SETS_THERE && !strcmp(setloc_root(SETM_SD), "/SD/Part2") && !strcmp(setloc_folder(), "/TRX64"));
        CHECK_STR(SetPath(SETF_HOST_CFG).path, "/SD/Part2/TRX64/trx/host.cfg");
        char d[2][SETLOC_PATH_MAX];
        CHECK(setloc_cores_dirs(m, "/SD/Part2", d) == 1 && !strcmp(d[0], "/SD/Part2/TRX64/cores"));
        CHECK(setloc_cores_prefix("/TRX64/cores/x.cor") == 6 && setloc_cores_prefix("/TRX64/cores") == 6);       // any depth: the prefix is the pointer's folder
        // the same card, the pointer on the stick: the other volume is not the card's
        MemIo none; none.have = { "/Flash" };
        VolIo n; n.have = { "/Flash", "/SD/Part2" }; n.v = { vol("SD/Part1", 0x11110001u, 10), vol("SD/Part2", 0x11110001u, 1000) };      // a clone: the same serial on two partitions
        n.f["/Flash/trx/settings.ptr"] = sealed("multicore=sd\nsettings=multicore\nserial=11110001\n");
        setloc_set_pointer(SETM_FLASH, false, 0);
        setloc_start_pointer(n);
        CHECK(setloc_start(n, 0) == SETS_AMBIGUOUS);                                                       // asked once, as with two sticks (pick = volume and size)
        char pt[64];
        CHECK(setloc_pick(1, pt, sizeof(pt)) && strstr(pt, "pick=SD/Part2:"));
        // the volume names in paths
        CHECK(setloc_volume_len("SD/Part2/cores/x.cor") == 8 && setloc_volume_len("SD/cores") == 2 && setloc_volume_len("USB1/Part10/x") == 4 && setloc_volume_len("USB1/Part9") == 10 &&
              setloc_volume_len("Net0/Part1/x") == 4 && setloc_volume_len("SD/Parts/x") == 2 && setloc_volume_len("Flash") == 5);
        char r[40];
        CHECK(setloc_volume_root("/USB0/Part1/cores/x.cor", r, sizeof(r)) && !strcmp(r, "/USB0/Part1") && setloc_volume_root("/SD/cores", r, sizeof(r)) && !strcmp(r, "/SD"));
        // the root listing as volumes: "SD" becomes "SD/Part2", a drive with no usable volume goes, others stay
        static VolIo *cur;
        cur = &m;
        setloc_volumes_fn() = [](SetVolume *o, int max) { return cur->volumes(o, max); };
        char names[4][SETLOC_VOL_MAX];
        CHECK(setloc_root_volumes("SD", names, 4) == 1 && !strcmp(names[0], "SD/Part2"));
        CHECK(setloc_root_volumes("Usb1", names, 4) == 1 && !strcmp(names[0], "Usb1"));
        CHECK(setloc_root_volumes("USB0", names, 4) == 0);
        CHECK(setloc_root_volumes("Flash", names, 4) == -1);
        CHECK_STR(setloc_sd(), "/SD/Part2");
        CHECK_STR(setloc_sd_sub("report"), "/SD/Part2/report");
        char roots[SETLOC_VOLS_MAX][SETLOC_ROOT_MAX];
        CHECK(setloc_roots(roots, SETLOC_VOLS_MAX, true) == 2 && !strcmp(roots[0], "/SD/Part2") && !strcmp(roots[1], "/USB1"));
        CHECK(setloc_roots(roots, SETLOC_VOLS_MAX, false) == 2 && !strcmp(roots[0], "/USB1") && !strcmp(roots[1], "/SD/Part2"));
        // D16: the pointer written safely: a folder that does not fit is refused with a word, nothing written; a good one is written, read back, and set
        setloc_sd_forget();
        MemIo w; w.have = { "/Flash" };
        const char *why = "";
        CHECK(!setloc_save_pointer(w, SETM_SD, true, 0x11u, "/a//b", &why) && why[0] && w.writes == 0);
        char longf[SETLOC_FOLDER_MAX + 8];
        memset(longf, 'a', sizeof(longf)); longf[0] = '/'; longf[sizeof(longf) - 1] = 0;
        CHECK(!setloc_save_pointer(w, SETM_SD, true, 0x11u, longf, &why) && strstr(why, "long") && w.writes == 0);
        CHECK(setloc_save_pointer(w, SETM_SD, true, 0x11u, "/TRX64/My Cores", &why) && w.writes == 1 && !strcmp(setloc_folder(), "/TRX64/My Cores") && setloc_serial() == 0x11u);
        CHECK_STR(w.f["/Flash/trx/settings.ptr"].c_str(), sealed("multicore=sd\nsettings=multicore\nserial=00000011\nfolder=/TRX64/My Cores\n").c_str());
        CHECK(!w.f.count("/Flash/trx/settings.new"));                                                                    // written new, renamed: nothing left behind
        w.lossy = true;
        const std::string before = w.f["/Flash/trx/settings.ptr"];
        CHECK(!setloc_save_pointer(w, SETM_SD, true, 0x12u, "/TRX64", &why) && why[0] && w.f["/Flash/trx/settings.ptr"] == before && setloc_serial() == 0x11u);   // a write that did not land: the old pointer, the state as it was
        setloc_volumes_fn() = 0;
    }
    // ---- T358 review F2: a path for a medium that is not there is no path; a card swapped while the host runs is a stranger's: nothing is written to it ----
    {
        static MemIo *cm;
        MemIo m;
        cm = &m;
        setloc_volumes_fn() = [](SetVolume *o, int max) { return setloc_default_volumes(*cm, o, max); };
        m.f["/Flash/trx/settings.ptr"] = sealed("multicore=sd\nsettings=multicore\nserial=0000AAAA\n");
        m.drives["SD"] = 0xBBBBu;                                                       // the card in the slot is B, the pointer names A
        m.have = { "/Flash", "/SD", "/SD/trx" };
        CHECK(setloc_start(m, 0) == SETS_MISSING);
        CHECK_STR(setloc_root(SETM_SD), "/SD");                                          // (the drive's name, as before: it says nothing)
        bool every_path_unusable = true, stay_ok = true;
        for (int f = 0; f < SETF_COUNT; f++) {
            const SetFileRow *r = setloc_row((SetFile)f);
            SetPath p((SetFile)f);
            if (r->cls == SETC_STAY) { stay_ok = stay_ok && !strncmp(p.path, "/Flash/", 7); }
            else { every_path_unusable = every_path_unusable && !strncmp(p.path, "/?", 2) && !strncmp(p.dir, "/?", 2) && !strncmp(setloc_cpath((SetFile)f), "/?", 2); }
        }
        CHECK(every_path_unusable && stay_ok);                                          // a caller that never asks the state (hostfs_save(SetPath(...))) gets no real path
        CHECK(!setloc_file_ready(SETF_HOST_CFG) && setloc_file_ready(SETF_REGISTRY_APP));
        // card A is put in: found by the poll, the paths are real
        m.drives["SD"] = 0xAAAAu;
        CHECK(setloc_poll(m) && setloc_state() == SETS_THERE);
        CHECK_STR(SetPath(SETF_HOST_CFG).path, "/SD/trx/host.cfg");
        CHECK(setloc_save(m, SETF_HOST_CFG, "mine", 4) && m.f["/SD/trx/host.cfg"] == "mine");
        // a stranger's card goes in while the host runs: before the next save the serial is looked up again, nothing is written
        m.drives["SD"] = 0xCCCCu;
        const int w0 = m.writes;
        CHECK(!setloc_save(m, SETF_HOST_CFG, "theirs", 6) && m.writes == w0 && m.f["/SD/trx/host.cfg"] == "mine");
        CHECK(setloc_state() == SETS_MISSING && !setloc_file_ready(SETF_TLS_SESSIONS));
        CHECK(!strncmp(SetPath(SETF_BOOT_STATE).path, "/?", 2));
        CHECK(setloc_load(m, SETF_HOST_CFG, b, sizeof(b)) == -2);
        // the card is taken out
        m.drives.erase("SD");
        CHECK(!setloc_save(m, SETF_HOST_CFG, "none", 4) && m.writes == w0);
        // card A is back: the settings are there again (setloc_poll)
        m.drives["SD"] = 0xAAAAu;
        CHECK(setloc_poll(m) && setloc_save(m, SETF_HOST_CFG, "again", 5) && m.f["/SD/trx/host.cfg"] == "again");
        // a pointer with serial 0 (the kind decides): the card taken out is as gone
        m.f["/Flash/trx/settings.ptr"] = sealed("multicore=sd\nsettings=multicore\nserial=00000000\n");
        m.drives["SD"] = 0u;
        CHECK(setloc_start(m, 0) == SETS_THERE && setloc_save(m, SETF_HOST_CFG, "k", 1));
        m.drives.erase("SD");
        CHECK(!setloc_save(m, SETF_HOST_CFG, "gone", 4) && m.f["/SD/trx/host.cfg"] == "k" && setloc_state() == SETS_MISSING);
        setloc_volumes_fn() = 0;
    }
    // ---- T358 review F5: the pointer has an end mark; a cut or damaged one counts as none, with a notice, and nothing is written; the write is new + read back + renamed ----
    {
        CHECK(setloc_crc32("123456789", 9) == 0xCBF43926u);                      // the usual CRC-32 (zlib's): tests/hostapp/t358_media.py and tests/updater/t358_ptr.py make the same check line
        const std::string good = "multicore=usb\nsettings=multicore\nserial=000000AB\nfolder=/TRX64/My Cores\n";
        const std::string full = sealed(good);
        SetMedium rm; bool rin, bad; uint32_t rser; char rf[SETLOC_FOLDER_MAX], rp[SETLOC_VOL_MAX]; uint32_t rpm;
        MemIo m;
        m.f["/Flash/trx/settings.ptr"] = full;
        setloc_read_pointer(m, &rm, &rin, &rser, rf, rp, &rpm, &bad);
        CHECK(!bad && rm == SETM_USB && rin && rser == 0xABu && !strcmp(rf, "/TRX64/My Cores"));
        // every cut of it (a write the power took): none of them yields a medium, a serial or a folder; each is a pointer that does not check out
        int cuts_bad = 0, cuts_ok = 0;
        for (size_t L = 1; L + 1 < full.size(); L++) {                          // (the last newline alone gone leaves the whole text: that one checks out)
            m.f["/Flash/trx/settings.ptr"] = full.substr(0, L);
            setloc_read_pointer(m, &rm, &rin, &rser, rf, rp, &rpm, &bad);
            if (bad && rm == SETM_FLASH && !rin && rser == 0 && !rf[0]) cuts_bad++; else cuts_ok++;
        }
        CHECK(cuts_ok == 0 && cuts_bad == (int)full.size() - 2);
        m.f["/Flash/trx/settings.ptr"] = full.substr(0, full.size() - 1);
        setloc_read_pointer(m, &rm, &rin, &rser, rf, rp, &rpm, &bad);
        CHECK(!bad && rm == SETM_USB && rser == 0xABu);
        // the same cuts of the text that used to be the whole pointer (no check line): the old reader took each prefix that parsed
        m.f["/Flash/trx/settings.ptr"] = good;
        setloc_read_pointer(m, &rm, &rin, &rser, rf, rp, &rpm, &bad);
        CHECK(bad && rm == SETM_FLASH);                                          // a pointer of the earlier form has no check: none, with the notice
        // a flipped bit anywhere
        for (size_t i = 0; i < full.size(); i += 7) {
            std::string x = full; x[i] ^= 0x04;
            m.f["/Flash/trx/settings.ptr"] = x;
            setloc_read_pointer(m, &rm, &rin, &rser, rf, rp, &rpm, &bad);
            CHECK(bad && rm == SETM_FLASH && rser == 0);
        }
        m.f["/Flash/trx/settings.ptr"] = "";
        setloc_read_pointer(m, &rm, &rin, &rser, rf, rp, &rpm, &bad);
        CHECK(bad && rm == SETM_FLASH);                                          // an empty file is a cut file
        // the start: none, the flash, a notice, nothing written, no wait for a medium
        m.f["/Flash/trx/settings.ptr"] = full.substr(0, full.size() / 2);
        m.have = { "/Flash" };
        const int w0 = m.writes;
        CHECK(setloc_start(m, 500) == SETS_THERE && setloc_medium() == SETM_FLASH && setloc_mc_medium() == SETM_FLASH && m.waits == 0);
        CHECK(strstr(setloc_notice(), "pointer is damaged") && m.writes == w0 && m.f.size() == 1);
        CHECK_STR(SetPath(SETF_HOST_CFG).path, "/Flash/trx/host.cfg");
        // a good pointer in place of it: the notice is gone
        m.f["/Flash/trx/settings.ptr"] = sealed("settings=flash\n");
        CHECK(setloc_start(m, 500) == SETS_THERE && !setloc_notice()[0]);
        // no pointer at all: no notice either
        MemIo n0; n0.have = { "/Flash" };
        CHECK(setloc_start(n0, 500) == SETS_THERE && !setloc_notice()[0]);
        // the write: new, read back, renamed; the old pointer stays until the new one is whole
        MemIo w; w.have = { "/Flash" };
        const char *why = "";
        w.f["/Flash/trx/settings.ptr"] = sealed("multicore=sd\nsettings=multicore\nserial=00000001\n");
        const std::string old = w.f["/Flash/trx/settings.ptr"];
        setloc_set_pointer(SETM_SD, true, 1);
        w.lossy = true;                                                          // the new file does not land whole
        CHECK(!setloc_save_pointer(w, SETM_USB, true, 0x22u, "", &why) && w.f["/Flash/trx/settings.ptr"] == old && setloc_serial() == 1 && setloc_mc_medium() == SETM_SD);
        w.lossy = false;
        w.rename_fails = true;                                                   // cut between the old file's removal and the new one's name
        CHECK(!setloc_save_pointer(w, SETM_USB, true, 0x22u, "", &why) && !w.f.count("/Flash/trx/settings.ptr") && w.f.count("/Flash/trx/settings.new") && setloc_serial() == 1);
        setloc_read_pointer(w, &rm, &rin, &rser, rf, rp, &rpm, &bad);
        CHECK(!bad && rm == SETM_USB && rser == 0x22u);                          // the whole settings.new is the pointer when the file is gone: nothing is lost
        w.rename_fails = false;
        w.f.erase("/Flash/trx/settings.new");
        w.f["/Flash/trx/settings.ptr"] = old;
        CHECK(setloc_save_pointer(w, SETM_USB, true, 0x22u, "", &why) && !w.f.count("/Flash/trx/settings.new") && setloc_serial() == 0x22u && setloc_mc_medium() == SETM_USB);
        setloc_read_pointer(w, &rm, &rin, &rser, rf, rp, &rpm, &bad);
        CHECK(!bad && rm == SETM_USB && rser == 0x22u);
        // an old settings.new that is cut is not a pointer: ignored while the file is there, and bad when it is the only one
        MemIo c; c.f["/Flash/trx/settings.new"] = full.substr(0, 20);
        setloc_read_pointer(c, &rm, &rin, &rser, rf, rp, &rpm, &bad);
        CHECK(bad && rm == SETM_FLASH);
        c.f["/Flash/trx/settings.ptr"] = full;
        setloc_read_pointer(c, &rm, &rin, &rser, rf, rp, &rpm, &bad);
        CHECK(!bad && rm == SETM_USB);
        // the answer to "two media": the text is made without a change in memory, the state changes only when the write landed
        setloc_set_pointer(SETM_USB, true, 0x99);
        setloc_global().state = SETS_AMBIGUOUS; setloc_global().namb = 2;
        snprintf(setloc_global().amb_name[0], SETLOC_VOL_MAX, "USB0"); snprintf(setloc_global().amb_name[1], SETLOC_VOL_MAX, "USB1");
        setloc_global().amb_mib[0] = 100; setloc_global().amb_mib[1] = 200;
        char pt[200];
        CHECK(setloc_pick(1, pt, sizeof(pt)) && strstr(pt, "pick=USB1:C8") && !setloc_global().pick[0] && !setloc_global().picked);
        setloc_pick_commit(1);
        CHECK(!strcmp(setloc_global().pick, "USB1") && setloc_global().pick_mib == 200 && setloc_global().picked);
        setloc_set_pointer(SETM_FLASH, false, 0);
    }
    // ---- T404 D6, S8: the editor's line says where menu.cfg is; was_there tells a stick that was missing at the start from one that dropped out and came back ----
    {
        char t[160];
        setloc_set_pointer(SETM_FLASH, false, 0);
        setloc_menu_where(t, sizeof(t));
        CHECK_STR(t, "Menu: on the flash disk");
        setloc_set_pointer(SETM_USB, false, 0x99);                                  // only the MultiCore folder on the stick: menu.cfg stays in the flash
        setloc_menu_where(t, sizeof(t));
        CHECK_STR(t, "Menu: on the flash disk");
        setloc_set_pointer(SETM_USB, true, 0x99, "/MultiCore");
        MemIo u;
        u.have = { "/Flash" };
        CHECK(setloc_find_medium(u, true) == SETS_MISSING && !setloc_global().was_there);
        setloc_menu_where(t, sizeof(t));
        CHECK_STR(t, "Menu: in the MultiCore folder, USB stick missing");
        u.drives["USB1"] = 0x99; u.have.insert("/USB1");
        CHECK(!setloc_global().was_there && setloc_poll(u) && setloc_global().was_there);
        setloc_menu_where(t, sizeof(t));
        CHECK_STR(t, "Menu: in the MultiCore folder /USB1/MultiCore");
        setloc_set_state(SETS_MISSING);                                             // dropped out ...
        CHECK(setloc_global().was_there && setloc_poll(u) && setloc_global().was_there);      // ... and back: not one that was missing at the start
        setloc_set_pointer(SETM_SD, true, 5, "/MultiCore");
        CHECK(!setloc_global().was_there);
    }
    setloc_set_pointer(SETM_FLASH, false, 0);
    DONE("setloc");
}
