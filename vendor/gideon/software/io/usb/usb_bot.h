// The status a USB stick sends after every command (Bulk-Only Transport, the 13 byte CSW), judged for a sector read or write (#540). Pure: no USB, no RTOS.
//
// A stick may deliver less than it was asked for, fill the rest up (often with zeros) and say so in the residue; or it reports a phase error. The driver took both for success. One sector of a
// folder read as zeros is an empty folder, and the next file written there is the only one left (tests/hostapp/test_fatdirgrow.cc).
//
// Some sticks send a residue that means nothing. Such a stick gives itself away: the bytes it says are missing hold data. `lies` remembers that (one per stick); from then on its residue is ignored.
// The first sector a volume is recognised by ends in 55 AA, so it shows at the first read.
#ifndef USB_BOT_H
#define USB_BOT_H
#include <stdint.h>

#define BOT_OK     0
#define BOT_FAILED 1        // the command failed: the sense data say why
#define BOT_SHORT  2        // less than asked for, or a phase error: what was transferred must not be used
#define BOT_STALE  3        // the status of the command before this one: the status of this one is still to come

static inline uint32_t bot_le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

// csw: the 13 bytes, their signature checked. tag: of the command, as sent. data/len: the buffer and the length asked for; in: a read.
static inline int bot_judge(const uint8_t *csw, uint32_t tag, bool in, const uint8_t *data, uint32_t len, bool *lies)
{
    if (bot_le32(csw + 4) == tag - 1) {
        return BOT_STALE;           // any other foreign tag is let through: there are sticks that do not repeat it
    }
    if (csw[12] == 1) {
        return BOT_FAILED;
    }
    if (csw[12]) {
        return BOT_SHORT;
    }
    uint32_t residue = bot_le32(csw + 8);
    if (!residue || residue > len || *lies) {
        return BOT_OK;
    }
    if (in) {
        for (uint32_t i = len - residue; i < len; i++) {
            if (data[i]) {
                *lies = true;
                return BOT_OK;
            }
        }
    }
    return BOT_SHORT;
}

#endif
