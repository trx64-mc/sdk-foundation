// T360: the selection of one page of a folder, entry by entry, in constant memory (hostfs_page, hostfs.cc, feeds it from the FileManager's walk). The page holds the n smallest
// entries after the cursor in the order of the host's listings: folders first, then by name with the case ignored. Pure, so a test runs it over thousands of names.
#ifndef HOST_HOSTPAGE_H
#define HOST_HOSTPAGE_H

#include <string.h>
#include <strings.h>
#include <stdio.h>
#include "hostfs.h"

struct HostPage {
    const char *after;
    bool after_dir;
    HostPageEntry *out;
    int n, got, total;
};

static inline int hostpage_cmp(bool da, const char *a, bool db, const char *b)
{
    return da != db ? (da ? -1 : 1) : strcasecmp(a, b);
}

static inline void hostpage_add(HostPage *x, const char *name, bool dir, uint64_t size, uint32_t mtime = 0)
{
    x->total++;
    if (x->after[0] && hostpage_cmp(dir, name, x->after_dir, x->after) <= 0) {
        return;                                              // before the page
    }
    int at = x->got;
    while (at > 0 && hostpage_cmp(dir, name, x->out[at - 1].dir, x->out[at - 1].name) < 0) {
        at--;
    }
    if (at >= x->n) {
        return;                                              // after the n smallest so far
    }
    if (x->got < x->n) {
        x->got++;
    }
    for (int i = x->got - 1; i > at; i--) {
        x->out[i] = x->out[i - 1];
    }
    snprintf(x->out[at].name, sizeof(x->out[at].name), "%s", name);
    x->out[at].dir = dir;
    x->out[at].mtime = mtime;
    x->out[at].size = size;
}

#endif
