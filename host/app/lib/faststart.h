// T290: the fast-start record as the host application writes and checks it (the byte layout is faststart_rec.h, which the boot ROM
// reads). Pure code: no flash, no board; tests/hostapp/test_faststart.cc runs it natively.
#ifndef HOST_FASTSTART_H
#define HOST_FASTSTART_H

#include <stdint.h>
#include "faststart_rec.h"

struct FastStart {
    uint8_t kind;                       // FSR_PERSISTENT or FSR_ONESHOT
    bool clocks;                        // the clock bytes are valid
    uint32_t bit_addr, bit_len;         // the bitstream copy
    uint32_t app_addr, app_len, app_dest;
    uint32_t hand_len;                  // bytes of hand[] (a multiple of 128, at most FSR_HAND_MAX)
    uint8_t clk_chan[2];
    uint8_t clk[2][8];
    uint8_t hand[FSR_HAND_MAX];
};

enum FsResult { FS_OK = 0, FS_SHORT, FS_MAGIC, FS_VERSION, FS_CRC, FS_USED, FS_RANGE };

const char *faststart_result_str(FsResult r);

// The range rules the boot ROM applies as well (addresses, lengths) and the kind; FS_OK or FS_RANGE. Both kinds pass here; the boot ROM takes a one-shot
// only (T290 D9, bootrom.c fast_start).
FsResult faststart_check(const FastStart &f);

// Writes the record to out (cap at least FSR_HDR + f.hand_len); returns its length, 0 when f breaks a range rule or cap is too small. The used word is erased (0xFFFFFFFF).
uint32_t faststart_encode(const FastStart &f, uint8_t *out, uint32_t cap);

// Reads n bytes (at least the header) as the boot ROM does: magic, version, CRC, ranges; a one-shot whose used word is not 0xFFFFFFFF is FS_USED. A
// persistent record parses FS_OK here; the boot ROM refuses it (D9).
// *used is set (true) when the used word says so, whatever the result.
FsResult faststart_parse(const uint8_t *in, uint32_t n, FastStart *out, bool *used = 0);

// True when the bytes hold a one-shot record the boot ROM has not marked used (magic, kind, used word not 0; not the CRC or the ranges: a record the boot ROM refused for them is still there).
bool faststart_oneshot_pending(const uint8_t *in, uint32_t n);

// zlib CRC-32 as the record uses it (start with 0)
uint32_t faststart_crc32(uint32_t crc, const uint8_t *p, uint32_t n);

// The bytes the record's CRC covers are the header's first FSR_CRC_HDR bytes then the hand-over bytes.
uint32_t faststart_crc(const uint8_t *rec, uint32_t hand_len);

#endif
