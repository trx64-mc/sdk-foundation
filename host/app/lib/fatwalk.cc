#include "fatwalk.h"
#include <string.h>
#include <strings.h>
#include <stdio.h>
#include <stdlib.h>

const char *fat_result_str(fat_result_t r)
{
    switch (r) {
    case FAT_OK: return "ok";
    case FAT_ERR_IO: return "cannot read the flash drive";
    case FAT_ERR_GEOMETRY: return "the flash drive is not FAT12/16";
    case FAT_ERR_FRAGMENTED: return "flash drive fragmented";
    case FAT_ERR_SIZE: return "the file's cluster chain does not match its size";
    case FAT_ERR_CLUSTER: return "bad cluster in the flash file";
    }
    return "?";
}

static uint32_t le16(const uint8_t *p) { return p[0] | ((uint32_t)p[1] << 8); }
static uint32_t le32(const uint8_t *p) { return p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }

static bool pow2(uint32_t v) { return v && !(v & (v - 1)); }

fat_result_t fat_geometry(fat_read_t rd, void *ctx, FatGeo *g)
{
    uint8_t s[512];
    if (!rd(ctx, 0, s, sizeof(s))) {
        return FAT_ERR_IO;
    }
    uint32_t bps = le16(s + 11), spc = s[13], rsv = le16(s + 14), nfat = s[16], nroot = le16(s + 17);
    uint32_t tot = le16(s + 19), spf = le16(s + 22);
    if (!tot) {
        tot = le32(s + 32);
    }
    if (le16(s + 510) != 0xAA55 || bps < 512 || bps > 4096 || !pow2(bps) || !pow2(spc) || !rsv || !nfat || !spf || !tot) {
        return FAT_ERR_GEOMETRY;                    // spf = 0 is FAT32 (its FAT size is in another field)
    }
    uint32_t root = (nroot * 32 + bps - 1) / bps;
    uint32_t meta = rsv + nfat * spf + root;
    if (meta >= tot) {
        return FAT_ERR_GEOMETRY;
    }
    uint32_t nclust = (tot - meta) / spc;
    if (nclust >= 65525) {
        return FAT_ERR_GEOMETRY;                    // FAT32 by the cluster count
    }
    g->bps = bps;
    g->spc = spc;
    g->csize = bps * spc;
    g->fat_off = rsv * bps;
    g->data_off = meta * bps;
    g->nclust = nclust;
    g->fatbits = nclust < 4085 ? 12 : 16;
    g->root_off = (rsv + nfat * spf) * bps;
    g->root_ents = nroot;
    g->serial = le32(s + 39);                       // BS_VolID of a FAT12/16 boot sector
    return FAT_OK;
}

// One FAT entry; the FAT is read in windows of 512 bytes (the file's chain runs through them in order).
struct FatWin {
    uint8_t b[514];                  // two bytes past the window: an entry may straddle it
    uint32_t at;
    bool valid;
};

static bool fat_entry(const FatGeo *g, fat_read_t rd, void *ctx, FatWin *w, uint32_t c, uint32_t *next)
{
    uint32_t pos = g->fatbits == 12 ? c + c / 2 : c * 2;
    uint32_t blk = pos & ~511u;
    if (!w->valid || w->at != blk) {
        w->valid = false;
        if (!rd(ctx, g->fat_off + blk, w->b, sizeof(w->b))) {
            return false;
        }
        w->at = blk;
        w->valid = true;
    }
    uint32_t v = le16(w->b + (pos - blk));
    *next = g->fatbits == 12 ? ((c & 1) ? v >> 4 : v & 0xFFF) : v;
    return true;
}

fat_result_t fat_contiguous(const FatGeo *g, fat_read_t rd, void *ctx, uint32_t first, uint32_t size, uint32_t *vol_off)
{
    if (!size) {
        return FAT_ERR_SIZE;
    }
    uint32_t n = (size + g->csize - 1) / g->csize;
    if (first < 2 || first - 2 >= g->nclust || n > g->nclust - (first - 2)) {
        return FAT_ERR_CLUSTER;
    }
    uint32_t eoc = g->fatbits == 12 ? 0xFF8 : 0xFFF8, bad = g->fatbits == 12 ? 0xFF7 : 0xFFF7;
    FatWin w;
    w.valid = false;
    w.at = 0;
    for (uint32_t k = 0; k < n; k++) {
        uint32_t c = first + k, next;
        if (!fat_entry(g, rd, ctx, &w, c, &next)) {
            return FAT_ERR_IO;
        }
        if (next == bad) {
            return FAT_ERR_CLUSTER;
        }
        if (k + 1 < n) {
            if (next >= eoc) {
                return FAT_ERR_SIZE;                // the chain ends before the file does
            }
            if (next != c + 1) {
                return next < 2 ? FAT_ERR_CLUSTER : FAT_ERR_FRAGMENTED;
            }
        } else if (next < eoc) {
            return FAT_ERR_SIZE;                    // the chain goes on past the file's last cluster
        }
    }
    *vol_off = g->data_off + (first - 2) * g->csize;
    return FAT_OK;
}

fat_result_t fat_largest_free(const FatGeo *g, fat_read_t rd, void *ctx, uint32_t *run)
{
    FatWin w;
    w.valid = false;
    w.at = 0;
    uint32_t best = 0, cur = 0;
    for (uint32_t k = 0; k < g->nclust; k++) {
        uint32_t next;
        if (!fat_entry(g, rd, ctx, &w, k + 2, &next)) {
            return FAT_ERR_IO;
        }
        cur = next == 0 ? cur + 1 : 0;
        if (cur > best) {
            best = cur;
        }
    }
    *run = best;
    return FAT_OK;
}

uint32_t fat_run_bytes(const FatGeo *g, uint32_t size)
{
    return (size + g->csize - 1) / g->csize * g->csize;
}

void fat_no_run_text(char *out, unsigned max, const FatGeo *g, uint32_t size)
{
    uint32_t need = fat_run_bytes(g, size);
    snprintf(out, max, "flash drive: no free run of %u KiB (%u clusters) in one piece. Tidy the flash drive (delete files you do not need) and start again",
             (unsigned)((need + 1023) / 1024), (unsigned)(need / g->csize));
}

// ---- T327: the whole drive -----------------------------------------------------------------------------------------------------------------------
namespace {
struct Scan {
    FatScan *s;
    FatEnt *ent;
    int cap;
    fat_read_t rd;
    void *ctx;
    uint8_t *fat;        // the whole FAT, as the volume holds it
    uint32_t fatbytes;
    uint8_t *seen;       // per cluster: claimed by a chain
    bool io;
    const char *const *pins;
    int npins;
};
}

static uint32_t fat_get(const Scan &c, uint32_t cl)
{
    const FatGeo &g = c.s->g;
    uint32_t pos = g.fatbits == 12 ? cl + cl / 2 : cl * 2;
    uint32_t v = c.fat[pos] | ((uint32_t)c.fat[pos + 1] << 8);
    return g.fatbits == 12 ? ((cl & 1) ? v >> 4 : v & 0xFFF) : v;
}

// Claims the chain of `first`: marks every cluster with owner `own`; returns the number of clusters and whether the chain is consecutive.
static uint32_t claim(Scan &c, uint32_t first, uint8_t own, bool *consecutive)
{
    FatScan &s = *c.s;
    uint32_t eoc = s.g.fatbits == 12 ? 0xFF8 : 0xFFF8, bad = eoc - 1;
    uint32_t n = 0, cl = first, prev = 0;
    *consecutive = true;
    while (cl >= 2 && cl - 2 < s.g.nclust) {
        if (c.seen[cl - 2]) {
            s.crosslinked++;
            return n;
        }
        c.seen[cl - 2] = 1;
        s.owner[cl - 2] = own;
        if (prev && cl != prev + 1) {
            *consecutive = false;
        }
        n++;
        uint32_t next = fat_get(c, cl);
        if (next >= eoc) {
            return n;
        }
        if (next == 0 || next == bad || next == 1) {
            s.chain_errors++;
            return n;
        }
        prev = cl;
        cl = next;
        if (n > s.g.nclust) {
            s.chain_errors++;
            return n;
        }
    }
    if (cl) {
        s.chain_errors++;                       // leaves the volume
    }
    return n;
}

static void put_char(char *name, int *n, uint32_t ch, bool *ascii, bool *cut)
{
    if (ch == 0 || ch == 0xFFFF) {
        return;
    }
    if (ch < 0x20 || ch > 0x7E) {
        *ascii = false;
        ch = '?';
    }
    if (*n < FAT_NAME_MAX) {
        name[(*n)++] = (char)ch;
    } else {
        *cut = true;                                   // the name is longer than the walk keeps
    }
}

static bool dir_bytes(Scan &c, uint32_t first, bool root, uint32_t k, uint8_t *buf, uint32_t n)
{
    // byte k * 512 ... of the folder: the root is a fixed region, a folder a chain (read through the FAT)
    const FatGeo &g = c.s->g;
    if (root) {
        return c.rd(c.ctx, g.root_off + k, buf, n);
    }
    uint32_t cl = first, hop = k / g.csize;
    while (hop--) {
        cl = fat_get(c, cl);
        if (cl < 2 || cl - 2 >= g.nclust) {
            return false;
        }
    }
    return c.rd(c.ctx, g.data_off + (cl - 2) * g.csize + k % g.csize, buf, n);
}

// base_cut: the folder's own path was cut, so every path below it is wrong too
static void walk_dir(Scan &c, const char *base, uint32_t first, bool root, int depth, bool base_cut)
{
    const FatGeo &g = c.s->g;
    uint32_t total = root ? g.root_ents * 32 : 0;
    if (!root) {
        // the folder's own length: the chain's clusters (counted without claiming again)
        uint32_t n = 0, cl = first, eoc = g.fatbits == 12 ? 0xFF8 : 0xFFF8;
        while (cl >= 2 && cl - 2 < g.nclust && n <= g.nclust) {
            n++;
            cl = fat_get(c, cl);
            if (cl >= eoc) {
                break;
            }
        }
        total = n * g.csize;
    }
    uint16_t lfnu[20 * 13];
    int lfnparts = 0;
    uint8_t lfncrc = 0;
    bool lfnvalid = false;
    uint8_t e[32];
    for (uint32_t k = 0; k < total && !c.io; k += 32) {
        if (!dir_bytes(c, first, root, k, e, 32)) {
            c.io = true;
            return;
        }
        if (e[0] == 0) {
            return;
        }
        if (e[0] == 0xE5) {
            lfnvalid = false;
            continue;
        }
        if ((e[11] & 0x3F) == 0x0F) {                     // a long-name part: the parts come last first, the first carries 0x40
            int part = e[0] & 0x1F;
            if (e[0] & 0x40) {
                lfnvalid = part >= 1 && part <= 20;
                lfnparts = part;
                lfncrc = e[13];
                memset(lfnu, 0, sizeof(lfnu));
            }
            if (lfnvalid && part >= 1 && part <= lfnparts && e[13] == lfncrc) {
                static const uint8_t offs[13] = { 1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30 };
                for (int i = 0; i < 13; i++) {
                    lfnu[(part - 1) * 13 + i] = (uint16_t)(e[offs[i]] | (e[offs[i] + 1] << 8));
                }
            } else {
                lfnvalid = false;
            }
            continue;
        }
        {
            int ff = 0;
            while (ff < 32 && e[ff] == 0xFF) {
                ff++;
            }
            if (ff == 32) {                                // an entry of 0xFF bytes is no entry: a directory sector erased by a cut and not yet programmed (a real label has a name)
                c.s->torn++;
                lfnvalid = false;
                continue;
            }
        }
        if ((e[11] & 0x08) || e[0] == '.') {               // the volume label, "." and ".."
            lfnvalid = false;
            continue;
        }
        char name[FAT_NAME_MAX + 1];
        int nn = 0;
        bool ascii = true, cut = base_cut;
        uint8_t sum = 0;
        for (int i = 0; i < 11; i++) {
            sum = (uint8_t)(((sum & 1) ? 0x80 : 0) + (sum >> 1) + e[i]);
        }
        if (lfnvalid && sum == lfncrc) {
            for (int i = 0; i < lfnparts * 13 && lfnu[i] != 0 && lfnu[i] != 0xFFFF; i++) {
                put_char(name, &nn, lfnu[i], &ascii, &cut);
            }
        } else {
            bool lb = e[12] & 0x08, le = e[12] & 0x10;
            for (int i = 0; i < 8 && e[i] != ' '; i++) {
                char ch = (char)e[i];
                if (lb && ch >= 'A' && ch <= 'Z') ch = (char)(ch + 32);
                put_char(name, &nn, (uint32_t)(uint8_t)ch, &ascii, &cut);
            }
            if (e[8] != ' ') {
                name[nn++] = '.';                          // 8 + 1 + 3 characters: always room
                for (int i = 8; i < 11 && e[i] != ' '; i++) {
                    char ch = (char)e[i];
                    if (le && ch >= 'A' && ch <= 'Z') ch = (char)(ch + 32);
                    put_char(name, &nn, (uint32_t)(uint8_t)ch, &ascii, &cut);
                }
            }
        }
        name[nn] = 0;
        lfnvalid = false;
        bool isdir = (e[11] & 0x10) != 0;
        uint32_t fc = e[26] | ((uint32_t)e[27] << 8), size = e[28] | ((uint32_t)e[29] << 8) | ((uint32_t)e[30] << 16) | ((uint32_t)e[31] << 24);
        FatScan &s = *c.s;
        // an entry past the list is still walked: its chain is claimed (FAT_OWN_OTHER), a folder is entered, a pinned path is kept
        FatEnt past;
        int idx = s.n;
        FatEnt &t = idx < c.cap ? c.ent[idx] : past;
        if (idx < c.cap) {
            s.n++;
        } else {
            s.overflow = true;
        }
        if ((size_t)snprintf(t.path, sizeof(t.path), "%s/%s", base, name) >= sizeof(t.path)) {
            cut = true;
        }
        t.dir = isdir;
        t.ascii = ascii;
        t.cut = cut;
        t.rdonly = (e[11] & 0x01) != 0;
        t.fdate = (uint16_t)(e[24] | (e[25] << 8));
        t.ftime = (uint16_t)(e[22] | (e[23] << 8));
        t.attr = (uint8_t)(e[11] & 0x26);
        t.size = isdir ? 0 : size;
        t.first = fc;
        t.one_run = false;
        t.clusters = 0;
        s.cut += cut;
        s.rdonly += t.rdonly;
        int pin = -1;
        for (int q = 0; q < c.npins && !cut; q++) {
            const size_t pl = strlen(c.pins[q]);
            const bool pre = pl && c.pins[q][pl - 1] == '*';
            const bool hi = pl && c.pins[q][pl - 1] == '+';
            // a prefix pin (the rewrite's marker) is a FILE in the root: a folder of that name, or a file inside one, is the person's (review 2, finding 13). A '+' pin is a prefix pin that
            // keeps the highest name of all it meets (the done marker: the highest generation), a '*' pin the first
            if (pre || hi ? !isdir && (hi ? !s.pin_found[q] || strcasecmp(t.path, s.pin[q].path) > 0 : !s.pin_found[q]) && !strncasecmp(t.path, c.pins[q], pl - 1) && !strchr(t.path + pl - 1, '/')
                          : !strcasecmp(t.path, c.pins[q])) {
                pin = q;
            }
        }
        uint8_t own = pin >= 0 ? (uint8_t)(FAT_OWN_PIN + pin) : idx < c.cap ? (uint8_t)(idx + 4) : (uint8_t)FAT_OWN_OTHER;
        bool cons = true;
        if (fc >= 2) {
            t.clusters = claim(c, fc, own, &cons);
        }
        if (!isdir) {
            t.one_run = fc >= 2 ? (cons && t.clusters == (size + g.csize - 1) / g.csize && size > 0) : size == 0;
            if (size > 0 && (uint64_t)t.clusters * g.csize < size) {
                s.damaged++;                               // the chain stops before the file does (or there is none): what the FAT says is not what the entry says
            }
        }
        if (pin >= 0) {
            s.pin[pin] = t;
            s.pin_found[pin] = true;
        }
        if (isdir && fc >= 2) {
            if (depth < FAT_DEPTH_MAX) {
                char sub[FAT_PATH_MAX];
                snprintf(sub, sizeof(sub), "%s", t.path);
                walk_dir(c, sub, fc, false, depth + 1, cut);
            } else {
                s.incomplete = true;                       // its files' clusters would read as lost
            }
        }
    }
}

fat_result_t fat_scan(fat_read_t rd, void *ctx, FatEnt *ent, int cap, FatScan *s, const char *const *pins, int npins)
{
    memset(s, 0, sizeof(*s));
    fat_result_t r = fat_geometry(rd, ctx, &s->g);
    if (r != FAT_OK) {
        return r;
    }
    const FatGeo &g = s->g;
    Scan c;
    c.s = s;
    c.ent = ent;
    c.cap = cap > FAT_ENT_CAP ? FAT_ENT_CAP : cap;
    c.rd = rd;
    c.ctx = ctx;
    c.io = false;
    c.pins = pins;
    c.npins = npins > FAT_PINS ? FAT_PINS : npins;
    c.fatbytes = (g.fatbits == 12 ? (g.nclust + 2) + (g.nclust + 2) / 2 : (g.nclust + 2) * 2) + 2;
    c.fat = (uint8_t *)calloc(c.fatbytes + 4, 1);
    c.seen = (uint8_t *)calloc(g.nclust, 1);
    s->owner = (uint8_t *)calloc(g.nclust, 1);
    uint8_t *pointed = (uint8_t *)calloc(g.nclust, 1);
    if (!c.fat || !c.seen || !s->owner || !pointed || !rd(ctx, g.fat_off, c.fat, c.fatbytes)) {
        free(c.fat);
        free(c.seen);
        free(pointed);
        fat_scan_free(s);
        return FAT_ERR_IO;
    }
    walk_dir(c, "", 0, true, 0, false);
    if (c.io) {
        free(c.fat);
        free(c.seen);
        free(pointed);
        fat_scan_free(s);
        return FAT_ERR_IO;
    }
    uint32_t eoc = g.fatbits == 12 ? 0xFF8 : 0xFFF8, badv = eoc - 1;
    // the classes: free, bad, lost; the free runs; the chain heads of the lost ones
    uint32_t run = 0;
    for (uint32_t k = 0; k <= g.nclust; k++) {
        uint32_t v = k < g.nclust ? fat_get(c, k + 2) : 1;      // one step past the end closes the last run
        if (v == 0) {
            run++;
            s->free_sum++;
            continue;
        }
        if (run) {
            s->free_runs++;
            if (run > s->largest_free) {
                s->free_second = s->largest_free;
                s->largest_free = run;
            } else if (run > s->free_second) {
                s->free_second = run;
            }
        }
        run = 0;
        if (k == g.nclust) {
            break;
        }
        s->used++;
        if (v == badv) {
            s->bad++;
            s->owner[k] = FAT_OWN_BAD;
        } else if (!c.seen[k]) {
            s->lost++;
            s->owner[k] = FAT_OWN_LOST;
            if (v >= 2 && v - 2 < g.nclust) {
                pointed[v - 2] = 1;
            }
        }
    }
    s->lost_head = (uint32_t *)calloc(s->lost ? s->lost : 1, sizeof(uint32_t));
    for (uint32_t k = 0; s->lost_head && k < g.nclust; k++) {
        if (s->owner[k] != FAT_OWN_LOST || pointed[k]) {
            continue;
        }
        s->lost_chains++;
        // follow it through lost clusters: FatFS's remove_chain frees it up to an end mark, a free cluster or a value past the volume (a cut write leaves those);
        // a chain that runs into a file's, a bad or a used cluster, or holds the value 1, is left alone
        uint32_t cl = k + 2, n = 0;
        bool good = false;
        while (n++ <= g.nclust) {
            uint32_t nx = fat_get(c, cl);
            if (nx >= 2 && nx - 2 >= g.nclust) { good = true; break; }   // an end mark is past the volume too
            if (nx < 2) break;
            if (s->owner[nx - 2] == FAT_OWN_FREE) { good = true; break; }   // the cut did not write the rest of the chain
            if (s->owner[nx - 2] != FAT_OWN_LOST) break;
            cl = nx;
        }
        if (good && !s->incomplete) {
            s->lost_head[s->nlost_head++] = k + 2;
            s->lost_freeable += n;
        }
    }
    free(pointed);
    free(c.fat);
    free(c.seen);
    return FAT_OK;
}

void fat_scan_free(FatScan *s)
{
    free(s->owner);
    free(s->lost_head);
    s->owner = 0;
    s->lost_head = 0;
}
