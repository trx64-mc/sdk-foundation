// The 1541 disk's zone geometry (track numbers are ZERO based): header only, so the generic sector reader (d1541_fs.cc) and the library's GCR codec (d1541_gcr.cc) share it
// without the reader linking any code of the cbm1541 library.
#ifndef D64_GEOM_H
#define D64_GEOM_H

#define D64_MAX_TRACKS        42
#define D71_TRACKS            70          // T170 D8: a .d71 is two sides of 35 tracks; side 1 is numbered 36 .. 70 and has the zones of 1 .. 35

static inline int d64_region(int track)
{
    static const int region_end[4] = { 17, 24, 30, 35 };
    for (int i = 0; i < 4; i++) {
        if (track < region_end[i]) {
            return i;
        }
    }
    return 3;
}

static inline int d64_region_sectors(int region)
{
    static const int sectors_per_track[4] = { 21, 19, 18, 17 };
    return sectors_per_track[region];
}

static inline int d64_sectors(int track) { return d64_region_sectors(d64_region(track)); }

static inline int d64_sectors_before(int track)
{
    int count = 0;
    for (int i = 0; i < track; i++) {
        count += d64_sectors(i);
    }
    return count;
}

// .d71 (zero based track 0 .. 69): side 1 starts at 35 and runs the zones of the tracks 1 .. 35 again
static inline int d71_sectors(int track) { return d64_sectors(track >= 35 ? track - 35 : track); }
static inline int d71_region(int track) { return d64_region(track >= 35 ? track - 35 : track); }
static inline int d71_sectors_before(int track) { return track <= 35 ? d64_sectors_before(track) : d64_sectors_before(35) + d64_sectors_before(track - 35); }

#endif
