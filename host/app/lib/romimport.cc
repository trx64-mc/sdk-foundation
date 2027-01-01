// The import of ROM files (romimport.h).
#include "romimport.h"
#include "cfgswap.h"
#include "corefolder.h"
#include "hostfs.h"
#include "setloc.h"
#include "sha256.h"
#include <ctype.h>
#include <new>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

RiPlan::~RiPlan()
{
    for (int i = 0; i < ncores; i++) {
        if (core[i].rows) {
            core[i].rows->~CmRows();
            free(core[i].rows);
        }
        free(core[i].sums);
    }
}

// The core's list of known dumps, in a block of its size; no memory: the ROMs are found by name and size, as without it
static void read_sums(CmFs &list, const char *cor, RiCore *o)
{
    RomSum *all = (RomSum *)malloc(ROMSUM_MAX * sizeof(RomSum));
    const int n = all ? list.core_sums(cor, all, ROMSUM_MAX) : 0;
    o->sums = n > 0 ? (RomSum *)malloc((size_t)n * sizeof(RomSum)) : 0;
    if (o->sums) {
        memcpy(o->sums, all, (size_t)n * sizeof(RomSum));
        o->nsums = n;
    }
    free(all);
}

RiPlan *ri_plan_new(void)
{
    void *m = malloc(sizeof(RiPlan));                                 // malloc: the board's operator new stops the machine when the heap is empty
    return m ? new (m) RiPlan : 0;
}
void ri_plan_free(RiPlan *p)
{
    if (p) {
        p->~RiPlan();
        free(p);
    }
}

static const char *base_name(const char *p)
{
    const char *s = strrchr(p, '/');
    return s ? s + 1 : p;
}

bool ri_core_one(CmFs &list, const char *cor, const char *dir, const char *label, RiPlan *p)
{
    if (p->ncores >= CM_CORES) {
        return true;
    }
    RiCore &o = p->core[p->ncores];
    memset(&o, 0, sizeof(o));
    void *m = malloc(sizeof(CmRows));                                 // malloc: the board's operator new stops the machine when the heap is empty
    if (!m) {
        return false;
    }
    o.rows = new (m) CmRows;
    p->ncores++;
    snprintf(o.dir, sizeof(o.dir), "%s", dir);
    snprintf(o.label, sizeof(o.label), "%s", label);
    o.known = cm_rows_of_core(list, cor, o.rows);
    if (o.known) {
        read_sums(list, cor, &o);
    }
    return true;
}

bool ri_cores(CmFs &list, RiPlan *p, RiTick tick, void *ctx)
{
    static CmRomList rl;
    if (!cm_rom_list(list, &rl)) {
        return false;
    }
    for (int i = 0; i < rl.n && p->ncores < CM_CORES; i++) {
        const CmRomCore &c = rl.core[i];
        char cores[CM_PATH], cor[CM_PATH], dir[CM_PATH], label[64], base[56];
        snprintf(base, sizeof(base), "%s", c.file);
        base[strlen(base) - 4] = 0;                                   // ".cor" (cm_rom_list lists nothing else)
        cm_cores_path(c.medium, c.pre, cores, sizeof(cores));
        snprintf(cor, sizeof(cor), "%s/%s", cores, c.file);
        snprintf(dir, sizeof(dir), "%s/%s", cores, base);
        snprintf(label, sizeof(label), "%s %s", c.medium, base);
        if (!ri_core_one(list, cor, dir, label, p)) {
            return false;
        }
        if (tick && tick(ctx, "Reading cores", p->nfiles)) {
            return false;
        }
    }
    return true;
}

// The version a Kickstart image names in its first 16 bytes (app/loaders/kickstart.h: 1111 or 1114, the version at 12, the revision at 14; 30..60 are versions)
static bool kick_version(FoFs &fs, const char *path, uint16_t *ver, uint16_t *rev)
{
    uint8_t h[16];
    void *f = fs.open_read(path);
    if (!f) {
        return false;
    }
    const int n = fs.read(f, h, sizeof(h));
    fs.close(f);
    if (n != 16 || h[0] != 0x11 || (h[1] != 0x11 && h[1] != 0x14)) {
        return false;
    }
    *ver = (uint16_t)(h[12] << 8 | h[13]);
    *rev = (uint16_t)(h[14] << 8 | h[15]);
    return *ver >= 30 && *ver <= 60;
}

static bool sha_of(FoFs &fs, const char *path, uint8_t out[32])
{
    uint8_t b[512];
    sha256_t h;
    int n;
    void *f = fs.open_read(path);
    if (!f) {
        return false;
    }
    sha256_init(&h);
    while ((n = fs.read(f, b, sizeof(b))) > 0) {
        sha256_update(&h, b, (uint32_t)n);
    }
    fs.close(f);
    sha256_final(&h, out);
    return n == 0;
}

static bool sha_file(FoFs &fs, RiFile &f)
{
    f.hashed = f.hashed || sha_of(fs, f.path, f.sha);
    return f.hashed;
}

static bool sha1_of(FoFs &fs, const char *path, uint8_t out[20])
{
    static uint8_t b[4096];
    Sha1 h;
    int n;
    void *f = fs.open_read(path);
    if (!f) {
        return false;
    }
    sha1_begin(&h);
    while ((n = fs.read(f, b, sizeof(b))) > 0) {
        sha1_add(&h, b, (uint32_t)n);
    }
    fs.close(f);
    sha1_end(&h, out);
    return n == 0;
}

static int sum_rom(const CmReq &r, int row) { return r.flags & 4 ? ROMSUM_SET : row; }

static bool row_listed(const RiCore &c, int row) { return romsum_has(c.sums, c.nsums, sum_rom(c.rows->req[row], row)); }

// The place of the file in the core's list for that row (0 = the preferred dump), the entry in *at; -1: not listed, or a size the core does not take
static int listed(const RiCore &c, int row, const RiFile &f, int *at = 0)
{
    const CmReq &r = c.rows->req[row];
    return f.summed && cm_row_size(r, f.size) ? romsum_find(c.sums, c.nsums, sum_rom(r, row), f.sha1, at) : -1;
}

static void take_file(FoFs &fs, RiPlan *p, const char *dir, const HostPageEntry &e, RiTick tick, void *ctx, bool *go)
{
    bool plain = false, set = false, versioned = false, sums = false;
    for (int c = 0; c < p->ncores; c++) {
        const CmRows &r = *p->core[c].rows;
        for (int i = 0; i < r.n; i++) {
            if (cm_row_takes(r.req[i], e.name, e.size) >= 0) {
                plain = plain || !(r.req[i].flags & 4);
                set = set || ((r.req[i].flags & 4) && !(r.req[i].flags >> 4));
                versioned = versioned || ((r.req[i].flags & 4) && (r.req[i].flags >> 4));
            }
            sums = sums || (cm_row_size(r.req[i], e.size) && romsum_has(p->core[c].sums, p->core[c].nsums, sum_rom(r.req[i], i)));
        }
    }
    if (!plain && !set && !versioned && !sums) {
        return;
    }
    RiFile f;
    memset(&f, 0, sizeof(f));
    const size_t dl = strlen(dir);
    if (dl + 1 + strlen(e.name) >= sizeof(f.path)) {
        p->unread = true;
        return;
    }
    snprintf(f.path, sizeof(f.path), "%s/%s", dir, e.name);
    f.name_at = (uint8_t)(dl + 1);
    f.size = (uint32_t)e.size;
    if (sums) {                                                   // T378: the content is read only for a size that a listed dump can have; <- stops before the next file
        if (tick && tick(ctx, dir, p->nfiles)) {
            *go = false;
            return;
        }
        f.summed = sha1_of(fs, f.path, f.sha1);
        for (int c = 0; f.summed && c < p->ncores; c++) {
            for (int i = 0; i < p->core[c].rows->n; i++) {
                if (listed(p->core[c], i, f) >= 0) {
                    const int fl = p->core[c].rows->req[i].flags;
                    versioned = versioned || ((fl & 4) && (fl >> 4));
                    plain = plain || !(fl & 4) || !(fl >> 4);
                }
            }
        }
    }
    f.head = versioned && kick_version(fs, f.path, &f.ver, &f.rev);
    if (!plain && !set && !f.head) {
        return;                                                   // the size of a Kickstart, and no Kickstart; or the size of a listed dump, and none
    }
    if (p->nfiles >= RI_FILES) {
        p->full = true;
        return;
    }
    p->file[p->nfiles++] = f;
}

static bool walk(RiPage page, FoFs &fs, const char *dir, int depth, RiPlan *p, RiTick tick, void *ctx)
{
    const int N = 128;                                                 // hostfs_page reads the folder anew for every page
    HostPageEntry *e = (HostPageEntry *)malloc(N * sizeof(HostPageEntry));
    char after[256] = "";
    bool after_dir = false, go = true;
    if (!e) {
        p->unread = true;
        return true;
    }
    for (int seen = 0, total = 1; go && seen < total;) {
        bool cut = false;
        const int n = hostpage_part(page(dir, after, after_dir, e, N, &total), &cut);
        if (cut) {                                          // what was read of it is looked at, and the list says that it was not all
            p->unread = true;
        }
        if (n <= 0) {
            break;
        }
        seen += n;
        if (tick && tick(ctx, dir, p->nfiles)) {
            go = false;
        }
        for (int i = 0; go && i < n; i++) {
            if (!e[i].dir) {
                p->seen++;
                take_file(fs, p, dir, e[i], tick, ctx, &go);
            } else if (e[i].name[0] != '.' && strcasecmp(e[i].name, "System Volume Information")) {
                char sub[CM_PATH];
                if (depth >= RI_DEPTH || strlen(dir) + 1 + strlen(e[i].name) >= sizeof(sub)) {
                    p->unread = true;
                    continue;
                }
                snprintf(sub, sizeof(sub), "%s/%s", dir, e[i].name);
                go = walk(page, fs, sub, depth + 1, p, tick, ctx);
            }
        }
        snprintf(after, sizeof(after), "%s", e[n - 1].name);
        after_dir = e[n - 1].dir;
    }
    free(e);
    return go;
}

bool ri_walk(RiPage page, FoFs &fs, const char *root, RiPlan *p, RiTick tick, void *ctx)
{
    snprintf(p->root, sizeof(p->root), "%s", root);
    size_t l = strlen(p->root);
    while (l > 1 && p->root[l - 1] == '/') {
        p->root[--l] = 0;
    }
    return walk(page, fs, p->root, 0, p, tick, ctx);
}

// "VIC-20" and "vic20" are one word: letters and digits only, case ignored
static bool same_word(const char *a, int an, const char *b)
{
    int i = 0;
    for (;;) {
        while (i < an && !isalnum((unsigned char)a[i])) {
            i++;
        }
        while (*b && !isalnum((unsigned char)*b)) {
            b++;
        }
        if (i >= an || !*b) {
            return i >= an && !*b;
        }
        if (tolower((unsigned char)a[i++]) != tolower((unsigned char)*b++)) {
            return false;
        }
    }
}

// The file lies in a folder named as the core (VIC20/kernal, C128/kernal: two machines use one file name)
static bool own_folder(const RiFile &f, const char *core)
{
    for (const char *s = f.path; *s == '/'; ) {
        const char *e = strchr(s + 1, '/');
        if (!e) {
            break;
        }
        if (same_word(s + 1, (int)(e - s - 1), core)) {
            return true;
        }
        s = e;
    }
    return false;
}

static bool in_list(const CmEntry *e, int n, const char *name)
{
    for (int i = 0; i < n; i++) {
        if (!strcasecmp(e[i].name, name)) {
            return true;
        }
    }
    return false;
}

struct Sort {
    CmEntry e[CM_SUB + 48];
    int n;
};

static void plan_copy(RiPlan *p, int core, int row, int file, const char *as, Sort &s)
{
    if (p->ncopies >= RI_COPIES || s.n >= (int)(sizeof(s.e) / sizeof(s.e[0]))) {
        p->full = true;
        return;
    }
    RiCopy &c = p->copy[p->ncopies++];
    memset(&c, 0, sizeof(c));
    c.file = (short)file;
    c.core = (short)core;
    snprintf(c.as, sizeof(c.as), "%s", as);
    int at;
    if (listed(p->core[core], row, p->file[file], &at) >= 0) {
        c.role = p->core[core].rows->req[row].role;
        c.label = p->core[core].sums[at].label;
    }
    memset(&s.e[s.n], 0, sizeof(s.e[0]));
    snprintf(s.e[s.n].name, sizeof(s.e[0].name), "%s", as);
    s.e[s.n++].size = p->file[file].size;
    p->core[core].ncopy++;
}

// How well a file fits a row, the smallest first. A file with a name and a size the core takes in a folder named as the core (that folder is the person's own word): the first
// accepted name, a listed dump before another file of that name. Then the dumps the core lists (T378), whatever they are called, in the order of the list: first those with an accepted
// name. Then any other file with an accepted name and size.
#define RANK_LISTED 10000
#define RANK_NAME 100000
#define RANK_NONE (1 << 20)
static int rank_of(const RiCore &c, int row, const RiFile &f, const char *core_name)
{
    const int k = cm_row_takes(c.rows->req[row], f.name(), f.size), l = listed(c, row, f);
    if (k >= 0 && own_folder(f, core_name)) {
        return k * 200 + (l >= 0 ? l : 199);
    }
    return l >= 0 ? RANK_LISTED + (k >= 0 ? 0 : 200) * 20 + l * 20 + (k >= 0 ? k : 0) : k >= 0 ? RANK_NAME + k : RANK_NONE;
}

// The name a listed dump gets: its own when the core takes it, else the accepted name that holds the first word of its label (901465-22: the PET tells its models by it), else the first
// one; never a name that is there. False: every accepted name is there.
static bool dump_name(const CmReq &r, const RiFile &f, const char *label, const Sort &s, char *out, int cap)
{
    if (cm_row_takes(r, f.name(), f.size) >= 0 && !in_list(s.e, s.n, f.name())) {
        snprintf(out, (size_t)cap, "%s", f.name());
        return true;
    }
    char word[ROMSUM_LABEL];
    snprintf(word, sizeof(word), "%s", label);
    word[strcspn(word, " ")] = 0;
    for (int pass = word[0] ? 0 : 1; pass < 2; pass++) {
        for (int k = 0; cm_row_name(r, k, out, cap); k++) {
            if ((pass || strstr(out, word)) && !in_list(s.e, s.n, out)) {
                return true;
            }
        }
    }
    return false;
}

// A row with names: the file that fits it best (rank_of). Several files of one accepted name with different bytes, none of them listed: none is taken and it is said.
static void sort_named(FoFs &fs, RiPlan *p, int core, int row, Sort &s)
{
    const RiCore &c = p->core[core];
    const char *cn = base_name(c.dir);
    int best = -1, rank = RANK_NONE, at = 0;
    for (int i = 0; i < p->nfiles; i++) {
        const int rk = rank_of(c, row, p->file[i], cn);
        if (rk < rank) {
            rank = rk;
            best = i;
        }
    }
    if (best < 0 || (p->start && rank >= RANK_NAME && row_listed(c, row))) {      // T414: before a start, never a mere match of name and size where dumps are listed
        return;
    }
    if (listed(c, row, p->file[best], &at) >= 0) {                // the same place in the list is the same content
        char as[48];
        if (dump_name(c.rows->req[row], p->file[best], c.sums[at].label, s, as, sizeof(as))) {
            plan_copy(p, core, row, best, as, s);
        }
        return;
    }
    for (int i = best + 1; i < p->nfiles; i++) {
        RiFile &a = p->file[best], &b = p->file[i];
        if (rank_of(c, row, b, cn) == rank && (!sha_file(fs, a) || !sha_file(fs, b) || memcmp(a.sha, b.sha, 32))) {
            snprintf(p->core[core].unsure, sizeof(p->core[core].unsure), "%s", a.name());
            return;
        }
    }
    if (in_list(s.e, s.n, p->file[best].name())) {
        return;                                                   // a file of that name with a wrong size is there: it is never overwritten, the row stays missing
    }
    plan_copy(p, core, row, best, p->file[best].name(), s);
}

// ---- a set (the Kickstarts) ----
// A core lists the files of its set by name and its choice Auto starts the first one of the version it wants (app/loaders/kickstart.cc ks_pick, coreapp/src/romset.cc). So a file more in the
// folder can change what a person's machine starts with. The rule of the import: what Auto starts today it starts after the import too.
#define KS_AGA 39            // kickstart.h KS_VER_AGA, KS_VER_13
#define KS_13 34

struct SetName {
    char name[56];
    uint16_t ver;
};
struct SetList {
    SetName f[RI_SET_MAX];
    int n;
};

// 0 the version Auto wants, 1 one of the same family, 2 another Kickstart, 3 none
static int auto_class(uint16_t ver, int want)
{
    return ver == want ? 0 : !ver ? 3 : (want >= KS_AGA ? ver >= KS_AGA : ver <= KS_13) ? 1 : 2;
}

// What Auto starts: the best class, in it the first name
static int set_auto(const SetList &l, int want)
{
    int best = -1;
    for (int i = 0; i < l.n; i++) {
        const int d = best < 0 ? -1 : auto_class(l.f[i].ver, want) - auto_class(l.f[best].ver, want);
        if (d < 0 || (d == 0 && strcasecmp(l.f[i].name, l.f[best].name) < 0)) {
            best = i;
        }
    }
    return best;
}

static bool set_add(SetList &l, const char *name, uint16_t ver)
{
    if (l.n >= RI_SET_MAX) {
        return false;
    }
    snprintf(l.f[l.n].name, sizeof(l.f[0].name), "%s", name);
    l.f[l.n++].ver = ver;
    return true;
}

// The name a file of a set gets: its own; a long one, one that is taken or has not the extension: by its version, or without a version by its own name with a number
static void set_name(const CmReq &r, const RiFile &f, bool own, const Sort &s, char *as, int cap)
{
    if (own && strlen(f.name()) < 40 && !in_list(s.e, s.n, f.name())) {
        snprintf(as, (size_t)cap, "%s", f.name());
        return;
    }
    int k = 0;
    do {
        if (!f.head) {
            const char *dot = strrchr(f.name(), '.');
            const int l = dot && dot > f.name() ? (int)(dot - f.name()) : (int)strlen(f.name());
            char no[8] = "";
            if (k) {
                snprintf(no, sizeof(no), "-%d", k + 1);
            }
            char stem[31];                                        // the board's printf knows no precision from an argument
            snprintf(stem, l < 30 ? l + 1 : sizeof(stem), "%s", f.name());
            snprintf(as, (size_t)cap, "%s%s%s", stem, no, r.names);
        } else if (k) {
            snprintf(as, (size_t)cap, "kick%u-%u-%d%s", f.ver, f.rev, k + 1, r.names);
        } else {
            snprintf(as, (size_t)cap, "kick%u-%u%s", f.ver, f.rev, r.names);
        }
    } while (in_list(s.e, s.n, as) && ++k < 20);
}

// Is the file in the core's folder already, or in the plan, under any name?
static bool set_has(FoFs &fs, const RiPlan *p, int core, RiFile &f, const Sort &s, int there)
{
    if (!sha_file(fs, f)) {
        return true;                                              // not readable: nothing to copy
    }
    for (int k = 0; k < p->ncopies; k++) {
        const RiFile &o = p->file[p->copy[k].file];
        if (p->copy[k].core == core && o.hashed && !memcmp(o.sha, f.sha, 32)) {
            return true;
        }
    }
    for (int k = 0; k < there; k++) {
        char q[CM_PATH + 70];
        uint8_t sh[32];
        snprintf(q, sizeof(q), "%s/roms/%s", p->core[core].dir, s.e[k].name);
        if (s.e[k].size == f.size && (!strcmp(q, f.path) || (sha_of(fs, q, sh) && !memcmp(sh, f.sha, 32)))) {
            return true;
        }
    }
    return false;
}

// T414: before a start a row with listed dumps takes no file of a set by name and size alone: a listed one, one in a folder named as the core, or a Kickstart by its version
static bool start_takes(const RiPlan *p, int core, int row, const RiFile &f)
{
    const RiCore &c = p->core[core];
    return !p->start || f.head || !row_listed(c, row) || listed(c, row, f) >= 0 || own_folder(f, base_name(c.dir));
}

// An empty folder: the file Auto shall start. The first dump of the core's list; without one the version Auto wants, its highest revision; two different files of that revision cannot be told
// apart (3.1 (40.68) is there for the A1200, the A3000 and the A4000): none is taken and it is said. -1: none
static int set_first(FoFs &fs, RiPlan *p, int core, int row)
{
    const CmReq &r = p->core[core].rows->req[row];
    const int want = r.flags >> 4;
    int best = -1, rank = 0;
    bool twice = false;
    for (int i = 0; i < p->nfiles; i++) {
        RiFile &f = p->file[i];
        const int l = listed(p->core[core], row, f);
        if ((l < 0 && cm_row_takes(r, f.name(), f.size) < 0) || (want && !f.head) || !start_takes(p, core, row, f)) {
            continue;
        }
        const int cls = want ? auto_class(f.ver, want) : 0;
        const int rk = cls * 100000000 + (l >= 0 ? l : 10000000 - (f.ver & 127) * 65536 - (f.rev & 0xFFFF));
        if (best < 0 || rk < rank) {
            best = i;
            rank = rk;
            twice = false;
        } else if (rk == rank && want && l < 0) {
            RiFile &a = p->file[best];
            twice = twice || !sha_file(fs, a) || !sha_file(fs, f) || memcmp(a.sha, f.sha, 32);
        }
    }
    if (twice) {
        snprintf(p->core[core].unsure, sizeof(p->core[core].unsure), "%s %u.%u", r.role, p->file[best].ver, p->file[best].rev);
        return -1;
    }
    return best;
}

// First the file for Auto when the core has none, then every other one (the listed dumps before the others, the same bytes once, at most as many as the core reads) that leaves Auto as it is.
static void sort_set(FoFs &fs, RiPlan *p, int core, int row, Sort &s)
{
    const CmReq &r = p->core[core].rows->req[row];
    const int want = r.flags >> 4, there = s.n;
    SetList l;
    l.n = 0;
    for (int i = 0; i < there; i++) {
        if (cm_row_takes(r, s.e[i].name, s.e[i].size) < 0) {
            continue;
        }
        uint16_t ver = 0, rev = 0;
        char q[CM_PATH + 70];
        snprintf(q, sizeof(q), "%s/roms/%s", p->core[core].dir, s.e[i].name);
        if (want && !kick_version(fs, q, &ver, &rev)) {
            ver = 0;
        }
        if (!set_add(l, s.e[i].name, ver)) {
            return;                                               // the core reads no more
        }
    }
    int first = -1;
    if (!l.n) {
        first = set_first(fs, p, core, row);
        if (first < 0) {
            return;
        }
    }
    for (int pass = first >= 0 ? -1 : 0; pass < 2; pass++) {
        for (int i = 0; i < p->nfiles; i++) {
            RiFile &f = p->file[i];
            const bool named = cm_row_takes(r, f.name(), f.size) >= 0, known = listed(p->core[core], row, f) >= 0;
            if ((!named && !known) || (want && !f.head) || (pass < 0 ? i != first : (known ? 0 : 1) != pass) || !start_takes(p, core, row, f) || set_has(fs, p, core, f, s, there)) {
                continue;
            }
            char as[48];
            SetList t;
            bool keeps = false;
            for (int own = named ? 1 : 0; own >= 0 && !keeps; own--) {        // its own name; when Auto would start it by that one, the name by its version
                set_name(r, f, own != 0, s, as, sizeof(as));
                t = l;
                if (!set_add(t, as, f.ver)) {
                    return;
                }
                keeps = !l.n || set_auto(t, want) != t.n - 1;
            }
            if (!keeps) {
                p->core[core].left++;                             // it stays where it is
                continue;
            }
            l = t;
            plan_copy(p, core, row, i, as, s);
        }
    }
}

bool ri_sort(CmFs &list, FoFs &fs, RiPlan *p, RiTick tick, void *ctx)
{
    static Sort s;
    for (int c = 0; c < p->ncores; c++) {
        RiCore &o = p->core[c];
        char dir[CM_PATH + 8];
        if (tick && tick(ctx, o.label, p->nfiles)) {
            return false;
        }
        if (!o.known) {
            continue;
        }
        snprintf(dir, sizeof(dir), "%s/roms", o.dir);
        s.n = list.dir_exists(dir) ? list.list(dir, s.e, CM_SUB) : 0;
        s.n = s.n < 0 ? 0 : s.n;
        cm_rom_status_rows(*o.rows, s.e, s.n, &o.need, &o.have, o.missing, sizeof(o.missing));
        for (int i = 0; i < o.rows->n; i++) {
            const CmReq &r = o.rows->req[i];
            if (o.elsewhere >> i & 1) {
                continue;
            }
            if (r.flags & 4) {
                sort_set(fs, p, c, i, s);
            } else if (!cm_row_present(r, s.e, s.n) && !((r.flags & 8) && (r.flags >> 4) <= o.rows->n && cm_row_present(o.rows->req[(r.flags >> 4) - 1], s.e, s.n)) &&
                       !cm_row_parts_present(*o.rows, i + 1, s.e, s.n)) {
                sort_named(fs, p, c, i, s);
            }
        }
        int need;
        cm_rom_missing_rows(*o.rows, s.e, s.n, &need, &o.after, o.missing, sizeof(o.missing));
    }
    return true;
}

bool ri_copy(FoFs &fs, RiPlan *p, int i, uint8_t *buf, uint32_t cap, FoProgress cb, void *ctx)
{
    RiCopy &c = p->copy[i];
    const RiFile &f = p->file[c.file];
    char dir[CM_PATH + 8];
    FoStat st;
    FoPlan pl;
    c.done = true;
    snprintf(dir, sizeof(dir), "%s", p->core[c.core].dir);
    if (!fs.stat(dir, &st) && !fs.make_dir(dir)) {
        c.why = "the folder of the core could not be made";
        return true;
    }
    snprintf(dir, sizeof(dir), "%s/roms", p->core[c.core].dir);
    if (!fs.stat(dir, &st) && !fs.make_dir(dir)) {
        c.why = "the roms folder could not be made";
        return true;
    }
    FoResult r = fo_plan(fs, f.path, dir, false, &pl, c.as);       // the target name: the copy may have another one than its source
    if (r == FO_OK) {
        r = fo_copy(fs, pl, false, buf, cap, cb, ctx);
    }
    c.why = r == FO_OK ? 0 : r == FO_EXISTS ? "a file of that name is there and stays" : fo_text(r);
    return r != FO_CANCELLED;
}

// ---- T414: the folder set in F8, and the search before a start ----------------------------------------------------------------
bool ri_folder(const char *set, bool (*there)(const char *path), char *out, int cap)
{
    snprintf(out, (size_t)cap, "%s", set);
    if (there(set)) {
        return true;
    }
    if (set[0] != '/' || strncasecmp(set + 1, "usb", 3)) {
        return false;
    }
    const int vl = setloc_volume_len(set + 1);                        // "USB0", "USB0/Part2"
    const char *rest = set + 1 + vl;
    if (!rest[0]) {
        return false;                                                 // a drive alone: another stick is not that folder
    }
    const int dl = (int)strcspn(set + 1, "/");                         // the drive's name in `set`; behind it the partition, if any
    char part[12] = "";
    if (vl > dl && vl - dl < (int)sizeof(part)) {
        memcpy(part, set + 1 + dl, (size_t)(vl - dl));
        part[vl - dl] = 0;
    }
    SetVolume v[SETLOC_VOLS_MAX];
    const int n = setloc_volumes_fn() ? setloc_volumes_fn()(v, SETLOC_VOLS_MAX) : 0;
    for (int i = 0; i < n; i++) {
        char p[CM_PATH];
        const int vd = (int)strcspn(v[i].name, "/");
        if (strncasecmp(v[i].name, "usb", 3) || (vd == dl && !strncasecmp(v[i].name, set + 1, (size_t)dl))) {
            continue;
        }
        char drive[16];
        snprintf(drive, sizeof(drive), "%s", v[i].name);
        if (vd < (int)sizeof(drive)) {
            drive[vd] = 0;
        }
        if (snprintf(p, sizeof(p), "/%s%s%s", drive, part[0] ? part : v[i].name + vd, rest) < (int)sizeof(p) && there(p)) {
            snprintf(out, (size_t)cap, "%s", p);
            return true;
        }
    }
    return false;
}

void ri_short(const char *path, char *out, int cap, int max)
{
    const int n = (int)strlen(path);
    if (n <= max) {
        snprintf(out, (size_t)cap, "%s", path);
        return;
    }
    int h = max / 3, t = n - (max - h - 3);
    while (h > 0 && (path[h] & 0xC0) == 0x80) {
        h--;
    }
    while (t < n && (path[t] & 0xC0) == 0x80) {
        t++;
    }
    snprintf(out, (size_t)cap, "%s", path);
    if (h < cap) {
        snprintf(out + h, (size_t)(cap - h), "...%s", path + t);
    }
}

void ri_cut_names(const char *names, char *out, int cap, int max)
{
    if ((int)strlen(names) <= max) {
        snprintf(out, (size_t)cap, "%s", names);
        return;
    }
    int end = 0;
    for (int i = 1; i <= max - 5; i++) {                       // room for ", ..."
        if (names[i] == ',') {
            end = i;
        }
    }
    const char *tail = ", ...";
    if (!end) {                                                // one name longer than the line
        end = max - 3;
        tail = "...";
    }
    snprintf(out, (size_t)cap, "%s", names);
    if (end < cap) {
        snprintf(out + end, (size_t)(cap - end), "%s", tail);
    }
}

namespace {
struct StartRun {
    const RiStartIo &io;
    const char *line;
    bool stopped;
};
bool start_ask(StartRun &r)
{
    r.stopped = r.stopped || r.io.say(r.io.ctx, r.line);
    return r.stopped;
}
bool start_tick(void *ctx, const char *, int) { return start_ask(*(StartRun *)ctx); }
int start_copy(void *ctx, int, uint64_t, uint64_t) { return start_ask(*(StartRun *)ctx); }
// The notice stays 2 s, the keys are looked at
void start_show(StartRun &r, const char *line)
{
    r.line = line;
    for (int i = 0; i < 20 && !start_ask(r); i++) {
        r.io.wait(r.io.ctx, 100);
    }
}
// The files a row takes in the places the core copies ROMs from itself, one per row
struct Elsewhere {
    CmEntry e[CM_ROWS];
    int n;
    uint32_t rows;
};
// What the core's folder has, with what it copies from elsewhere: true when it can start; else the names in `missing`
bool start_complete(CmFs &list, const char *roms, const CmRows &rows, const Elsewhere *other, int *need, int *have, char *missing, int missing_len)
{
    CmEntry *e = (CmEntry *)malloc((CM_SUB + CM_ROWS) * sizeof(CmEntry));
    if (!e) {
        return true;                                                  // no memory: as if nothing was missing, the start goes on
    }
    int n = list.dir_exists(roms) ? list.list(roms, e, CM_SUB) : 0;
    n = n < 0 ? 0 : n;
    for (int i = 0; other && i < other->n; i++) {
        e[n++] = other->e[i];
    }
    cm_rom_status_rows(rows, e, n, need, have, missing, missing_len);
    free(e);
    return *have >= *need;
}
// The core's own places (corefolder.h rom_place), by the same names and sizes. The board's /flash/roms counts for a core that is the firmware
// of a board of its own (own_board: TRX64U copies its ROMs from there at its first start) or whose .cor states no ROM needs. For any other machine a file of that name and size there is
// a wrong ROM.
void look_elsewhere(CmFs &list, const char *cor, const char *folder, bool flash, const CmRows &rows, Elsewhere *out)
{
    enum { N = 128 };                                                 // as many as the core reads of a folder (romfind.cc)
    struct Work {
        char store[SETLOC_VOLS_MAX][SETLOC_ROOT_MAX];
        const char *roots[SETLOC_VOLS_MAX + 2];
        CmEntry e[N];
    };
    out->n = 0;
    out->rows = 0;
    Work *w = (Work *)malloc(sizeof(Work));
    if (!w) {
        return;
    }
    w->roots[0] = "/flash";
    const int nr = setloc_roots(w->store, SETLOC_VOLS_MAX, false);
    for (int i = 0; i < nr; i++) {
        w->roots[i + 1] = w->store[i];
    }
    w->roots[nr + 1] = 0;
    char beside[CM_PATH + 8], src[CM_PATH + 8];
    snprintf(beside, sizeof(beside), "%s", cor);
    char *slash = strrchr(beside, '/');
    snprintf(slash ? slash : beside, 8, "/roms");
    bool shared = false;
    for (int i = 0; i < rows.n; i++) {
        shared = shared || (rows.req[i].flags & 2);
    }
    int kind;
    for (int k = 0; rom_place(k, flash ? ROM_FLASH_PLACE : 0, w->roots, folder, shared, beside, src, sizeof(src), &kind); k++) {
        if ((kind == ROMPLACE_CORE && !folder[0]) || !list.dir_exists(src)) {
            continue;
        }
        const int n = list.list(src, w->e, N);
        for (int i = 0; i < rows.n; i++) {
            const CmReq &r = rows.req[i];
            if ((out->rows >> i & 1) || (kind == ROMPLACE_SHARED && !(r.flags & 2)) || ((r.flags & 4) && kind != ROMPLACE_BOARD && kind != ROMPLACE_CORE)) {
                continue;
            }
            for (int f = 0; f < n; f++) {
                if (!w->e[f].dir && cm_row_takes(r, w->e[f].name, w->e[f].size) >= 0) {
                    out->rows |= 1u << i;
                    out->e[out->n++] = w->e[f];
                    break;
                }
            }
        }
    }
    free(w);
}
}  // namespace

int ri_start(CmFs &list, FoFs &fs, RiPage page, bool (*there)(const char *path), const char *cor, const char *set, const RiStartIo &io, const char **why)
{
    static char said[128 + 48];
    const size_t cl = strlen(cor);
    if (!set[0] || cl < 5 || cl >= CM_PATH || strcasecmp(cor + cl - 4, ".cor")) {
        return RI_GO;                                                 // D4: no folder set, nothing is read
    }
    const uint32_t t0 = io.now(io.ctx);
    char dir[CM_PATH], roms[CM_PATH + 8], missing[CM_MISS], log[CM_PATH + CM_MISS + 64];
    snprintf(dir, sizeof(dir), "%s", cor);
    dir[cl - 4] = 0;
    snprintf(roms, sizeof(roms), "%s/roms", dir);
    CmRows *rows = 0;
    void *m = malloc(sizeof(CmRows));
    int need = 0, have = 0;
    bool complete = true, stated = false;
    if (m) {
        rows = new (m) CmRows;
        stated = list.core_roms(cor, rows);
        complete = (!stated && !cm_rows_of_core(list, cor, rows)) || start_complete(list, roms, *rows, 0, &need, &have, missing, sizeof(missing));
    }
    snprintf(log, sizeof(log), "[host] roms: %d of %d there, looked in %u ms", have, need, (unsigned)(io.now(io.ctx) - t0));
    io.log(io.ctx, log);
    Elsewhere *other = 0;
    if (!complete) {                                                  // what the core copies itself at its start is not looked for
        other = (Elsewhere *)malloc(sizeof(Elsewhere));
        if (other) {
            char folder[32] = "";
            bool own_board = false;
            if (stated) {
                list.core_folder(cor, folder, sizeof(folder), &own_board);
            } else if (rows->n) {
                snprintf(folder, sizeof(folder), "%s", rows->req[0].folder);
            }
            look_elsewhere(list, cor, folder, !stated || own_board, *rows, other);
            complete = start_complete(list, roms, *rows, other, &need, &have, missing, sizeof(missing));
            if (complete) {
                io.log(io.ctx, "[host] roms: the core has them in a place of its own");
            }
        } else {
            complete = true;                                          // no memory: as if nothing was missing
        }
    }
    if (complete) {
        free(other);
        if (rows) {
            rows->~CmRows();
            free(rows);
        }
        return RI_GO;
    }
    StartRun r = { io, said, false };
    char at[CM_PATH], name[48];
    int result = RI_GO;
    RiPlan *plan = 0;
    uint8_t *buf = 0;
    char cut[64];
    if (!ri_folder(set, there, at, sizeof(at))) {
        ri_short(set, name, sizeof(name), 26);
        ri_cut_names(missing, cut, sizeof(cut), 55);
        snprintf(said, sizeof(said), "%s is not there:\n%s", name, cut);
        snprintf(log, sizeof(log), "[host] roms: %s is not there: %s", set, missing);
        io.log(io.ctx, log);
        start_show(r, said);
    } else {
        ri_short(at, name, sizeof(name), 26);
        snprintf(said, sizeof(said), "Looking for ROMs in %s", name);
        plan = ri_plan_new();
        buf = (uint8_t *)malloc(32768);
        const char *base = base_name(dir);
        if (!plan || !buf) {
            io.log(io.ctx, "[host] roms: no memory for the search");
        } else if (!start_ask(r) && ri_core_one(list, cor, dir, base, plan)) {
            plan->start = true;
            if (plan->ncores) {
                plan->core[0].elsewhere = other->rows;
            }
            if (ri_walk(page, fs, at, plan, start_tick, &r) && ri_sort(list, fs, plan, start_tick, &r)) {
                static char bad[128];
                bool failed = false;
                for (int i = 0; i < plan->ncopies && !start_ask(r); i++) {
                    if (ri_copy(fs, plan, i, buf, 32768, start_copy, &r) && plan->copy[i].why) {
                        if (!failed) {
                            snprintf(bad, sizeof(bad), "%s not copied: %s", plan->copy[i].as, plan->copy[i].why);
                            failed = true;
                        }
                        snprintf(log, sizeof(log), "[host] roms: %s not copied: %s", plan->copy[i].as, plan->copy[i].why);
                        io.log(io.ctx, log);
                    } else if (plan->copy[i].done && !plan->copy[i].why) {
                        snprintf(log, sizeof(log), "[host] roms: %s copied from %s", plan->copy[i].as, plan->file[plan->copy[i].file].path);
                        io.log(io.ctx, log);
                    }
                }
                snprintf(log, sizeof(log), "[host] roms: %d files looked at, %d copies, %u ms", plan->seen, plan->ncopies, (unsigned)(io.now(io.ctx) - t0));
                io.log(io.ctx, log);
                if (!r.stopped && !start_complete(list, roms, *rows, other, &need, &have, missing, sizeof(missing))) {
                    if (failed) {                                     // a copy that failed stops the start only when the core lacks a ROM
                        *why = bad;
                        result = RI_FAILED;
                    } else {
                        ri_cut_names(missing, cut, sizeof(cut), 55);
                        snprintf(said, sizeof(said), "Not found in %s:\n%s", name, cut);
                        snprintf(log, sizeof(log), "[host] roms: not found in %s: %s", at, missing);
                        io.log(io.ctx, log);
                        start_show(r, said);
                    }
                }
            }
        }
    }
    free(other);
    free(buf);
    ri_plan_free(plan);
    rows->~CmRows();
    free(rows);
    return r.stopped ? RI_STOPPED : result;
}

// ---- the folder the web page puts dropped files into ----
bool hc_roms_drop_root(const char *path)
{
    SetVolume v[SETLOC_VOLS_MAX];
    const int n = path[0] == '/' && setloc_volumes_fn() ? setloc_volumes_fn()(v, SETLOC_VOLS_MAX) : 0;
    for (int i = 0; i < n; i++) {
        if (!strcasecmp(v[i].name, path + 1)) {
            return true;
        }
    }
    return false;
}

bool hc_roms_drop_ours(FoFs &fs, const char *folder)
{
    static const char want[] = HC_ROMS_MARK_TEXT;
    char p[CM_PATH + 60], got[sizeof(want)];
    if (snprintf(p, sizeof(p), "%s/%s", folder, HC_ROMS_MARK) >= (int)sizeof(p)) {
        return false;
    }
    void *h = fs.open_read(p);
    if (!h) {
        return false;
    }
    const int n = fs.read(h, got, sizeof(got));
    fs.close(h);
    return n == (int)sizeof(want) - 1 && !memcmp(got, want, sizeof(want) - 1);
}

// The files in the page's folder (it has no subfolders), and with `whole` the folder itself: the mark goes last, so a cut in between leaves a folder that is still known as ours, or an empty one.
void hc_roms_drop_clear(FoFs &fs, CmFs &cm, const char *dir, bool whole)
{
    static CmEntry e[64];
    char p[CM_PATH + 60];
    if (!hc_roms_drop_ours(fs, dir)) {
        return;
    }
    for (int round = 0; round < 8; round++) {
        const int n = cm.list(dir, e, 64);
        int gone = 0;
        for (int i = 0; i < n; i++) {
            snprintf(p, sizeof(p), "%s/%s", dir, e[i].name);
            gone += !e[i].dir && strcasecmp(e[i].name, HC_ROMS_MARK) && fo_delete(fs, p) == FO_OK;
        }
        if (n < 64 || !gone) {
            break;
        }
    }
    if (whole && fs.dir_entries(dir) == 1) {
        snprintf(p, sizeof(p), "%s/%s", dir, HC_ROMS_MARK);
        fo_delete(fs, p);
        fo_delete(fs, dir);
    }
}

bool hc_roms_drop_open(FoFs &fs, CmFs &cm, const char *medium, char *folder, int cap, const char **why)
{
    FoStat st;
    if (!hc_roms_drop_root(medium)) {
        *why = "Put an SD card or a USB stick into the board first.";
        return false;
    }
    snprintf(folder, (size_t)cap, "%s/%s", medium, HC_ROMS_DROP);
    if (hc_roms_drop_ours(fs, folder)) {
        hc_roms_drop_clear(fs, cm, folder, false);
        return true;
    }
    if (fs.stat(folder, &st) ? !st.dir || fo_delete(fs, folder) != FO_OK : !cfgswap_absent(&fs, folder)) {      // an empty one goes (a cut before the mark); fo_delete refuses one with anything in it. A stat that failed is no proof that it is not there
        *why = "The drive has a folder trx64-rom-drop that this host did not make. Rename it first.";
        return false;
    }
    char p[CM_PATH + 60];
    snprintf(p, sizeof(p), "%s/%s", folder, HC_ROMS_MARK);
    static const char text[] = HC_ROMS_MARK_TEXT;
    void *h = fs.make_dir(folder) ? fs.open_write(p) : 0;
    const bool w = h && fs.write(h, text, sizeof(text) - 1);
    if (!h || !fs.close(h) || !w || !hc_roms_drop_ours(fs, folder)) {
        if (h) {
            fo_delete(fs, p);
        }
        fo_delete(fs, folder);                                                        // only an empty one
        *why = "The drive did not make a folder for the files. Is it write protected?";
        return false;
    }
    return true;
}
