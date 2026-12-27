// T360, #519: the keys of the question "Allow web access?" (the host's hostui.cc confirm_grant, a core's uiapp.cc). Pure: keys and a clock go in, a verdict comes out (tests/hostapp/test_grantask.cc).
//   - only a key of the board itself is an answer: a key that came over the network (a page that has access already, a script) is dropped, or it could let the next browser in;
//   - no key counts in the first GRANTASK_GAP_MS: it was meant for what was on the screen before;
//   - a RETURN within GRANTASK_REPEAT_MS of the one before is the key repeat of a RETURN that is held down (the first repeat comes after 250 to 660 ms): it counts as the one before for the next, so a
//     RETURN pressed before the gap is over and held is never an answer.
#ifndef COREAPP_GRANTASK_H
#define COREAPP_GRANTASK_H

#include <stdint.h>
#include "uic.h"

#define GRANTASK_GAP_MS    1000
#define GRANTASK_REPEAT_MS 700

struct GrantAsk {
    uint32_t t0, t_ret;
    bool have_ret;
};
static inline void grantask_open(GrantAsk *g, uint32_t now)
{
    g->t0 = now;
    g->t_ret = now;
    g->have_ret = true;                         // the RETURN that may have been held when the question came
}
// 1: allowed; -1: refused; 0: no answer
static inline int grantask_key(GrantAsk *g, bool local, bool ret, uint32_t now)
{
    if (!local) {
        return 0;
    }
    const bool repeat = ret && g->have_ret && now - g->t_ret < GRANTASK_REPEAT_MS;
    if (ret) {
        g->t_ret = now;
        g->have_ret = true;
    }
    if (repeat || now - g->t0 < GRANTASK_GAP_MS) {
        return 0;
    }
    return ret ? 1 : -1;
}
static inline bool grantask_over(const GrantAsk *g, uint32_t now) { return now - g->t0 >= UIC_GRANT_MS; }

#endif
