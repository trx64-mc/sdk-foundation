// T297 S6: the start panel's draw rate. One LVGL pass on the board takes up to 2-9 s (startlog.txt), and the staging runs in the same task, so the panel is drawn at most
// every START_UPDATE_MS, forced draws (a step change) included. An urgent draw (the first picture, the failure text, the last one before the hand-over) is never held back.
// A held-back change is not lost: the state is in the panel's variables, the next due draw shows the one that is current then. Pure, benched (tests/hostapp/test_hostui_start.cc).
#ifndef HOST_DRAWGATE_H
#define HOST_DRAWGATE_H

#include <stdint.h>

#define START_UPDATE_MS 500u

struct DrawGate {
    uint32_t last;       // the time of the last draw (ms)
    uint32_t draws;      // how many draws were let through
};

static inline bool dg_due(DrawGate &g, uint32_t now, bool urgent)
{
    if (!urgent && now - g.last < START_UPDATE_MS) {
        return false;
    }
    g.last = now;
    g.draws++;
    return true;
}

#endif
