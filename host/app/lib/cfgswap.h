// T360: reading and replacing one small text file (a core's settings, a config) so that neither a failed read nor a power cut loses it. Pure over FoFs (tests/hostapp/test_cfgswap.cc).
//   Reading tells three things apart that all look like "no text": the file is not there, it is too large, it is there (or may be) and cannot be read now. Only the first may be
//   answered with a new file; the caller that writes over the others would replace the whole file by the one line it has.
//   Replacing: <name>.tmp whole, <name>.cfg -> <name>.bak, <name>.tmp -> <name>.cfg, <name>.bak away (FatFs cannot rename over a file). A cut between the renames leaves no <name>.cfg:
//   the next read puts it right (cfgswap_settle). A <name>.bak without <name>.cfg is the proof that <name>.tmp was whole.
#ifndef HOST_CFGSWAP_H
#define HOST_CFGSWAP_H

#include "fileops.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

enum { CFGSWAP_ABSENT = -1, CFGSWAP_LARGE = -2, CFGSWAP_BAD = -3 };

static inline bool cfgswap_names(const char *path, char tmp[300], char bak[300])
{
    const int pl = (int)strlen(path);
    if (pl < 5 || pl >= 300 || strcasecmp(path + pl - 4, ".cfg")) {
        return false;
    }
    memcpy(tmp, path, (size_t)pl - 4);
    memcpy(bak, path, (size_t)pl - 4);
    memcpy(tmp + pl - 4, ".tmp", 5);
    memcpy(bak + pl - 4, ".bak", 5);
    return true;
}

// What a cut replace left is put right: the new text, else the old one. True when the file is there now because of it.
static inline bool cfgswap_settle(FoFs *fo, const char *path)
{
    char tmp[300], bak[300];
    FoStat st;
    if (!cfgswap_names(path, tmp, bak) || fo->stat(path, &st) || !fo->stat(bak, &st) || st.dir) {
        return false;
    }
    if (fo->stat(tmp, &st) && !st.dir && fo->rename(tmp, path)) {
        fo->remove(bak);
        return true;
    }
    return fo->rename(bak, path);
}

// The file is certainly not there: its folder is read and does not have it, or the folder itself is certainly not there. A medium that does not answer says neither.
static inline bool cfgswap_absent(FoFs *fo, const char *path)
{
    char dir[300];
    snprintf(dir, sizeof(dir), "%s", path);
    FoStat st;
    for (;;) {
        char *sl = strrchr(dir, '/');
        if (!sl || sl == dir) {
            return false;
        }
        *sl = 0;
        if (fo->dir_entries(dir) >= 0) {
            return !fo->stat(path, &st);
        }
        if (fo->stat(dir, &st)) {
            return false;
        }
    }
}

// The same for a file that is looked for again and again: when the folder of the file is there, the answer costs a look-up and not a listing; so a folder with a damaged entry counts as read.
static inline bool cfgswap_absent_quick(FoFs *fo, const char *path)
{
    char dir[300];
    FoStat st;
    snprintf(dir, sizeof(dir), "%s", path);
    char *sl = strrchr(dir, '/');
    if (!sl || sl == dir) {
        return false;
    }
    *sl = 0;
    return fo->stat(dir, &st) && st.dir ? !fo->stat(path, &st) : cfgswap_absent(fo, path);
}

// May a new file take this name: 1 yes, 0 there is one (also one that a cut replace left, put right here), -1 nobody knows: the folder could not be read to its end.
static inline int cfgswap_free(FoFs *fo, const char *path)
{
    FoStat st;
    cfgswap_settle(fo, path);
    return fo->stat(path, &st) ? 0 : cfgswap_absent(fo, path) ? 1 : -1;
}

// Removes a file: 1 it is gone now, 0 there was none (for certain), -1 it is there or may be: the medium is out, busy or write protected.
static inline int cfgswap_remove(FoFs *fo, const char *path)
{
    FoStat st;
    if (fo->stat(path, &st)) {
        return fo->remove(path) ? 1 : -1;
    }
    return cfgswap_absent(fo, path) ? 0 : -1;
}

// The text of a file, with a 0 behind it and `extra` bytes of room (free() it). Null: *len says why, one of the three above.
static inline char *cfgswap_read(FoFs *fo, const char *path, int *len, int extra, uint32_t max)
{
    FoStat st;
    cfgswap_settle(fo, path);
    if (!fo->stat(path, &st)) {
        *len = cfgswap_absent(fo, path) ? CFGSWAP_ABSENT : CFGSWAP_BAD;
        return 0;
    }
    *len = st.dir ? CFGSWAP_BAD : CFGSWAP_LARGE;
    if (st.dir || st.size > max) {
        return 0;
    }
    *len = CFGSWAP_BAD;
    char *b = (char *)malloc((size_t)st.size + (size_t)extra + 1);
    void *h = b ? fo->open_read(path) : 0;
    if (!h) {
        free(b);
        return 0;
    }
    uint32_t n = 0;
    int r = 1;
    while (n < st.size && (r = fo->read(h, b + n, (uint32_t)st.size - n)) > 0) {
        n += (uint32_t)r;
    }
    fo->close(h);
    if (n != st.size) {                         // an error, or fewer bytes than the file has
        free(b);
        return 0;
    }
    b[n] = 0;
    *len = (int)n;
    return b;
}

static inline bool cfgswap_write(FoFs *fo, const char *path, const char *text, int len)
{
    char tmp[300], bak[300];
    if (!cfgswap_names(path, tmp, bak)) {
        return false;
    }
    void *h = fo->open_write(tmp);
    if (!h) {
        return false;
    }
    bool ok = len == 0 || fo->write(h, text, (uint32_t)len);
    ok = fo->close(h) && ok;
    if (!ok) {
        fo->remove(tmp);
        return false;
    }
    FoStat st;
    const bool had = fo->stat(path, &st);
    if (had) {
        fo->remove(bak);
        if (!fo->rename(path, bak)) {
            fo->remove(tmp);
            return false;
        }
    }
    if (!fo->rename(tmp, path)) {
        if (had) {
            fo->rename(bak, path);
        }
        fo->remove(tmp);
        return false;
    }
    if (had) {
        fo->remove(bak);
    }
    return true;
}

#endif
