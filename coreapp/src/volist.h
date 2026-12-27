// T358 D15, review F3: the list of volumes (SD, USB1, SD/Part2 ...) the settings block, the root listing and every search over the media ask for. Header only, over a VolSource (fm_setio.cc gives the board's,
// tests/coreapp/test_volist.cc a fake), so the logic runs natively.
//
//  - made once per medium: the answer of a drive is kept until the drive says its medium changed (VolDrive::stamp: the file manager counts every attach and detach of a disk, so a medium that came, went, was
//    swapped or formatted is a new number) or the file manager's mount of it changed. A listing of known media then costs the cheap questions of VolSource::drive: no sector read, no round trip to a stick or a card.
//  - no buffer is shared: the sector buffer is the sniffer's own per call (mediasniff.cc), the answers are kept in the list, and one lock (VolSource::lock) is held while a list is made or copied. The lock is a leaf: the
//    sniffer reads sectors through BlockDevice::read, which takes the driver's own per-command lock (SD: sd_card mutex, USB: usb_scsi mutex, the same ones FatFs reads through); nothing is called from here
//    that takes the file manager's serializer, so a caller that holds it (a root listing) cannot deadlock with a task that waits for this lock.
//  - a medium the file manager mounts is never missing from the list because the sniffer does not know its boot sector: the drive itself is then the one volume, serial 0 (VolDrive::mounted).
#ifndef COREAPP_VOLIST_H
#define COREAPP_VOLIST_H

#include "setloc.h"
#include "mediasniff.h"

struct VolDrive {
    bool ready;                  // a medium is in the drive and the file manager has it up
    bool cacheable;              // false: `stamp` cannot tell a change (the updater's file manager has no counter): the drive is sniffed at every call
    uint32_t stamp;              // changes whenever the medium may have changed
    bool mounted;                // the file manager has the drive's root mounted as one volume
    // only filled by VolSource::geometry, which is asked when the medium has to be read (the questions that cost a round trip to the medium: its size)
    uint32_t sector_size, sectors;
    MediaRead rd;                // reads one sector of the medium
    void *ctx;
};

struct VolSource {
    virtual ~VolSource() { }
    virtual int drives() = 0;
    virtual const char *name(int i) = 0;                    // "SD", "USB0" ...
    virtual bool drive(int i, VolDrive *d) = 0;             // false: no medium in it. Cheap: nothing that is a round trip to the medium (a listing of known media asks this of every drive and no more)
    virtual bool geometry(int i, VolDrive *d) = 0;          // the size and the reader of the medium (a round trip each on a stick or a card); asked only when the medium is read. False: it did not answer
    virtual void lock() { }
    virtual void unlock() { }
};

struct VolList {
    struct Entry {
        bool valid;
        uint32_t stamp;
        bool mounted;
        int n;
        SetVolume v[MEDIA_VOL_MAX];
    } e[SETLOC_DRIVE_COUNT];
    int sniffs;                  // how often a medium was read (for the test: a listing of a known medium adds none)
};

static inline void vollist_forget(VolList &l)
{
    for (int i = 0; i < SETLOC_DRIVE_COUNT; i++) {
        l.e[i].valid = false;
    }
}

// The volumes of one drive as the file manager mounts them: the drive's own name when the medium is one volume, "<drive>/PartN" for each usable partition when it has several (a partition with no FAT or exFAT file system,
// an unreadable one, and a medium that is a GPT, blank or of another kind give none, unless the file manager has the drive mounted: then it is the one volume, serial 0).
static inline int vollist_build(VolList &l, const char *drive, const VolDrive &d, SetVolume *v, int max)
{
    MediaSniff sn;
    media_sniff(d.rd, d.ctx, d.sectors, d.sector_size, &sn);
    l.sniffs++;
    int n = 0;
    if (sn.type != MT_NONE && sn.type != MT_ERROR && sn.type != MT_GPT) {
        for (int i = 0; i < sn.nvol && n < max; i++) {
            if (sn.nreg > 1) {
                snprintf(v[n].name, sizeof(v[n].name), "%s/Part%d", drive, sn.vol[i].index);
            } else {
                snprintf(v[n].name, sizeof(v[n].name), "%s", drive);
            }
            v[n].serial = sn.vol[i].serial;
            v[n].fat = sn.vol[i].type != MT_EXFAT;
            v[n].mib = (uint32_t)(((uint64_t)sn.vol[i].len * d.sector_size) >> 20);
            n++;
        }
    }
    if (n == 0 && d.mounted && max > 0) {
        snprintf(v[0].name, sizeof(v[0].name), "%s", drive);
        v[0].serial = 0;
        v[0].fat = false;
        v[0].mib = (uint32_t)(((uint64_t)d.sectors * d.sector_size) >> 20);
        n = 1;
    }
    return n;
}

static inline int vollist_get(VolList &l, VolSource &src, SetVolume *v, int max)
{
    int n = 0;
    src.lock();
    const int nd = src.drives() < SETLOC_DRIVE_COUNT ? src.drives() : SETLOC_DRIVE_COUNT;
    for (int i = 0; i < nd && n < max; i++) {
        VolList::Entry &e = l.e[i];
        VolDrive d;
        memset(&d, 0, sizeof(d));
        if (!src.drive(i, &d) || !d.ready) {
            e.valid = false;
            continue;
        }
        if (!(d.cacheable && e.valid && e.stamp == d.stamp && e.mounted == d.mounted)) {
            if (!src.geometry(i, &d)) {
                e.valid = false;
                continue;
            }
            e.n = vollist_build(l, src.name(i), d, e.v, MEDIA_VOL_MAX);
            e.valid = d.cacheable;
            e.stamp = d.stamp;
            e.mounted = d.mounted;
        }
        for (int k = 0; k < e.n && n < max; k++) {
            v[n++] = e.v[k];
        }
    }
    src.unlock();
    return n;
}

#endif
