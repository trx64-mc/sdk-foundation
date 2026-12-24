// T358 D13: the updater marks the update occasion ([Setup] Wizard=update in host.cfg) where the settings pointer says host.cfg lies (coreapp/src/setloc_mark.h, the code update_trx.cc runs).
// Scenarios: no pointer, settings on the SD card, on a stick (found by its serial number in another port), in the old and the new layout, the medium missing (nothing written anywhere),
// two media with one serial, a pointer that keeps the settings in the flash while the card is gone, no host.cfg, a host.cfg too large for the buffer, a write that does not land.
#include "check.h"
#include "setloc_mark.h"
#include <map>
#include <set>
#include <string>

// T358 review F5: the pointer ends with its check line; a fixture that wants a pointer that checks out seals its text like the writer does
static std::string sealed(const std::string &body)
{
    char t[1024];
    const int n = setloc_pointer_seal(body.data(), (int)body.size(), t, (int)sizeof(t));
    return std::string(t, (size_t)n);
}

struct MemIo : SetIo {
    std::map<std::string, std::string> f;
    std::set<std::string> roots;                         // the roots that answer
    std::map<std::string, uint32_t> drives;
    int writes = 0;
    bool lossy = false;
    int read(const char *path, char *buf, int max) override
    {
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
        std::string d((const char *)buf, (size_t)len);
        if (lossy && len > 0) d[0] ^= 1;
        f[std::string(dir) + "/" + name] = d;
        return true;
    }
    bool exists(const char *p) override { return roots.count(p) || f.count(p); }
    bool remove(const char *p) override { return f.erase(p) > 0; }
    bool drive_ready(const char *d, uint32_t *s) override { auto i = drives.find(d); if (i == drives.end()) return false; *s = i->second; return true; }
};

static const char *NONE = "[Setup]\nWizard=none\n\n[Network]\nDHCP=on\n";
static const char *DONE = "[Setup]\nWizard=update\n\n[Network]\nDHCP=on\n";

static void reset(void)
{
    setloc_global() = SetLocState{ SETM_FLASH, false, 0, SETS_UNKNOWN, "", "", false };
}

// what the updater does: the pointer, the wait for its medium, the marking
static SetMarkResult updater(MemIo &io)
{
    static char buf[8192];
    reset();
    setloc_start(io);
    return setloc_mark_wizard_update(io, buf, sizeof(buf));
}

int main()
{
    // no pointer: the flash's host.cfg, as before T358; the other lines stay
    {
        MemIo io;
        io.roots.insert("/Flash");
        io.f["/Flash/trx/host.cfg"] = NONE;
        CHECK(updater(io) == SETMARK_DONE);
        CHECK(io.f["/Flash/trx/host.cfg"] == DONE);
        CHECK_EQ(io.writes, 1);
    }
    // no pointer and no host.cfg: nothing is made (the host's first start plays the new installation's flow)
    {
        MemIo io;
        io.roots.insert("/Flash");
        CHECK(updater(io) == SETMARK_NO_FILE);
        CHECK_EQ(io.writes, 0);
    }
    // settings on the SD card, found by its serial number: the card's host.cfg is marked, the flash's own copy is not touched
    {
        MemIo io;
        io.roots.insert("/Flash"); io.roots.insert("/SD");
        io.drives["SD"] = 0x00C0FFEEu;
        io.f["/Flash/trx/settings.ptr"] = sealed("multicore=sd\nsettings=multicore\nserial=00C0FFEE\n");
        io.f["/Flash/trx/host.cfg"] = NONE;
        io.f["/SD/trx/host.cfg"] = NONE;
        CHECK(updater(io) == SETMARK_DONE);
        CHECK(io.f["/SD/trx/host.cfg"] == DONE);
        CHECK(io.f["/Flash/trx/host.cfg"] == NONE);
        CHECK_EQ(io.writes, 1);
    }
    // the new layout: the pointer's folder
    {
        MemIo io;
        io.roots.insert("/Flash"); io.roots.insert("/SD");
        io.drives["SD"] = 0x00C0FFEEu;
        io.f["/Flash/trx/settings.ptr"] = sealed("multicore=sd\nsettings=multicore\nserial=00C0FFEE\nfolder=/MultiCore\n");
        io.f["/SD/MultiCore/trx/host.cfg"] = NONE;
        io.f["/SD/trx/host.cfg"] = NONE;                 // the old layout's copy is not the one
        CHECK(updater(io) == SETMARK_DONE);
        CHECK(io.f["/SD/MultiCore/trx/host.cfg"] == DONE);
        CHECK(io.f["/SD/trx/host.cfg"] == NONE);
    }
    // settings on a stick that sits in another port than when the pointer was written: the serial decides
    {
        MemIo io;
        io.roots.insert("/Flash"); io.roots.insert("/USB2");
        io.drives["USB2"] = 0xCAFE0001u;
        io.drives["USB0"] = 0x11111111u;                 // another stick, not ours (no root answers: not a volume)
        io.f["/Flash/trx/settings.ptr"] = sealed("multicore=usb\nsettings=multicore\nserial=CAFE0001\n");
        io.f["/USB2/trx/host.cfg"] = NONE;
        CHECK(updater(io) == SETMARK_DONE);
        CHECK(io.f["/USB2/trx/host.cfg"] == DONE);
        CHECK_EQ(io.writes, 1);
    }
    // the medium is missing (the card is out, or the stick never came): nothing is written, not to the flash either; the flash's old host.cfg is not made the second truth
    for (const char *ptr : { "multicore=sd\nsettings=multicore\nserial=00C0FFEE\n", "multicore=usb\nsettings=multicore\nserial=CAFE0001\n" }) {
        MemIo io;
        io.roots.insert("/Flash");
        io.f["/Flash/trx/settings.ptr"] = sealed(ptr);
        io.f["/Flash/trx/host.cfg"] = NONE;
        CHECK(updater(io) == SETMARK_NO_MEDIUM);
        CHECK(setloc_state() == SETS_MISSING);
        CHECK_EQ(io.writes, 0);
        CHECK(io.f["/Flash/trx/host.cfg"] == NONE);
        MemIo bare;                                      // no host.cfg anywhere: the same answer, still nothing
        bare.roots.insert("/Flash");
        bare.f["/Flash/trx/settings.ptr"] = sealed(ptr);
        CHECK(updater(bare) == SETMARK_NO_MEDIUM);
        CHECK_EQ(bare.writes, 0);
    }
    // a card of another serial in the drive: not the medium
    {
        MemIo io;
        io.roots.insert("/Flash"); io.roots.insert("/SD");
        io.drives["SD"] = 0x12345678u;
        io.f["/Flash/trx/settings.ptr"] = sealed("multicore=sd\nsettings=multicore\nserial=00C0FFEE\n");
        io.f["/SD/trx/host.cfg"] = NONE;
        CHECK(updater(io) == SETMARK_NO_MEDIUM);
        CHECK_EQ(io.writes, 0);
        CHECK(io.f["/SD/trx/host.cfg"] == NONE);
    }
    // two media with the pointer's serial: ambiguous, nothing is written
    {
        MemIo io;
        io.roots.insert("/Flash"); io.roots.insert("/USB0"); io.roots.insert("/USB1");
        io.drives["USB0"] = 0xABCDu; io.drives["USB1"] = 0xABCDu;
        io.f["/Flash/trx/settings.ptr"] = sealed("multicore=usb\nsettings=multicore\nserial=0000ABCD\n");
        io.f["/USB0/trx/host.cfg"] = NONE; io.f["/USB1/trx/host.cfg"] = NONE;
        CHECK(updater(io) == SETMARK_NO_MEDIUM);
        CHECK(setloc_state() == SETS_AMBIGUOUS);
        CHECK_EQ(io.writes, 0);
    }
    // the pointer names the card for the cores only: the settings stay in the flash, and are marked there with the card gone
    {
        MemIo io;
        io.roots.insert("/Flash");
        io.f["/Flash/trx/settings.ptr"] = sealed("multicore=sd\nsettings=flash\nserial=00C0FFEE\n");
        io.f["/Flash/trx/host.cfg"] = NONE;
        CHECK(updater(io) == SETMARK_DONE);
        CHECK(io.f["/Flash/trx/host.cfg"] == DONE);
    }
    // the settings are on the card but it has no host.cfg: nothing is made there
    {
        MemIo io;
        io.roots.insert("/Flash"); io.roots.insert("/SD");
        io.drives["SD"] = 0x00C0FFEEu;
        io.f["/Flash/trx/settings.ptr"] = sealed("multicore=sd\nsettings=multicore\nserial=00C0FFEE\n");
        io.f["/Flash/trx/host.cfg"] = NONE;
        CHECK(updater(io) == SETMARK_NO_FILE);
        CHECK_EQ(io.writes, 0);
        CHECK(io.f["/Flash/trx/host.cfg"] == NONE);
    }
    // a host.cfg that fills the buffer is not cut and marked; a write that does not land is told
    {
        MemIo io;
        io.roots.insert("/Flash");
        io.f["/Flash/trx/host.cfg"] = std::string(8192, 'x');
        CHECK(updater(io) == SETMARK_READ_FAIL);
        CHECK_EQ(io.writes, 0);
        MemIo bad;
        bad.roots.insert("/Flash");
        bad.f["/Flash/trx/host.cfg"] = NONE;
        bad.lossy = true;
        CHECK(updater(bad) == SETMARK_WRITE_FAIL);
    }
    // the marked file starts the update tour: the line is read by the host's own store, so the text is the one cfgfile_set writes into an existing section
    {
        MemIo io;
        io.roots.insert("/Flash");
        io.f["/Flash/trx/host.cfg"] = "[Network]\nDHCP=on\n";                  // no [Setup] section yet: it is added
        CHECK(updater(io) == SETMARK_DONE);
        CHECK(io.f["/Flash/trx/host.cfg"].find("[Setup]\nWizard=update\n") != std::string::npos && io.f["/Flash/trx/host.cfg"].find("DHCP=on") != std::string::npos);
    }
    DONE("test_setloc_mark");
}
