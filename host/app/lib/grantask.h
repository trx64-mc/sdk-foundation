// T360: the keys of the question "Allow web access?" (hostui.cc confirm_grant). Pure: keys and a clock go in, a verdict comes out (tests/hostapp/test_grantask.cc).
//   - only a key of the board itself is an answer: a key that came over the network (a page that has access already, a script) is dropped, or it could let the next browser in;
//   - no key counts in the first FMTC_MIN_GAP_MS: it was meant for what was on the screen before;
//   - a RETURN within FMTC_REPEAT_MS of the one before is the key repeat of a RETURN that is held down, the rule of fmtconfirm.h (T111 D7): it counts as the one before for the next.
#ifndef HOST_GRANTASK_H
#define HOST_GRANTASK_H

#include <stdint.h>
#include "fmtconfirm.h"
#include "uic.h"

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
    const bool repeat = ret && g->have_ret && now - g->t_ret < FMTC_REPEAT_MS;
    if (ret) {
        g->t_ret = now;
        g->have_ret = true;
    }
    if (repeat || now - g->t0 < FMTC_MIN_GAP_MS) {
        return 0;
    }
    return ret ? 1 : -1;
}
static inline bool grantask_over(const GrantAsk *g, uint32_t now) { return now - g->t0 >= UIC_GRANT_MS; }

#endif
