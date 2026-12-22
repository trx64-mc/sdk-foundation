// T332 D3: which drive drive A is. The setting "Drive model" is Auto, 1541, 1571 or 1581; Auto is the machine's drive (set_home) until a disk needs another.
// The library alone (CbmDrive) against the model of the drive hardware (drive_model.h) on the gateware with all three drives.
#include "check.h"
#include "fakes.h"
#include "drive_model.h"
#include "d1541_drive.h"
#include <vector>

typedef std::vector<uint8_t> Bytes;

struct DrvIo : FakeIo {
    DriveModel dm;
    bool drv_present() { return dm.present; }
    uint8_t drv_rd(uint32_t off) { return dm.rd(off); }
    void drv_wr(uint32_t off, uint8_t v) { dm.wr(off, v); }
    void ddr_abs_write(uint32_t addr, const void *p, uint32_t n) { dm.abs_write(addr, p, n); }
    void ddr_abs_read(uint32_t addr, void *p, uint32_t n) { dm.abs_read(addr, p, n); }
    uint8_t *drv_buffer(uint32_t bytes, uint32_t *phys) { return dm.buffer(bytes, phys); }
};

struct Rig {
    DrvIo io;
    FakeFs fs;
    CbmDrive d;
    char msg[256];
    Bytes rom[3];
    Rig() : d(&io, &fs)
    {
        io.dm.multi = io.dm.has1571 = true;
        for (int t = 0; t < 3; t++) rom[t] = Bytes(32768, (uint8_t)(0x41 + t));
        fs.put("/usb0/a.d64", Bytes(174848, 0));
        fs.put("/usb0/a.d71", Bytes(349696, 0));
        fs.put("/usb0/a.d81", Bytes(819200, 0));
        msg[0] = 0;
    }
    int put(int t) { msg[0] = 0; return d.put_rom(t, rom[t].data(), 32768, msg, sizeof(msg)); }
    void roms() { put(DT_1541); put(DT_1571); put(DT_1581); }
    int model(int m) { msg[0] = 0; return d.set_model(m, msg, sizeof(msg)); }
    int home(int t) { msg[0] = 0; return d.set_home(t, msg, sizeof(msg)); }
    int mount(const char *p, int mode = MM_RW) { msg[0] = 0; return d.mount(p, mode, msg, sizeof(msg)); }
    int eject() { msg[0] = 0; return d.eject(msg, sizeof(msg)); }
    // the drive's type, the register the gateware selects it with, the ROM the drive's CPU reads and its power agree
    bool is(int t) { return d.type() == t && io.dm.type_latched == t && io.dm.rom() == rom[t] && d.powered() && io.dm.reg[0] == 1; }
};

int main()
{
    // Auto on a machine with the 1541: every ROM is there, the 1541 runs; a disk moves it, the eject gives it back
    {
        Rig r;
        r.roms();
        CHECK(r.is(DT_1541));
        CHECK_EQ(r.mount("/usb0/a.d64"), 0);
        CHECK(r.is(DT_1541));
        CHECK_EQ(r.mount("/usb0/a.d71"), 0);
        CHECK(r.is(DT_1571));
        CHECK_EQ(r.mount("/usb0/a.d81"), 0);
        CHECK(r.is(DT_1581));
        CHECK_EQ(r.mount("/usb0/a.d64"), 0);
        CHECK(r.is(DT_1541));
        CHECK_EQ(r.mount("/usb0/a.d81"), 0);
        CHECK_EQ(r.eject(), 0);
        CHECK(r.is(DT_1541));
    }
    // Auto on the C128 in 128 mode: the 1571, in either order of the ROMs; in C64 mode the 1541 (the core says so at the reset)
    for (int order = 0; order < 2; order++) {
        Rig r;
        r.home(DT_1571);
        r.put(order ? DT_1571 : DT_1541);
        r.put(order ? DT_1541 : DT_1571);
        CHECK(r.is(DT_1571));
        CHECK_EQ(r.mount("/usb0/a.d64"), 0);
        CHECK(r.is(DT_1571));
        CHECK_EQ(r.home(DT_1541), 0);
        CHECK(r.is(DT_1541));
        CHECK_EQ(r.home(DT_1571), 0);
        CHECK(r.is(DT_1571));
    }
    // the ROM of the machine's drive is missing: the other one-sided drive runs
    {
        Rig r;
        r.home(DT_1571);
        r.put(DT_1541);
        CHECK(r.is(DT_1541));
        Rig q;
        q.put(DT_1571);
        CHECK(q.is(DT_1571));
        q.put(DT_1541);
        CHECK(q.is(DT_1541));
    }
    // a fixed model stays, whatever disk comes; a disk it cannot read is refused with the model to choose, and the disk that is in stays
    {
        Rig r;
        r.roms();
        CHECK_EQ(r.model(DM_1571), 0);
        CHECK(r.is(DT_1571));
        CHECK_EQ(r.mount("/usb0/a.d64"), 0);
        CHECK(r.is(DT_1571));
        CHECK_EQ(r.mount("/usb0/a.d81"), 1);
        CHECK_STR(r.msg, "A .d81 needs the 1581: set Drive model to Auto or 1581.");
        CHECK(r.is(DT_1571));
        CHECK_STR(r.d.image_name(), "a.d64");
        CHECK_EQ(r.model(DM_1541), 0);
        CHECK(r.is(DT_1541));
        CHECK_EQ(r.mount("/usb0/a.d71"), 1);
        CHECK_STR(r.msg, "A .d71 needs the 1571: set Drive model to Auto or 1571.");
        CHECK_EQ(r.eject(), 0);
        CHECK_EQ(r.model(DM_1581), 0);
        CHECK(r.is(DT_1581));
        CHECK_EQ(r.mount("/usb0/a.d64"), 1);
        CHECK_STR(r.msg, "A .d64 needs the 1541 or the 1571: set Drive model to Auto, 1541 or 1571.");
        CHECK_EQ(r.mount("/usb0/a.d81"), 0);
        CHECK_EQ(r.eject(), 0);
        CHECK(r.is(DT_1581));
        CHECK_EQ(r.model(DM_AUTO), 0);
        CHECK(r.is(DT_1541));
    }
    // S5: a model without its ROM is told with VICE's name and the drive stays what it is; the ROM put later makes it the chosen one
    {
        Rig r;
        r.put(DT_1541);
        CHECK_EQ(r.model(DM_1581), 1);
        CHECK(strstr(r.msg, "No ROM for the 1581") != 0 && strstr(r.msg, "dos1581-318045-02.bin") != 0);
        CHECK(r.is(DT_1541));
        CHECK_EQ(r.put(DT_1581), 0);
        CHECK(r.is(DT_1581));
    }
    // the setting comes before any ROM at a start: the chosen model runs once its ROM is in
    {
        Rig r;
        r.model(DM_1571);
        r.roms();
        CHECK(r.is(DT_1571));
    }
    // a disk that needs its drive keeps it when another model is chosen; the choice comes with the eject
    {
        Rig r;
        r.roms();
        CHECK_EQ(r.mount("/usb0/a.d81"), 0);
        CHECK_EQ(r.model(DM_1541), 1);
        CHECK_STR(r.msg, "Drive A stays the 1581 until its disk is ejected.");
        CHECK(r.is(DT_1581));
        CHECK_EQ(r.eject(), 0);
        CHECK(r.is(DT_1541));
        CHECK_EQ(r.model(DM_AUTO), 0);
        CHECK_EQ(r.mount("/usb0/a.d71", MM_UNLINKED), 0);
        CHECK_EQ(r.home(DT_1541), 0);
        CHECK(r.is(DT_1571));
    }
    // the head writes: the change waits for it, the track goes into the file whole, then the poll changes the drive
    {
        Rig r;
        r.home(DT_1571);
        r.roms();
        CHECK_EQ(r.mount("/usb0/a.d64"), 0);
        r.io.dm.dirty[17] = r.io.dm.any_dirty = true;
        r.io.dm.reg[DR_TRACK] = 17 * 2;
        r.io.dm.reg[DR_STATUS] = DR_STAT_WRITEBUSY;
        CHECK_EQ(r.home(DT_1541), 1);
        CHECK_STR(r.msg, "Drive A becomes the 1541 when it has written its disk.");
        r.d.poll();
        CHECK(r.is(DT_1571));
        r.io.dm.reg[DR_STATUS] = 0;
        r.d.poll();
        r.d.poll();
        CHECK(!r.io.dm.dirty[17]);
        CHECK(r.is(DT_1541));
    }
    // only the 1581's ROM: the drive is off until a .d81 comes, then it runs
    {
        Rig r;
        r.put(DT_1581);
        CHECK(!r.d.powered());
        CHECK_EQ(r.mount("/usb0/a.d81"), 0);
        CHECK(r.is(DT_1581));
    }
    // a gateware with the 1541 alone: the models it has not are refused and Auto stays
    {
        Rig r;
        r.io.dm.multi = r.io.dm.has1571 = false;
        r.put(DT_1541);
        CHECK_EQ(r.model(DM_1571), 1);
        CHECK_STR(r.msg, "This gateware has no 1571.");
        CHECK_EQ(r.d.model(), DM_AUTO);
        CHECK_EQ(r.d.type(), DT_1541);
        CHECK_EQ(r.mount("/usb0/a.d64"), 0);
    }
    DONE("d1541_model");
}
