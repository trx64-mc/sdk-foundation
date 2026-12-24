// T358 review F3: the list of volumes (coreapp/src/volist.h) over a fake source. Made once per medium and kept until the medium changes, no buffer shared between two tasks asking at once, and a medium the file manager
// mounts never vanishes because the sniffer does not know its boot sector (odd boot sectors: another jump byte, a BPB the sniffer refuses, nothing at all).
#include "check.h"
#include "volist.h"
#include <thread>
#include <atomic>
#include <mutex>
#include <vector>
#include <chrono>

struct Medium {
    std::vector<uint8_t> sec0;          // sector 0 (the boot sector, or the MBR)
    std::vector<uint8_t> vbr;           // the volume boot record of a partition at sector 63
    uint32_t sectors = 2000000;
    bool read_error = false;
    uint32_t stamp = 1;
    bool mounted = false;
};

static void le32(uint8_t *p, uint32_t v) { for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (8 * i)); }

// a FAT32 boot sector the sniffer accepts, with the given jump byte and serial
static std::vector<uint8_t> fat32(uint8_t jump, uint32_t serial)
{
    std::vector<uint8_t> b(512, 0);
    b[0] = jump; b[1] = 0x58; b[2] = 0x90;
    b[11] = 0x00; b[12] = 0x02;          // 512 bytes per sector
    b[13] = 8;                           // sectors per cluster
    b[14] = 32;                          // reserved
    b[16] = 2;                           // FATs
    le32(&b[32], 1000000);               // total sectors
    le32(&b[36], 1000);                  // FAT size
    b[66] = 0x29;
    le32(&b[67], serial);
    memcpy(&b[71], "NO NAME    ", 11);
    memcpy(&b[82], "FAT32   ", 8);
    b[510] = 0x55; b[511] = 0xAA;
    return b;
}

struct FakeSrc : VolSource {
    Medium *m[SETLOC_DRIVE_COUNT] = { 0, 0, 0, 0, 0 };
    bool cacheable = true;
    std::mutex mu;
    int locks = 0, unlocks = 0;
    std::atomic<int> inside{0};
    std::atomic<int> overlap{0};
    int delay_us = 0;
    int drives() override { return SETLOC_DRIVE_COUNT; }
    const char *name(int i) override { return setloc_drive_name(i); }
    static bool rd(void *ctx, uint32_t lba, uint8_t *buf)
    {
        Medium *x = (Medium *)ctx;
        if (x->read_error) return false;
        memset(buf, 0, 512);
        const std::vector<uint8_t> &src = lba == 0 ? x->sec0 : lba == 63 ? x->vbr : std::vector<uint8_t>();
        if (!src.empty()) memcpy(buf, src.data(), 512);
        return true;
    }
    bool drive(int i, VolDrive *d) override
    {
        if (!m[i]) return false;
        d->ready = true; d->cacheable = cacheable; d->stamp = m[i]->stamp; d->mounted = m[i]->mounted;
        return true;
    }
    int geoms = 0;                       // the round trips to the medium
    bool geometry(int i, VolDrive *d) override
    {
        geoms++;
        d->sector_size = 512; d->sectors = m[i]->sectors; d->rd = rd; d->ctx = m[i];
        return true;
    }
    void lock() override { mu.lock(); locks++; if (inside.fetch_add(1)) overlap++; }
    void unlock() override { inside.fetch_sub(1); unlocks++; mu.unlock(); }
};

static int list(FakeSrc &s, VolList &l, SetVolume *v) { return vollist_get(l, s, v, SETLOC_VOLS_MAX); }

int main()
{
    SetVolume v[SETLOC_VOLS_MAX];
    // a plain medium: the one volume, its serial; the second call reads nothing
    {
        FakeSrc s; VolList l; memset(&l, 0, sizeof(l));
        Medium sd; sd.sec0 = fat32(0xEB, 0xCAFE0001);
        s.m[0] = &sd;
        CHECK_EQ(list(s, l, v), 1);
        CHECK_STR(v[0].name, "SD");
        CHECK_EQ(v[0].serial, 0xCAFE0001u);
        CHECK_EQ(l.sniffs, 1);
        for (int i = 0; i < 20; i++) list(s, l, v);
        CHECK_EQ(l.sniffs, 1);                                  // F3: a listing of a known medium reads no sector...
        CHECK_EQ(s.geoms, 1);                                   // ... and asks it nothing that is a round trip
        CHECK_EQ(s.locks, s.unlocks);
        // the medium is formatted (the file manager's detach and attach count): read again, the new serial
        sd.sec0 = fat32(0xEB, 0x11112222); sd.stamp++;
        CHECK_EQ(list(s, l, v), 1);
        CHECK_EQ(v[0].serial, 0x11112222u);
        CHECK_EQ(l.sniffs, 2);
        // removed: gone from the list, and back with another medium
        s.m[0] = 0;
        CHECK_EQ(list(s, l, v), 0);
        CHECK_EQ(l.sniffs, 2);
        Medium other; other.sec0 = fat32(0xEB, 0x33334444); other.stamp = sd.stamp;     // the same stamp as before: the removal forgot the entry
        s.m[0] = &other;
        CHECK_EQ(list(s, l, v), 1);
        CHECK_EQ(v[0].serial, 0x33334444u);
        // forget: the next call reads again
        const int before = l.sniffs;
        vollist_forget(l);
        list(s, l, v);
        CHECK_EQ(l.sniffs, before + 1);
    }
    // a source that cannot tell a change (the updater): every call reads, still correct
    {
        FakeSrc s; VolList l; memset(&l, 0, sizeof(l)); s.cacheable = false;
        Medium sd; sd.sec0 = fat32(0xEB, 0x0A0B0C0D); s.m[1] = &sd;
        list(s, l, v); list(s, l, v);
        CHECK_EQ(l.sniffs, 2);
        CHECK_STR(v[0].name, "USB0");
    }
    // odd boot sectors
    {
        FakeSrc s; VolList l; memset(&l, 0, sizeof(l));
        Medium a, b, c, d, e;
        a.sec0 = fat32(0xE8, 0x000000A1);            // FatFs accepts jump 0xE8 (ff.c check_fs): the sniffer did not
        b.sec0 = fat32(0xEB, 0x000000B2); b.sec0[11] = 0; b.sec0[12] = 0;         // bytes per sector 0: the sniffer refuses it; the file manager has it mounted
        b.mounted = true;
        c.sec0.assign(512, 0); c.mounted = true;                                  // nothing at all in sector 0, mounted
        d.sec0 = fat32(0xEB, 0x000000D4); d.sec0[510] = 0; d.mounted = true;      // no 0x55AA, mounted
        e.sec0 = fat32(0xEB, 0x000000E5); e.read_error = true; e.mounted = true;  // sector 0 cannot be read by the sniffer, mounted
        s.m[0] = &a; s.m[1] = &b; s.m[2] = &c; s.m[3] = &d; s.m[4] = &e;
        const int n = list(s, l, v);
        CHECK_EQ(n, 5);
        CHECK_STR(v[0].name, "SD");   CHECK_EQ(v[0].serial, 0xA1u);
        CHECK_STR(v[1].name, "USB0"); CHECK_EQ(v[1].serial, 0u);                  // the drive itself is the one volume, serial 0
        CHECK_STR(v[2].name, "USB1"); CHECK_EQ(v[2].serial, 0u);
        CHECK_STR(v[3].name, "USB2"); CHECK_EQ(v[3].serial, 0u);
        CHECK_STR(v[4].name, "USB3"); CHECK_EQ(v[4].serial, 0u);
        CHECK_EQ(v[1].mib, 2000000u * 512 >> 20);
        // the same media that the file manager does NOT mount: not listed (blank, no signature, unreadable, an unknown BPB)
        for (Medium *x : { &b, &c, &d, &e }) x->mounted = false;
        VolList l2; memset(&l2, 0, sizeof(l2));
        CHECK_EQ(list(s, l2, v), 1);
        CHECK_STR(v[0].name, "SD");
        // mounted later (the first browse): the entry is made again, not kept as "none"
        b.mounted = true;
        CHECK_EQ(list(s, l2, v), 2);
        CHECK_STR(v[1].name, "USB0");
    }
    // two partitions: "SD/Part0", "SD/Part1" with their own serials; a partition the sniffer does not know is not listed
    {
        FakeSrc s; VolList l; memset(&l, 0, sizeof(l));
        Medium sd;
        sd.sec0.assign(512, 0);
        sd.sec0[510] = 0x55; sd.sec0[511] = 0xAA;
        uint8_t *e0 = &sd.sec0[446];
        e0[4] = 0x0C; le32(e0 + 8, 63); le32(e0 + 12, 100000);
        uint8_t *e1 = &sd.sec0[446 + 16];
        e1[4] = 0x0C; le32(e1 + 8, 63); le32(e1 + 12, 100000);     // both at 63: one VBR is enough for the test
        sd.vbr = fat32(0xEB, 0x5555AAAA);
        s.m[0] = &sd;
        CHECK_EQ(list(s, l, v), 2);
        CHECK_STR(v[0].name, "SD/Part0");
        CHECK_STR(v[1].name, "SD/Part1");
        CHECK_EQ(v[1].serial, 0x5555AAAAu);
    }
    // two tasks at once, the drives holding different media: every answer is its own medium's (no shared buffer, no shared list)
    {
        FakeSrc s; VolList l; memset(&l, 0, sizeof(l)); s.cacheable = false;
        Medium a, b;
        a.sec0 = fat32(0xEB, 0x0000AAAA); b.sec0 = fat32(0xEB, 0x0000BBBB);
        s.m[0] = &a; s.m[1] = &b;
        std::atomic<int> bad{0};
        std::vector<std::thread> th;
        for (int t = 0; t < 8; t++) {
            th.emplace_back([&]() {
                SetVolume w[SETLOC_VOLS_MAX];
                for (int i = 0; i < 3000; i++) {
                    const int n = vollist_get(l, s, w, SETLOC_VOLS_MAX);
                    if (n != 2 || strcmp(w[0].name, "SD") || w[0].serial != 0xAAAAu || strcmp(w[1].name, "USB0") || w[1].serial != 0xBBBBu) bad++;
                }
            });
        }
        for (auto &x : th) x.join();
        CHECK_EQ(bad.load(), 0);
        CHECK_EQ(s.overlap.load(), 0);                      // one task inside the list at a time
        CHECK_EQ(s.locks, s.unlocks);
    }
    // the sniffer alone, from several tasks with two different media: each gets its own (the static buffer of mediasniff.cc did not allow it)
    {
        Medium a, b;
        a.sec0 = fat32(0xEB, 0x0000A0A0); b.sec0 = fat32(0xEB, 0x0000B0B0);
        std::atomic<int> bad{0};
        std::vector<std::thread> th;
        for (int t = 0; t < 8; t++) {
            th.emplace_back([&, t]() {
                Medium *m = t & 1 ? &b : &a;
                for (int i = 0; i < 20000; i++) {
                    MediaSniff sn;
                    media_sniff(FakeSrc::rd, m, 2000000, 512, &sn);
                    if (sn.type != MT_FAT32 || sn.serial != (t & 1 ? 0xB0B0u : 0xA0A0u)) bad++;
                }
            });
        }
        for (auto &x : th) x.join();
        CHECK_EQ(bad.load(), 0);
    }
    DONE("test_volist");
}
