// T327: the flash drive's health - one check, the reserved slots, the repairs (docs/specs/T327-flash-drive-slots.md).
// The UI (the F8 page "Flash Health & Maintenance") and the boot and update callers are built against this header. Pure code over two small interfaces: the
// volume's bytes (fat_read_t, fatwalk.h) and FhFs (the file operations of the mounted FatFS volume); tests/hostapp/test_flashhealth.cc runs it over the real
// ff.c on a RAM disk, flashhealth_board.cc binds it to /Flash. Every path is from the volume's root ("/legacy/fullcore.bit").
#ifndef HOST_FLASHHEALTH_H
#define HOST_FLASHHEALTH_H

#include "fatwalk.h"

// ---- the three slots (D1): one run of clusters each, reserved once, overwritten in place ----------------------------------------------------------
enum FhSlotId { FH_SLOT_BIT = 0, FH_SLOT_APP, FH_SLOT_REC, FH_SLOTS };
#define FH_PATH_BIT    "/legacy/fullcore.bit"
#define FH_PATH_APP    "/legacy/fullcore.app"
#define FH_PATH_REC    "/trx/hostrecovery.app"
#define FH_PATH_STAMP  "/legacy/fullcore.stm"
#define FH_PATH_RSTAMP "/trx/hostrecovery.stm"
#define FH_PATH_SECRET "/trx/tls.sessions"      // T239.4.2 D11: holds TLS session keys; never copied off the flash drive (a compaction drops it)
#define FH_TORN_PREFIX "/fhtorn-"               // "/fhtorn-<n>.mrk", an empty file in the root: the boot check has settled a drive with n erased directory entries (0xFF, never reused until Format): it waited for a late medium once and found no backup, or restored one. The same count is not waited for again (B6).
#define FH_DONE_PREFIX "/fhdone-"               // "/fhdone-<generation>.mrk", an empty file in the root: the last rewrite that finished on this drive (T327 fix check, B3). A pending record of a
                                                // generation not above it is stale. Kept by a rewrite (not in the backup, not wiped), replaced by the next one, cleared by Format
#define FH_MARK_PREFIX "/fhrewrite-"            // "/fhrewrite-<token>-<serial>-<kept>.mrk", an empty file (no cluster) on the drive while a compaction rewrites it: names the
                                                // backup (its token, the volume's serial number, 1 when the backup survives a power cut) the files are in

struct FhConfig {
    uint32_t bit_clusters;     // the bitstream slot: 536 on the XC7A50T (follows the FPGA)
    uint32_t app_clusters;     // the application slot: 512 by default (D6, the setting on the page)
    uint32_t rec_clusters;     // the recovery copy: the host application's image in clusters (444 today)
};
#define FH_DEFAULT_CONFIG { 536, 512, 444 }

struct FhMeta {                // what a rewrite gives a file back besides its bytes (review 2, finding 10): a boot entry whose file is on /Flash is checked by size and date
    uint16_t fdate, ftime;
    uint8_t attr;              // AM_HID | AM_SYS | AM_ARC
};

// ---- the file operations of the mounted volume --------------------------------------------------------------------------------------------------
struct FhFs {
    virtual ~FhFs() { }
    virtual bool mkdir(const char *path) = 0;                                      // one folder; true when it is there afterwards
    virtual bool remove(const char *path) = 0;                                     // a file or an empty folder
    virtual void *open_read(const char *path) = 0;                                 // 0: no such file
    virtual int read(void *h, void *buf, uint32_t n) = 0;                          // bytes read, 0 at the end, -1 on error
    virtual void *create(const char *path, uint32_t reserve, bool *no_run) = 0;    // a NEW file (fails when the path exists) that holds `reserve` bytes in ONE run at once (f_expand from the
                                                                                   // bottom of the volume); *no_run: no run of that size
    virtual void *open_inplace(const char *path) = 0;                              // an existing file for writing from its first byte; its size and clusters stay
    virtual bool write(void *h, const void *buf, uint32_t n) = 0;
    virtual bool close(void *h) = 0;                                               // false: the data could not be finished
    virtual bool free_chain(uint32_t first) = 0;                                   // gives a chain of lost clusters back (it ends in an end mark, a free cluster or a value past the volume, and belongs to no file)
    virtual bool set_meta(const char *path, const FhMeta &m) { (void)path; (void)m; return true; }   // after the file is closed: its date, time and attributes as they were
    virtual void bottom() = 0;                                                     // the next allocation starts at the bottom of the volume (as after a mount)
    virtual const char *writer() { return 0; }                                    // another writer has a file of the drive open (an FTP upload): who; 0: none
};

// T358: the volume's 4 KiB erase sectors and 256-byte pages themselves, beside FatFS: the data of a slot that exists is written over in place without a directory entry or a FAT
// entry being touched (every FatFS write of the directory is an erase of its sector), and the core record (corerec.h) lives in the slot's last sector. Offsets are the volume's
// byte offsets, as fat_read_t's. FatFS holds no data sector in its window (only directory and FAT sectors) and every FileManager call closes its file, so nothing of FatFS's is
// stale or dirty beside these writes.
struct FhRaw {
    virtual ~FhRaw() { }
    // D17: the largest erase that starts at off (4096-aligned) and stays inside `remaining` bytes (a multiple of 4096): 4096, 32768 or 65536. Block alignment is the CHIP's: the volume
    // need not start on a block. 4096 where the chip's block erase is not known (flasherase.h).
    virtual uint32_t erase_unit(uint32_t off, uint32_t remaining) { (void)off; (void)remaining; return 4096; }
    virtual bool erase(uint32_t off, uint32_t bytes, const char **why) = 0;                // `bytes` (what erase_unit returned) at off; false when it does not read blank afterwards (*why: Protect Flash)
    virtual bool program(uint32_t off, const void *buf, uint32_t n, int verify) = 0;      // one 256-byte page (off and n page-sized); bits only go to 0; verify 0: none, 1: read back against the old bits AND the new (3 tries), 2: the page was erased just before (read back = the new, 3 tries)
};

struct FhIo {
    fat_read_t rd;             // reads the volume's bytes
    void *rctx;
    FhFs *fs;
    FhRaw *raw;                // 0: the flash is not one this code writes by sector (no record can be kept: every start copies)
};

// ---- the numbers and the map (D3, D4) -----------------------------------------------------------------------------------------------------------
enum FhClass { FH_C_FREE = 0, FH_C_BIT, FH_C_APP, FH_C_REC, FH_C_FILE, FH_C_DIR, FH_C_LOST, FH_C_BAD };

struct FhSlotState {
    const char *path;
    uint32_t want;             // clusters the configuration asks for
    bool exists;
    bool one_run;              // the file's chain is consecutive
    uint32_t first, clusters, size;
    bool small;                // exists, but holds fewer clusters than `want`: it works for what fits, the next larger one makes a bigger slot
};

struct FhCoreApp {             // an application the page checks against the setting (the caller lists the cores)
    const char *name;
    uint32_t clusters;
};

#define FH_OVER_MAX 6
#define FH_ENT_MAX  160

struct FhHealth {
    bool ok;                   // the volume was read
    const char *why;           // when not
    uint32_t csize, total;     // bytes per cluster, clusters of the data area
    uint32_t used, free_sum, largest_free;     // used includes the lost; free_sum is the sum of the pieces, largest_free the run a file can take
    uint32_t lost, lost_freeable, lost_chains; // clusters the FAT marks used that no file holds
    uint32_t bad, crosslinked, chain_errors;
    uint32_t damaged;          // files whose chain is shorter than their size (or that have no first cluster): the FAT is damaged (a torn sector). Nothing is freed or rewritten then, only a
                               // cut rewrite's restore may write; the person formats the drive or restores a backup
    uint32_t torn;             // directory entries of 0xFF bytes (a directory sector erased by a cut) while clusters are held by no file: counted in `damaged`. The files they held are not known (their chains read as lost); nothing is freed or rewritten
    uint32_t torn_seen;        // those entries whether or not clusters are lost (a restore frees the lost chains and writes every file again: the entries stay, harmless)
    uint32_t files, dirs;
    FhSlotState slot[FH_SLOTS];
    uint32_t slot_clusters;    // held by the slots
    uint32_t other_clusters;   // held by every other file and folder
    uint32_t need_run;         // the largest run a missing or fragmented slot asks for (0: none)
    bool slots_ok;             // every slot exists, the bitstream and the application in one run
    bool needs_room;           // a slot is missing or fragmented and no free run makes it
    bool compactable;          // a compaction can rewrite this drive
    const char *not_compactable;   // when not: why
    bool packed;               // no file or folder lies above a free cluster, not counting the lost clusters no chain frees and the bad ones (a rewrite cannot move those): a rewrite
                               // cannot make the free space more one run than it is (review 2, finding 11)
    bool fragmented;           // the free space is split (largest_free < free_sum) or a file the slots do not own is not in one run
    uint32_t free_runs, free_second;   // the free space in pieces: how many, the largest piece besides the largest run (the rest is never named as free space)
    bool incomplete;           // a folder could not be walked (deeper than FAT_DEPTH_MAX): its clusters read as lost; nothing is written
    uint32_t cut, rdonly;      // entries whose name or path is longer than the walk keeps, entries with the read-only attribute
    bool walk_exact;           // every cluster's owner is known (complete walk, no cross-link, no broken or short chain): lost clusters may be freed
    bool cut_rewrite;          // the rewrite's marker (FH_MARK_PREFIX) is on the drive: a compaction was cut, its files are in its backup
    uint32_t over_n;           // D6: applications larger than the application slot setting
    FhCoreApp over[FH_OVER_MAX];
    uint32_t over_max;         // the largest application seen (clusters), over or not
    bool core_copy;            // T327 Q10: the core copy (/legacy/fullcore.bit or .app) is on the drive: "Delete the core copy" has something to remove
    const uint8_t *map;        // per cluster 0 ... total - 1 an FhClass; owned by this struct
    // internal: the walk behind the numbers
    FatScan scan;
    FatEnt *ent;
};

// The read-only check. cores/ncores: the applications to compare with the slot setting (may be 0). false: the volume could not be read (h->why).
bool fh_check(const FhIo &io, const FhConfig &cfg, const FhCoreApp *cores, int ncores, FhHealth *h);
void fh_release(FhHealth *h);
// The check as one line for the log and a toast.
void fh_summary(const FhHealth &h, char *out, int max);
// The text that names what is wrong (empty when nothing is): largest usable run against what the slots need, the lost clusters, the applications over the setting.
void fh_problem(const FhHealth &h, char *out, int max);

// ---- the backup place of a compaction (D7) -------------------------------------------------------------------------------------------------------
struct FhSink {
    virtual ~FhSink() { }
    virtual const char *where() = 0;                       // "DDR2" or the medium's name, for the page
    virtual uint64_t capacity() = 0;                       // bytes it can hold (0: unknown, try)
    virtual bool begin_write() = 0;
    virtual bool append(const void *buf, uint32_t n) = 0;
    virtual bool end_write() = 0;                          // the container is whole (it ends in its closing record)
    virtual bool begin_read() = 0;                         // false: there is none
    virtual int read(void *buf, uint32_t n) = 0;           // bytes read, 0 at the end, -1 on error
    virtual void end_read() = 0;
    virtual bool discard() = 0;                            // the backup is not needed any more (its pending state goes first); false: it could not be removed
    virtual bool keeps() { return true; }                  // it survives a power cut
    // T327 review 2, finding 3: the container's own witness that the drive's files are only in it. Set before the drive is emptied, cleared by begin_write and discard. A cut inside a
    // root-directory sector of the drive can take the rewrite's marker with it; this one lives on the backup place, not in the FAT volume.
    // `gen` is the generation of the rewrite (one above the drive's done marker, FH_DONE_PREFIX): a pending record whose generation the drive's done marker has reached belongs to a rewrite
    // that finished, and is never written back (T327 fix check, B3).
    virtual bool set_pending(uint32_t token, uint32_t serial, uint32_t nclust, uint32_t gen) { (void)token; (void)serial; (void)nclust; (void)gen; return true; }
    virtual bool pending(uint32_t *token, uint32_t *serial, uint32_t *nclust, uint32_t *gen) { (void)token; (void)serial; (void)nclust; (void)gen; return false; }
    virtual bool drop_pending() { return true; }           // only the pending record goes (the end of a whole rewrite clears it before the marker); false: it is still there or cannot be known to be gone
};

#define FH_RAM_TAIL 32u
// A backup in memory (DDR2: the caller gives the region). Lost with the power.
struct FhRamSink : FhSink {
    uint8_t *base;
    uint64_t cap, len, pos;
    FhRamSink(void *b, uint64_t c) : base((uint8_t *)b), cap(c), len(0), pos(0) { }
    const char *where() { return "DDR2"; }
    uint64_t capacity() { return cap > FH_RAM_TAIL ? cap - FH_RAM_TAIL : 0; }   // the last bytes of the region hold the pending record
    bool begin_write();
    bool append(const void *buf, uint32_t n);
    bool end_write();
    bool begin_read();                                     // a container in the region is found also by a new object (the length is read from the records)
    int read(void *buf, uint32_t n);
    void end_read() { }
    bool discard();
    bool keeps() { return false; }
    bool set_pending(uint32_t token, uint32_t serial, uint32_t nclust, uint32_t gen);
    bool pending(uint32_t *token, uint32_t *serial, uint32_t *nclust, uint32_t *gen);
    bool drop_pending();
};

// A backup in one file of a medium (the SD card or a USB stick): survives a power cut. fs is the file layer of the medium (FoFs, coreapp/src/fileops.h).
struct FoFs;
FhSink *fh_file_sink(FoFs *fs, const char *path, const char *medium_name);

// ---- the operations (D5, D7, D8) ------------------------------------------------------------------------------------------------------------------
typedef int (*fh_progress_t)(void *ctx, int pct, const char *what);   // a non-zero return stops the operation (a compaction stops only before it deletes)

#define FH_PHASE_WRITE "Writing the files back"   // the progress text from the point of no return on (the backup is the only whole copy): a stop request is not honoured from here
struct FhResult {
    bool ok;
    const char *why;           // when not
    uint32_t freed;            // clusters given back (lost clusters, the core copy)
    uint32_t files;            // files rewritten by a compaction
    uint32_t largest_before, largest_after;   // the largest free run
    bool deleted_copy;         // the core copy in legacy/ was deleted (D8, step 1)
    bool compacted;            // the drive was compacted (D8, step 2)
    bool restored;             // an interrupted compaction was completed from its backup
    bool split;                // nothing was compacted (the files are packed) and the free space is still in pieces: bad or unfreeable clusters split it
    bool backup_left;          // a compaction failed after the drive was emptied and the files could not be written back: they are only in the backup
};

// Gives the lost clusters back: exactly the chains no file holds. Every file stays as it is.
bool fh_free_lost(const FhIo &io, FhResult *r);
// Rewrites the drive: every file is backed up to `sink` and the backup is read back whole, the rewrite's marker names it on the drive, the drive is emptied, and every file is
// written again - folders first, then the three slots, then the rest - each in one run, all behind each other, so the free space is one run. Nothing is formatted. A failure
// after the emptying writes the files back from the backup at once; when that fails too they stay in it (r->backup_left) and fh_restore completes it.
bool fh_compact(const FhIo &io, FhSink &sink, fh_progress_t prog, void *pctx, FhResult *r);
// Completes an interrupted compaction from the backup in `sink`: every file of the backup is written again from it (files the backup does not hold stay), the lost
// clusters a cut left are freed first. Only a backup of this drive's cut rewrite is taken (fh_restore_due); false with r->why otherwise.
bool fh_restore(const FhIo &io, FhSink &sink, fh_progress_t prog, void *pctx, FhResult *r);
// Is there a complete backup in `sink` (whatever drive it was made from)?
bool fh_backup_pending(FhSink &sink);
// Is the backup in `sink` the one of this drive's cut rewrite: complete, made from this volume (serial number, clusters) and named by the drive's marker (FH_MARK_PREFIX) - or,
// when the marker is gone (a cut inside the root directory's sector), pending on the backup place itself (FhSink::set_pending) while the drive lacks a file of it?
bool fh_restore_due(const FhIo &io, FhSink &sink);
// A pending record of this volume that is not due because the drive already holds every file of it (no marker, newer than the done marker): finishes it as a whole rewrite ends (done
// marker, record, backup), so a later change of a file's size never brings the old backup back. true: retired.
bool fh_retire_stale(const FhIo &io, FhSink &sink);
// A pending record of this volume whose generation the drive's done marker has reached goes with its backup (it can never be due). true: it went.
bool fh_drop_stale(const FhIo &io, FhSink &sink);
// The erased directory entries (FhHealth::torn_seen) the boot check has settled (FH_TORN_PREFIX): true when `torn` is the count it wrote. fh_torn_settle writes it (the older one goes after the new one).
bool fh_torn_settled(const FhIo &io, uint32_t torn);
void fh_torn_settle(const FhIo &io, uint32_t torn);
// The drive's marker names a backup in DDR2 (lost with the power): true. fh_forget_cut removes the marker - the board does it when no DDR2 backup is due after a
// start, so the drive is not held for a backup that is gone.
bool fh_cut_in_ram(const FhIo &io);
void fh_forget_cut(const FhIo &io);
// D8 step 1: deletes the core copy in legacy/ (bitstream, application, stamp): a cache the next start writes again. T327 Q10: FH_DEL_REMOVED only when a copy was there before and neither
// file is there afterwards; FH_DEL_NONE: there was none; FH_DEL_REFUSED: one is still there (the drive refused).
enum { FH_DEL_NONE = 0, FH_DEL_REMOVED, FH_DEL_REFUSED };
int fh_delete_core_copy(const FhIo &io);
// The check every boot and every update runs (D3, D5, D8): completes a cut compaction, makes every missing slot where a free run holds it and makes room when none does -
// first the core copy, then (sink given) a compaction. rec_clusters in cfg is the recovery copy about to be written. Nothing is written when the slots are fine, except that a slot smaller than the setting is made at the setting once (a free run of it permitting).
bool fh_ensure(const FhIo &io, const FhConfig &cfg, FhSink *sink, fh_progress_t prog, void *pctx, FhResult *r);

// ---- the start and the update write into the slots (D1) -------------------------------------------------------------------------------------------
typedef int (*fh_wprogress_t)(void *ctx, uint32_t done, uint32_t total);   // non-zero: stop
// Writes data[0, len) into the slot `path` (bitstream or application): in place when the file exists, is one run and holds len bytes (its size stays the slot's), else the
// file is made again, reserved in one run of max(len, want_bytes). false: *no_run tells that no free run is the reason; *why a text.
bool fh_write_slot(const FhIo &io, const char *path, uint32_t want_bytes, const uint8_t *data, uint32_t len, fh_wprogress_t prog, void *pctx, bool *no_run, const char **why);

#endif
