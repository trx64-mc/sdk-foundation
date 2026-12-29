#include "startcheck.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

static EntryCheck of_result(cor_result_t r)
{
    switch (r) {
    case COR_ERR_PARTIAL: return EC_PARTIAL;
    case COR_ERR_LARGE: return EC_LARGE;
    case COR_ERR_IO: return EC_UNREAD;
    default: return EC_BAD;
    }
}

EntryCheck startcheck_entry(const BootEntry &e, StartFs &fs, CorInfo &ci, FileStat &st)
{
    memset(&ci, 0, sizeof(ci));
    if (!fs.stat(e.path, &st)) {
        return EC_MISSING;
    }
    CorSource *src = fs.open(e.path);
    if (!src) {
        return EC_MISSING;
    }
    cor_result_t r = cor_probe(*src, ci);
    delete src;
    return of_result(r);
}

EntryCheck startcheck_firmware(const BootEntry &e, StartFs &fs, FileStat &st)
{
    if (!fs.stat(e.path, &st)) {
        return EC_MISSING;
    }
    if (!e.mtime) {
        return EC_UNCHECKED;
    }
    return st.size == e.size && st.mtime == e.mtime ? EC_OK : EC_CHANGED;
}

bool startcheck_migrate(BootEntry &e, StartFs &fs)
{
    FileStat st;
    if (!fs.stat(e.path, &st)) {
        return false;
    }
    e.size = st.size;
    e.mtime = st.mtime;
    e.hdr = 0;
    return true;
}
