// Starting a full firmware from a .cfw or a large .cor (T115 D2-D4): the host checks the image, keeps the bitstream of the FPGA it runs on in ONE file in the flash drive, and,
// on the flash way, the application in a second one (T297: not copied again when the stamp and the lengths say the core is there); that way starts by the one-shot record and
// the power cycle. T297 D16, an own large core with [Start] Core program = SD card, and any start whose power cycle cannot be done: the application is staged in DDR2 under the
// right address map and the host hands over with an ICAP IPROG whose WBSTAR is the bitstream file's flash address. A full firmware does not return; an own core may come
// back by an IPROG (Return to host menu).
// The parsing (cfw.h) and the cluster walk (fatwalk.h) are pure and benched; this file is the board half.
#ifndef HOST_LEGACY_H
#define HOST_LEGACY_H

#include <stdint.h>
#include "coreboot.h"          // core_progress_t, the STEP_* numbers
#include "cfw.h"
#include "legacyhave.h"     // legacy_stamp_text (T297: pure); the record and the decision are corerec.h (T358)

#define LEGACY_DIR   "/Flash/legacy"
#define LEGACY_FILE  "fullcore.bit"
#define LEGACY_APP_FILE "fullcore.app"      // T290: the staged application beside the bitstream copy, one run of clusters (the boot ROM copies it from the flash)

struct LegacyPlan {
    CfwInfo info;
    uint32_t flash_addr;       // where the bitstream file (fullcore.bit) starts in the SPI flash
    uint32_t app_addr;         // T297: where the application file starts in the SPI flash (fullcore.app)
    uint32_t stage_len;        // the staged application, rounded up to 128 bytes
    bool in_flash;             // T297 1b: the core was in the flash already: nothing was read from the SD card or written
    bool app_in_ram;           // the application is staged in DDR2 for legacy_jump (1a); false in 1b: legacy_restage_app stages it when the hand-over from here is needed
    bool verify;               // the file was never hashed (legacy_stage's verify): legacy_restage_app checks the application against its SHA-256 too
    bool app_sd;               // T297 D16: an own core whose application is started from the SD card: only the bitstream is in the flash, no one-shot record
    uint32_t ms_check;         // 1b: the stamp, the lengths and the clusters of both files
    uint32_t ms_read;          // 1a: the parts read from the SD card (once)
    uint32_t ms_bit, ms_app;   // 1a: each file written to the flash drive
    uint32_t ms_total;         // the whole staging
    uint32_t free_run;         // the longest run of free clusters in the flash drive after the staging (0: not read)
    uint32_t cluster;          // bytes per cluster of the flash drive
    char check[150];           // T297 D17: what the check found, for the start log ("": the setting is off); set on a failure too
};

// Brings the flash drive up to date for a start (T297 D14, every start alike): when the stamp names this core and both files have the stamp's lengths and each lie in one run
// of clusters, nothing is read from the SD card but the file's header and manifest, and nothing is compared or written (in_flash). Otherwise the core is copied once: each part
// is read from the SD card once and written, with no compare before and no read-back after, and the stamp is written last. The steps, as for core_progress_t: STEP_VERIFY the read
// from the SD card, STEP_STAGE the copy to the flash (its own label through the progress message), STEP_READY the end of the staging. On failure *why says what is wrong and
// nothing has been handed over.
// path is a .cfw or a large .cor (T115 section 7; cfw_probe reads both, the start is the same). verify: the file was never hashed (started from the browser, not added to the
// menu): a .cor is then checked against the SHA-256 of its manifest while it is read (before the header patch). Otherwise nothing is hashed; a .cfw has no hash and is never checked.
// patch (T271): the path of a .txp; its application is staged instead of the entry's own (the entry still brings the bitstream and the address map). The SHA-256 of the
// patch's application (from its manifest) is part of the stamp's identity; a copy checks the patch's application against it (a .txp is offered from its folder unregistered too).
// app_sd (T297 D16, [Start] Core program = SD card): for an own large .cor (not a stock firmware, no patch) only the bitstream is written and stamped (app_sd in the plan);
// the start then hands over from here with the application read from the SD card.
// check (T297 D17, [Start] Check the core copy = On): the record alone is not believed. The core is read from its medium against its SHA-256 (a .cfw, which has none, is read twice), up to
// three times, and the copy in the flash is compared with it: right -> no write; wrong, or no copy yet -> written and compared, at most twice. plan.check says what was found.
bool legacy_stage(const char *path, LegacyPlan *p, const char **why, core_progress_t cb, void *ctx, bool verify = false, const char *patch = 0, bool app_sd = false, bool check = false);

// T297 D5, D16: the application into the staging area, for a start that found the core in the flash (app_in_ram false) and hands over from here: every SD-card start of an own
// core whose bitstream is in the flash, and a flash-way start whose power cycle could not be done. The same patch as legacy_stage got.
bool legacy_restage_app(const char *path, LegacyPlan *p, const char **why, core_progress_t cb, void *ctx, const char *patch = 0);

// T290 (docs/specs/done/T290-stock-fast-start.md): a firmware started from the power-on instead of from this running host, by the boot ROM.
// legacy_fast_arm writes the fast-start record (kind FSR_ONESHOT: the next power-on only; D9: the host arms no FSR_PERSISTENT any more) over the two files legacy_stage
// left in the flash drive. T297 D8: every large core on the flash way (a stock firmware always; an own core with Core program = Flash, D16). Call it after legacy_stage, before the flash is locked. false: *why says why; the start can go on as before (legacy_jump).
bool legacy_fast_arm(const LegacyPlan &p, int kind, const char **why, core_progress_t cb, void *ctx);
// Removes the record (nothing is erased when there is none).
void legacy_fast_clear(void);

// T290 D9: true when a fast start failed at this boot: an unused one-shot record is still in the flash (the boot ROM refused it), or the boot ROM's DDR2 marker says the
// bitstream copy did not come up and the FPGA fell back to this host, or the boot ROM stopped after it began to mark the one-shot used. The marker is cleared by the
// call; the record is not (the caller clears it with legacy_fast_clear). T297 D15: an own core that ran and came back by an IPROG (Return to host menu) leaves the same marker
// in DDR2; the core's menu request tells the two apart (directboot_decide).
bool legacy_fast_failed(void);
// T383 D9: what legacy_fast_failed found, for the start log: whether the board came up with the start that was asked for by the last power cycle.
const char *legacy_fast_text(void);
// A start of a large core on the flash way (menu or direct): arms a one-shot and asks the ESP32 for the power cycle. Does not return when the request went out; false (record cleared) when it did not.
bool legacy_fast_oneshot(const LegacyPlan &p, const char **why, core_progress_t cb, void *ctx);

// Hands over: interrupts and network off, boot magic, trampoline, copy of the application to 0x30000, IPROG. Does not return.
void legacy_jump(const LegacyPlan *p) __attribute__((noreturn));

#endif
