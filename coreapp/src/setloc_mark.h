// T358 D13: the update occasion of the MultiCore host, as the updater marks it (vendor update_trx.cc, mark_update_occasion): [Setup] Wizard=update in host.cfg, where the settings pointer
// says host.cfg lies. Header only, on the settings block's SetIo (setloc.h), so the updater (fm_setio.cc over its FileManager) and the unit test (tests/coreapp/test_setloc_mark.cc over a
// map) run the same code. The caller has read the pointer and waited for its medium (setloc_start / fm_setloc_ensure) before.
#ifndef COREAPP_SETLOC_MARK_H
#define COREAPP_SETLOC_MARK_H

#include "setloc.h"
#include "cfgfile.h"

enum SetMarkResult {
    SETMARK_DONE = 0,         // the line is in host.cfg, read back
    SETMARK_NO_FILE,          // host.cfg is not there: the host's first start makes it and plays the new installation's flow (nothing to mark, nothing written)
    SETMARK_NO_MEDIUM,        // the settings live on a card or stick that is not there (missing, or two media with one serial): NOTHING is written, anywhere; the update tour is lost
    SETMARK_READ_FAIL,        // host.cfg is there and could not be read whole
    SETMARK_WRITE_FAIL        // the line did not fit, or the file did not read back the same
};

// `buf` holds `max` bytes (host.cfg is at most 8 KiB, coreapp/src/hostcfg.h HOSTCFG_MAX).
static inline SetMarkResult setloc_mark_wizard_update(SetIo &io, char *buf, int max)
{
    if (setloc_medium() != SETM_FLASH && setloc_state() != SETS_THERE) {
        return SETMARK_NO_MEDIUM;
    }
    int n = setloc_load(io, SETF_HOST_CFG, buf, max - 1);
    if (n == -1) {
        return SETMARK_NO_FILE;
    }
    if (n < 0 || n >= max - 1) {          // unreadable, or as long as the buffer: a file that may be cut is not marked
        return SETMARK_READ_FAIL;
    }
    int len = n;
    buf[len] = 0;
    if (!cfgfile_set(buf, &len, max, "Setup", "Wizard", "update") || !setloc_save(io, SETF_HOST_CFG, buf, len)) {
        return SETMARK_WRITE_FAIL;
    }
    return SETMARK_DONE;
}

#endif
