// T327: the board's half of the flash drive's health. See flashhealth_board.h.
#include "flashhealth_board.h"
#include "flasherase.h"
#include "guard.h"
#include "flashfw.h"
#include "hostfs.h"
#include "setloc.h"
#include "coreboot.h"
#include "fatwalk.h"
#include "filemanager.h"
#include "filesystem_fat.h"
#include "flash.h"
#include "guardnote.h"
#include "cfw.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FH_ROOT "/Flash"

namespace {
struct FlashVol {
    Flash *fl;
    uint32_t start;
};
FlashVol g_vol;

bool flash_rd(void *ctx, uint32_t off, void *buf, uint32_t n)
{
    FlashVol *v = (FlashVol *)ctx;
    v->fl->read_linear_addr((int)(v->start + off), (int)n, buf);
    return true;
}

FileManager *fm() { return FileManager :: getFileManager(); }

// T327 D11: the drive holds files the ordinary calls refuse (passwords, TLS sessions: every access; the access key: every change). A rewrite moves every file, so these go the host's own way.
FRESULT open_own(const char *p, uint8_t flags, File **f) { return fm()->is_own_path(p) ? fm()->fopen_private(p, flags, f) : fm()->fopen(p, flags, f); }
FRESULT delete_own(const char *p) { return fm()->is_own_path(p) ? fm()->delete_private(p) : fm()->delete_file(p); }

void full(char *out, int max, const char *vp) { snprintf(out, (size_t)max, FH_ROOT "%s", vp); }

FIL *fil_of(File *f) { return static_cast<FileFAT *>(f)->getFIL(); }   // the flash drive is a FAT volume (fat_geometry accepted it)

// The temporary file of the hint and of free_chain: a NEW file (a person's file of that name is never cut to nothing); an empty leftover of an earlier cut is removed first, a name that
// holds data is skipped for the next of four (review 2, finding 13). `path` holds the name that was made; null: none could be.
File *open_tmp(char *path, int max)
{
    static const char *const name[4] = { FH_ROOT "/.fhtmp", FH_ROOT "/.fhtmq", FH_ROOT "/.fhtmr", FH_ROOT "/.fhtms" };
    for (int i = 0; i < 4; i++) {
        File *f = NULL;
        FRESULT r = fm()->fopen(name[i], FA_WRITE | FA_CREATE_NEW, &f);
        if (r == FR_EXIST) {
            File *o = NULL;
            bool empty = false;
            if (fm()->fopen(name[i], FA_READ, &o) == FR_OK && o) {
                uint8_t b;
                uint32_t got = 1;
                empty = o->read(&b, 1, &got) == FR_OK && got == 0;
                fm()->fclose(o);
            }
            if (!empty || fm()->delete_file(name[i]) != FR_OK || fm()->fopen(name[i], FA_WRITE | FA_CREATE_NEW, &f) != FR_OK) {
                f = NULL;
            }
        } else if (r != FR_OK) {
            f = NULL;
        }
        if (f) {
            snprintf(path, (size_t)max, "%s", name[i]);
            return f;
        }
    }
    return NULL;
}

// The allocation hint is a field of the volume's FATFS, reached through any open file of it: a temporary empty file.
void set_hint(uint32_t v)
{
    char tmp[24];
    File *f = open_tmp(tmp, sizeof(tmp));
    if (f) {
        fil_of(f)->obj.fs->last_clst = v;
        fm()->fclose(f);
        fm()->delete_file(tmp);
    }
}

int g_pdrv = -1;                                                // FatFS's drive number of the flash drive, learned from the first file made

class FmFs : public FhFs {
public:
    bool mkdir(const char *p)
    {
        char t[FAT_PATH_MAX + 8];
        full(t, sizeof(t), p);
        FRESULT r = fm()->create_dir(t);
        return r == FR_OK || r == FR_EXIST;
    }
    bool remove(const char *p)
    {
        char t[FAT_PATH_MAX + 8];
        full(t, sizeof(t), p);
        return delete_own(t) == FR_OK;
    }
    void *open_read(const char *p)
    {
        char t[FAT_PATH_MAX + 8];
        full(t, sizeof(t), p);
        File *f = NULL;
        return open_own(t, FA_READ, &f) == FR_OK ? f : 0;
    }
    int read(void *h, void *buf, uint32_t n)
    {
        uint32_t got = 0;
        return ((File *)h)->read(buf, n, &got) == FR_OK ? (int)got : -1;
    }
    void *create(const char *p, uint32_t reserve, bool *no_run)
    {
        char t[FAT_PATH_MAX + 8];
        full(t, sizeof(t), p);
        *no_run = false;
        File *f = NULL;
        if (open_own(t, FA_WRITE | FA_CREATE_NEW, &f) != FR_OK || !f) {    // never over a file that is there (a slot the walk missed stays whole)
            return 0;
        }
        g_pdrv = fil_of(f)->obj.fs->pdrv;
        if (reserve) {
            // the search starts at the bottom: R0.14's f_expand counts a run on across the volume's end when it starts in the middle and then writes past the FAT
            fil_of(f)->obj.fs->last_clst = 0xFFFFFFFFu;
            FRESULT er = f_expand(fil_of(f), reserve, 1);       // one run, or FR_DENIED
            if (er != FR_OK) {
                fm()->fclose(f);
                delete_own(t);
                *no_run = er == FR_DENIED;
                return 0;
            }
        }
        return f;
    }
    void *open_inplace(const char *p)
    {
        char t[FAT_PATH_MAX + 8];
        full(t, sizeof(t), p);
        File *f = NULL;
        return open_own(t, FA_WRITE | FA_OPEN_EXISTING, &f) == FR_OK ? f : 0;
    }
    bool write(void *h, const void *buf, uint32_t n)
    {
        uint32_t tr = 0;
        return ((File *)h)->write(buf, n, &tr) == FR_OK && tr == n;
    }
    bool close(void *h)
    {
        bool ok = ((File *)h)->sync() == FR_OK;
        fm()->fclose((File *)h);
        return ok;
    }
    // A file object that owns the lost chain, truncated to nothing: FatFS's remove_chain gives the clusters back up to an end mark, a free cluster or a value past the
    // volume (fat_scan called the chain freeable only when it ends so and touches no file).
    bool free_chain(uint32_t first)
    {
        char tmp[24];
        File *f = open_tmp(tmp, sizeof(tmp));
        if (!f) {
            return false;
        }
        FIL *fp = fil_of(f);
        fp->obj.sclust = first;
        fp->obj.objsize = 0x7FFFFFFF;
        fp->fptr = 0;
        fp->flag |= 0x40;                                       // FA_MODIFIED (internal to ff.c): the entry is written when it is closed
        FRESULT r = f_truncate(fp);
        fm()->fclose(f);
        fm()->delete_file(tmp);
        return r == FR_OK;
    }
    // the file's date, time and attributes as they were (review 2, finding 10): FatFS's own functions, which take the volume's drive number (any open file of the volume tells it)
    bool set_meta(const char *p, const FhMeta &m)
    {
        char t[FAT_PATH_MAX + 8];
        if (g_pdrv < 0) {
            return false;
        }
        snprintf(t, sizeof(t), "%d:%s", g_pdrv, p);
        bool ok = true;
        if (m.fdate || m.ftime) {
            FILINFO fi;
            memset(&fi, 0, sizeof(fi));
            fi.fdate = m.fdate;
            fi.ftime = m.ftime;
            ok = f_utime(t, &fi) == FR_OK;
        }
        return f_chmod(t, m.attr, AM_HID | AM_SYS | AM_ARC) == FR_OK && ok;
    }
    void bottom() { set_hint(0xFFFFFFFFu); }
    // a file of /Flash open for writing by anyone (an FTP upload: the FTP server cannot take the drive's lock; FileManager knows its open files)
    const char *writer() { return fm()->count_open_writes(FH_ROOT "/") > 0 ? "an FTP upload" : 0; }
};

// T358: the volume's sectors by the chip's own erase and page program (what blockdev_flash.cc does for FatFS), see FhRaw.
class BoardRaw : public FhRaw {
public:
    uint32_t erase_unit(uint32_t off, uint32_t remaining) { return fe_unit(g_vol.fl, g_vol.start + off, remaining); }
    bool erase(uint32_t off, uint32_t bytes, const char **why)
    {
        *why = "";
        Flash *fl = g_vol.fl;
        if (!fe_erase(fl, g_vol.start + off, bytes)) {
            return false;
        }
        uint8_t b[256];
        for (uint32_t s = 0; s < bytes; s += 4096) {
            for (uint32_t o = 0; o < 4096; o += 256) {
                if (!fl->read_page((int)((g_vol.start + off + s + o) / 256), b)) {
                    return false;
                }
                for (uint32_t i = 0; i < 256; i++) {
                    if (b[i] != 0xFF) {
                        *why = "the flash did not erase (Protect Flash?): switch the power off and on, then start again";
                        return false;
                    }
                }
            }
        }
        return true;
    }
    bool program(uint32_t off, const void *buf, uint32_t n, int verify)
    {
        if (n != 256 || (off % 256)) {
            return false;
        }
        Flash *fl = g_vol.fl;
        const int page = (int)((g_vol.start + off) / 256);
        uint8_t old[256], now[256], want[256];
        if (verify == 1) {
            if (!fl->read_page(page, old)) {
                return false;
            }
            for (int i = 0; i < 256; i++) {
                want[i] = (uint8_t)(old[i] & ((const uint8_t *)buf)[i]);       // a program only clears bits
            }
        } else if (verify) {
            memcpy(want, buf, 256);                                             // the page was erased just before
        }
        for (int tries = 0; tries < (verify ? 3 : 1); tries++) {
            if (!fl->write_page(page, buf)) {
                continue;
            }
            if (!verify) {
                return true;
            }
            if (fl->read_page(page, now) && !memcmp(now, want, 256)) {
                return true;
            }
        }
        return false;
    }
};
BoardRaw g_raw;

FmFs g_fs;
bool g_have;
uint32_t g_app_clusters = 512;
char g_note[200];
bool g_checked;

bool open_vol()
{
    if (g_have) {
        return true;
    }
    Flash *fl = get_flash();
    t_flash_address fa;
    if (!fl) {
        return false;
    }
    memset(&fa, 0, sizeof(fa));
    fl->get_image_addresses(FLASH_ID_FLASHDRIVE, &fa);
    if (fa.id != FLASH_ID_FLASHDRIVE) {
        return false;
    }
    g_vol.fl = fl;
    g_vol.start = (uint32_t)fa.start;
    g_have = true;
    return true;
}

// D7: a backup place in DDR2: the staging area of the application and of the bitstream, 12 MiB.
#ifndef FH_DDR2_BASE
#define FH_DDR2_BASE ((uint8_t *)STAGE_APP_ADDR)          // tests/hostapp/test_flashhealth.cc compiles this file with a region of its own
#endif
uint8_t *const ddr2_base = FH_DDR2_BASE;
const uint64_t ddr2_cap = (uint64_t)STAGE_APP_MAX + STAGE_BIT_MAX;
}

bool fh_board_io(FhIo *io)
{
    if (!open_vol()) {
        return false;
    }
    io->rd = flash_rd;
    io->rctx = &g_vol;
    io->fs = &g_fs;
    // T358: by-sector writes only on the flash the drive's FatFS sectors are made for: 4 KiB erase sectors, 256-byte pages, an erase before a program, the drive aligned to a sector
    Flash *fl = g_vol.fl;
    io->raw = fl->get_page_size() == 256 && fl->get_sector_size((int)g_vol.start) == 4096 && fl->need_erase() && !(g_vol.start % 4096) ? &g_raw : 0;
    return true;
}

// D6: the bitstream slot follows the FPGA: an uncompressed full bitstream of the part (UG470: XC7A50T 17,536,096 bits = 2,192,012 bytes, XC7A100T 30,606,304 bits =
// 3,825,788 bytes) and the .bit header, in clusters of 4096 bytes.
uint32_t fh_board_bit_clusters(void)
{
    return (cfw_host_idcode() & CFW_IDCODE_MASK) == (CFW_IDCODE_XC7A100T & CFW_IDCODE_MASK) ? 935 : 536;
}

FhConfig fh_board_config(void)
{
    FhConfig c = FH_DEFAULT_CONFIG;
    c.bit_clusters = fh_board_bit_clusters();
    c.app_clusters = g_app_clusters;
    uint32_t len = 0;
    if (get_flash() && fw_flash_app_len(get_flash(), &len) && len) {
        c.rec_clusters = (len + 4095) / 4096;                   // the recovery copy is the application in the flash
    }
    return c;
}

void fh_board_set_app_clusters(uint32_t clusters) { g_app_clusters = clusters >= 64 ? clusters : 512; }
uint32_t fh_board_app_clusters(void) { return g_app_clusters; }

FhSink *fh_board_sink_ddr2(void) { return new FhRamSink(ddr2_base, ddr2_cap); }

// medium i: 0 the SD card, 1-4 the USB sticks 0-3 (the order the boot looks in); null when it is not in
static FhSink *medium_at(int i, char *name, int max)
{
    FoFs *fo = hostfs_fo();
    FoStat st;
    char p[24], b[48];
    if (i == 0) {
        const char *sd = setloc_sd();                                     // the card's volume (T358 D15)
        if (!fo->stat(sd, &st) || !st.dir) {
            return 0;
        }
        snprintf(name, (size_t)max, "SD card");
        snprintf(b, sizeof(b), "%s/flashdrive.bak", sd);
        return fh_file_sink(fo, b, "SD card");
    }
    {
        char dr[8];
        snprintf(dr, sizeof(dr), "USB%d", i - 1);
        if (!setloc_drive_root(dr, p, sizeof(p))) {
            snprintf(p, sizeof(p), "/%s", dr);
        }
    }
    if (!fo->stat(p, &st) || !st.dir) {
        return 0;
    }
    snprintf(name, (size_t)max, "USB stick");
    snprintf(b, sizeof(b), "%s/flashdrive.bak", p);
    return fh_file_sink(fo, b, "USB stick");
}

FhSink *fh_board_sink_medium(char *name, int max)
{
    for (int i = 0; i < 5; i++) {
        FhSink *m = medium_at(i, name, max);
        if (m) {
            return m;
        }
    }
    return 0;
}

// The backup of a cut rewrite of this drive, wherever it is: DDR2 (kept over a reset), else on any medium that is in (a backup written to a stick while no card was in is found
// once a card is in too). null: none is there.
FhSink *fh_board_find_backup(const FhIo &io)
{
    FhSink *d = fh_board_sink_ddr2();
    if (fh_restore_due(io, *d)) {
        return d;
    }
    delete d;
    for (int i = 0; i < 5; i++) {
        char nm[24];
        FhSink *m = medium_at(i, nm, sizeof(nm));
        if (m && fh_restore_due(io, *m)) {
            return m;
        }
        delete m;
    }
    return 0;
}

// The boot check's clean-up of a pending record that is not due (the drive holds all its files, the marker entry was the only loss): retired on DDR2 and on every medium.
static void retire_stale_records(const FhIo &io)
{
    FhSink *d = fh_board_sink_ddr2();
    fh_retire_stale(io, *d);
    delete d;
    for (int i = 0; i < 5; i++) {
        char nm[24];
        FhSink *m = medium_at(i, nm, sizeof(nm));
        if (m) {
            fh_retire_stale(io, *m);
        }
        delete m;
    }
}

// The boot check's eager clean-up: a record the drive's done marker has reached (a card pulled at the end of a rewrite left it) is dropped on DDR2 and on every medium that is in, with its backup.
static void drop_stale_records(const FhIo &io)
{
    FhSink *d = fh_board_sink_ddr2();
    fh_drop_stale(io, *d);
    delete d;
    for (int i = 0; i < 5; i++) {
        char nm[24];
        FhSink *m = medium_at(i, nm, sizeof(nm));
        if (m) {
            fh_drop_stale(io, *m);
        }
        delete m;
    }
}

const char *fh_board_note(void) { return g_note; }

const char *fh_board_stage_guard(void)
{
    FhIo io;
    if (!fh_board_io(&io)) {
        return 0;
    }
    // DDR2 holds the only copy of the drive's files when a backup there is one that would be written back: the marker names it, or - the marker lost with its root directory sector - its own
    // pending record does (fix check, B4). A marker with no such container (B7: the backup went with the power, or the marker is left of a whole rewrite) refuses nothing: no file is in DDR2.
    FhSink *d = fh_board_sink_ddr2();
    const bool due = fh_restore_due(io, *d);
    delete d;
    if (!due) {
        return 0;
    }
    return "The files of the flash drive are only in DDR2 (a rewrite was cut): F8, Flash Health, Compact writes them back first. Do not power off";
}

static int log_progress(void *, int pct, const char *what)
{
    static int last = -1;
    if (pct / 10 != last / 10 || pct < last) {                   // a line per tenth, not per file
        printf("[host] flash drive: %s %d %s\n", what, pct, "%");
    }
    last = pct;
    return 0;
}

static bool medium_present()
{
    for (int i = 0; i < 5; i++) {
        char nm[24];
        FhSink *m = medium_at(i, nm, sizeof(nm));
        const bool there = m != 0;
        delete m;
        if (there) {
            return true;
        }
    }
    return false;
}

// The backup of a cut rewrite: DDR2 when a reset kept it, else a medium, which may come up later than /Flash (waited for, 30 s, when the marker says the backup survives a cut, or when no marker is
// there but the root directory is torn, no medium is in and the torn count is not settled). `any_medium_ends`: the wait is over as soon as a medium is in and holds no backup (no marker: nothing
// says a backup is on a medium that is not here yet). null: none is here.
static FhSink *cut_backup(const FhIo &io, bool wait, bool any_medium_ends)
{
    FhSink *b = fh_board_find_backup(io);
    if (b || !wait) {
        return b;
    }
    for (int i = 0; i < 60; i++) {
        b = fh_board_find_backup(io);
        if (b) {
            return b;
        }
        if (any_medium_ends && medium_present()) {
            return 0;
        }
        guard_sleep_ms(500);
    }
    return 0;
}

void fh_board_boot_check(void)
{
    FhIo io;
    g_note[0] = 0;
    if (!fh_board_io(&io)) {
        return;
    }
    FhConfig cfg = fh_board_config();
    FhHealth h;
    fh_check(io, cfg, 0, 0, &h);
    const bool cut = h.ok && h.cut_rewrite;
    const uint32_t torn_n = h.ok ? h.torn_seen : 0;
    fh_release(&h);
    drop_stale_records(io);                                         // a record the drive's done marker has reached is never due: it goes now, with its backup
    const bool keeps = !fh_cut_in_ram(io);
    // a rewrite's backup (the marker names it, or - the marker lost to a cut - its own pending record) is written back from the place it is in; the compaction after it, if the slots
    // still need one, goes to the medium, never to DDR2 (D8: the backup on the medium)
    // B6: a cut inside the root directory's sector takes the marker with it and leaves erased entries (0xFF) behind: no marker, but such entries and no medium yet - the backup may be on a USB
    // stick that is not enumerated yet - is waited for as for a marker, until a medium is in (every medium is looked at). The erased entries stay after a restore: the wait is made once per count
    // of them (FH_TORN_PREFIX, written at the end of this check), so a board without a card is not held for 30 s at every start.
    const bool torn_wait = !cut && torn_n && !fh_torn_settled(io, torn_n) && !medium_present();
    FhSink *back = cut_backup(io, (cut && keeps) || torn_wait, !cut);
    const bool had_back = back != 0;
    bool lost_ram = false;
    FhResult r;
    memset(&r, 0, sizeof(r));
    r.why = "";
    bool ok = true;
    if (back) {
        ok = fh_restore(io, *back, log_progress, 0, &r);
        delete back;
    } else if (!cut) {
        retire_stale_records(io);
    } else if (cut && !keeps) {                                     // its backup was in DDR2 and went with the power: the marker would hold the drive for good
        fh_forget_cut(io);
        lost_ram = true;
    }
    char name[24];
    if (ok) {
        FhSink *sink = fh_board_sink_medium(name, sizeof(name));
        FhResult e;
        ok = fh_ensure(io, cfg, sink, log_progress, 0, &e);
        delete sink;
        e.restored = e.restored || r.restored;
        e.files += r.files;
        r = e;
    }
    char line[240];
    if (fh_check(io, cfg, 0, 0, &h)) {
        fh_summary(h, line, sizeof(line));
        printf("[host] %s\n", line);
        if (!ok) {
            fh_problem(h, g_note, sizeof(g_note));
        }
    }
    if (h.ok && h.torn_seen && !h.cut_rewrite && ((torn_wait && !had_back) || (had_back && ok))) {
        fh_torn_settle(io, h.torn_seen);                            // waited and found no backup, or wrote one back: this count of erased entries is not waited for again
    }
    fh_release(&h);
    if (lost_ram && fh_cut_in_ram(io)) {                            // B7: the marker cannot be removed (it may be of a rewrite that finished): no claim about files
        snprintf(g_note, sizeof(g_note), "The flash drive holds the marker of a rewrite whose backup was in DDR2, gone with the power; it cannot be removed. Compact stays refused: Format the flash drive (F8) clears it.");
    } else if (lost_ram) {
        snprintf(g_note, sizeof(g_note), "A rewrite of the flash drive was cut and its DDR2 backup is gone with the power: files it had not written back are lost.");
    } else if (!ok && (cut || r.backup_left || !g_note[0])) {
        snprintf(g_note, sizeof(g_note), "Flash drive: %s", r.why);
    }
    if (r.restored) {
        printf("[host] flash drive: a rewrite that was cut was completed from its backup (%u files)\n", (unsigned)r.files);
    }
    if (r.deleted_copy || r.compacted) {
        printf("[host] flash drive: room made for the slots (core copy deleted %d, drive rewritten %d, largest run %u -> %u clusters)\n", r.deleted_copy, r.compacted,
               (unsigned)r.largest_before, (unsigned)r.largest_after);
    }
    if (!ok) {
        printf("[host] flash drive: %s\n", r.why);
    }
    g_checked = true;
}

bool fh_board_update_room(uint32_t rec_bytes)
{
    FhIo io;
    if (!fh_board_io(&io)) {
        return false;
    }
    FhConfig cfg = fh_board_config();
    if (rec_bytes) {
        cfg.rec_clusters = (rec_bytes + 4095) / 4096;
    }
    fdrive_take("the update");                                     // finding 3: one writer of the drive at a time
    char name[24];
    FhSink *sink = fh_board_sink_medium(name, sizeof(name));
    FhResult r;
    bool ok = fh_ensure(io, cfg, sink, log_progress, 0, &r);
    delete sink;
    fdrive_give();
    printf("[host] flash drive: room for the update %s (core copy deleted %d, drive rewritten %d)%s%s\n", ok ? "ok" : "NOT made", r.deleted_copy, r.compacted, ok ? "" : ": ", ok ? "" : r.why);
    return ok;
}

const char *fh_board_busy(void)
{
    const char *who = fdrive_holder();
    if (who) {
        return who;
    }
    return g_fs.writer();
}

bool fh_board_try_hold(const char *who) { return fdrive_try(who); }
void fh_board_release(void) { fdrive_give(); }

bool fh_board_write_slot(const char *vpath, uint32_t want_bytes, const uint8_t *data, uint32_t len, fh_wprogress_t prog, void *pctx, bool *no_run, const char **why)
{
    FhIo io;
    if (!fh_board_io(&io)) {
        *no_run = false;
        *why = "no flash drive";
        return false;
    }
    return fh_write_slot(io, vpath, want_bytes, data, len, prog, pctx, no_run, why);
}

File *fh_board_open_slot(const char *path, uint32_t len, uint32_t at)
{
    File *f = NULL;
    if (fm()->fopen(path, FA_WRITE | FA_OPEN_EXISTING, &f) != FR_OK || !f) {
        return 0;
    }
    FIL *fp = fil_of(f);
    if (len && len != f_size(fp)) {
        bool shrink = len < f_size(fp);
        if (f_lseek(fp, len) != FR_OK || (shrink && f_truncate(fp) != FR_OK) || f_size(fp) != len) {
            fm()->fclose(f);
            return 0;
        }
    }
    f_lseek(fp, at);
    return f;
}

// ff.c's own flag FA_MODIFIED: the directory entry has to be written when the file is closed
#define FIL_MODIFIED 0x40

// Makes `path` new with room for `size` bytes and leaves its directory entry and its chain written. null: no room (nothing is left behind).
static File *cache_make(const char *path, uint32_t size)
{
    File *f = NULL;
    if (fm()->fopen(path, FA_READ | FA_WRITE | FA_CREATE_ALWAYS, &f) != FR_OK || !f) {
        return 0;
    }
    FIL *fp = fil_of(f);
    if (f_lseek(fp, size) == FR_OK && f_size(fp) == size && f_sync(fp) == FR_OK) {
        return f;
    }
    fm()->fclose(f);
    fm()->delete_file(path);
    return 0;
}

bool fh_board_cache_save(const char *path, const void *buf, uint32_t len, uint32_t reserve)
{
    const uint32_t S = 4096;
    reserve = (reserve + S - 1) / S * S;
    uint8_t *b = len <= reserve ? (uint8_t *)malloc(2 * S) : 0;
    if (!b) {
        return false;
    }
    uint8_t *want = b, *now = b + S;
    File *f = NULL;
    if (fm()->fopen(path, FA_READ | FA_WRITE | FA_OPEN_EXISTING, &f) == FR_OK && f && (f_size(fil_of(f)) < reserve || f_size(fil_of(f)) % S)) {
        fm()->fclose(f);
        f = NULL;
    }
    if (!f) {
        f = cache_make(path, reserve);
    }
    bool ok = f != NULL;
    for (uint32_t off = 0; ok && off < len; off += S) {
        const uint32_t n = len - off < S ? len - off : S;
        FIL *fp = fil_of(f);
        UINT got = 0;
        memcpy(want, (const uint8_t *)buf + off, n);
        memset(want + n, 0xFF, S - n);
        ok = f_lseek(fp, off) == FR_OK && f_read(fp, now, S, &got) == FR_OK && got == S;
        if (!ok || !memcmp(now, want, S)) {
            continue;                                           // the sector holds it already: not erased
        }
        // a whole sector at a sector's start inside the file: FatFS writes it straight to its place, no cluster is taken
        ok = f_lseek(fp, off) == FR_OK && f_write(fp, want, S, &got) == FR_OK && got == S && f_lseek(fp, off) == FR_OK && f_read(fp, now, S, &got) == FR_OK && got == S && !memcmp(now, want, S);
    }
    if (f) {
        fil_of(f)->flag &= (BYTE)~FIL_MODIFIED;                 // size and chain are as they were: the close writes no directory entry (its date stays)
        fm()->fclose(f);
    }
    free(b);
    return ok;
}
