// T356 D2: the one bar of a core's copy to the flash drive. It counts the bytes legacy_stage reads from the SD card (the bitstream, then the application) and writes to the
// flash drive (the bitstream, then the application's slot; the application stays off the flash when it is read from the SD card), each byte once, equal weight.
// A value is the running sum in percent: the phases follow each other and a phase's byte count only rises, so the value never falls.
#ifndef HOST_LEGACY_BAR_H
#define HOST_LEGACY_BAR_H

#include <stdint.h>

enum LegacyBarPhase { LB_READ_BIT = 0, LB_READ_APP, LB_WRITE_BIT, LB_WRITE_APP };

struct LegacyBar {
    uint64_t base[4];            // the bytes counted before each phase
    uint64_t all;                // the bytes counted in all

    // bit_len: the bitstream's length; app_len: the application's bytes read; write_app: the application's bytes written (0 when it stays on the SD card)
    void plan(uint32_t bit_len, uint32_t app_len, uint32_t write_app)
    {
        base[LB_READ_BIT] = 0;
        base[LB_READ_APP] = bit_len;
        base[LB_WRITE_BIT] = (uint64_t)bit_len + app_len;
        base[LB_WRITE_APP] = base[LB_WRITE_BIT] + bit_len;
        all = base[LB_WRITE_APP] + write_app;
    }
    // `done` bytes of the phase are counted: 0 .. 100
    int pct(int phase, uint64_t done) const
    {
        const uint64_t at = base[phase] + done;
        return all == 0 ? 0 : at >= all ? 100 : (int)(at * 100 / all);
    }
};

#endif
