// T358 D1: the flash drive's side of the core record (corerec.h): where the record lies (the bitstream slot's last sector), the decision over the drive, the order of a copy, and the
// slot data written over in place by sector. Pure code over FhIo (flashhealth.h): tests/hostapp/test_flashhealth.cc runs it over the real FatFS on a RAM disk that loses the power.
//
// The order of a copy (legacy.cc): cc_begin (the record is destroyed, an older host's stamp file goes) - the bitstream slot - the application slot (when it goes to the flash) -
// cc_finish (the record). A record is believed only after all of it was programmed and read back; every earlier step leaves none.
// One erase per 4 KiB sector and copy: the slot data of a slot that exists is written by cc_inplace_write (erase and program of its sectors, no directory entry and no FAT entry is
// written: FatFS is not asked), the record is programmed into the blank rest of the last sector (or, when the data did not reach that sector, that sector is erased once).
#ifndef HOST_CORECOPY_H
#define HOST_CORECOPY_H

#include "flashhealth.h"
#include "corerec.h"

// "In flash" (lh_decide) over the drive: no stamp file of an older host, the record in the bitstream slot, both slots in one run. Addresses in *out are the volume's byte offsets.
LhResult cc_have(const FhIo &io, const char *ident, uint32_t bit_len, uint32_t stage_len, LhFound *out);

// The record is destroyed (its magic programmed to zeros: no erase): true when none is left. false: it could not be (*why), nothing else was changed.
bool cc_drop(const FhIo &io, const char **why);
// The first step of a copy: cc_drop, then fullcore.stm (an older host's) is removed so that the state is clean again when the copy ends.
bool cc_begin(const FhIo &io, const char **why);
// The last step of a copy: the record for `ident` and the application length app_len (0: the application stays on the SD card, D16) over the two slots as they lie now.
// bit/bit_len and app (app_len bytes) are what was written (the sampled first sectors and, when the data did not reach the last sector, its content come from them).
// false: no record was written (the bitstream leaves no room, a slot is not one run, the flash refused): the next start copies again; *why says why.
bool cc_finish(const FhIo &io, const char *ident, uint32_t app_len, const uint8_t *bit, uint32_t bit_len, const uint8_t *app, const char **why);

// The order of a copy as one function (legacy.cc calls it with the board's slot writer; the bench with fh_write_slot): cc_begin, write(0) the bitstream slot, write(1) the application
// slot when app_len is not 0, cc_finish. CC_COPY_FAILED: a step failed (*why), the record is gone; CC_COPY_NO_RECORD: the slots are written, the record could not be (*why): the core is
// usable now and the next start copies again; CC_COPY_OK.
enum CcCopyResult { CC_COPY_FAILED = 0, CC_COPY_NO_RECORD, CC_COPY_OK };
struct CcCopy {
    const char *ident;                                         // 0: no record is written (the slots only)
    uint32_t app_len;                                          // bytes of the application in the flash (0: it stays on the SD card, D16)
    const uint8_t *bit;
    uint32_t bit_len;
    const uint8_t *app;
    bool (*write)(void *ctx, int part, const char **why);     // part 0: the bitstream slot, 1: the application slot
    void *ctx;
};
CcCopyResult cc_copy(const FhIo &io, const CcCopy &c, const char **why);

// T297 D17: how many of data's len bytes the volume holds differently from byte offset `off` on; *first is the first one's place in data. A drive that cannot be read differs in all of them.
uint32_t cc_differs(const FhIo &io, uint32_t off, const uint8_t *data, uint32_t len, uint32_t *first);

// Writes data[0, len) at the volume's byte offset `off` of a slot of slot_bytes by sector (a page that does not take is tried again, then the write fails) (erase, program the pages that hold data). false with *attempted = false: this drive or offset cannot be written so
// (no FhRaw, not sector aligned): nothing was done, the caller writes through FatFS. Otherwise true / false = written / failed (*why).
bool cc_inplace_write(const FhIo &io, uint32_t off, uint32_t slot_bytes, const uint8_t *data, uint32_t len, fh_wprogress_t prog, void *pctx, bool *attempted, const char **why);

#endif
