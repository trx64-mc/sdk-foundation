// A read-only walk over the FAT12/16 cluster chain of one file on a volume, to tell whether the file lies in ONE run
// of clusters and where (T115 D2). The volume is the flash drive: its sectors are linear from the drive's start, so a
// contiguous file is also contiguous in the SPI flash and the FPGA can load a bitstream from its first byte.
// Pure code: the bytes come through a read callback, so tests/hostapp/test_fatwalk.cc runs it over a fake image.
#ifndef HOST_FATWALK_H
#define HOST_FATWALK_H

#include <stdint.h>

typedef enum {
    FAT_OK = 0,
    FAT_ERR_IO,          // the read callback failed
    FAT_ERR_GEOMETRY,    // no FAT12/16 boot sector
    FAT_ERR_FRAGMENTED,  // the chain leaves the run of consecutive clusters
    FAT_ERR_SIZE,        // the chain is shorter or longer than the file's size needs
    FAT_ERR_CLUSTER      // a start cluster, a free or bad cluster in the chain, out of range
} fat_result_t;

const char *fat_result_str(fat_result_t r);

// Reads n bytes at byte offset `off` from the start of the volume.
typedef bool (*fat_read_t)(void *ctx, uint32_t off, void *buf, uint32_t n);

struct FatGeo {
    uint32_t bps, spc;        // bytes per sector, sectors per cluster
    uint32_t csize;           // bytes per cluster
    uint32_t fat_off;         // byte offset of the first FAT
    uint32_t data_off;        // byte offset of cluster 2
    uint32_t nclust;          // clusters in the data area (numbered 2 ... nclust + 1)
    int fatbits;              // 12 or 16
    uint32_t root_off;        // byte offset of the fixed root directory (FAT12/16)
    uint32_t root_ents;       // its entries
    uint32_t serial;          // the volume serial number of the boot sector (BS_VolID): a format gives a new one
};

// Parses the boot sector at offset 0. FAT32 and exFAT are refused.
fat_result_t fat_geometry(fat_read_t rd, void *ctx, FatGeo *g);

// The file of `size` bytes whose first cluster is `first`: the chain must be first, first + 1, ... for exactly
// ceil(size / csize) clusters and then end. On FAT_OK *vol_off is the byte offset of its first byte from the start of
// the volume: data_off + (first - 2) * csize. The flash address is the drive's start address plus that (D2).
fat_result_t fat_contiguous(const FatGeo *g, fat_read_t rd, void *ctx, uint32_t first, uint32_t size, uint32_t *vol_off);

// The bytes a file of `size` bytes takes when it lies in one run of clusters: whole clusters.
uint32_t fat_run_bytes(const FatGeo *g, uint32_t size);

// The longest run of free clusters (FAT entry 0) in the data area, in clusters; *run gets it. A read-only walk of the FAT: the number a file that needs ONE
// run (f_expand) can use, not the sum of the free clusters.
fat_result_t fat_largest_free(const FatGeo *g, fat_read_t rd, void *ctx, uint32_t *run);

// The text for a start that is refused because the flash drive has no free run of `size` bytes in one piece (f_expand: FR_DENIED).
void fat_no_run_text(char *out, unsigned max, const FatGeo *g, uint32_t size);

// ---- T327: the whole drive in one read-only walk -----------------------------------------------------------------------------------------------
// Every directory and file of the volume (long names read), the owner of every cluster, the clusters the FAT marks used that no file or directory holds
// (lost), the free runs. Pure: the bytes come through the same read callback. Every folder is walked, also past the caller's list (its entries are then only
// counted, their clusters claimed), so the lost clusters are those of the whole drive; a walk that could not see a folder says so (incomplete).
#define FAT_PATH_MAX 96
#define FAT_NAME_MAX 63
#define FAT_DEPTH_MAX 8
#define FAT_PINS 4                // paths the walk finds wherever they are in the walk order (the slots, the rewrite's marker), past the list too; a pin that ends in '*'
                                  // takes the first path that starts with what is before it; one that ends in '+' takes the highest (by name, case ignored)
// owner[] values: 0 free, 1 lost, 2 bad, an entry of the list i + 4 (the list holds at most FAT_ENT_CAP), a pinned path FAT_OWN_PIN + k, any other entry FAT_OWN_OTHER
#define FAT_OWN_FREE  0
#define FAT_OWN_LOST  1
#define FAT_OWN_BAD   2
#define FAT_ENT_CAP   240
#define FAT_OWN_PIN   246
#define FAT_OWN_OTHER 251

struct FatEnt {
    char path[FAT_PATH_MAX];  // "/legacy/fullcore.bit": from the volume's root, long names
    bool dir;
    bool ascii;               // false: the name has a character outside 0x20-0x7E (a compaction cannot write it back)
    bool cut;                 // the name (more than FAT_NAME_MAX characters) or the path (FAT_PATH_MAX) was cut: path is not the entry's name
    bool rdonly;              // the read-only attribute: FatFS refuses to delete it
    uint16_t fdate, ftime;    // the entry's date and time as FatFS keeps them
    uint8_t attr;             // its hidden, system and archive attributes (AM_HID | AM_SYS | AM_ARC; read-only is refused by the rewrite)
    bool one_run;             // a file: its chain is first, first + 1, ... for exactly the clusters its size needs
    uint32_t size;            // bytes (a folder: 0)
    uint32_t first;           // first cluster (0: an empty file)
    uint32_t clusters;        // clusters in the chain
};

struct FatScan {
    FatGeo g;
    uint32_t used, free_sum, largest_free, bad;   // clusters: used by a file or folder or lost, free (entry 0), the longest free run, marked bad
    uint32_t free_runs, free_second;              // the free runs, and the longest run besides the longest
    uint32_t lost, lost_chains;                   // used by nothing, and the chains they form
    uint32_t lost_freeable;                       // lost clusters in chains fh_free_lost can free (each ends in an end mark, a free cluster or leaves the volume, and touches no file)
    uint32_t crosslinked;                         // clusters claimed by two chains
    uint32_t chain_errors;                        // chains that leave the volume, loop or end in a free or bad cluster
    uint32_t damaged;                             // files (size > 0) whose chain holds fewer clusters than their size needs, or that have no first cluster: a torn FAT sector (erase + a cut)
                                                  // leaves exactly that (T327 review 2, finding 1); the clusters behind such a chain read as lost and are not lost
    uint32_t torn;                                // directory entries of 0xFF bytes: a 4 KiB directory sector erased and cut before it was programmed (T327 fix check, B1). Such an entry is no valid one,
                                                  // the files it held are gone from the walk and their chains read as lost and freeable: with torn entries the walk is not exact
    int n;                                        // entries filled
    bool overflow;                                // more entries than the caller's array holds (the walk went on: the numbers are those of the whole drive)
    bool incomplete;                              // a folder deeper than FAT_DEPTH_MAX was not walked: its clusters count as lost, none is freeable
    uint32_t cut, rdonly;                         // entries whose name or path was cut, entries with the read-only attribute (the whole drive)
    FatEnt pin[FAT_PINS];                         // the pinned paths (pin_found[k]: there, as a file or a folder)
    bool pin_found[FAT_PINS];
    uint8_t *owner;                               // per cluster 2 ... nclust + 1 (index c - 2): the FAT_OWN_ values above; malloc'd, fat_scan_free frees it
    uint32_t *lost_head;                          // first cluster of each freeable lost chain, malloc'd
    uint32_t nlost_head;
};

// Walks the volume. ent[0..cap) (cap at most FAT_ENT_CAP); pins: up to FAT_PINS paths found anywhere (may be 0). Not FAT_OK only when the volume cannot be read
// or is no FAT12/16.
fat_result_t fat_scan(fat_read_t rd, void *ctx, FatEnt *ent, int cap, FatScan *s, const char *const *pins = 0, int npins = 0);
void fat_scan_free(FatScan *s);

#endif
