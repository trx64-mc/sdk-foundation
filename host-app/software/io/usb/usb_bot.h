// The status a USB stick sends after every command (Bulk-Only Transport, the 13 byte CSW), judged for a sector read or write (#540). Pure: no USB, no RTOS.
//
// A stick may deliver less than it was asked for, fill the rest up (often with zeros) and say so in the residue; or it reports a phase error. The driver took both for success. One sector of a
// folder read as zeros is an empty folder, and the next file written there is the only one left (tests/hostapp/test_fatdirgrow.cc).
//
// Some sticks send a residue or a tag that means nothing, and they must go on working. BotStick remembers what was found out about a stick; it lives as long as the stick is plugged in.
// Not seen here: a stick that fills up with something else than zeros. That looks like a residue that means nothing.
#ifndef USB_BOT_H
#define USB_BOT_H
#include <stdint.h>
#include <string.h>

#define BOT_OK     0
#define BOT_FAILED 1        // the command failed: the sense data say why
#define BOT_SHORT  2        // less than asked for, or a phase error: what was transferred must not be used

struct BotStick
{
    bool residue_lies;      // the bytes it called missing were there: its residue means nothing
    bool write_lies;        // it calls every write short: accepted, as before #540
    int  short_writes;      // writes called short, one after the other
    bool tag_lies;          // it answers with the tag of the command before, always
};

static inline uint32_t bot_le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

// READ CAPACITY answers exactly 8 bytes, before any sector is read. All of them there and a residue all the same: this stick's residue means nothing.
static inline void bot_learn_capacity(const uint8_t *csw, int got, BotStick *s)
{
    if (got == 8 && csw[12] == 0 && bot_le32(csw + 8)) {
        s->residue_lies = true;
    }
}

// csw: the 13 bytes, their signature checked. data/len: the buffer and the length asked for, got: what the transfer gave (negative: an error); in: a read.
static inline int bot_judge(const uint8_t *csw, bool in, const uint8_t *data, int got, uint32_t len, BotStick *s)
{
    if (csw[12] == 1) {
        return BOT_FAILED;
    }
    if (csw[12] || got < 0 || (uint32_t)got != len) {
        return BOT_SHORT;           // the buffer still holds older bytes: nothing to learn from
    }
    uint32_t residue = bot_le32(csw + 8);
    if (!in && !residue) {
        s->short_writes = 0;
    }
    if (!residue || residue > len || s->residue_lies || (!in && s->write_lies)) {
        return BOT_OK;
    }
    if (in) {
        for (uint32_t i = len - residue; i < len; i++) {
            if (data[i]) {
                s->residue_lies = true;
                return BOT_OK;
            }
        }
    }
    return BOT_SHORT;
}

// The whole answer. next(csw) fetches another status into the same 13 bytes, false = none came. A status with the tag of the command before is a late one, and this command's is still to come;
// when none comes and everything else is right, the stick always answers like that. Any other foreign tag is let through: there are sticks that do not repeat it.
template <class Next>
static inline int bot_answer(uint8_t *csw, uint32_t tag, bool in, const uint8_t *data, int got, uint32_t len, BotStick *s, Next next)
{
    if (bot_le32(csw + 4) == tag - 1 && !s->tag_lies) {
        uint8_t first[13];
        memcpy(first, csw, 13);
        if (!next(csw)) {
            memcpy(csw, first, 13);
            if (csw[12] == 0 && got >= 0 && (uint32_t)got == len) {
                s->tag_lies = true;
            }
        }
    }
    return bot_judge(csw, in, data, got, len, s);
}

// A write called short, with status 0. Refusing it for good would refuse sticks that work: when the same write comes back short in all its tries, it counts, and so do the ones after it.
static inline bool bot_write_counts(const uint8_t *csw, int got, uint32_t len, int tries, BotStick *s)
{
    if (csw[12] || got < 0 || (uint32_t)got != len) {
        return false;
    }
    if (++s->short_writes >= tries) {
        s->write_lies = true;
    }
    return s->write_lies;
}

#endif
