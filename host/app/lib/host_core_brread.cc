// What the File Browser reads about the selected file, and when (host_core_brread.h, T348 D2).
#include "host_core_brread.h"
#include <string.h>

namespace {

enum { SLOTS = 6, H_MAN = 1, H_BK = 2, H_CF = 4 };

struct Slot {
    bool used;
    char path[200];
    uint32_t size, mtime;                           // the key, with the path: the file's directory entry
    uint8_t have;
    bool backup;
    HcBrManifest m;
};

HcBrReadOps g_ops;
Slot g_slot[SLOTS];
int g_next;                                         // the slot the next new file takes
int g_cur = -1;                                     // the slot of the selection, -1 when its entry was not looked at yet
char g_cur_path[200];
uint32_t g_cur_gen;
int g_tried;                                        // the H_* reads tried for the selection and failed: not tried again until the selection is looked at again
HcBrCounts g_n;

// The selection's slot answers only for the list generation it was looked at in: a file replaced at the same path is then read as not read until the next look.
bool cur_is(const char *path, uint32_t gen)
{
    return g_cur >= 0 && g_cur_gen == gen && !strcmp(g_cur_path, path);
}

// The file's entry: the slot of this path, size and date (kept), or a free one.
void look(const char *path, uint32_t gen)
{
    uint32_t size = 0, mtime = 0;
    g_n.stats++;
    if (!g_ops.stat || !g_ops.stat(path, &size, &mtime)) {
        size = mtime = 0;                           // no entry to key on: the file is read anew, the slot is not matched later
    }
    int at = -1;
    for (int i = 0; i < SLOTS; i++) {
        if (g_slot[i].used && size && !strcmp(g_slot[i].path, path) && g_slot[i].size == size && g_slot[i].mtime == mtime) {
            at = i;
        }
    }
    if (at < 0) {
        at = g_next;
        g_next = (g_next + 1) % SLOTS;
        memset(&g_slot[at], 0, sizeof(g_slot[at]));
        g_slot[at].used = true;
        strncpy(g_slot[at].path, path, sizeof(g_slot[at].path) - 1);   // zeroed above: the end stays 0
        g_slot[at].size = size;
        g_slot[at].mtime = mtime;
    }
    g_cur = at;
    g_cur_gen = gen;
    g_tried = 0;
    strncpy(g_cur_path, path, sizeof(g_cur_path) - 1);
    g_cur_path[sizeof(g_cur_path) - 1] = 0;
}

void read_manifest(Slot &s)
{
    g_n.probes++;
    memset(&s.m, 0, sizeof(s.m));
    if (!g_ops.probe || g_ops.probe(s.path, &s.m)) {
        s.have |= H_MAN;
    } else {
        g_tried |= H_MAN;                           // a failed read is no result: the getters say not read; the next look tries again
    }
}

}  // namespace

void hc_brread_init(const HcBrReadOps *ops)
{
    memset(&g_ops, 0, sizeof(g_ops));
    if (ops) {
        g_ops = *ops;
    }
    memset(g_slot, 0, sizeof(g_slot));
    g_next = 0;
    g_cur = -1;
    g_tried = 0;
    g_cur_path[0] = 0;
    memset(&g_n, 0, sizeof(g_n));
}

void hc_brread_forget(void)
{
    g_cur = -1;
}

const HcBrManifest *hc_brread_manifest(const char *path, uint32_t gen)
{
    return cur_is(path, gen) && (g_slot[g_cur].have & H_MAN) ? &g_slot[g_cur].m : 0;
}

int hc_brread_backup(const char *path, uint32_t gen)
{
    return cur_is(path, gen) && (g_slot[g_cur].have & H_BK) ? (g_slot[g_cur].backup ? 1 : 0) : -1;
}

bool hc_brread_configs(const char *path, int *n)
{
    return g_ops.peek && g_ops.peek(path, n);
}

bool hc_brread_step(const char *path, uint32_t gen, int want)
{
    if (!cur_is(path, gen)) {
        look(path, gen);
        return true;                                // a kept result of this file appears with the step: the screen draws it
    }
    Slot &s = g_slot[g_cur];
    if ((want & HCBR_MANIFEST) && !(s.have & H_MAN) && !(g_tried & H_MAN)) {
        read_manifest(s);
        return true;
    }
    if ((want & HCBR_BACKUP) && !(s.have & H_BK) && !(g_tried & H_BK)) {
        g_n.backups++;
        const int b = g_ops.backup ? g_ops.backup(path) : 0;
        if (b >= 0) {
            s.backup = b > 0;
            s.have |= H_BK;
        } else {
            g_tried |= H_BK;
        }
        return true;
    }
    int n;
    if ((want & HCBR_CONFIGS) && g_ops.configs && !(g_tried & H_CF) && !hc_brread_configs(path, &n)) {
        g_tried |= H_CF;                            // the folder is listed once per selection; the platform keeps the count for its own generation
        g_n.configs++;
        g_ops.configs(path);
        return true;
    }
    return false;
}

const HcBrManifest *hc_brread_need(const char *path, uint32_t gen)
{
    if (!cur_is(path, gen)) {
        look(path, gen);
    }
    if (!(g_slot[g_cur].have & H_MAN)) {
        read_manifest(g_slot[g_cur]);
    }
    return &g_slot[g_cur].m;
}

HcBrCounts hc_brread_counts(void)
{
    return g_n;
}
