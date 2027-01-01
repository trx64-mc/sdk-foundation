// T382, T324 D16: the one rule for a question that one RETURN of the board's own keys answers, in the host and in a core. A RETURN less than FMTC_MIN_GAP_MS after the
// question opened, or less than FMTC_REPEAT_MS after the previous one, does not count (typed ahead, or the key repeat of a held key); one that does not count is the
// previous one for the next. The RETURN that opened it is the first previous one. An answer from outside (the web page, the API) is no key and is not asked.
#ifndef COREAPP_RETURNGUARD_H
#define COREAPP_RETURNGUARD_H

#include <stdint.h>

#define FMTC_MIN_GAP_MS    1000      // a RETURN counts only this long after the question opened
#define FMTC_REPEAT_MS     150       // a RETURN this close to the previous one is a key repeat

struct ReturnGuard {
    uint32_t t_open, t_ret;
    void open(uint32_t now) { t_open = t_ret = now; }
    bool counts(uint32_t now)
    {
        const bool ok = (uint32_t)(now - t_open) >= FMTC_MIN_GAP_MS && (uint32_t)(now - t_ret) >= FMTC_REPEAT_MS;
        t_ret = now;
        return ok;
    }
    // A key of the board while a question waits. False: it is an answer "yes" that does not count yet. A key that is no answer starts the second again.
    bool pass(uint32_t now, bool yes, bool no)
    {
        if (yes) {
            return counts(now);
        }
        if (!no) {
            open(now);
        }
        return true;
    }
};

#endif
