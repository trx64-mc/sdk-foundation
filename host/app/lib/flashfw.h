// The firmware flash layer (T137 D4; the MultiCore update of T152 builds on it, T152 D2): check before the first erase, the write, the read-back.
// Pure code over the Ultimate application's `Flash` class. The layer does not decide WHO may be written (fwrestore.cc does for a restore); it
// guarantees the order: an image exists only after fw_image_seal() was handed a package whose checks passed, and fw_write() refuses an unsealed
// image before it touches the chip. docs/specs/done/T137-host-convert-and-restore.md is the description; the code is the check.
#ifndef HOST_FLASHFW_H
#define HOST_FLASHFW_H

#include <stdint.h>
#include "cor.h"
#include "sha256.h"
#include "faststart_rec.h"
#include "flashregion.h"

class Flash;

// ---- the flash layout, by the running FPGA part (flashregion.h: the 50T table and the 100T table; T49, T53 8.4 P2)
// Every region below is a read of that table, so the numbers follow the part the host runs on. A part that is none of the two gives zeros, nothing fits them and
// fw_flash_check() refuses every write. Use FWR_BIT_SLOT_FULL_MAX / FWR_APP_SLOT_MAX for a buffer that has to hold either part's image.
#define FW_BIT_ADDR        0x000000u
#define FW_BIT_SLOT        (fw_reg().bit_slot)           // the bitstream slot (T265 D2); the recovery slot starts right behind it
#define FW_BIT_SLOT_FULL   (fw_reg().bit_slot_full)      // a whole firmware of Gideon or Commodore (a restore, T137): its bitstream may run over the recovery slot and the record, a clean install of that firmware (T265 D2)
#define FW_RECOVERY_ADDR   (fw_reg().recovery_addr)      // T265 D2: the recovery program (the boot ROM starts it when the application is not the host's own)
#define FW_RECOVERY_SLOT   FWR_RECOVERY_SLOT
#define FW_RECORD_ADDR     (fw_reg().record_addr)        // T265 D2: the guard's record, the one 4 KiB sector behind the recovery slot
#define FW_APP_ADDR        (fw_reg().app_addr)
#define FW_APP_SLOT        (fw_reg().app_slot)           // the application slot, 12-byte record included
// the fast-start record's places (faststart_rec.h gives the offset and the end of the drive; the boot ROM computes the same from the application's address)
#define FSR_SECTOR         (fw_reg().record_addr)                       // the guard's sector the record shares
#define FSR_ADDR           (fw_reg().record_addr + FSR_REC_OFF)         // the record: its second half
#define FSR_FLASH_MIN      (fw_reg().drive_addr)                        // the flash drive starts here
#define FW_REC_HDR         12u
#define FW_SECTOR          4096u
#define FW_PAGE            256u
// the DDR2 staging of the checked package (outside the host's image, the core windows and the trampoline; coreboot.h): the application where a
// core's application waits, the bitstream behind it. A firmware write never runs together with a core start.
#define FW_STAGE_APP       0x03000000u
#define FW_STAGE_BIT       0x03400000u

// ---- checksums and the boot ROM's stamp walk
uint32_t fw_crc32(const void *data, uint32_t len);                        // zlib CRC-32
uint32_t fw_crc32_update(uint32_t crc, const void *data, uint32_t len);   // streaming: start with 0
uint32_t fw_chk(uint32_t c, const void *data, uint32_t len);              // Gideon's calc_checksum, start with 0
// The AXSS stamp (USR_ACCESS write) the boot ROM's walk finds in a bitstream (tools/trx_pkg.py axss); false when there is none.
bool fw_axss(const uint8_t *bit, uint32_t len, uint32_t *value);

// ---- reading a part into the staging buffer while it is hashed
typedef void (*FwStageProgress)(void *ctx, uint32_t done, uint32_t total);
struct FwHash {
    uint32_t crc, chk;
    sha256_t sha;
    uint32_t seen, skip;
};
void fw_hash_begin(FwHash *h, uint32_t skip);                 // skip: leading bytes that are not hashed (a raw image's header)
void fw_hash_feed(FwHash *h, const uint8_t *d, uint32_t n);
void fw_hash_sha_hex(FwHash *h, char out[65]);
// Reads `have` bytes from src at off into dst (n bytes; the rest of n is a zero pad) in chunks, feeding h; polls abort(ctx) per chunk.
// *done_all counts across calls for the progress callback. false: unreadable or aborted.
bool fw_read_part(CorSource &src, uint32_t off, uint8_t *dst, uint32_t n, uint32_t have, FwHash &h, FwStageProgress cb, void *ctx,
                  uint32_t *done_all, uint32_t total_all, bool (*abort)(void *));

// ---- the image
struct FwImage {
    const uint8_t *bit;               // written at FW_BIT_ADDR
    uint32_t bit_len;
    const uint8_t *app;               // written at FW_APP_ADDR: record + data, padded to 4
    uint32_t app_len;
    uint32_t axss;                    // the stamp the bitstream must show in the flash, 0 = none demanded
    uint32_t bit_slot;                // where the bitstream's slot ends: FW_BIT_SLOT, or FW_BIT_SLOT_FULL for fw_image_seal (0 reads as FW_BIT_SLOT)
    uint32_t sealed;                  // FW_SEALED once fw_image_seal() accepted it
};
#define FW_SEALED 0x53454C44u
// The one gate to the write: the caller's checks passed (`checked`), the parts fit their slots and the application record is one the boot ROM
// accepts. Anything else leaves *img unsealed and names the reason. Nothing here touches the flash.
bool fw_image_seal(FwImage *img, bool checked, const uint8_t *bit, uint32_t bit_len, const uint8_t *app, uint32_t app_len, uint32_t axss, const char **why);
// The same gate for an image of ONE part (T152 D5: a .txu may carry only the host app, or only the host): the absent part is NULL / 0. At least one
// part must be present. Such an image goes to fw_write_parts(); fw_write() refuses it (it writes both regions).
bool fw_image_seal_parts(FwImage *img, bool checked, const uint8_t *bit, uint32_t bit_len, const uint8_t *app, uint32_t app_len, uint32_t axss, const char **why);

// The chip the host may write: the type string of the Ultimate application's flash classes. HOSTAPP_EMU_FLASH adds the emulator's chip.
bool fw_chip_ok(const char *type);
// Chip and geometry: 256-byte pages, 4 KiB sectors, erase needed. *type is the chip's name for the page.
bool fw_flash_check(Flash *fl, const char **type, const char **why);
// Whole image against the flash (both regions byte by byte); true when the flash holds exactly it already.
bool fw_flash_equals(Flash *fl, const FwImage &img);
// One region of the image against the flash: the bitstream bytes [0, bit_len) / the application record and data. false for a part the image lacks.
bool fw_flash_equals_bit(Flash *fl, const FwImage &img);
bool fw_flash_equals_app(Flash *fl, const FwImage &img);

enum { FWP_APP = 0, FWP_BIT, FWP_READBACK, FWP_PHASES };
// done/total in sectors (FWP_APP, FWP_BIT) or pages (FWP_READBACK); detail: "erasing" / "programming" / "checking" / "tail".
typedef void (*FwProgress)(void *ctx, int phase, uint32_t done, uint32_t total, const char *detail);

struct FwWriteResult {
    bool ok;
    int phase;                        // where it stopped
    uint32_t sector;                  // the flash address of the sector or page that failed
    const char *why;
    uint32_t erases, programs;        // counted, for the page
    bool started;                     // the first erase was issued: the flash is changed
};
// The write: application first with its first sector erased first and programmed last (descending pages), then the bitstream front to
// back and the rest of its slot erased, every page read back (3 tries), then both regions read back whole and the AXSS stamp walked in the flash.
// Idempotent: a repeat after a failure starts again from the staged image. No cancel exists: the callback cannot stop it. An unsealed image, a chip
// that is not ok or a part that does not fit is refused with started = false, before any erase.
bool fw_write(Flash *fl, const FwImage &img, FwProgress cb, void *ctx, FwWriteResult *res);
// T152: the same write for the parts named in `parts` (FW_PART_*), each of which the image must hold. A part not named is not erased, not
// programmed and not read back as a whole; the region of an unnamed part is never touched (a bench counts erases and programs per region).
#define FW_PART_BIT 1u
#define FW_PART_APP 2u
bool fw_write_parts(Flash *fl, const FwImage &img, uint32_t parts, FwProgress cb, void *ctx, FwWriteResult *res);

// ---- T265: the guard's record and the recovery program (docs/specs/T265/p1-p3-guard-and-recovery.md, 1.2 and 2.6)
// The record, 16 bytes at FW_RECORD_ADDR, the rest of its sector stays 0xFF: "TRXG", the length of the application as written at FW_APP_ADDR (record + data,
// padded to 4: FwImage::app_len), its CRC-32 (zlib), and chk = ~(magic ^ len ^ crc). A page that was only partly programmed fails chk and reads as no record.
#define FW_GUARD_MAGIC     0x47585254u
struct FwGuardRecord {
    uint32_t len, crc;
};
uint32_t fw_guard_chk(uint32_t len, uint32_t crc);
// true when the record is there and its chk agrees
bool fw_read_record(Flash *fl, FwGuardRecord *rec);
// Erases the record's sector and programs the 16 bytes, read back. false: *res says why (started = the erase was issued).
bool fw_write_record(Flash *fl, uint32_t len, uint32_t crc, FwWriteResult *res);
// The recovery image (a Gideon record {dest, length, run}, the data, a CRC-32 trailer over both: tools/rec_trailer.py) as the flash holds it.
bool fw_recovery_equals(Flash *fl, const uint8_t *img, uint32_t len);
// Writes it at FW_RECOVERY_ADDR: header sector last, every page read back, the rest of the slot erased. len at most FW_RECOVERY_SLOT.
bool fw_write_recovery(Flash *fl, const uint8_t *img, uint32_t len, FwWriteResult *res);
// ---- T290: the fast-start record (faststart_rec.h) in the second half of the guard record's sector, FSR_ADDR..FSR_ADDR+0x7FF (0x21F800 on a 50T, 0x3BF800 on a 100T).
// Nothing but this code writes it (and the boot ROM, which programs the used word of a one-shot: bits only go to 0). The guard's 16 bytes
// at FW_RECORD_ADDR share the sector, so every erase here writes the first half back (whatever it holds, only pages that are not blank).
// Reads FSR_MAX bytes of the record place into buf (cap at least FSR_MAX).
bool fw_read_faststart(Flash *fl, uint8_t *buf, uint32_t cap);
// Makes the record place hold rec[0, len): nothing is done when it already does; a blank place is only programmed; otherwise the sector
// is erased and the first half restored. Read back. false: *res says why (started = an erase was issued: the guard's record may be missing until it is rewritten).
bool fw_write_faststart(Flash *fl, const uint8_t *rec, uint32_t len, FwWriteResult *res);
// Removes the record (the sector is erased and the first half restored) unless the place is blank already. res->erases says whether anything was erased.
bool fw_clear_faststart(Flash *fl, FwWriteResult *res);

// ---- T304: the config sectors of a stock firmware (Gideon's, Commodore's), FW_CONFIG_ADDR..0xFFFFFF behind the flash drive (flash.h FLASH_ID_CONFIG of the
// 50T and the 100T board: 0xFE8000, 0x18000, the same on both). Every stock firmware keeps its settings there; the host keeps them per core (cfgseesaw.h).
#define FW_CONFIG_ADDR     FSR_FLASH_END
#define FW_CONFIG_LEN      0x18000u      // 24 sectors of 4 KiB, 98,304 bytes
// The FW_CONFIG_LEN bytes as the flash holds them into buf. false: a page could not be read.
bool fw_read_config(Flash *fl, uint8_t *buf);
// Makes the config sectors hold img[0, FW_CONFIG_LEN) (img NULL: erased, 0xFF). Sector by sector: one that holds it already is not touched, one that is not blank
// is erased, its pages that are not blank are programmed and read back (3 tries). res->erases and res->programs count what was done (both 0: nothing was written).
// false: *res says why; the sectors may then hold a mix of old and new (cfgseesaw.cc makes sure nothing saves such a mix as a core's settings).
bool fw_write_config(Flash *fl, const uint8_t *img, FwWriteResult *res);

// The application as the flash holds it: its record is read, checked as fw_image_seal_parts does, the CRC-32 of the whole image is made while it is read.
// *len is the image length (record + data padded to 4, the number the guard's record keeps). false: nothing valid there.
bool fw_flash_app_crc(Flash *fl, uint32_t *len, uint32_t *crc);
// The same record's length alone, from its header page (no CRC, no shared buffer); false when the record is not a valid application.
bool fw_flash_app_len(Flash *fl, uint32_t *len);

#endif
