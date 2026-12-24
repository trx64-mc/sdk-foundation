// T358 D1: the note which core lies in the flash drive is a record at the end of the bitstream slot (no fullcore.stm file: a file costs the directory and the FAT an erase at
// every step). Pure code (no board, no SD card, no FatFS): the record's bytes, the identity text it carries and the decision over what the flash drive holds. The flash is
// reached through LhIo; tests/hostapp/test_legacyhave.cc and test_corecopy.cc (in test_flashhealth.cc) run it, corecopy.cc binds it to the drive's volume, legacy.cc to the board.
#ifndef HOST_COREREC_H
#define HOST_COREREC_H

#include <stdint.h>

// The identity text of a copy ("cor4o|...\n", legacyhave.h) followed by "app len N\n" (the staged application's length). T297 D14: the record alone says what the two slots hold.
int lh_stamp_build(const char *ident, uint32_t app_len, char *out, int max);
// true when text[0..n) is exactly that text for `ident`.
bool lh_stamp_parse(const char *text, uint32_t n, const char *ident, uint32_t *app_len);

// ---- the record ---------------------------------------------------------------------------------------------------------------------------------
// It lies in the last LH_REC_AREA bytes of the last 4 KiB sector of the bitstream slot (the file's chain, whole clusters): the largest bitstream of the XC7A50T (2,192,012
// bytes) leaves 3,444 bytes in its slot's last sector (XC7A100T: 3,972). A bitstream that reaches into the area has no record (lh_rec_fits): the next start copies again.
//   0  "TCR1"                     magic
//   4  payload length (u32)       = 16 + the text
//   8  bit_addr  (u32)            where the bitstream slot's data starts (the volume's byte offset): a slot that moved does not carry its record along
//  12  app_addr  (u32)            the application slot's (0: the application is not in the flash, D16)
//  16  bit_crc   (u32)            CRC-32 of the first min(4096, bit length) bytes of the bitstream slot as they were written, app_crc the same for the application (0: none)
//  24  the text                   what lh_stamp_build wrote
//      CRC-32 (u32) over everything before it
// The sampled first sectors are what an older host's copy, a person's file copy or a slot made new again changes first (a copy runs front to back).
#define LH_REC_AREA   512u
#define LH_REC_SAMPLE 4096u
#define LH_REC_MAGIC  0x31524354u         // "TCR1"
#define LH_REC_HEAD   24u

uint32_t lh_crc32_update(uint32_t crc, const void *data, uint32_t len);       // zlib CRC-32, start with 0
// Does a bitstream of bit_len bytes leave the record's area free in a slot of slot_bytes?
bool lh_rec_fits(uint32_t slot_bytes, uint32_t bit_len);
// The record for this copy into out[0, LH_REC_AREA) (out is the area as it is programmed: the bytes behind the record are not touched by the caller). Returns its length or -1.
int lh_rec_build(const char *ident, uint32_t app_len, uint32_t bit_addr, uint32_t app_addr, uint32_t bit_crc, uint32_t app_crc, uint8_t *out, uint32_t max);

enum LhRecState { LHR_NONE, LHR_OTHER, LHR_OK };   // no record (no magic, torn, CRC wrong) / a whole record of another identity or place / this one
LhRecState lh_rec_parse(const uint8_t *area, uint32_t n, const char *ident, uint32_t bit_addr, uint32_t app_addr, uint32_t *app_len, uint32_t *bit_crc, uint32_t *app_crc);
// The record's first magic byte is destroyed by programming zeros: true when the area holds a magic (a record, valid or torn) that a destroy has to take away.
bool lh_rec_has_magic(const uint8_t *area, uint32_t n);

// ---- the decision ---------------------------------------------------------------------------------------------------------------------------------
struct LhIo {
    void *ctx;
    bool (*old_stamp)(void *ctx);                                                       // fullcore.stm of an older host is on the drive: the record is not believed (D1)
    bool (*file_info)(void *ctx, int which, uint32_t *size, uint32_t *first);          // which 0 = bitstream file, 1 = application file; false: missing
    int (*contiguous)(void *ctx, uint32_t first, uint32_t size, uint32_t *flash_addr); // 0: one run, *flash_addr set; 1: not one run; -1: read error
    bool (*read_raw)(void *ctx, uint32_t addr, void *buf, uint32_t n);                 // the drive's bytes at an address of contiguous()
    uint32_t csize;                                                                     // bytes per cluster: the slot is whole clusters
};

enum LhResult { LH_HAVE, LH_NO_STAMP, LH_STAMP_OTHER, LH_NO_BIT, LH_NO_APP, LH_BIT_RUN, LH_APP_RUN, LH_IO, LH_OLD_STAMP, LH_NO_ROOM, LH_SLOT_CHANGED };
const char *lh_result_str(LhResult r);

struct LhFound {
    uint32_t bit_addr, app_addr;      // addresses of the two files (LH_HAVE)
};

// "In flash": no older host's stamp file is there, the record names this identity and the application length stage_len and the two slots' places, the two files have the lengths
// bit_len and stage_len each in one run of clusters, and the first sectors of the slots are the ones the record saw. stage_len 0 (T297 D16): only the bitstream slot is looked at.
// Anything else is a result that says what is missing; the caller copies then.
LhResult lh_decide(const LhIo &io, const char *ident, uint32_t bit_len, uint32_t stage_len, LhFound *out);

#endif
