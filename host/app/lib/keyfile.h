// T360 D17: the file of the board's access key (setloc.h: ui.token, and ui.new while a new one is made). Pure over FoFs (tests/hostapp/test_keyfile.cc).
//   Save: the new key whole into ui.new and read back; ui.token away; ui.new -> ui.token (FatFs cannot rename over a file). Up to the removal the old key is untouched, and a failure ends
//   with it; from the removal on the new key counts, whatever comes after, because
//   Load: takes ui.new when ui.token is missing or holds no key, and finishes the swap.
#ifndef HOST_KEYFILE_H
#define HOST_KEYFILE_H

#include "cfgswap.h"
#include "uic.h"

static inline int keyfile_read(FoFs *fo, const char *path, char *buf, int cap)        // the length, -1: not opened or not read
{
    void *h = fo->open_read(path);
    if (!h) {
        return -1;
    }
    const int n = fo->read(h, buf, (uint32_t)cap);
    fo->close(h);
    return n < 0 ? -1 : n;
}

static inline bool keyfile_save(FoFs *fo, const char *path, const char *fresh, const char *buf, int n)
{
    char back[80];
    FoStat st;
    void *h = fo->open_write(fresh);
    bool ok = h && fo->write(h, buf, (uint32_t)n);
    ok = h && fo->close(h) && ok;
    ok = ok && n < (int)sizeof(back) && keyfile_read(fo, fresh, back, sizeof(back)) == n && !memcmp(back, buf, (size_t)n);
    if (ok && fo->stat(path, &st)) {
        ok = fo->remove(path);
    }
    if (!ok) {
        if (h) {
            fo->remove(fresh);
        }
        return false;
    }
    fo->rename(fresh, path);                             // not done: the next load takes the new key from where it is
    return true;
}

// The length of what the key's file holds, UIC_FILE_BAD: not readable now, -1: there is none (`ready`: the settings medium is there).
static inline int keyfile_load(FoFs *fo, const char *path, const char *fresh, char *buf, int cap, bool ready)
{
    const int n = keyfile_read(fo, path, buf, cap);
    if (n > 0 && uic_key_len(buf, n)) {
        return n;
    }
    if (n < 0 && !(ready && cfgswap_absent_quick(fo, path))) {
        return UIC_FILE_BAD;
    }
    char two[80];
    const int m = keyfile_read(fo, fresh, two, sizeof(two));
    if (m > 0 && m <= cap && uic_key_len(two, m)) {
        if (n < 0 || fo->remove(path)) {
            fo->rename(fresh, path);
        }
        memcpy(buf, two, (size_t)m);
        return m;
    }
    FoStat st;
    return m < 0 && fo->stat(fresh, &st) ? UIC_FILE_BAD : n;
}

#endif
