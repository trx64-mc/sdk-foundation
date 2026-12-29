#include "legacy.h"
#include "stageguard.h"
#include "legacyhave.h"
#include "corecopy.h"
#include "legacy_bar.h"
#include "handover.h"
#include "fatwalk.h"
#include "hostfs.h"
#include "guardnote.h"
#include "sha256.h"
#include "srcverify.h"
#include "txp.h"
#include "bitpatch.h"
#include "faststart.h"
#include "flashhealth_board.h"
#include "flashfw.h"
#include "espreboot.h"
#include "sd_card.h"
#include "FreeRTOS.h"
#include "task.h"
#include "itu.h"
#include "u2p.h"
#include "u64.h"
#include "iomap.h"
#include "usb_base.h"
#include "trx_lv_port.h"
#include "filemanager.h"
#include "flash.h"
#include "filesystem_fat.h"
#include "i2c_drv.h"
#include <stdio.h>
#include <string.h>

extern "C" bool rtc_time_valid(void);
extern "C" void get_current_time(int &wd, int &year, int &month, int &day, int &hour, int &min, int &sec);
#include <stdlib.h>

#define HOST_RMII_RX_ENABLE (*(volatile uint8_t *)(RMII_BASE + 0x08))   // rmii_interface.h RMII_RX_ENABLE, as in coreboot.cc
#define HOST_WIFI_FLOWCTRL  (*(volatile uint8_t *)(WIFI_UART_BASE + 0x03))   // dma_uart.h flowctrl; bit 7 = soft_reset (uart_dma.vhd c_uart_flowctrl)

#define LEGACY_PATH      LEGACY_DIR "/" LEGACY_FILE
#define LEGACY_APP_PATH  LEGACY_DIR "/" LEGACY_APP_FILE
#define LEGACY_CHUNK     32768u
#define TRAMP_SEQ_OFFSET 0x200u         // the ICAP bytes wait in DDR2 this far behind the trampoline code

static_assert(CFW_APP_MAX == STAGE_APP_MAX, "the parser and the staging area agree on the largest application");
static_assert(CFW_BIT_MAX <= STAGE_BIT_MAX, "a .bit fits where the bitstream is staged");
static_assert(CFW_APP_ADDR >= FSR_APP_DEST_MIN, "the firmware's application lands above the boot ROM's scratch");

extern "C" void tb_legacy_start(void);
extern "C" void tb_legacy_end(void);

static uint8_t chunk[LEGACY_CHUNK] __attribute__((aligned(8)));

struct FlashVol {
    Flash *fl;
    uint32_t start;              // the flash drive's first byte in the SPI flash
};

static bool flash_rd(void *ctx, uint32_t off, void *buf, uint32_t n)
{
    FlashVol *v = (FlashVol *)ctx;
    v->fl->read_linear_addr((int)(v->start + off), (int)n, buf);
    return true;
}

// 1: the user asked to stop
static int report(core_progress_t cb, void *ctx, int step, int pct, const char *msg = NULL)
{
    return cb ? cb(step, pct, msg, ctx) : 0;
}

// T356 D2: the one bar of a copy (legacy_bar.h) counts what is read from the SD card and written to the flash drive, equal weight per byte (T356 section 5).
static LegacyBar g_bar;

enum Scratch { SC_OK, SC_MISSING, SC_FRAGMENTED, SC_CHAIN, SC_ERROR };

// Where does the flash file lie? It must have the length `len` and be one run of clusters; sets *faddr then. Reads the directory entry and the FAT chain, never the file's data.
static Scratch locate_file(FlashVol &fv, const FatGeo &geo, const char *name, uint32_t len, uint32_t *faddr, const char **why)
{
    FileManager *fm = FileManager :: getFileManager();
    File *f = NULL;
    if (fm->fopen(LEGACY_DIR, name, FA_READ, &f) != FR_OK || !f) {
        return SC_MISSING;
    }
    uint32_t size = f->get_size32(), first = f->get_inode();
    fm->fclose(f);
    if (size < len) {                                            // T327 D1: a slot is larger than the content; its real length is the record's
        return SC_MISSING;
    }
    uint32_t vol_off = 0;
    fat_result_t r = fat_contiguous(&geo, flash_rd, &fv, first, size, &vol_off);
    if (r == FAT_ERR_IO) {
        *why = fat_result_str(r);
        return SC_ERROR;
    }
    if (r != FAT_OK) {
        printf("[host] legacy: the flash file is not one run of clusters (%s)\n", fat_result_str(r));
        return r == FAT_ERR_FRAGMENTED ? SC_FRAGMENTED : SC_CHAIN;
    }
    *faddr = fv.start + vol_off;
    return SC_OK;
}

// T290 review S1: the fast-start record points at the bitstream copy and the application file; it is cleared before the first flash write of a stage
// (a power cut in between must not leave a record over changed files). Cleared once per stage, only when something is about to be written.
static bool g_fast_dropped;
static void fast_drop(void)
{
    if (!g_fast_dropped) {
        g_fast_dropped = true;
        legacy_fast_clear();
    }
}
// Writes the RAM copy into the flash file (nothing is compared before, nothing read back after; T297 D14). T358: a slot that exists is written by sector without FatFS (fh_write_slot). T327 D1: the file is a SLOT: a run of clusters reserved once (f_expand) that
// every start writes over in place; the file keeps the slot's size and the record names the real lengths. Only a missing or too small file is made again, reserved in one run.
struct WriteProg {
    core_progress_t cb;
    void *ctx;
    const char *msg;
    int phase;                   // T356: LB_WRITE_BIT or LB_WRITE_APP of g_bar
};

static int write_prog(void *c, uint32_t done, uint32_t total)
{
    WriteProg *w = (WriteProg *)c;
    (void)total;
    if (!done) {
        return 0;                                                // a write that failed reports 0 (fh_write_slot): the bar does not fall back for it, the start ends with the reason
    }
    report(w->cb, w->ctx, STEP_STAGE, g_bar.pct(w->phase, done), w->msg);   // T297 D6: the write names itself; a stop request is honoured after the write
    return 0;
}

static bool write_file(const FatGeo &geo, const char *name, const uint8_t *bit, uint32_t len, const char *msg, const char **why, core_progress_t cb, void *ctx, int bar_phase)
{
    static char no_run[192];
    FhConfig fc = FH_DEFAULT_CONFIG;
    fc.bit_clusters = fh_board_bit_clusters();                   // D6: the slot follows the FPGA (935 clusters on a 100T)
    fc.app_clusters = fh_board_app_clusters();
    const bool is_bit = !strcmp(name, LEGACY_FILE);
    char vpath[48];
    snprintf(vpath, sizeof(vpath), "/legacy/%s", name);
    WriteProg wp = { cb, ctx, msg, bar_phase };
    bool nr = false;
    const char *w = "";
    if (!fh_board_write_slot(vpath, (is_bit ? fc.bit_clusters : fc.app_clusters) * geo.csize, bit, len, write_prog, &wp, &nr, &w)) {
        if (nr) {
            fat_no_run_text(no_run, sizeof(no_run), &geo, len);
            *why = no_run;
            printf("[host] legacy: %s\n", no_run);
        } else {
            *why = w;
        }
        return false;
    }
    return true;
}


// Progress and staging for sv_read: the share of the VERIFY bar a part takes, and (the application) the staging under the map.
struct StageCtx {
    core_progress_t cb;
    void *ctx;
    int phase;                   // T356 D2: the phase of g_bar this read counts in (LB_READ_BIT, LB_READ_APP), or -1: the read stands alone, its own bytes are the bar (legacy_restage_app)
    uint32_t total;
    const CfwInfo *ci;           // set for the application: every chunk is padded to 128 bytes and permuted into the staging area
    int step;                    // the panel's step and the line of text its one row shows (T297 D12)
    const char *msg;
};

static int stage_sink(void *vc, uint32_t done, uint8_t *buf, uint32_t n)
{
    StageCtx *c = (StageCtx *)vc;
    if (c->ci) {
        uint32_t padded = (n + 127) & ~127u;
        memset(buf + n, 0, padded - n);                          // the last 128-byte block is whole, its tail zero
        cfw_stage_copy(c->ci->map, (void *)STAGE_APP_ADDR, done, buf, padded);
    }
    return report(c->cb, c->ctx, c->step, c->phase < 0 ? (int)((uint64_t)(done + n) * 100 / c->total) : g_bar.pct(c->phase, done + n), c->msg);
}

static const char *sv_why(sv_result_t r, bool app)
{
    if (r == SV_STOPPED) {
        return CORE_ABORTED;
    }
    if (r == SV_READ) {
        return "cannot read the firmware file";
    }
    return app ? "Program read wrong 3 times: damaged file or medium"
               : "Bitstream read wrong 3 times: damaged file or medium";   // only a read that is hashed can mismatch
}

// T290 D3: the copy of a stock firmware's bitstream in the flash drive gets dual SPI and the faster configuration clock, and its CRC made right
// (bitpatch.h); the bytes in RAM are patched in place, so the write and the fast-start record see the patched
// file. The vendor file is not touched, and what is checked against the manifest's SHA-256 is the unpatched read (patching comes after it).
// Only a vendor firmware (cfw_vendor: a .cfw, or a .cor converted from or backed up as one): our own large cores keep their bytes.
static uint8_t *patched(const CfwInfo &ci, uint8_t *bit)
{
    if (cfw_vendor(ci)) {
        bp_result_t r = bitpatch_fast(bit, ci.bit_len);
        if (r != BP_ALREADY) {
            printf("[host] legacy: bitstream header for the faster configuration: %s\n", bitpatch_result_str(r));
        }
    }
    return bit;
}

static int g_wrong;                                              // T297 D17: the reads of this staging that did not match

// The application, permuted into the staging area under the map (D3). from `s` at off/len, read once; sha: its SHA-256 to check it against, or NULL (not hashed: T297 D14).
static bool stage_app(const CfwInfo &ci, CorSource &s, uint32_t off, uint32_t len, const char *sha, const char *lpath, int phase, core_progress_t cb, void *ctx,
                      const char **why, int step = STEP_VERIFY, const char *msg = "Reading the core from the SD card...", bool twice = false)
{
    StageCtx sc_app = { cb, ctx, phase, len, &ci, step, msg };
    SvJob ja = { off, len, NULL, chunk, sizeof(chunk), sha, twice, stage_sink, &sc_app, 3, 1, "application", lpath, &g_wrong };
    sv_result_t sr = sv_read(s, ja);
    if (sr != SV_OK) {
        *why = sv_why(sr, true);
        return false;
    }
    return true;
}

static uint32_t ms_since(uint32_t t)
{
    return (core_cycles() - t) / CORE_CYC_PER_MS;
}

// The part of legacy_stage that ends the same way for both branches: the hand-over page (written under the application's map) and the largest free run.
static void stage_finish(LegacyPlan *p, const char *path, uint32_t t0, FlashVol &fv, const FatGeo &geo)
{
    // T112 Q1: the application of a large .cor learns the path it was started from (ROMs and .cfg beside it); a .cfw leaves a wiped page.
    // The page goes into the one-shot record (the power cycle) and into DDR2 at HANDOVER_ADDR (the hand-over from here).
    const CfwInfo &ci = p->info;
    static uint32_t page[CFW_HANDOVER_BYTES / 4];
    int now[6], wd;
    bool timed = rtc_time_valid();                 // T191 S9: the large core's application has no SNTP either
    if (timed) {
        get_current_time(wd, now[0], now[1], now[2], now[3], now[4], now[5]);
    }
    // T290 N2: no time in a vendor firmware's page (a record with the time would differ at every start). T297 Q3: an own core's page carries the time of the arming
    // (seconds old after the power cycle; the record is written again at every start of it).
    cfw_handover_page(ci, path, (uint8_t *)page, timed && !cfw_vendor(ci) ? now : 0);
    memcpy((void *)HANDOVER_ADDR, page, CFW_HANDOVER_BYTES);
    uint32_t run = 0;
    if (fat_largest_free(&geo, flash_rd, &fv, &run) == FAT_OK) {
        p->free_run = run;
    }
    p->cluster = geo.csize;
    p->ms_total = ms_since(t0);
    if (p->app_sd) {
        printf("[host] legacy: bitstream file at 0x%x, the application from the SD card, %u ms in all\n", (unsigned)p->flash_addr, (unsigned)p->ms_total);
    } else {
        printf("[host] legacy: bitstream file at 0x%x, application file at 0x%x, %u ms in all\n", (unsigned)p->flash_addr, (unsigned)p->app_addr, (unsigned)p->ms_total);
    }
}

bool legacy_stage(const char *path, LegacyPlan *p, const char **why, core_progress_t cb, void *ctx, bool verify, const char *patch, bool app_sd, bool check)
{
    verify = verify || check;                        // T297 D17: the setting checks what is read, for every start
    if (fdrive_holder()) {                           // the screen says why the start waits (a boot check that rewrites the drive takes minutes)
        report(cb, ctx, STEP_VERIFY, PROGRESS_NONE, "Waiting for the flash drive (its check runs)");
    }
    FdriveHold hold("a large core start");          // T327: one writer of the flash drive at a time (the boot check, the recovery copy, the F8 actions wait or refuse)
    if (const char *g = stage_guard()) {            // T327 review 2: the staging area holds the flash drive's only copy. Asked after the lock is ours (fix check, B4): a boot check that was
        *why = g;                                   // restoring from DDR2 is done by now, or has failed and left the record, and nothing stages between the question and the staging
        return false;
    }
    g_fast_dropped = false;
    g_wrong = 0;
    memset(p, 0, sizeof(*p));
    p->verify = verify;                              // legacy_restage_app checks the application only when the file was never hashed
    uint32_t t0 = core_cycles();
    if (!core_icap_present()) {
        *why = "no ICAP loader in this bitstream (ID byte is not 0x7A)";
        return false;
    }
    if ((uint32_t)((uintptr_t)tb_legacy_end - (uintptr_t)tb_legacy_start) > TRAMP_SEQ_OFFSET) {
        *why = "internal error: the hand-over code is larger than its slot";
        return false;
    }
    if (report(cb, ctx, STEP_VERIFY, PROGRESS_NONE)) {
        *why = CORE_ABORTED;
        return false;
    }
    FileSource src(path);
    if (!src.ok()) {
        *why = "cannot open the firmware file";
        return false;
    }
    cfw_result_t r = cfw_probe(src, cfw_host_idcode(), p->info);
    if (r != CFW_OK) {
        *why = cfw_result_str(r);
        return false;
    }
    const CfwInfo &ci = p->info;
    printf("[host] legacy: %s%s: bitstream +0x%x len 0x%x, application +0x%x len 0x%x, map %s\n", ci.name, ci.from_cor ? " (.cor)" : "", (unsigned)ci.bit_off,
           (unsigned)ci.bit_len, (unsigned)ci.app_off, (unsigned)ci.app_len, ci.map == CFW_MAP_IDENTITY ? "identity" : "gideon_bl4");

    // T271: a patch (a .txp) brings the application: its bytes and SHA-256 are the patch's, the address map is the entry's (the bitstream decides it); the entry's own
    // application is not read. The patch's header, manifest and sizes are checked again here, from the file as it is now.
    TxpInfo pti;
    struct PatchSrc {
        FileSource *s;
        ~PatchSrc() { delete s; }
    } psrc = { patch ? new FileSource(patch) : 0 };
    if (patch) {
        if (!psrc.s->ok()) {
            *why = "cannot open the patch file";
            return false;
        }
        txp_result_t tr = txp_probe(*psrc.s, pti);
        if (tr != TXP_OK) {
            *why = txp_result_str(tr);
            return false;
        }
    }
    const uint32_t app_len = patch ? pti.app_size : ci.app_len;
    p->stage_len = (app_len + 127) & ~127u;

    // the flash drive
    Flash *fl = get_flash();
    t_flash_address fa;
    if (!fl) {
        *why = "no flash";
        return false;
    }
    memset(&fa, 0, sizeof(fa));
    fl->get_image_addresses(FLASH_ID_FLASHDRIVE, &fa);
    if (fa.id != FLASH_ID_FLASHDRIVE) {
        *why = "no flash drive";
        return false;
    }
    FlashVol fv = { fl, (uint32_t)fa.start };
    FatGeo geo;
    fat_result_t fr = fat_geometry(flash_rd, &fv, &geo);
    if (fr != FAT_OK) {
        *why = fat_result_str(fr);
        return false;
    }
    uint32_t fmtime = 0;
    if (!ci.from_cor) {
        uint32_t fsz;
        if (!hostfs_stat(path, &fsz, &fmtime)) {
            fmtime = 0;
        }
    }
    // T297 D16: an own large core whose application comes from the SD card ([Start] Core program = SD card): only the bitstream goes into the flash, the record names
    // the bitstream alone ("app len 0"), and the start hands over from here. A stock firmware and a patch (a stock firmware's) always take the flash way (T290).
    p->app_sd = app_sd && ci.from_cor && !cfw_vendor(ci) && !patch;
    const uint32_t flash_app_len = p->app_sd ? 0 : p->stage_len;
    char ident[300];
    bool have_ident = legacy_stamp_text(ci, fmtime, ident, sizeof(ident), patch ? pti.app_sha : NULL, p->app_sd) > 0;

    // T297 D14, T358 D1: the record decides, for every start. When it names this core (the identity, the application's length) and both files have the record's lengths and each lie in one run
    // of clusters, the core is in the flash: nothing is read from the SD card but the file's header and manifest (above), nothing is compared, nothing is written. D16 (app_sd):
    // the record names the bitstream alone and only its file is looked at; the application is read from the SD card later (legacy_restage_app).
    FhIo fio;
    memset(&fio, 0, sizeof(fio));
    if (!fh_board_io(&fio)) {
        *why = "no flash drive";
        return false;
    }
    LhFound fnd;
    bool copy_there = false;                         // D17: the record names this core, and its copy is compared below
    if (have_ident) {
        uint32_t t1 = core_cycles();
        LhResult lr = cc_have(fio, ident, ci.bit_len, flash_app_len, &fnd);
        copy_there = lr == LH_HAVE && check;
        if (lr == LH_HAVE && !check) {
            p->in_flash = true;
            p->app_in_ram = false;
            p->flash_addr = fv.start + fnd.bit_addr;
            p->app_addr = fnd.app_addr ? fv.start + fnd.app_addr : 0;
            p->ms_check = ms_since(t1);
            printf(p->app_sd ? "[host] legacy: bitstream in flash (record, one run, checked in %u ms), no flash write; the application comes from the SD card\n"
                             : "[host] legacy: core in flash (record, both files in one run, checked in %u ms), no SD read, no flash write\n", (unsigned)p->ms_check);
            report(cb, ctx, STEP_VERIFY, PROGRESS_NONE, "Checking the flash...");     // T356 D3: nothing is read or written, so no bar
            report(cb, ctx, STEP_STAGE, PROGRESS_NONE);
            report(cb, ctx, STEP_READY, PROGRESS_NONE);
            stage_finish(p, path, t0, fv, geo);
            return true;
        }
        if (!copy_there) {
            printf("[host] legacy: core not in flash: %s; copying it\n", lh_result_str(lr));
        }
    }

    // A miss copies once: each part is read from the SD card once and written to the flash drive, nothing compared before and nothing read back after. A .cor is hashed only when
    // `verify` says it was never hashed (a file started from the browser, not added to the menu): against its manifest's SHA-256, BEFORE the header patch (the patch changes the
    // bytes). A .cfw has no hash and is read once. One bar counts the bytes of the whole copy (below).
    uint32_t t1 = core_cycles();
    uint8_t *bit = (uint8_t *)STAGE_BIT_ADDR;
    // T356 D2: the one bar of the copy counts what it reads (the bitstream, the application) and what it writes (the bitstream, and the application's slot unless it stays on the SD
    // card); the write of a file counts its length, the same bytes the read counted. Equal weight per byte: the same bitstream took 1,680 and 20,938 ms to write on the board (T322 §5.3's logs), so no fixed ratio is true
    g_bar.plan(ci.bit_len, app_len, p->app_sd ? 0 : p->stage_len);
    if (report(cb, ctx, STEP_VERIFY, g_bar.pct(LB_READ_BIT, 0), "Reading the core from the SD card...")) {     // the bar comes up at 0
        *why = CORE_ABORTED;
        return false;
    }
    {
        StageCtx sc_bit = { cb, ctx, LB_READ_BIT, ci.bit_len, NULL, STEP_VERIFY, "Reading the core from the SD card..." };
        SvJob jb = { ci.bit_off, ci.bit_len, bit, chunk, sizeof(chunk), verify && ci.from_cor ? ci.bit_sha : NULL, check && !ci.from_cor, stage_sink, &sc_bit, 3, 1, "bitstream", path, &g_wrong };
        sv_result_t sr = sv_read(src, jb);
        if (sr != SV_OK) {
            *why = sv_why(sr, false);
            if (check && sr == SV_MISMATCH) {
                snprintf(p->check, sizeof(p->check), "the bitstream was read wrong %d times from the medium: not started", g_wrong);
            }
            return false;
        }
    }
    patched(ci, bit);                                            // after the check, before the write: the copy in RAM is what the flash file holds
    {
        uint32_t t2 = core_cycles();
        bool ok = patch ? stage_app(ci, *psrc.s, pti.app_off, app_len, pti.app_sha, patch, LB_READ_APP, cb, ctx, why)   // a .txp is offered from its folder unregistered too: a copy checks it
                        : stage_app(ci, src, ci.app_data, app_len, verify && ci.from_cor ? ci.app_sha : NULL, path, LB_READ_APP, cb, ctx, why, STEP_VERIFY,
                                    "Reading the core from the SD card...", check && !ci.from_cor);
        if (!ok) {
            if (check && g_wrong) {
                snprintf(p->check, sizeof(p->check), "the core was read wrong %d times from the medium: not started", g_wrong);
            }
            return false;
        }
        if (verify && (patch || ci.from_cor)) {
            printf("[host] legacy: application read and checked against its SHA-256 in %u ms\n", (unsigned)ms_since(t2));
        }
    }
    p->ms_read = ms_since(t1);
    printf("[host] legacy: read from the SD card once in %u ms\n", (unsigned)p->ms_read);
    if (report(cb, ctx, STEP_STAGE, g_bar.pct(LB_WRITE_BIT, 0))) {
        *why = CORE_ABORTED;
        return false;
    }
    const uint8_t *img = (const uint8_t *)STAGE_APP_ADDR;
    // T297 D17: the bytes the copy in the flash holds differently from what was read (bit_at, app_at: the volume's offsets), as text; "" when it is right
    struct Compare {
        static bool right(const FhIo &io, uint32_t bit_at, const uint8_t *bit, uint32_t bit_len, uint32_t app_at, const uint8_t *app, uint32_t app_len, char *txt, int cap)
        {
            uint32_t f = 0, n = cc_differs(io, bit_at, bit, bit_len, &f);
            const char *part = "bitstream";
            if (!n && app_len) {
                part = "application";
                n = cc_differs(io, app_at, app, app_len, &f);
            }
            snprintf(txt, cap, n ? "%s copy wrong in %u bytes from 0x%x" : "", part, (unsigned)n, (unsigned)f);
            return n == 0;
        }
    };
    char found[72] = "no copy yet";
    if (copy_there) {
        report(cb, ctx, STEP_VERIFY, PROGRESS_NONE, "Checking the core copy in the flash...");
        const uint32_t t2 = core_cycles();
        if (Compare::right(fio, fnd.bit_addr, bit, ci.bit_len, fnd.app_addr, img, flash_app_len, found, sizeof(found))) {
            p->in_flash = true;
            p->app_in_ram = true;                                // read and checked above: the hand-over from here needs no second read
            p->flash_addr = fv.start + fnd.bit_addr;
            p->app_addr = fnd.app_addr ? fv.start + fnd.app_addr : 0;
            p->ms_check = ms_since(t2);
            snprintf(p->check, sizeof(p->check), "copy right, %d wrong reads from the medium", g_wrong);
            report(cb, ctx, STEP_STAGE, 100);
            report(cb, ctx, STEP_READY, 100);
            stage_finish(p, path, t0, fv, geo);
            return true;
        }
    }
    struct Part {
        const char *name, *path, *msg, *fail_run;
        const uint8_t *data;
        uint32_t len, *addr, *ms;
    } parts[2] = {
        { LEGACY_FILE, LEGACY_PATH, "Copying core to flash: bitstream", "flash drive fragmented: the bitstream does not lie in one run of clusters. Free space on the flash drive",
          bit, ci.bit_len, &p->flash_addr, &p->ms_bit },
        { LEGACY_APP_FILE, LEGACY_APP_PATH, "Copying core to flash: application", "flash drive fragmented: the application file does not lie in one run of clusters. Free space on the flash drive",
          img, p->stage_len, &p->app_addr, &p->ms_app },
    };
    // T358 D1: the order of a copy (cc_copy): the record is destroyed before anything of either slot changes (the fast-start record, which names the files, before that), then the
    // bitstream, the application (D16: not when it stays on the SD card; the slot stays where it is, T327 D1: a start never gives a slot back) and the record last.
    struct PartRun {
        Part *parts;
        const FatGeo *geo;
        FlashVol *fv;
        LegacyPlan *p;
        core_progress_t cb;
        void *ctx;
    } pr = { parts, &geo, &fv, p, cb, ctx };
    struct Writer {
        static bool run(void *c, int k, const char **why)        // T297 D16: the application stays in DDR2 only (cc_copy asks for part 1 only when it goes to the flash)
        {
            PartRun &r = *(PartRun *)c;
            Part &pt = r.parts[k];
            uint32_t t3 = core_cycles();
            if (!write_file(*r.geo, pt.name, pt.data, pt.len, pt.msg, why, r.cb, r.ctx, k == 0 ? LB_WRITE_BIT : LB_WRITE_APP)) {
                return false;
            }
            Scratch sc = locate_file(*r.fv, *r.geo, pt.name, pt.len, pt.addr, why);   // where it lies (the IPROG address) and that it is one run: the chain, not the data
            if (sc != SC_OK) {
                FileManager :: getFileManager()->delete_file(pt.path);       // a file that cannot be started from is not left behind
                if (sc != SC_ERROR) {
                    *why = sc == SC_MISSING ? "the flash file is missing after writing" : pt.fail_run;
                }
                return false;
            }
            *pt.ms = ms_since(t3);
            printf("[host] legacy: %s written in %u ms\n", pt.name, (unsigned)*pt.ms);
            return true;
        }
    };
    CcCopy cc = { have_ident ? ident : NULL, flash_app_len, bit, ci.bit_len, img, Writer::run, &pr };
    const char *rw = "";
    CcCopyResult cr = CC_COPY_FAILED;
    for (int writes = 1;; writes++) {
        fast_drop();
        cr = cc_copy(fio, cc, &rw);
        if (cr == CC_COPY_FAILED) {
            *why = rw;
            return false;
        }
        if (!check) {
            break;
        }
        char now[72];
        report(cb, ctx, STEP_STAGE, 100, "Checking the core copy in the flash...");
        const bool right = Compare::right(fio, p->flash_addr - fv.start, bit, ci.bit_len, p->app_addr - fv.start, img, flash_app_len, now, sizeof(now));
        snprintf(p->check, sizeof(p->check), "%s; written %d times, now %s; %d wrong reads", found, writes, right ? "right" : now, g_wrong);
        if (right) {
            break;
        }
        if (writes == 2) {
            const char *dw = "";
            cc_drop(fio, &dw);                                   // no later start believes this copy
            *why = "the core copy in the flash is wrong after two writes: the flash drive may be damaged";
            return false;
        }
    }
    // the record is the last write: the files are there (both, or the bitstream alone for D16), written from what was read from the SD card
    if (have_ident) {
        if (cr == CC_COPY_OK) {
            printf("[host] legacy: record written\n");
        } else {
            printf("[host] legacy: the record could not be written (%s): the next start copies again\n", rw);
        }
    }
    p->app_in_ram = true;
    report(cb, ctx, STEP_STAGE, 100);
    report(cb, ctx, STEP_READY, 100);                             // the bar stays whole while the core is ready (the hand-over after it is text only)
    stage_finish(p, path, t0, fv, geo);
    return true;
}

// The fall-back of a start that found the core in the flash and could not arm the one-shot or cycle the power: the application is read into the staging area now
// (the slow way of 0.3.1, once). A patch is read from its file again.
#define RESTAGE_MSG "Reading the application for the start from here..."   // under the last step (the panel never goes back): an SD-card start (D16) or a failed power cycle
bool legacy_restage_app(const char *path, LegacyPlan *p, const char **why, core_progress_t cb, void *ctx, const char *patch)
{
    if (p->app_in_ram) {
        return true;
    }
    if (const char *g = stage_guard()) {            // T327 review 2
        *why = g;
        return false;
    }
    const CfwInfo &ci = p->info;
    uint32_t t0 = core_cycles();
    bool ok;
    if (patch) {
        FileSource ps(patch);
        TxpInfo pti;
        if (!ps.ok()) {
            *why = "cannot open the patch file";
            return false;
        }
        txp_result_t tr = txp_probe(ps, pti);
        if (tr != TXP_OK) {
            *why = txp_result_str(tr);
            return false;
        }
        ok = stage_app(ci, ps, pti.app_off, pti.app_size, p->verify ? pti.app_sha : NULL, patch, -1, cb, ctx, why, STEP_JUMP, RESTAGE_MSG);
    } else {
        FileSource s(path);
        if (!s.ok()) {
            *why = "cannot open the firmware file";
            return false;
        }
        ok = stage_app(ci, s, ci.app_data, ci.app_len, p->verify && ci.from_cor ? ci.app_sha : NULL, path, -1, cb, ctx, why, STEP_JUMP, RESTAGE_MSG);
    }
    if (ok) {
        p->app_in_ram = true;
        printf("[host] legacy: application staged for the hand-over from here in %u ms\n", (unsigned)ms_since(t0));
    }
    return ok;
}

// The two clock synthesizers (CDCE913, 0xC8 on the 1V8 and the HDMI bus) to the PLL bytes the firmware's boot ROM writes itself
// (bootloader_u64ii.c init_ext_pll: init_ntsc to the video PLL, init_hdmi_60 to the other one; the video PLL sits on the HDMI bus on
// board rev 0x15, on the 1V8 bus otherwise) - T115 section 3, D8. Our gateware (cdce_i2c.v) runs the video PLL with both output
// dividers at 1; when the boot ROM moves them from 1 to 3, Gideon's 09/10 bitstream comes up with its border one phi cycle right of
// the character grid in about 6 of 7 starts, with the boot ROM's bytes already in place in every start (board, 2026-10-25). The
// application reaches the synthesizers only with CDCE open (app_i2c.v, +8 b1; any scan_enable write clears it): set here, after
// the lock, as the last I2C use before the hand-over.
static const uint8_t init_ntsc[8] = { 0x57, 0x00, 0x03, 0x03, 0x02, 0xD0, 0x22, 0x08 };
static const uint8_t init_hdmi_60[8] = { 0x57, 0x00, 0x01, 0x01, 0x55, 0xF7, 0x82, 0x89 };

// The two writes of legacy_clocks as data: the I2C channel register value and the 8 bytes of each (T290: the fast-start record carries them to the boot ROM).
static void legacy_clock_plan(uint8_t chan[2], uint8_t bytes[2][8])
{
    bool rev15 = (U2PIO_BOARDREV >> 3) == 0x15;
    chan[0] = (uint8_t)(rev15 ? I2C_CHANNEL_HDMI : I2C_CHANNEL_1V8);
    chan[1] = (uint8_t)(rev15 ? I2C_CHANNEL_1V8 : I2C_CHANNEL_HDMI);
    memcpy(bytes[0], init_ntsc, 8);
    memcpy(bytes[1], init_hdmi_60, 8);
}

static void legacy_clocks(void)
{
    volatile uint8_t *scan_reg = (volatile uint8_t *)(U64II_HW_I2C_BASE + 8);   // b0 scan_enable, b1 CDCE open
    uint8_t chan[2], bytes[2][8];
    legacy_clock_plan(chan, bytes);
    i2c->i2c_lock("legacy_clocks");   // the scanner is off (T242 D6, legacy_jump): the lock and the unlock write nothing to +8
    *scan_reg = 0x02;                 // CDCE open, scan_enable 0; it stays so up to the IPROG
    i2c->set_channel(chan[0]);
    int e1 = i2c->i2c_write_block(0xC8, 0x14, bytes[0], 8);
    i2c->set_channel(chan[1]);
    int e2 = i2c->i2c_write_block(0xC8, 0x14, bytes[1], 8);
    i2c->i2c_unlock();
    printf("[host] legacy: clock synthesizers on the boot ROM's PLL bytes (%d, %d)\n", e1, e2);
    vTaskDelay(pdMS_TO_TICKS(20));
}

void legacy_jump(const LegacyPlan *p)
{
    uint32_t code = (uint32_t)((uintptr_t)tb_legacy_end - (uintptr_t)tb_legacy_start);
    printf("[host] legacy handover: %u bytes to 0x%08x, WBSTAR 0x%08x\n", (unsigned)p->stage_len, (unsigned)CFW_APP_ADDR, (unsigned)p->flash_addr);
    uint8_t seq[CFW_IPROG_LEN];
    cfw_iprog_seq(p->flash_addr, seq);

    // T242 D6 (from PR #112): the P7 scanner off. The first command of legacy_clocks() parks it between two transactions
    // (host/app_i2c.v) and it stays parked, so no scanner transaction runs on the I2C bus when the IPROG starts the firmware or
    // the large core (both come here); and the unlock no longer writes +8, so CDCE open stays set as legacy_clocks() left it.
    i2c->enable_scan(false, false);

    legacy_clocks();

    // before the jump: the SD engine (T322 D3) reads and writes the DDR2 by itself and holds the card in a transfer: it ends here, the card is idle when the FPGA is reconfigured
    sd_engine_quiesce();

    // before the jump: pixel layer off, nothing writing into the old memory, no interrupts
    trx_lv_yield_layer();
    HOST_RMII_RX_ENABLE = 0;                         // received frames would land in the heap
    ioWrite8(ITU_IRQ_GLOBAL, 0);
    portDISABLE_INTERRUPTS();
    HOST_WIFI_FLOWCTRL = HOST_WIFI_FLOWCTRL | 0x80;  // ESP32 frames too: soft_reset drops the armed address (uart_dma.vhd rx_addr_valid, rx_dma flush); the module runs on

    // the boot magic: the firmware's boot ROM jumps to the application instead of loading its own from flash. Both words map
    // to themselves under either address map (bits 6:3 of 0xFFF8-0xFFFF are all one).
    volatile uint32_t *jump = (volatile uint32_t *)CFW_BOOT_JUMP_ADDR;
    volatile uint32_t *magic = (volatile uint32_t *)CFW_BOOT_MAGIC_ADDR;
    *jump = CFW_APP_ADDR;
    *magic = CFW_BOOT_MAGIC;
    __asm__ volatile ("fence" ::: "memory");
    (void)*magic;

    memcpy((void *)TRAMPOLINE_ADDR, (const void *)tb_legacy_start, code);
    memcpy((void *)(TRAMPOLINE_ADDR + TRAMP_SEQ_OFFSET), seq, sizeof(seq));
    __asm__ volatile ("fence" ::: "memory");
    (void)*(volatile uint32_t *)(TRAMPOLINE_ADDR + code - 4);                 // posted stores are done
    (void)*(volatile uint32_t *)(TRAMPOLINE_ADDR + TRAMP_SEQ_OFFSET + sizeof(seq) - 4);
    (void)*(volatile uint32_t *)(STAGE_APP_ADDR + p->stage_len - 4);
    ((void (*)(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t))TRAMPOLINE_ADDR)(CFW_APP_ADDR, STAGE_APP_ADDR, p->stage_len,
                                                                                  TRAMPOLINE_ADDR + TRAMP_SEQ_OFFSET, sizeof(seq));
    for (;;) {
    }
}

// ---- T290: the fast start -----------------------------------------------------------------------------------------------------------------
// The record (faststart_rec.h) that tells the boot ROM where the bitstream copy and the application file lie (legacy_stage left both in the flash drive, p.app_addr and p.flash_addr),
// and what to hand over. The application is the staged one (padded and permuted under the address map), so the boot ROM copies it to 0x30000 as it is. Called after legacy_stage
// and before the flash is locked.
bool legacy_fast_arm(const LegacyPlan &p, int kind, const char **why, core_progress_t, void *)
{
    *why = "";
    if (p.stage_len == 0 || p.stage_len > FSR_APP_MAX || p.flash_addr == 0 || p.app_addr == 0) {
        *why = "nothing a fast start can use is staged";
        return false;
    }
    Flash *fl = get_flash();
    if (!fl) {
        *why = "no flash";
        return false;
    }
    FdriveHold hold("a large core start");
    const uint32_t aaddr = p.app_addr;                           // T297: legacy_stage left both files in the flash drive (written, or there already)
    // the hand-over page as legacy_stage left it in DDR2: its non-zero prefix goes into the record (the rest of the 4 KiB is zero by definition)
    const uint8_t *page = (const uint8_t *)HANDOVER_ADDR;
    uint32_t hl = CFW_HANDOVER_BYTES;
    while (hl && page[hl - 1] == 0) {
        hl--;
    }
    hl = (hl + 127) & ~127u;
    if (hl > FSR_HAND_MAX) {
        *why = "the hand-over page is larger than the record holds";
        return false;
    }
    static FastStart f;
    memset(&f, 0, sizeof(f));
    f.kind = (uint8_t)kind;
    f.clocks = true;
    f.bit_addr = p.flash_addr;
    f.bit_len = p.info.bit_len;
    f.app_addr = aaddr;
    f.app_len = p.stage_len;
    f.app_dest = CFW_APP_ADDR;
    f.hand_len = hl;
    memcpy(f.hand, page, hl);
    legacy_clock_plan(f.clk_chan, f.clk);
    static uint8_t rec[FSR_MAX];
    uint32_t n = faststart_encode(f, rec, sizeof(rec));
    if (!n) {
        *why = "the fast-start record breaks a range rule";
        return false;
    }
    FwWriteResult res;
    if (!fw_write_faststart(fl, rec, n, &res)) {
        *why = res.why;
        return false;
    }
    printf("[host] fast start: %s record written (bitstream 0x%x, application 0x%x + 0x%x, hand-over %u bytes, %u erase)\n", kind == FSR_PERSISTENT ? "persistent" : "one-shot",
           (unsigned)f.bit_addr, (unsigned)f.app_addr, (unsigned)f.app_len, (unsigned)hl, (unsigned)res.erases);
    return true;
}

void legacy_fast_clear(void)
{
    Flash *fl = get_flash();
    if (!fl) {
        return;
    }
    FdriveHold hold("the fast-start record");                 // T327: one writer of the flash drive at a time
    FwWriteResult res;
    if (!fw_clear_faststart(fl, &res)) {
        printf("[host] fast start: the record could not be cleared: %s\n", res.why);
    } else if (res.erases) {
        printf("[host] fast start: record cleared\n");
    }
}

// The boot ROM's marker of a fast start (host/bootrom/bootrom.c FS_MARK0 / FS_MARK1, DDR2 0xFF40 / 0xFF44): after a fast start that fell back to this host, or one the
// boot ROM gave up after it had written that form ahead of the used word (the used word did not program, or the clock bytes timed out), it holds FS_MARK0 = 0 and
// FS_MARK1 = ~"FTST"; nothing else in the host application, its loader or the guard blocks (0xFF60-0xFFFF) addresses 0xFF40-0xFF47. A record that cannot be read
// counts as no unused one-shot; the console says so.
#define FSR_MARK_VALUE 0x54535446u
static const char *g_fast_text = "not looked at";
const char *legacy_fast_text(void) { return g_fast_text; }
bool legacy_fast_failed(void)
{
    volatile uint32_t *m = (volatile uint32_t *)0x0000FF40u;
    bool bit_failed = m[0] == 0 && m[1] == ~FSR_MARK_VALUE;
    if (bit_failed) {
        m[1] = 0;
    }
    bool rec_failed = false;
    Flash *fl = get_flash();
    static uint8_t rec[FSR_MAX];
    if (fl && fw_read_faststart(fl, rec, sizeof(rec))) {
        rec_failed = faststart_oneshot_pending(rec, sizeof(rec));
        FastStart fs;
        bool used = false;
        faststart_parse(rec, sizeof(rec), &fs, &used);
        g_fast_text = rec_failed ? "NOT taken: the request is still in the flash" : bit_failed ? "taken, but it fell back to the host" : used ? "taken by the boot ROM" : "none was asked for";
    } else {
        g_fast_text = "the request could not be read";
        printf("[host] fast start: the record could not be read (%s)\n", fl ? "flash read failed" : "no flash");
    }
    printf("[host] fast start: record unused %d, marker %d\n", rec_failed, bit_failed);
    return bit_failed || rec_failed;
}

// A start of a large core on the flash way, a stock firmware or one of ours with Core program = Flash (menu or direct, T290 D7/D9, T297 D8, D16): the one-shot record, then the ESP32 power cycle, so the firmware is configured within a power-on's time and finds the keyboard board
// (T290 P5). Returns only when it did not happen (the record is cleared again): the caller goes on with legacy_jump.
bool legacy_fast_oneshot(const LegacyPlan &p, const char **why, core_progress_t cb, void *ctx)
{
    if (!legacy_fast_arm(p, FSR_ONESHOT, why, cb, ctx)) {
        return false;
    }
    if (!esp_power_cycle(why)) {
        legacy_fast_clear();
        return false;
    }
    printf("[host] fast start: power cycle requested\n");
    for (int i = 0; i < 50; i++) {
        vTaskDelay(pdMS_TO_TICKS(100));                          // the power goes within moments
    }
    printf("[host] fast start: the power did not go within 5 s, starting from here\n");   // T290 S5: no endless wait on a dead ESP32
    legacy_fast_clear();
    *why = "the power cycle did not happen";
    return false;
}
