// MultiCore's folder and settings to another place (mcmove.h).
#include "mcmove.h"
#include "cfgswap.h"
#include <ctype.h>
#include <new>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define MC_DEPTH 16
#define MC_CFG_MAX (64 * 1024)                 // a core's text file with paths in it is never larger

namespace {

bool fail(McPlan *pl, const char *text)
{
    snprintf(pl->err, sizeof(pl->err), "%s", text);
    return false;
}

bool is_there(FoFs &fs, const char *p)
{
    FoStat st;
    return fs.stat(p, &st);
}

// 1 there, 0 certainly not there, -1 the medium does not say. A stat that fails alone is no proof: a read error looks the same.
int there(FoFs &fs, const char *p)
{
    return is_there(fs, p) ? 1 : cfgswap_absent(&fs, p) ? 0 : -1;
}

uint64_t path_id(const char *p)
{
    uint64_t h = 14695981039346656037ull;
    for (; *p; p++) {
        h = (h ^ (uint8_t)tolower((unsigned char)*p)) * 1099511628211ull;
    }
    return h;
}
// The source as it is before its copy starts. No memory: not noted, so the file is kept later.
void seen_add(McPlan *pl, const char *path, const FoStat &st)
{
    if (!pl) {
        return;
    }
    if (pl->nseen == pl->cseen) {
        const int c = pl->cseen ? pl->cseen * 2 : 256;
        McSeen *s = (McSeen *)realloc(pl->seen, (size_t)c * sizeof(McSeen));
        if (!s) {
            return;
        }
        pl->seen = s;
        pl->cseen = c;
    }
    const McSeen n = { path_id(path), st.size, st.mtime };
    pl->seen[pl->nseen++] = n;
}
bool seen_same(const McPlan *pl, const char *path, const FoStat &st)
{
    const uint64_t id = path_id(path);
    for (int i = pl->nseen - 1; i >= 0; i--) {                          // the last copy of it counts
        if (pl->seen[i].path == id) {
            return pl->seen[i].size == st.size && pl->seen[i].mtime == st.mtime;
        }
    }
    return false;
}

void name_of(const char *path, char *out, int n)                        // the last part, cut (the board's printf takes no precision for a string)
{
    const char *b = strrchr(path, '/');
    b = b ? b + 1 : path;
    const size_t l = strlen(b) < (size_t)n - 1 ? strlen(b) : (size_t)n - 1;
    memcpy(out, b, l);
    out[l] = 0;
}

// Every entry below `root`: a folder before its files, or after them (`post`: a delete). `fn` false stops the walk.
struct Walk {
    const McEnv &e;
    bool post;
    bool (*fn)(void *ctx, const char *path, bool dir, uint64_t size);
    void *ctx;
    char path[FO_PATH_MAX];
    bool unread, toolong;
    char bad[61];                                                       // toolong: the name it happened at
    bool stopped;
    Walk(const McEnv &en, bool p, bool (*f)(void *, const char *, bool, uint64_t), void *c) : e(en), post(p), fn(f), ctx(c), unread(false), toolong(false), stopped(false) { bad[0] = 0; }
    bool run(const char *root)
    {
        snprintf(path, sizeof(path), "%s", root);
        level(0);
        return !stopped && !unread && !toolong;
    }
private:
    enum { N = 16 };
    void level(int depth)
    {
        if (depth >= MC_DEPTH) {
            toolong = true;
            name_of(path, bad, sizeof(bad));
            return;
        }
        HostPageEntry *en = (HostPageEntry *)malloc(sizeof(HostPageEntry) * (N + 1));     // the last one: where the next page goes on
        if (!en) {
            unread = true;
            return;
        }
        HostPageEntry &last = en[N];
        last.name[0] = 0;
        last.dir = true;
        const size_t l = strlen(path);
        while (!stopped && !toolong) {
            const int n = e.page(path, last.name, last.dir, en, N, 0);
            if (n < 0) {
                unread = true;
                break;
            }
            for (int i = 0; i < n && !stopped && !unread && !toolong; i++) {
                if (!strcmp(en[i].name, ".") || !strcmp(en[i].name, "..")) {
                    continue;
                }
                if (l + 1 + strlen(en[i].name) >= sizeof(path)) {
                    toolong = true;
                    snprintf(bad, sizeof(bad), "%s", en[i].name);
                    break;
                }
                snprintf(path + l, sizeof(path) - l, "/%s", en[i].name);
                if (!en[i].dir || !post) {
                    stopped = !fn(ctx, path, en[i].dir, en[i].size);
                }
                if (en[i].dir && !stopped) {
                    level(depth + 1);
                    if (post && !stopped) {
                        stopped = !fn(ctx, path, true, 0);
                    }
                }
                path[l] = 0;
            }
            if (n < N || unread) {
                break;
            }
            last = en[N - 1];
        }
        free(en);
    }
};

bool put(FoFs &fs, const char *path, const void *data, uint32_t n)      // written and read back
{
    void *h = fs.open_write(path);
    if (!h) {
        return false;
    }
    const bool w = n == 0 || fs.write(h, data, n);
    if (!fs.close(h) || !w) {
        return false;
    }
    h = fs.open_read(path);
    if (!h) {
        return false;
    }
    uint8_t c[256];
    uint32_t off = 0;
    int r;
    bool same = true;
    while (same && (r = fs.read(h, c, sizeof(c))) != 0) {
        same = r > 0 && off + (uint32_t)r <= n && !memcmp(c, (const uint8_t *)data + off, (size_t)r);
        off += r > 0 ? (uint32_t)r : 0;
    }
    fs.close(h);
    return same && off == n;
}

// The whole file on the heap with a 0 behind it: null when it is certainly not there (*n -1), too large (-2) or not readable now (-3)
char *get(FoFs &fs, const char *path, uint32_t max, int *n)
{
    FoStat st;
    if (!fs.stat(path, &st)) {
        *n = cfgswap_absent(&fs, path) ? -1 : -3;
        return 0;
    }
    *n = -2;
    if (st.dir || st.size > max) {
        return 0;
    }
    *n = -3;
    char *t = (char *)malloc((size_t)st.size + 1);
    void *h = t ? fs.open_read(path) : 0;
    uint32_t got = 0;
    int r = 0;
    while (h && got < st.size && (r = fs.read(h, t + got, (uint32_t)st.size - got)) > 0) {
        got += (uint32_t)r;
    }
    if (h) {
        fs.close(h);
    }
    if (!h || got != st.size) {
        free(t);
        return 0;
    }
    t[got] = 0;
    *n = (int)got;
    return t;
}

// A file copied under its own name and compared with the source; the secret files take this way, too (no second name they would lie open under).
bool copy_plain(const McEnv &e, const char *src, const char *dst)
{
    int n;
    char *t = get(*e.fs, src, 1024 * 1024, &n);
    const bool ok = t && put(*e.fs, dst, t, (uint32_t)n);
    free(t);
    return ok;
}

// An existing text file replaced: new, read back, the old one goes, the new one takes its name. A cut between the last two leaves <file>.mv, which the next pass takes first.
bool replace_text(FoFs &fs, const char *path, const char *t, int n)
{
    char tmp[FO_PATH_MAX + 4];
    snprintf(tmp, sizeof(tmp), "%s.mv", path);
    return put(fs, tmp, t, (uint32_t)n) && fs.remove(path) && fs.rename(tmp, path);
}

bool fix_file(FoFs &fs, const char *path, const char *from, const char *to, uint32_t max)
{
    char tmp[FO_PATH_MAX + 4];
    snprintf(tmp, sizeof(tmp), "%s.mv", path);
    const int have = there(fs, path);
    if (have < 0 || (!have && is_there(fs, tmp) && !fs.rename(tmp, path))) {
        return false;
    }
    int n, hits = 0;
    char *t = get(fs, path, max, &n);
    if (!t) {
        return n == -1 || (n == -2 && max == MC_CFG_MAX);       // not there; or a .cfg too large to be a text of ours: left as it is
    }
    const int cap = n * 2 + 4096;
    char *o = (char *)malloc((size_t)cap);
    const int m = o ? mc_text(t, n, from, to, o, cap, &hits) : -1;
    const bool ok = m >= 0 && (!hits || replace_text(fs, path, o, m));
    free(o);
    free(t);
    return ok;
}

struct FixCtx {
    const McEnv *e;
    const char *from, *to;
    bool ok;
    size_t root;                                                        // length of the cores folder's path
    int done, total;                                                    // its folders, for McEnv::step
};
int count_dirs(const McEnv &e, const char *path)                        // directly in it; a listing has its folders first
{
    enum { N = 16 };
    HostPageEntry *en = (HostPageEntry *)malloc(sizeof(HostPageEntry) * (N + 1));
    int k = 0, n = N;
    if (!en) {
        return 0;
    }
    memset((void *)&en[N], 0, sizeof(en[N]));
    en[N].dir = true;
    while (n == N) {
        n = e.page(path, en[N].name, en[N].dir, en, N, 0);
        for (int i = 0; i < n; i++) {
            if (!en[i].dir) {
                n = 0;
                break;
            }
            k += strcmp(en[i].name, ".") && strcmp(en[i].name, "..");
        }
        if (n == N) {
            en[N] = en[N - 1];
        }
    }
    free(en);
    return k;
}
bool ends(const char *p, const char *suffix)
{
    const size_t l = strlen(p), k = strlen(suffix);
    return l > k && !strcasecmp(p + l - k, suffix);
}
bool fix_visit(void *ctx, const char *path, bool dir, uint64_t)
{
    FixCtx &f = *(FixCtx *)ctx;
    if (dir) {
        if (f.e->step && strlen(path) > f.root && !strchr(path + f.root + 1, '/')) {
            f.e->step(f.e->ctx, MCP_PATHS, path + f.root + 1, f.done++, f.total);
        }
        return true;
    }
    char p[FO_PATH_MAX];
    snprintf(p, sizeof(p), "%s", path);
    if (ends(p, ".cfg.mv")) {
        p[strlen(p) - 3] = 0;
    }
    if (ends(p, ".cfg") && !fix_file(*f.e->fs, p, f.from, f.to, MC_CFG_MAX)) {
        f.ok = false;
    }
    return true;
}

// The entries of the boot menu below `from` point below `to`, with the size and the date their file has there (a start compares both).
bool fix_menu(const McEnv &e, const char *path, const char *from, const char *to, bool list)
{
    if (!fix_file(*e.fs, path, from, to, BOOT_LIST_TEXT_MAX)) {
        return false;
    }
    int n;
    char *t = get(*e.fs, path, BOOT_LIST_TEXT_MAX, &n);
    if (!t) {
        return n == -1;
    }
    BootCfg *c = (BootCfg *)malloc(sizeof(BootCfg));
    char *o = (char *)malloc(BOOT_LIST_TEXT_MAX);
    bool ok = c && o;
    if (ok) {
        bootcfg_init(c);
        if (list) {
            bootcfg_parse_list(c, t);
        } else {
            bootcfg_parse(c, t);
        }
        const size_t tl = strlen(to);
        int changed = 0, proven = -1;
        for (int i = 0; i < c->n; i++) {
            BootEntry &b = c->e[i];
            uint32_t size, mtime;
            if (b.mtime && !strncasecmp(b.path, to, tl) && b.path[tl] == '/' && hostfs_stat(b.path, &size, &mtime) && size == b.size && mtime != b.mtime) {
                b.mtime = mtime;                                // the content was read back when it was copied, so the check the entry had still holds
                changed++;
            }
        }
        if (changed && (!list || (bootcfg_list_complete(t, &proven) && proven == c->n))) {
            const int m = list ? bootcfg_format_list(c, o, BOOT_LIST_TEXT_MAX) : bootcfg_format(c, o, BOOT_LIST_TEXT_MAX);
            ok = m >= 0 && replace_text(*e.fs, path, o, m);
        }
    }
    free(o);
    free(c);
    free(t);
    return ok;
}

// ---- the settings files (setloc.h SETLOC_FILES) at a place ----
void set_dir(const McPlace *p, SetFile f, char *out, int n)             // p null: the flash
{
    if (p) {
        mc_path(*p, SETLOC_TRX, out, n);
    } else {
        snprintf(out, (size_t)n, "%s", setloc_row(f)->flash_dir);
    }
}
bool cache_file(int f) { return f == SETF_MENU_ROWS || f == SETF_MENU_SNAP; }      // made again by the host: they hold the old paths
bool moves(int f) { return setloc_row((SetFile)f)->cls != SETC_STAY; }

struct SetCopy {
    const McEnv *e;
    const McPlace *from, *to;
    uint64_t bytes;
    int kept;
    bool measure, del, ok;
    McPlan *pl;                                                         // what is copied is noted in it, and only what did not change since is deleted; null (a move that is finished at the next start): by the dates
    char src[FO_PATH_MAX], dst[FO_PATH_MAX];
    void one(const char *name, int f, bool cache)
    {
        char a[SETLOC_PATH_MAX], b[SETLOC_PATH_MAX];
        set_dir(from, (SetFile)f, a, sizeof(a));
        set_dir(to, (SetFile)f, b, sizeof(b));
        snprintf(src, sizeof(src), "%s/%s", a, name);
        snprintf(dst, sizeof(dst), "%s/%s", b, name);
        FoStat st, dt;
        const bool have = e->fs->stat(src, &st);
        if (!have && !del && !cfgswap_absent(e->fs, src)) {
            ok = false;                                                 // it may be there: nothing is switched on a guess
            return;
        }
        if (measure) {
            bytes += have && !cache ? st.size + 4096 : 0;
        } else if (del) {
            if (have && !cache && e->fs->stat(dst, &dt) && !dt.dir && !(pl ? seen_same(pl, src, st) : st.mtime <= dt.mtime)) {
                kept++;                                                 // written after it was copied
            } else if (have && (cache || (e->fs->stat(dst, &dt) && !dt.dir))) {
                e->fs->remove(src);
            }
        } else if (have && !cache) {
            seen_add(pl, src, st);
            ok = ok && copy_plain(*e, src, dst);
        } else if (const int d = there(*e->fs, dst)) {
            ok = ok && d > 0 && e->fs->remove(dst);                     // the place has none of its own now: one from before would count again
        }
    }
    void all()
    {
        for (int f = 0; f < SETF_COUNT && ok; f++) {
            if (!measure && !del && e->step) {
                e->step(e->ctx, MCP_SETTINGS, setloc_name((SetFile)f), f, SETF_COUNT);
            }
            if (moves(f)) {
                one(setloc_name((SetFile)f), f, cache_file(f));
            }
        }
        char dir[SETLOC_PATH_MAX], t[SETLOC_PATH_MAX + 8];
        set_dir(from, SETF_HOST_CFG, dir, sizeof(dir));
        snprintf(t, sizeof(t), "%s/" SETLOC_TOUR_DIR, dir);
        FoStat st;
        if (!e->fs->stat(t, &st) || !st.dir) {
            ok = ok && (del || is_there(*e->fs, t) || cfgswap_absent(e->fs, t));
            return;
        }
        if (!measure && !del) {
            char d[SETLOC_PATH_MAX], td[SETLOC_PATH_MAX + 8];
            set_dir(to, SETF_HOST_CFG, d, sizeof(d));
            snprintf(td, sizeof(td), "%s/" SETLOC_TOUR_DIR, d);
            ok = ok && (is_there(*e->fs, td) || e->fs->make_dir(td));
        }
        Walk w(*e, true, tour, this);
        ok = w.run(t) && ok;
        if (del) {
            fo_delete(*e->fs, t);
        }
    }
    static bool tour(void *ctx, const char *path, bool dir, uint64_t)
    {
        SetCopy &s = *(SetCopy *)ctx;
        const char *b = strrchr(path, '/');
        char n[80];
        if (!dir && snprintf(n, sizeof(n), SETLOC_TOUR_DIR "%s", b) < (int)sizeof(n)) {
            s.one(n, SETF_HOST_CFG, false);
        }
        return s.ok;
    }
};
void set_copy_init(SetCopy *s, const McEnv &e, const McPlace *from, const McPlace *to)
{
    s->e = &e;
    s->from = from;
    s->to = to;
    s->bytes = 0;
    s->kept = 0;
    s->pl = 0;
    s->measure = s->del = false;
    s->ok = true;
}

// The settings at a place name the cores folder's new place
bool fix_settings(const McEnv &e, const McPlace *at, const char *from, const char *to)
{
    static const SetFile text[] = { SETF_HOST_CFG, SETF_BOOT_STATE, SETF_SEESAW_STATE, SETF_MENU_BAK };
    char d[SETLOC_PATH_MAX], p[SETLOC_PATH_MAX + 24];
    bool ok = true;
    for (unsigned i = 0; i < sizeof(text) / sizeof(text[0]); i++) {
        set_dir(at, text[i], d, sizeof(d));
        snprintf(p, sizeof(p), "%s/%s", d, setloc_name(text[i]));
        ok = fix_file(*e.fs, p, from, to, BOOT_LIST_TEXT_MAX) && ok;
    }
    static const SetFile menu[] = { SETF_BOOT_CFG, SETF_MENU_NEW, SETF_MENU_CFG };
    for (int i = 0; i < 3; i++) {
        set_dir(at, menu[i], d, sizeof(d));
        snprintf(p, sizeof(p), "%s/%s", d, setloc_name(menu[i]));
        ok = fix_menu(e, p, from, to, menu[i] != SETF_BOOT_CFG) && ok;
    }
    static const SetFile cache[] = { SETF_MENU_ROWS, SETF_MENU_SNAP };
    for (int i = 0; i < 2; i++) {
        set_dir(at, cache[i], d, sizeof(d));
        snprintf(p, sizeof(p), "%s/%s", d, setloc_name(cache[i]));
        if (is_there(*e.fs, p)) {
            e.fs->remove(p);
        }
    }
    return ok;
}

// ---- the journal ----
struct Journal {
    bool rename, settings, named;
    McPlace from, to;
};

// Written once for a move and never again: a cut in the middle of a second write would lose it
bool named_gone(const McEnv &e)
{
    return !e.io->exists(SETLOC_FLASH_TRX "/" MC_NAMED) || e.io->remove(SETLOC_FLASH_TRX "/" MC_NAMED);
}
bool journal_write(const McEnv &e, const McPlan &pl)
{
    if (!named_gone(e)) {                                               // of a move before this one
        return false;
    }
    char b[420], t[440];
    int n = snprintf(b, sizeof(b), "kind=%s\nsettings=%d\nfrom=%08X/%s%s\nto=%08X/%s%s\n", pl.rename ? "rename" : "copy", pl.settings_after ? 1 : 0, (unsigned)pl.from.serial, pl.from.vol, pl.from.folder,
                     (unsigned)pl.to.serial, pl.to.vol, pl.to.folder);
    n = n < (int)sizeof(b) ? setloc_pointer_seal(b, n, t, (int)sizeof(t)) : -1;
    return n > 0 && e.io->write(SETLOC_FLASH_TRX, MC_JOURNAL, t, n);
}

// "<serial>/<volume><folder>": the volume by its serial wherever it sits now, by its name when the serial is none or held by two
bool journal_place(const McEnv &e, const char *v, int len, McPlace *p)
{
    char t[SETLOC_FOLDER_MAX + 40];
    if (len < 11 || len >= (int)sizeof(t)) {
        return false;
    }
    memcpy(t, v, (size_t)len);
    t[len] = 0;
    const uint32_t serial = (uint32_t)strtoul(t, 0, 16);
    if (!mc_volume(e, t + 8, p) || (serial && p->serial != serial)) {
        SetVolume vol[SETLOC_VOLS_MAX];
        const int n = e.volumes(vol, SETLOC_VOLS_MAX);
        int k = -1;
        for (int i = 0; serial && i < n; i++) {
            k = vol[i].serial == serial ? i : k;
        }
        const int vl = setloc_volume_len(t + 9);
        snprintf(p->folder, sizeof(p->folder), "%s", t + 9 + vl);
        p->serial = serial;
        p->mib = k < 0 ? 0 : vol[k].mib;
        if (k < 0) {                                                    // not there: its name still says what the old paths were
            t[9 + vl < (int)sizeof(t) ? 9 + vl : 9] = 0;
            snprintf(p->vol, sizeof(p->vol), "%s", t + 9);
            return false;
        }
        snprintf(p->vol, sizeof(p->vol), "%s", vol[k].name);
    }
    return true;
}

// 0 none, 1 read, -1 there and its media are not (or it is damaged: *bad)
int journal_read(const McEnv &e, Journal *j, bool *bad)
{
    char t[440];
    int bl = 0;
    *bad = false;
    const int n = e.io->read(SETLOC_FLASH_TRX "/" MC_JOURNAL, t, (int)sizeof(t) - 1);
    if (n < 0) {
        return 0;
    }
    if (!setloc_pointer_unseal(t, n, &bl)) {
        *bad = true;
        return -1;
    }
    bool f = false, o = false;
    j->rename = j->settings = false;
    j->named = e.io->exists(SETLOC_FLASH_TRX "/" MC_NAMED);
    memset(&j->from, 0, sizeof(j->from));
    memset(&j->to, 0, sizeof(j->to));
    for (int i = 0; i < bl;) {
        int en = i;
        const char *v;
        int vl;
        while (en < bl && t[en] != '\n') { en++; }
        if (setloc_line_value(t + i, en - i, "kind=", &v, &vl)) { j->rename = vl == 6; }
        else if (setloc_line_value(t + i, en - i, "settings=", &v, &vl)) { j->settings = vl == 1 && *v == '1'; }
        else if (setloc_line_value(t + i, en - i, "from=", &v, &vl)) { f = journal_place(e, v, vl, &j->from); }
        else if (setloc_line_value(t + i, en - i, "to=", &v, &vl)) { o = journal_place(e, v, vl, &j->to); }
        i = en + 1;
    }
    return o && (f || !j->rename) ? 1 : -1;
}
void journal_gone(const McEnv &e)
{
    if (e.io->exists(SETLOC_FLASH_TRX "/" MC_JOURNAL)) {
        e.io->remove(SETLOC_FLASH_TRX "/" MC_JOURNAL);
    }
    named_gone(e);
}
bool same_place(const McPlace &a, const McPlace &b) { return !strcasecmp(a.vol, b.vol) && !strcasecmp(a.folder, b.folder); }

bool write_pointer(const McEnv &e, const McPlace &to, bool in_mc, const char **why)
{
    SetVolume v[SETLOC_VOLS_MAX];
    const int n = e.volumes(v, SETLOC_VOLS_MAX);
    int same = 0;
    for (int i = 0; i < n; i++) {
        same += to.serial && v[i].serial == to.serial;
    }
    char t[SETLOC_FOLDER_MAX + 120];
    const int l = setloc_format_pointer(to.vol[0] == 'S' || to.vol[0] == 's' ? SETM_SD : SETM_USB, in_mc, to.serial, t, (int)sizeof(t), to.folder, same > 1 ? to.vol : "", same > 1 ? to.mib : 0);
    return l > 0 && l < (int)sizeof(t) && setloc_write_pointer(*e.io, t, l, why);
}

bool pointer_names(const McEnv &e, const McPlace &p)
{
    SetMedium mc;
    bool in_mc;
    uint32_t serial, mib;
    char folder[SETLOC_FOLDER_MAX], pick[SETLOC_VOL_MAX];
    setloc_read_pointer(*e.io, &mc, &in_mc, &serial, folder, pick, &mib);
    return mc != SETM_FLASH && serial == p.serial && !strcasecmp(folder, p.folder) && (!pick[0] || !strcasecmp(pick, p.vol));
}

bool make_folders(FoFs &fs, const McPlace &p)                           // every folder on the way to p
{
    char t[SETLOC_PATH_MAX];
    mc_path(p, "", t, sizeof(t));
    for (size_t i = strlen(p.vol) + 2; ; i++) {
        if (t[i] == '/' || !t[i]) {
            const char c = t[i];
            t[i] = 0;
            if (i > strlen(p.vol) + 2 && !is_there(fs, t) && !fs.make_dir(t)) {
                return false;
            }
            t[i] = c;
            if (!c) {
                return true;
            }
        }
    }
}

void old_folder_gone(const McEnv &e, const McPlace &p)                  // trx and the folder itself, when nothing is in them
{
    char t[SETLOC_PATH_MAX];
    mc_path(p, SETLOC_TRX, t, sizeof(t));
    fo_delete(*e.fs, t);
    if (p.folder[0]) {
        mc_path(p, "", t, sizeof(t));
        fo_delete(*e.fs, t);
    }
}

// From the pointer on: the pointer, the paths, the old settings. The same steps again after a cut do no harm.
bool finish(const McEnv &e, const Journal &j, McPlan *pl, char *err, int n)
{
    char a[SETLOC_PATH_MAX], b[SETLOC_PATH_MAX];
    const char *why = "";
    mc_path(j.from, "cores", a, sizeof(a));
    mc_path(j.to, "cores", b, sizeof(b));
    if (!pointer_names(e, j.to) && !write_pointer(e, j.to, j.settings, &why)) {
        snprintf(err, (size_t)n, "%s", why);
        return false;
    }
    bool ok = true;
    if (j.rename) {
        FixCtx f = { &e, a, b, true, strlen(b), 0, e.step ? count_dirs(e, b) : 0 };
        Walk w(e, false, fix_visit, &f);
        ok = w.run(b) && f.ok;
    }
    ok = fix_settings(e, j.settings ? &j.to : 0, a, b) && ok;
    if (j.rename && ok) {
        if (j.settings) {
            SetCopy s;
            set_copy_init(&s, e, &j.from, &j.to);
            s.del = true;
            s.pl = pl;
            s.all();
            if (pl) {
                pl->kept += s.kept;
            }
        }
        old_folder_gone(e, j.from);
    }
    if (ok) {
        journal_gone(e);
    } else {
        snprintf(err, (size_t)n, "%s", "The move is done, but some paths are still the old ones. The next start tries again.");
    }
    return ok;
}

bool wipe_visit(void *ctx, const char *path, bool dir, uint64_t)
{
    const McEnv &e = *(const McEnv *)ctx;
    if (dir) {
        fo_delete(*e.fs, path);
    } else {
        e.fs->remove(path);
    }
    return true;
}
// The copy that is not complete goes (only ever the folder MC_COPYING, a name nothing else makes)
void copying_gone(const McEnv &e, const McPlace &to)
{
    char t[SETLOC_PATH_MAX];
    mc_path(to, MC_COPYING, t, sizeof(t));
    if (is_there(*e.fs, t)) {
        Walk w(e, true, wipe_visit, (void *)&e);
        w.run(t);
        fo_delete(*e.fs, t);
    }
}

struct TreeCopy {
    const McEnv *e;
    McPlan *pl;
    char from[SETLOC_PATH_MAX], to[SETLOC_PATH_MAX];                    // the cores folder and its copy
    char names[SETLOC_PATH_MAX];                                        // ... as it is called when it is complete
    size_t fl;
    uint64_t done;                                                      // of twice the bytes: the copy and its reading back
    uint64_t size, most;                                                // most: the largest file the new medium holds
    const char *what;
    bool stopped;
};
int copy_cb(void *ctx, int phase, uint64_t done, uint64_t total)
{
    TreeCopy &c = *(TreeCopy *)ctx;
    (void)total;
    c.stopped = c.stopped || (c.e->tick && c.e->tick(c.e->ctx, c.what, c.done + (phase == FO_PHASE_VERIFY ? c.size : 0) + done, c.pl->bytes * 2));
    return c.stopped;
}
bool scan_visit(void *ctx, const char *path, bool dir, uint64_t size)
{
    TreeCopy &c = *(TreeCopy *)ctx;
    if (strlen(c.names) + strlen(path) - c.fl + 8 >= FO_PATH_MAX) {
        char nm[61];
        name_of(path, nm, sizeof(nm));
        snprintf(c.pl->err, sizeof(c.pl->err), "The path is too long at the new place: %s", nm);
        return false;
    }
    if (!dir && !c.pl->rename && size > c.most) {
        char nm[61];
        name_of(path, nm, sizeof(nm));
        snprintf(c.pl->err, sizeof(c.pl->err), "Too large for the new medium (FAT32 holds 4 GB a file): %s", nm);
        return false;
    }
    if (!dir) {
        c.pl->bytes += size;
        c.pl->files++;
        c.pl->room_need += (size + 32767) / 32768 * 32768;
    } else {
        c.pl->room_need += 32768;
    }
    c.stopped = c.e->tick && c.e->tick(c.e->ctx, path + c.fl, 0, 0);
    return !c.stopped;
}
bool copy_visit(void *ctx, const char *path, bool dir, uint64_t)
{
    TreeCopy &c = *(TreeCopy *)ctx;
    char d[FO_PATH_MAX];
    snprintf(d, sizeof(d), "%s%s", c.to, path + c.fl);
    if (dir) {
        if (!is_there(*c.e->fs, d) && !c.e->fs->make_dir(d)) {
            return fail(c.pl, "A folder could not be made. Is the medium write protected?");
        }
        return true;
    }
    FoPlan p;
    char *sl = strrchr(d, '/');
    *sl = 0;
    FoResult r = fo_plan(*c.e->fs, path, d, false, &p);
    if (r == FO_OK || r == FO_EXISTS) {
        FoStat st;
        if (c.e->fs->stat(path, &st)) {
            seen_add(c.pl, path, st);
        }
        c.size = p.size;
        c.what = strrchr(path, '/') + 1;
        r = fo_copy(*c.e->fs, p, true, c.e->buf, c.e->buf_size, copy_cb, &c);
        c.done += p.size * 2;
    }
    if (r != FO_OK) {
        const char *w = c.e->fs->refuse_why();
        char nm[41];
        name_of(path, nm, sizeof(nm));
        snprintf(c.pl->err, sizeof(c.pl->err), "%s: %s", nm, r == FO_CANCELLED ? "stopped" : w ? w : fo_text(r));
        return false;
    }
    if (ends(p.dst, ".cfg") && !fix_file(*c.e->fs, p.dst, c.from, c.names, MC_CFG_MAX)) {
        return fail(c.pl, "The settings of a core could not be written.");
    }
    return true;
}

struct DelCtx {
    const McEnv *e;
    const McPlan *pl;
    const char *to;
    size_t fl;
    int kept;
};
bool del_visit(void *ctx, const char *path, bool dir, uint64_t)
{
    DelCtx &d = *(DelCtx *)ctx;
    char n[FO_PATH_MAX];
    if (dir) {
        fo_delete(*d.e->fs, path);
        return true;
    }
    if (d.e->tick) {
        d.e->tick(d.e->ctx, strrchr(path, '/') + 1, 0, 0);              // nothing to stop here: the new place counts
    }
    FoStat a, b;
    if (snprintf(n, sizeof(n), "%s%s", d.to, path + d.fl) >= (int)sizeof(n) || !d.e->fs->stat(path, &a) || !seen_same(d.pl, path, a) || !d.e->fs->stat(n, &b) || b.dir ||
        (a.size != b.size && !ends(n, ".cfg")) || !d.e->fs->remove(path)) {              // a .cfg has other paths in it now, so its size may differ
        d.kept++;
    }
    return true;
}

// ---- T383: what lies outside the folder ----
enum { TS_PATCHES, TS_REPORT, TS_TXU, TS_N };
const char *const TIDY_SUB[TS_N] = { "patches", "report", "txu" };

bool digits(const char *p, int n)
{
    for (int i = 0; i < n; i++) {
        if (!isdigit((unsigned char)p[i])) {
            return false;
        }
    }
    return true;
}
bool our_log(const char *n) { return !strcasecmp(n, "startlog.txt") || !strcasecmp(n, "menutime.txt"); }
bool ours(int sub, const char *n)                                       // a name only MultiCore gives
{
    if (sub == TS_PATCHES) {
        return ends(n, ".txp") || ends(n, ".source");
    }
    if (sub == TS_TXU) {
        return ends(n, ".txu");
    }
    return our_log(n) || (ends(n, ".txt") && (!strncasecmp(n, "nodate-", 7) || (digits(n, 8) && n[8] == '-' && digits(n + 9, 6))));     // 20261228-214500.txt (bugreport.h)
}

struct TidyCtx {
    const McEnv *e;
    McTidy *t;
    int sub;
    bool run, same_vol;
    char from[SETLOC_PATH_MAX], to[SETLOC_PATH_MAX];
    bool stopped;
};
int tidy_cb(void *ctx, int, uint64_t done, uint64_t total)
{
    TidyCtx &c = *(TidyCtx *)ctx;
    c.stopped = c.stopped || (c.e->tick && c.e->tick(c.e->ctx, c.from, done, total));
    return c.stopped;
}
bool same_file(const McEnv &e, const char *a, const char *b)
{
    uint8_t x[256], y[256];
    void *h = e.fs->open_read(a), *g = h ? e.fs->open_read(b) : 0;
    bool same = h && g;
    int r;
    while (same && (r = e.fs->read(h, x, sizeof(x))) != 0) {
        same = r > 0 && e.fs->read(g, y, (uint32_t)r) == r && !memcmp(x, y, (size_t)r);
    }
    same = same && e.fs->read(g, y, 1) == 0;
    if (h) {
        e.fs->close(h);
    }
    if (g) {
        e.fs->close(g);
    }
    return same;
}
void tidy_kept(TidyCtx &c, const char *name, const char *why)
{
    c.t->kept++;
    if (!c.t->err[0]) {
        char nm[41];
        name_of(name, nm, sizeof(nm));
        snprintf(c.t->err, sizeof(c.t->err), "%s: %s", nm, why);
    }
}
// One file into the folder c.to: renamed on the same volume, else copied, read back and then deleted
void tidy_file(TidyCtx &c, const char *src, uint64_t size)
{
    FoFs &fs = *c.e->fs;
    const char *name = strrchr(src, '/') + 1;
    char dst[FO_PATH_MAX];
    if (snprintf(dst, sizeof(dst), "%s/%s", c.to, name) >= (int)sizeof(dst)) {
        return tidy_kept(c, name, "its path would be too long");
    }
    const int d = there(fs, dst);
    if (d < 0) {
        return tidy_kept(c, name, "the folder cannot be read now");
    }
    if (d > 0 && !our_log(name)) {                                      // a log of ours: the folder's goes on, the old one goes
        FoStat st;
        if (!fs.stat(dst, &st) || st.dir || st.size != size || (c.run && !same_file(*c.e, src, dst))) {
            return tidy_kept(c, name, "another file of that name is in the folder already");
        }
    }
    if (c.run && c.e->step) {
        c.e->step(c.e->ctx, MCP_TIDY, name, c.t->files, 0);
    }
    c.t->files++;
    if (!d && !c.same_vol) {
        c.t->bytes += size;
    }
    if (!c.run) {
        return;
    }
    bool ok = is_there(fs, c.to) || fs.make_dir(c.to);
    if (ok && !d && c.same_vol) {
        ok = fs.rename(src, dst);
    } else if (ok) {
        if (!d) {
            FoPlan p;
            ok = fo_plan(fs, src, c.to, false, &p) == FO_OK && fo_copy(fs, p, true, c.e->buf, c.e->buf_size, tidy_cb, &c) == FO_OK;
        }
        ok = ok && fs.remove(src);
    }
    if (!ok) {
        c.t->files--;
        tidy_kept(c, name, c.stopped ? "stopped" : "it could not be moved");
    }
}
bool tidy_visit(void *ctx, const char *path, bool dir, uint64_t size)
{
    TidyCtx &c = *(TidyCtx *)ctx;
    const char *b = strrchr(path, '/');
    if (!dir && (size_t)(b - path) == strlen(c.from) && ours(c.sub, b + 1)) {      // directly in it, not deeper
        tidy_file(c, path, size);
    }
    return !c.stopped;
}

bool below(const char *p, const char *dir)
{
    const size_t l = strlen(dir);
    return !strncasecmp(p, dir, l) && (p[l] == '/' || !p[l]);
}

}  // namespace

int mc_text(const char *in, int n, const char *from, const char *to, char *out, int cap, int *hits)
{
    const int fl = (int)strlen(from), tl = (int)strlen(to);
    int o = 0;
    *hits = 0;
    for (int i = 0; i < n;) {
        const bool start = i == 0 || !(isalnum((unsigned char)in[i - 1]) || strchr("_-.)]", in[i - 1]));       // "/SD" at the start of a path, not in the middle of one
        const char after = i + fl < n ? in[i + fl] : 0;
        if (start && i + fl <= n && !strncasecmp(in + i, from, (size_t)fl) && (after == 0 || strchr("/\r\n|,;\"", after))) {
            if (o + tl >= cap) {
                return -1;
            }
            memcpy(out + o, to, (size_t)tl);
            o += tl;
            i += fl;
            (*hits)++;
        } else {
            if (o + 1 >= cap) {
                return -1;
            }
            out[o++] = in[i++];
        }
    }
    out[o] = 0;
    return o;
}

void mc_path(const McPlace &p, const char *sub, char *out, int n)
{
    snprintf(out, (size_t)n, "/%s%s%s%s", p.vol, p.folder, sub[0] ? "/" : "", sub);
}

bool mc_volume(const McEnv &e, const char *path, McPlace *out)
{
    if (path[0] != '/') {
        return false;
    }
    const int l = setloc_volume_len(path + 1);
    SetVolume v[SETLOC_VOLS_MAX];
    const int n = e.volumes(v, SETLOC_VOLS_MAX);
    for (int i = 0; i < n; i++) {
        if ((int)strlen(v[i].name) == l && !strncasecmp(v[i].name, path + 1, (size_t)l) && strlen(path + 1 + l) < sizeof(out->folder)) {
            snprintf(out->vol, sizeof(out->vol), "%s", v[i].name);
            snprintf(out->folder, sizeof(out->folder), "%s", path + 1 + l);
            const size_t fl = strlen(out->folder);
            if (fl && out->folder[fl - 1] == '/') {
                out->folder[fl - 1] = 0;
            }
            out->serial = v[i].serial;
            out->mib = v[i].mib;
            return true;
        }
    }
    return false;
}

int mc_places(const McEnv &e, McPlace *out, int max)
{
    const SetLocState &s = setloc_global();
    char t[SETLOC_PATH_MAX];
    if (s.mc != SETM_FLASH) {
        if (s.state != SETS_THERE || max < 1) {
            return 0;
        }
        snprintf(t, sizeof(t), "%s%s", s.root, s.folder);
        if (!mc_volume(e, t, &out[0])) {
            return 0;
        }
        if (!s.folder_set) {                                            // named without a folder: the cores may lie in either layout
            McPlace m = out[0];
            char c[SETLOC_PATH_MAX];
            m.folder[0] = 0;
            mc_path(m, "cores", c, sizeof(c));
            if (!is_there(*e.fs, c)) {
                snprintf(m.folder, sizeof(m.folder), "%s", MC_FOLDER);
                mc_path(m, "cores", c, sizeof(c));
                if (is_there(*e.fs, c)) {
                    out[0] = m;
                }
            }
        }
        return 1;
    }
    SetVolume v[SETLOC_VOLS_MAX];
    const int n = e.volumes(v, SETLOC_VOLS_MAX);
    int k = 0;
    for (int i = 0; i < n; i++) {
        for (int f = 0; f < 2 && k < max; f++) {
            snprintf(t, sizeof(t), "/%s%s", v[i].name, f ? MC_FOLDER : "");
            if (mc_volume(e, t, &out[k])) {
                mc_path(out[k], "cores", t, sizeof(t));
                k += is_there(*e.fs, t);
            }
        }
    }
    return k;
}

bool mc_old_layout(const McEnv &e, const McPlace &p)
{
    char t[SETLOC_PATH_MAX];
    mc_path(p, "cores", t, sizeof(t));
    return !p.folder[0] && is_there(*e.fs, t);
}

bool mc_plan(const McEnv &e, int what, const McPlace &from, const McPlace &to, McPlan *pl)
{
    char a[SETLOC_PATH_MAX], b[SETLOC_PATH_MAX], t[SETLOC_PATH_MAX];
    mc_plan_free(pl);
    memset((void *)pl, 0, sizeof(*pl));
    pl->what = what;
    pl->from = from;
    pl->to = to;
    pl->settings_in_mc = setloc_medium() != SETM_FLASH;
    pl->settings_after = what == MCW_TO_FOLDER || (what != MCW_TO_FLASH && pl->settings_in_mc);
    if (pl->settings_in_mc && setloc_state() != SETS_THERE && what != MCW_USE) {
        return fail(pl, "The medium with your settings is not there. Put it in and restart first.");
    }
    if (to.folder[0]) {
        const char *w = setloc_folder_why(setloc_folder_ok(to.folder, (int)strlen(to.folder)));
        if (w[0]) {
            return fail(pl, w);
        }
    }
    mc_path(from, "cores", a, sizeof(a));
    mc_path(to, "cores", b, sizeof(b));
    if (strlen(b) + 40 > SETLOC_PATH_MAX) {
        return fail(pl, setloc_folder_why(2));
    }
    if (what == MCW_USE) {
        if (!is_there(*e.fs, b)) {
            return fail(pl, "There is no folder named cores in it.");
        }
        mc_path(to, SETLOC_TRX "/host.cfg", t, sizeof(t));
        if (pl->settings_in_mc && setloc_state() != SETS_THERE && !is_there(*e.fs, t)) {
            pl->settings_after = false;                                  // the settings that counted are not there and the folder has none: the flash's
        }
        return true;
    }
    SetCopy s;
    const bool set = what != MCW_ALL || pl->settings_in_mc;              // the settings files are copied, too
    set_copy_init(&s, e, pl->settings_in_mc ? &from : 0, pl->settings_after ? &to : 0);
    s.measure = true;
    if (set) {
        s.all();
        if (!s.ok) {
            return fail(pl, "The settings cannot be read now. Check the card, the stick or the cable.");
        }
    }
    if (what == MCW_TO_FOLDER || what == MCW_TO_FLASH) {
        set_dir(pl->settings_after ? &to : 0, SETF_HOST_CFG, t, sizeof(t));
        snprintf(t + strlen(t), sizeof(t) - strlen(t), "/host.cfg");
        const int h = there(*e.fs, t);
        if (h < 0) {
            return fail(pl, "The new place cannot be read now. Check the card, the stick or the cable.");
        }
        pl->over = h > 0;
    }
    if (!e.fs->free_bytes(what == MCW_TO_FLASH ? SETLOC_FLASH : b, &pl->room)) {
        char v[SETLOC_VOL_MAX + 2];
        snprintf(v, sizeof(v), "/%s", to.vol);
        if (!e.fs->free_bytes(v, &pl->room)) {
            return fail(pl, "The free space of the medium cannot be read.");
        }
    }
    pl->room_need = s.bytes;
    if (what == MCW_ALL) {
        if (same_place(from, to)) {
            return fail(pl, "MultiCore is there already.");
        }
        if (!is_there(*e.fs, a)) {
            return fail(pl, "There is no folder with cores to move.");
        }
        mc_path(to, "", t, sizeof(t));
        char x[SETLOC_PATH_MAX];
        mc_path(from, SETLOC_TRX, x, sizeof(x));
        if (below(t, a) || below(t, x)) {
            return fail(pl, "The new folder lies inside the old cores or trx folder. Choose another one.");
        }
        pl->rename = !strcasecmp(from.vol, to.vol);
        Journal j;
        bool bad;
        const bool mine = journal_read(e, &j, &bad) == 1 && same_place(j.to, to) && same_place(j.from, from) && j.rename == pl->rename;      // a move to the same place was cut: what is there is its own
        const bool again = pl->again = mine && !pl->rename && j.named && is_there(*e.fs, b);          // the same move, cut after its copy got the name: what is there is its copy
        if (there(*e.fs, b) < 0) {
            return fail(pl, "The new place cannot be read now. Check the card, the stick or the cable.");
        }
        if (!again && is_there(*e.fs, b) && e.fs->dir_entries(b) != 0) {
            return fail(pl, "Another MultiCore folder is there already. F3 can use it (H), or delete it first.");
        }
        mc_path(to, SETLOC_TRX "/host.cfg", t, sizeof(t));
        if (!mine && pl->settings_in_mc && there(*e.fs, t) != 0) {
            return fail(pl, "Settings of another MultiCore folder are there already. F3 can use it (H), or delete them.");
        }
        for (int i = 0; i < 2; i++) {                                    // an entry holds 95 characters of path
            const SetPath mp(i ? SETF_BOOT_CFG : SETF_MENU_CFG);
            int n;
            char *m = get(*e.fs, mp.path, BOOT_LIST_TEXT_MAX, &n);
            for (const char *l = m; l; l = strchr(l, '\n') ? strchr(l, '\n') + 1 : 0) {
                const char *bar = !strncmp(l, "core=", 5) ? strchr(l, '|') : 0;
                if (bar && !strncasecmp(l + 5, a, strlen(a)) && (size_t)(bar - l - 5) - strlen(a) + strlen(b) > BOOT_PATH_MAX) {
                    free(m);
                    return fail(pl, "The folder is too long for the entries of the boot menu. Choose a shorter one.");
                }
            }
            free(m);
        }
        TreeCopy c;
        memset(&c, 0, sizeof(c));
        c.e = &e;
        c.pl = pl;
        snprintf(c.names, sizeof(c.names), "%s", b);
        c.fl = strlen(a);
        c.most = e.fs->max_file(b);
        if (!pl->rename) {
            mc_path(to, MC_COPYING, t, sizeof(t));
            const int left = there(*e.fs, t);
            if (left && (left < 0 || !mine) && e.fs->dir_entries(t) != 0) {
                return fail(pl, "A folder cores.new is there already. Rename it or delete it first.");
            }
            if (mine) {
                copying_gone(e, to);                                     // what a cut left of a copy takes room
            }
        }
        const uint64_t set_room = pl->room_need;
        Walk w(e, false, scan_visit, &c);                                // a rename, too: a path that is too long afterwards would leave the move unfinished for ever
        if (!w.run(a)) {
            if (w.toolong) {
                snprintf(pl->err, sizeof(pl->err), "Too many folders inside each other, or too long: %s", w.bad);
                return false;
            }
            return c.stopped ? fail(pl, "Stopped. Nothing was moved.") : pl->err[0] ? false : fail(pl, "The cores folder cannot be read to its end.");
        }
        if (pl->rename) {
            pl->bytes = 0;
            pl->room_need = set_room;
        }
    }
    if (pl->room_need > pl->room && !pl->again) {                        // the same move again: most of it is there, a full medium stops the copy with nothing lost
        char x[24], y[24];
        snprintf(x, sizeof(x), "%u", (unsigned)((pl->room_need + 1048575) / 1048576));
        snprintf(y, sizeof(y), "%u", (unsigned)(pl->room / 1048576));
        snprintf(pl->err, sizeof(pl->err), "Not enough room: %s MB are needed, %s MB can be used.", x, y);
        return false;
    }
    return true;
}

bool mc_run(const McEnv &e, McPlan *pl)
{
    char a[SETLOC_PATH_MAX], b[SETLOC_PATH_MAX], t[SETLOC_PATH_MAX];
    const char *why = "";
    mc_path(pl->from, "cores", a, sizeof(a));
    mc_path(pl->to, "cores", b, sizeof(b));
    if (pl->what != MCW_ALL) {
        bool copy = pl->what != MCW_USE;
        if (pl->what == MCW_USE) {
            mc_path(pl->to, SETLOC_TRX "/host.cfg", t, sizeof(t));
            const int own = there(*e.fs, t);
            if (pl->settings_after && own < 0) {
                return fail(pl, "The folder cannot be read now. Check the card, the stick or the cable.");
            }
            copy = pl->settings_after && !same_place(pl->from, pl->to) && !own;       // the folder's own settings count when it has some
        }
        if (copy) {
            SetCopy s;
            set_copy_init(&s, e, pl->settings_in_mc ? &pl->from : 0, pl->settings_after ? &pl->to : 0);
            s.pl = pl;
            set_dir(s.to, SETF_HOST_CFG, t, sizeof(t));
            if (!is_there(*e.fs, t) && !e.fs->make_dir(t)) {
                return fail(pl, "The folder for the settings could not be made. Is the medium write protected?");
            }
            s.all();
            if (!s.ok) {
                return fail(pl, "A settings file could not be copied. The settings stay where they were.");
            }
        }
        pl->switched = write_pointer(e, pl->to, pl->settings_after, &why);
        return pl->switched || fail(pl, why);
    }
    if (!pl->again && !journal_write(e, *pl)) {
        return fail(pl, "The flash drive cannot be written. Nothing was moved.");
    }
    if (!make_folders(*e.fs, pl->to)) {
        journal_gone(e);
        return fail(pl, "The folder could not be made. Is the medium write protected?");
    }
    if (!pl->rename) {
        TreeCopy c;
        memset(&c, 0, sizeof(c));
        c.e = &e;
        c.pl = pl;
        snprintf(c.from, sizeof(c.from), "%s", a);
        mc_path(pl->to, MC_COPYING, c.to, sizeof(c.to));
        snprintf(c.names, sizeof(c.names), "%s", b);
        c.fl = strlen(a);
        if (is_there(*e.fs, b) && fo_delete(*e.fs, b) != FO_OK && (!pl->again || is_there(*e.fs, c.to) || !e.fs->rename(b, c.to))) {      // empty: it goes; the copy of a move cut just before the pointer: written over
            if (!pl->again) {
                journal_gone(e);
            }
            return fail(pl, "The folder at the new place cannot be used.");
        }
        if (pl->again && !named_gone(e)) {               // nothing of this move has the name cores now
            return fail(pl, "The flash drive cannot be written. Nothing was moved.");
        }
        if (!is_there(*e.fs, c.to) && !e.fs->make_dir(c.to)) {
            return fail(pl, "The folder could not be made. Is the medium write protected?");
        }
        Walk w(e, false, copy_visit, &c);
        if (!w.run(a)) {
            if (!pl->again) {
                copying_gone(e, pl->to);
                fo_delete(*e.fs, b);
                mc_path(pl->to, "", t, sizeof(t));
                if (pl->to.folder[0]) {
                    fo_delete(*e.fs, t);
                }
                journal_gone(e);
            }
            return c.stopped ? fail(pl, "Stopped. Everything is as it was.") : pl->err[0] ? false : fail(pl, "The cores folder could not be read to its end.");
        }
        if (!e.io->write(SETLOC_FLASH_TRX, MC_NAMED, "1\n", 2) || !e.fs->rename(c.to, b)) {
            return fail(pl, "The copied folder could not get its name.");
        }
    } else if (is_there(*e.fs, b)) {
        fo_delete(*e.fs, b);                                            // empty (mc_plan)
    }
    if (pl->settings_in_mc) {
        SetCopy s;
        set_copy_init(&s, e, &pl->from, &pl->to);
        s.pl = pl;
        mc_path(pl->to, SETLOC_TRX, t, sizeof(t));
        if (!is_there(*e.fs, t) && !e.fs->make_dir(t)) {
            return fail(pl, "The folder for the settings could not be made.");
        }
        s.all();
        if (!s.ok || !fix_settings(e, &pl->to, a, b)) {
            return fail(pl, "A settings file could not be copied. Everything stays where it was.");
        }
    }
    if (pl->rename && !e.fs->rename(a, b)) {
        return fail(pl, "The cores folder could not be renamed. Everything stays where it was.");
    }
    pl->begun = pl->rename;
    Journal j;
    j.rename = pl->rename;
    j.settings = pl->settings_after;
    j.from = pl->from;
    j.to = pl->to;
    const bool ok = finish(e, j, pl, pl->err, sizeof(pl->err));
    pl->switched = ok || pointer_names(e, pl->to);
    if (pl->begun && !pl->switched) {
        fail(pl, "The folder has its new name, but the flash could not be written. The next start finishes the move.");
    }
    return ok;
}

void mc_delete_old(const McEnv &e, McPlan *pl)
{
    char a[SETLOC_PATH_MAX], b[SETLOC_PATH_MAX];
    pl->kept = 0;
    if (pl->rename) {
        return;                                                         // nothing old is left
    }
    if (pl->what == MCW_ALL) {
        mc_path(pl->from, "cores", a, sizeof(a));
        mc_path(pl->to, "cores", b, sizeof(b));
        DelCtx d = { &e, pl, b, strlen(a), 0 };
        Walk w(e, true, del_visit, &d);
        w.run(a);
        fo_delete(*e.fs, a);
        pl->kept += d.kept;
    }
    if (pl->what != MCW_ALL || pl->settings_in_mc) {
        SetCopy s;
        set_copy_init(&s, e, pl->settings_in_mc ? &pl->from : 0, pl->settings_after ? &pl->to : 0);
        s.del = true;
        s.pl = pl;
        s.all();
        pl->kept += s.kept;
    }
    if (pl->what == MCW_ALL || pl->settings_in_mc) {
        old_folder_gone(e, pl->from);
    }
}

void mc_plan_free(McPlan *pl)
{
    free(pl->seen);
    pl->seen = 0;
    pl->nseen = pl->cseen = 0;
}

int mc_folders(const McPlace &from, const McPlace &to, bool settings_flash, char out[MC_FOLDERS_MAX][SETLOC_PATH_MAX])
{
    int n = 0;
    mc_path(from, "cores", out[n++], SETLOC_PATH_MAX);
    mc_path(from, SETLOC_TRX, out[n++], SETLOC_PATH_MAX);
    if (!same_place(from, to)) {
        mc_path(to, "cores", out[n++], SETLOC_PATH_MAX);
        mc_path(to, MC_COPYING, out[n++], SETLOC_PATH_MAX);
        mc_path(to, SETLOC_TRX, out[n++], SETLOC_PATH_MAX);
    }
    if (settings_flash) {
        snprintf(out[n++], SETLOC_PATH_MAX, "%s", SETLOC_FLASH_TRX);
    }
    McPlace at[4] = { from, from, to, from };                           // the folder now, the root of its volume, the root of the new one's, the root of the card
    at[1].folder[0] = at[2].folder[0] = at[3].folder[0] = 0;
    snprintf(at[3].vol, sizeof(at[3].vol), "%s", "SD");
    for (int i = 0; i < 4; i++) {
        bool dup = false;
        for (int k = 0; k < i; k++) {
            dup = dup || same_place(at[k], at[i]);
        }
        for (int s = 0; s < TS_N && !dup; s++) {
            mc_path(at[i], TIDY_SUB[s], out[n++], SETLOC_PATH_MAX);
        }
    }
    return n;
}

bool mc_tidy(const McEnv &e, const McPlace *from, const McPlace &to, bool run, McTidy *t)
{
    memset(t, 0, sizeof(*t));
    TidyCtx c;
    memset(&c, 0, sizeof(c));
    c.e = &e;
    c.t = t;
    c.run = run;
    McPlace at[SETLOC_VOLS_MAX + 2];
    int n = 0;
    if (from) {
        at[n++] = *from;
    }
    SetVolume v[SETLOC_VOLS_MAX];
    const int nv = e.volumes(v, SETLOC_VOLS_MAX);
    for (int i = 0; i < nv; i++) {
        if (!strncasecmp(v[i].name, "SD", 2) || !strcasecmp(v[i].name, to.vol)) {
            char r[SETLOC_VOL_MAX + 2];
            snprintf(r, sizeof(r), "/%s", v[i].name);
            n += mc_volume(e, r, &at[n]);
        }
    }
    bool ok = true;
    for (int i = 0; i < n && !c.stopped; i++) {
        bool dup = same_place(at[i], to);
        for (int k = 0; k < i; k++) {
            dup = dup || same_place(at[k], at[i]);
        }
        for (c.sub = 0; c.sub < TS_N && !dup && !c.stopped; c.sub++) {
            mc_path(at[i], TIDY_SUB[c.sub], c.from, sizeof(c.from));
            mc_path(to, TIDY_SUB[c.sub], c.to, sizeof(c.to));
            FoStat st;
            if (!e.fs->stat(c.from, &st)) {
                ok = ok && cfgswap_absent(e.fs, c.from);
                continue;
            }
            if (!st.dir) {
                continue;
            }
            c.same_vol = !strcasecmp(at[i].vol, to.vol);
            Walk w(e, false, tidy_visit, &c);
            ok = (w.run(c.from) || w.toolong) && ok;                    // too deep: a folder in it that is not ours
            if (run) {
                fo_delete(*e.fs, c.from);                               // only when nothing is in it
            }
        }
    }
    FoStat st;                                                          // the registry app; the network drives' library stays for cores of an older SDK (D4)
    char src[SETLOC_PATH_MAX];
    snprintf(src, sizeof(src), "%s", SETLOC_REGISTRY_APP);
    if (!c.stopped && e.fs->stat(src, &st) && !st.dir) {
        snprintf(c.from, sizeof(c.from), "%s", SETLOC_FLASH_TRX);
        mc_path(to, SETLOC_APPS_SUB, c.to, sizeof(c.to));
        char dst[SETLOC_PATH_MAX + 16];
        snprintf(dst, sizeof(dst), "%s%s", c.to, strrchr(src, '/'));
        c.same_vol = false;
        t->flash = true;
        const int h = there(*e.fs, dst);
        if (h < 0) {
            tidy_kept(c, src, "the folder cannot be read now");
        } else if (h == 0) {
            tidy_file(c, src, st.size);
        } else {                                                        // the folder has one: it is the one that is used
            t->files++;
            if (run && !e.fs->remove(src)) {
                t->files--;
                tidy_kept(c, src, "it could not be deleted");
            }
        }
    }
    if (!ok && !t->err[0]) {
        snprintf(t->err, sizeof(t->err), "%s", "A folder cannot be read now. Check the card, the stick or the cable.");
    }
    return ok && !(run && c.stopped) && !(run && t->kept);
}

int mc_unfinished(const McEnv &e, McPlace *to)
{
    Journal j;
    bool bad;
    const int r = journal_read(e, &j, &bad);
    if (!r || bad || j.rename || pointer_names(e, j.to)) {
        return 0;
    }
    *to = j.to;
    McPlace p;
    char t[SETLOC_PATH_MAX];
    mc_path(j.to, "", t, sizeof(t));
    return mc_volume(e, t, &p) && p.serial == j.to.serial ? 1 : -1;
}

bool mc_drop_copy(const McEnv &e)
{
    McPlace to;
    const int r = mc_unfinished(e, &to);
    if (!r) {
        return false;
    }
    if (r > 0) {
        char t[SETLOC_PATH_MAX];
        copying_gone(e, to);
        mc_path(to, MC_COPYING, t, sizeof(t));
        if (there(*e.fs, t) != 0) {
            return false;                                               // the note stays, so it can be tried again
        }
    }
    journal_gone(e);
    return !e.io->exists(SETLOC_FLASH_TRX "/" MC_JOURNAL);
}

int mc_resume(const McEnv &e)
{
    Journal j;
    bool bad;
    int r = journal_read(e, &j, &bad);
    if (bad) {                                                          // the write of the journal itself was cut: nothing had begun
        journal_gone(e);
        return 0;
    }
    if (r && !j.rename && !pointer_names(e, j.to)) {                    // a copy the pointer does not name yet: the old place counts, whatever is in the board; nothing to wait for
        return 2;
    }
    for (uint32_t t = 0; r < 0 && e.wait_ms && t < SETLOC_WAIT_USB_MS; t += SETLOC_WAIT_STEP_MS) {
        e.wait_ms(SETLOC_WAIT_STEP_MS);
        r = journal_read(e, &j, &bad);
    }
    if (r <= 0) {
        return r;
    }
    char a[SETLOC_PATH_MAX], b[SETLOC_PATH_MAX], err[124];
    mc_path(j.from, "cores", a, sizeof(a));
    mc_path(j.to, "cores", b, sizeof(b));
    const bool begun = pointer_names(e, j.to) || (j.rename && !is_there(*e.fs, a) && is_there(*e.fs, b));
    if (!begun) {
        return 2;
    }
    return finish(e, j, 0, err, sizeof(err)) ? 1 : pointer_names(e, j.to) ? 3 : -1;
}
