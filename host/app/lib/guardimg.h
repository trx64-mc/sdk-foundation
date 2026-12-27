// T265 P2: what the recovery program takes for a host application (hostrecovery.bin from a stick or the SD card, or the flash copy /Flash/trx/hostrecovery.app): header-only and free of every dependency, so the recovery program
// (host-app/software/hostrecovery/recovery.cc) and tests/hostapp/test_guard.cc run the very same rule. The rule is the one fw_image_seal_parts takes from the boot
// ROM (tools/trx_pkg.py check_app_record) plus: the file is exactly the record and its data padded to 4, nothing behind it.
#ifndef HOST_GUARDIMG_H
#define HOST_GUARDIMG_H

#include <stdint.h>
#include "flashregion.h"

// the numbers the recovery program shares with the application (guard.h, flashfw.h); guard.cc asserts they are the same
#define GUARDIMG_BLK_ADDR        0x0000FF60u      // GUARD_BLK_ADDR: the recovery block is its first 8 words
#define GUARDIMG_RECOVERY_MAGIC  0x31564352u      // GUARD_RECOVERY_MAGIC "RCV1"
#define GUARDIMG_REJECTED_MAGIC  0x58564352u      // "RCVX": host/hoststub/hoststub.c, the image that the recovery program started from the block's medium did not unpack (T355)
#define GUARDIMG_RECORD_MAGIC    0x47585254u      // FW_GUARD_MAGIC "TRXG"
// The record's address and the application slot follow the FPGA part (flashregion.h, T53 8.4 P2): guardimg_record_addr() / guardimg_app_slot() read the running part, the
// source of its capability word is set by the program (the recovery program: fw_caps_source_ref() = getFpgaCapabilities). 0 for no supported part: nothing is accepted.
static inline uint32_t guardimg_record_addr(void) { return fw_reg().record_addr; }
static inline uint32_t guardimg_app_slot(void) { return fw_reg().app_slot; }

static inline uint32_t guardimg_le32(const uint8_t *p) { return p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }

// The first medium of the search (recovery.cc: 1 flash copy, 2 flash copy's new file, 3 SD card, 4 USB): 1, or the one behind the medium whose image did not unpack. The USB
// sticks are always searched: another stick can be put in. Which stick it was is in word 6 of the block (guardimg_usb_after).
static inline int guardimg_first_medium(uint32_t magic, uint32_t medium)
{
    return magic == GUARDIMG_REJECTED_MAGIC && medium >= 1 && medium < 4 ? (int)medium + 1 : magic == GUARDIMG_REJECTED_MAGIC && medium == 4 ? 4 : 1;
}

// T360: the sticks. The block's word 6 is the number of the USB volume ("Usb1" -> 2: number + 1, 0 = not a stick) the image came from. When that image did not unpack, the search goes on
// with the volumes behind it first; only when GUARDIMG_USB_WAIT_MS brought none (a stick is found some seconds after the start), it begins at the first one again.
#define GUARDIMG_USB_WAIT_MS 8000u
static inline uint32_t guardimg_usb_after(uint32_t magic, uint32_t medium, uint32_t vol) { return magic == GUARDIMG_REJECTED_MAGIC && medium == 4 && vol < 256 ? vol : 0; }
// The number + 1 of a volume's name ("Usb0" -> 1, "Usb0/Part2" -> 1); 0: no stick.
static inline uint32_t guardimg_usb_number(const char *n)
{
    if (!n || (n[0] | 32) != 'u' || (n[1] | 32) != 's' || (n[2] | 32) != 'b' || n[3] < '0' || n[3] > '9') {
        return 0;
    }
    uint32_t v = 0;
    for (const char *p = n + 3; *p >= '0' && *p <= '9' && v < 100; p++) {
        v = v * 10 + (uint32_t)(*p - '0');
    }
    return v + 1;
}
static inline bool guardimg_usb_try(uint32_t number, uint32_t after, uint32_t waited_ms) { return number && (number > after || waited_ms >= GUARDIMG_USB_WAIT_MS); }

// hdr: the first 12 bytes of the file, file_size: its length. true and *total = 12 + padded length when it is an application the host may start.
static inline bool guardimg_ok(const uint8_t *hdr, uint64_t file_size, uint32_t *total)
{
    const uint32_t slot = guardimg_app_slot();
    uint32_t dest = guardimg_le32(hdr), len = guardimg_le32(hdr + 4), run = guardimg_le32(hdr + 8);
    if (len == 0 || len > slot - 12u || (dest & 3) || dest < 0x10000u || dest > 0x04000000u - len || run < dest || run >= dest + len) {
        return false;
    }
    uint32_t t = 12u + ((len + 3u) & ~3u);
    if (file_size != t) {
        return false;
    }
    *total = t;
    return true;
}

#endif
