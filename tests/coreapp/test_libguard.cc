// T104.1 5.5, Alex's decision of 2026-10-18 (the rescue from a crashing library): holding the Commodore key while a core starts loads no
// library, and a boot-attempt mark - set before the libraries load, cleared once the core has started - makes the start after one that
// never finished skip them. T358 D10: the mark is a file of its own, lib_attempt, in the core's folder on the medium the core came from (or in the flash for a
// core whose .cor lies there, the exception of fsif.h); boot.cfg is not written. The file system is the board's flash guard over a map: a write the CoreFs
// would refuse is refused here too, so the paths the guard uses are the allowed ones.
#include <string>
#include <fstream>
#include <sstream>
#include "check.h"
#include "fakes.h"
#include "libguard.h"
#include "bootcfg.h"
#include "board.h"

struct FlashFs : FakeFs {
    int refused_writes = 0;
    bool need_dir = false;                               // a real medium: a file needs its folder (FakeFs makes one up)
    FlashFs() { put_text("/flash/volume.mark", ""); put_text("/usb1/volume.mark", ""); }    // the media are mounted: their roots list
    bool save(const char *path, const void *buf, uint32_t len)
    {
        if (fs_write_refused(path)) { refused_writes++; return false; }
        if (need_dir) {
            std::string d = path;
            d.resize(d.rfind('/'));
            if (!is_dir(d.c_str())) return false;
        }
        return FakeFs::save(path, buf, len);
    }
    bool mkdir(const char *path)
    {
        if (fs_write_refused(path)) { refused_writes++; return false; }
        return FakeFs::mkdir(path);
    }
};

static const char *MONO = "/flash/trx64u/lib_attempt", *FLASHCORE = "/Flash/cores/x/lib_attempt", *USB = "/usb1/Games/lib_attempt";

static bool marked(FlashFs &fs, const char *path) { return fs.has(path); }

int main()
{
    CHECK(fs_flash_set_exceptions("/flash/trx64u/boot.cfg", 0));          // what board_set_core registers for the core "trx64u"
    // ---- no folder (a .cor with none, the standalone profile with no valid core id): the counter lives in memory and nothing is written
    {
        FlashFs fs;
        LibGuard g(&fs, "");
        LibGuardPlan p;
        g.begin(false, &p);
        CHECK_EQ(p.skip, LIBSKIP_NONE); CHECK_STR(p.why, "");
        g.arm(&p);
        CHECK(p.armed); CHECK(g.finished()); CHECK_EQ(fs.writes, 0);
        LibGuard g2(&fs, "");
        g2.begin(true, &p);
        CHECK_EQ(p.skip, LIBSKIP_KEY); CHECK_EQ(fs.writes, 0);
    }
    for (const char *path : { MONO, FLASHCORE, USB }) {
        const char *boot = "# TRX64 boot menu\ndirect=1\ndefault=-1\nvideo=1,4\n";
        // ---- an undisturbed start: the mark is made before the libraries and removed after the start; two mutations, boot.cfg is not touched
        {
            FlashFs fs;
            fs.put_text("/Flash/boot.cfg", boot);
            LibGuard g(&fs, path);
            LibGuardPlan p;
            g.begin(false, &p);
            CHECK_EQ(p.skip, LIBSKIP_NONE); CHECK(!p.armed); CHECK_STR(p.why, ""); CHECK_EQ(fs.mutations, 0);
            g.arm(&p);
            CHECK(p.armed && !p.log_only); CHECK(marked(fs, path)); CHECK_EQ(fs.mutations, 1);
            g.arm(&p); CHECK_EQ(fs.mutations, 1);                                         // once
            CHECK(g.finished());
            CHECK(!marked(fs, path)); CHECK_EQ(fs.mutations, 2);
            CHECK(g.finished()); CHECK_EQ(fs.mutations, 2);                               // nothing to clear
            CHECK_EQ(fs.refused_writes, 0);
            CHECK(fs.text("/Flash/boot.cfg") == boot);                                    // byte for byte: a core does not write boot.cfg
        }
        // ---- a start that never finishes (the crash): the next start skips the libraries and says why, the one after loads again
        {
            FlashFs fs;
            { LibGuard g(&fs, path); LibGuardPlan p; g.begin(false, &p); CHECK_EQ(p.skip, LIBSKIP_NONE); g.arm(&p); }       // ... and the machine hangs here
            CHECK(marked(fs, path)); int w = fs.mutations;
            LibGuard g2(&fs, path);
            LibGuardPlan p2;
            g2.begin(false, &p2);
            CHECK_EQ(p2.skip, LIBSKIP_COUNTER); CHECK_EQ(fs.mutations, w); CHECK(!p2.log_only);
            CHECK(strstr(p2.why, "not loaded") && strstr(p2.why, "did not finish"));
            CHECK(g2.finished());
            CHECK(!marked(fs, path)); CHECK_EQ(fs.mutations, w + 1);
            LibGuard g3(&fs, path);
            LibGuardPlan p3;
            g3.begin(false, &p3);
            CHECK_EQ(p3.skip, LIBSKIP_NONE);                                              // the libraries get another try
            g3.arm(&p3);
            CHECK(g3.finished());
        }
        // ---- the Commodore key: skipped, said so, no write when there was no mark; with a mark left from a crash the start clears it
        {
            FlashFs fs;
            LibGuard g(&fs, path);
            LibGuardPlan p;
            g.begin(true, &p);
            CHECK_EQ(p.skip, LIBSKIP_KEY); CHECK_EQ(fs.mutations, 0);
            CHECK(strstr(p.why, "Commodore key") && strstr(p.why, "not loaded"));
            CHECK(g.finished()); CHECK_EQ(fs.mutations, 0);
            FlashFs fs2;
            fs2.put_text(path, "1\n");
            LibGuard g2(&fs2, path);
            g2.begin(true, &p);
            CHECK_EQ(p.skip, LIBSKIP_KEY); CHECK_EQ(fs2.mutations, 0);
            CHECK(g2.finished()); CHECK(!marked(fs2, path)); CHECK_EQ(fs2.mutations, 1);
        }
        // ---- the power goes between the two writes: the mark was made, the removal never happened (any content, an empty file too): the next start skips, the one after loads
        for (const char *content : { "1\n", "" }) {
            FlashFs fs;
            { LibGuard g(&fs, path); LibGuardPlan p; g.begin(false, &p); g.arm(&p); }
            fs.put_text(path, content);                                                   // a torn write
            LibGuard g2(&fs, path);
            LibGuardPlan p2;
            g2.begin(false, &p2);
            CHECK_EQ(p2.skip, LIBSKIP_COUNTER);
            CHECK(g2.finished()); CHECK(!marked(fs, path));
            LibGuard g3(&fs, path);
            LibGuardPlan p3;
            g3.begin(false, &p3);
            CHECK_EQ(p3.skip, LIBSKIP_NONE);
        }
        // ---- the power goes, or the medium fails, at the removal: finished() says it, the mark stays, the next start skips
        {
            FlashFs fs;
            LibGuard g(&fs, path);
            LibGuardPlan p;
            g.begin(false, &p);
            g.arm(&p);
            fs.mut_budget = 0;
            CHECK(!g.finished());
            CHECK(marked(fs, path));
            fs.mut_budget = -1;
            LibGuard g2(&fs, path);
            g2.begin(false, &p);
            CHECK_EQ(p.skip, LIBSKIP_COUNTER);
        }
        // ---- the power goes before the mark is written: nothing is there, the next start loads (the libraries had not begun)
        {
            FlashFs fs;
            fs.mut_budget = 0;
            LibGuard g(&fs, path);
            LibGuardPlan p;
            g.begin(false, &p);
            g.arm(&p);
            CHECK(!p.armed && p.log_only && strstr(p.why, "could not write")); CHECK(!marked(fs, path));
            CHECK(g.finished());
            fs.mut_budget = -1;
            LibGuard g2(&fs, path);
            g2.begin(false, &p);
            CHECK_EQ(p.skip, LIBSKIP_NONE);
        }
        // ---- a medium that does not take the write (write protected): the counter stays in memory, said in the log only, the start goes on
        {
            FlashFs fs;
            fs.read_only = true;
            LibGuard g(&fs, path);
            LibGuardPlan p;
            g.begin(false, &p);
            g.arm(&p);
            CHECK_EQ(p.skip, LIBSKIP_NONE); CHECK(!p.armed && p.log_only); CHECK(strstr(p.why, "could not write") && strstr(p.why, "memory"));
            CHECK(g.finished());
        }
        // ---- a start that finds no library: begin() and finished() alone write nothing
        {
            FlashFs fs;
            LibGuard g(&fs, path);
            LibGuardPlan p;
            g.begin(false, &p);
            CHECK(g.finished()); CHECK_EQ(fs.mutations, 0);
        }
        // ---- the medium is not mounted yet, so stat() fails and its root does not list: the mark is unknown, not absent; nothing is written
        {
            FakeFs bare;
            LibGuard g(&bare, path);
            LibGuardPlan p;
            g.begin(false, &p);
            g.arm(&p);
            CHECK(!p.armed && p.log_only); CHECK(strstr(p.why, "could not read")); CHECK_EQ(bare.writes, 0);
            CHECK(g.finished()); CHECK_EQ(bare.writes, 0);
        }
        // ---- the mark is listed in its folder but stat() fails (a transient FR_ error): not absent, nothing is written over it
        {
            struct StatFails : FlashFs { bool stat(const char *, uint64_t *, bool *) { return false; } } fs;
            fs.put_text(path, "1\n");
            LibGuard g(&fs, path);
            LibGuardPlan p;
            g.begin(false, &p);
            g.arm(&p);
            CHECK(!p.armed && p.log_only); CHECK_EQ(fs.writes, 0);
        }
    }
    // ---- the folder is gone (the core's folder was deleted, the medium is there): it is made once, the mark goes in it; where a folder cannot be made (flash, read only) the mark stays in memory
    {
        FlashFs fs;
        fs.need_dir = true;
        fs.dirs.insert("/usb1");
        LibGuard g(&fs, USB);
        LibGuardPlan p;
        g.begin(false, &p);
        g.arm(&p);
        CHECK(p.armed && marked(fs, USB) && fs.is_dir("/usb1/Games"));
        CHECK(g.finished() && !marked(fs, USB));
        FlashFs fl;
        fl.need_dir = true;
        LibGuard g2(&fl, FLASHCORE);
        g2.begin(false, &p);
        g2.arm(&p);
        CHECK(!p.armed && p.log_only && strstr(p.why, "could not write") && !marked(fl, FLASHCORE));
        CHECK(g2.finished());
    }
    // ---- the medium goes while the libraries load (the stick is pulled): finished() cannot clear the mark and says so; the card that comes back still has it, a card changed does not
    {
        FlashFs a, b;
        LibGuard g(&a, USB);
        LibGuardPlan p;
        g.begin(false, &p);
        g.arm(&p);
        a.gone = true;
        CHECK(!g.finished());
        a.gone = false;
        CHECK(marked(a, USB));
        LibGuard ga(&a, USB);                                  // the same card again: the previous start did not finish
        ga.begin(false, &p);
        CHECK_EQ(p.skip, LIBSKIP_COUNTER);
        LibGuard gb(&b, USB);                                  // another card: its own folder holds no mark, the libraries load
        gb.begin(false, &p);
        CHECK_EQ(p.skip, LIBSKIP_NONE); CHECK(!marked(b, USB));
    }
    // ---- an old boot.cfg with lib_attempt=1 (an older core application wrote it): the guard does not read it, boot.cfg is not touched
    {
        FlashFs fs;
        fs.put_text("/Flash/boot.cfg", "direct=1\nlib_attempt=1\n");
        LibGuard g(&fs, USB);
        LibGuardPlan p;
        g.begin(false, &p);
        CHECK_EQ(p.skip, LIBSKIP_NONE);
        g.arm(&p); CHECK(g.finished());
        CHECK(fs.text("/Flash/boot.cfg") == "direct=1\nlib_attempt=1\n");
    }
    // ---- the paths: the flash guard lets exactly the mark through, and nothing next to it
    {
        FlashFs fs;
        LibGuard g(&fs, "/flash/trx64u/lib_attempt.bak");
        LibGuardPlan p;
        g.begin(false, &p);
        g.arm(&p);
        CHECK(!p.armed); CHECK(fs.refused_writes >= 1);
        LibGuard g2(&fs, "/Flash/boot.cfg");
        g2.begin(false, &p);
        g2.arm(&p);
        CHECK(!p.armed); CHECK(!fs.has("/Flash/boot.cfg"));
    }
    // ---- the board's start (run.cc BoardUi, Kawari report 2026-11-30): the user's way back from the ROM dialog clears the counter before it leaves
    // (it stayed at 1 and every later start skipped the libraries), and a start message of a skipped start names the skip
    {
        std::ifstream f(std::string(COREAPP_DIR) + "/src/run.cc");
        CHECK(f.good());
        std::stringstream ss;
        ss << f.rdbuf();
        std::string src = ss.str();
        size_t ui = src.find("class BoardUi : public BootUi");
        size_t end = src.find("};", ui);
        size_t left = src.find("lib_board_left();", ui), back = src.find("return hw_return_to_host(msg, n);", ui);
        CHECK(ui != std::string::npos && left < back && back < end);
        size_t skip = src.find("lib_board_skipped()", ui), shown = src.find("ui_message(title, text, bad);", ui);
        CHECK(skip < shown && shown < end);
    }
    DONE("test_libguard");
}
