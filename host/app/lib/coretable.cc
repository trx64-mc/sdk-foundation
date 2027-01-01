// The host's core table (coretable.h, T319).
#include "coretable.h"
#include "cachefile.h"
#include "coretouch.h"
#include "hostfs.h"
#include "hostshare.h"
#include "setloc.h"
#include "sha256.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

namespace {

CoreTable *g_table;                                  // the newest table: coretouch.h's handler reaches it

void on_touch(const char *path)
{
    if (g_table) {
        g_table->touched(path);
    }
}

bool ends_cor(const char *s)
{
    size_t n = strlen(s);
    return n > 4 && !strcasecmp(s + n - 4, ".cor");
}

// "/<medium><folder>/cores/<file>.cor" -> medium, folder part and file; false for any other path (it is not kept: the real CmFs answers it). The folder part is the settings block's
// (setloc_cores_prefix, D12): "" for the root layout, "/MultiCore" for the new one.
bool key_of(const char *path, char *medium, int mcap, char *pre, int pcap, char *file, int fcap)
{
    if (!path || path[0] != '/') {
        return false;
    }
    const char *m = path + 1, *s1 = m + setloc_volume_len(m);          // "SD" or "SD/Part2" (T358 D15)
    if (*s1 != '/' || s1 == m || s1 - m >= mcap) {
        return false;
    }
    const int pl = setloc_cores_prefix(s1);
    if (pl < 0 || pl >= pcap || s1[pl + 6] != '/') {
        return false;
    }
    const char *f = s1 + pl + 7;
    if (!f[0] || strchr(f, '/') || (int)strlen(f) >= fcap || !ends_cor(f)) {
        return false;
    }
    memcpy(medium, m, (size_t)(s1 - m));
    medium[s1 - m] = 0;
    memcpy(pre, s1, (size_t)pl);
    pre[pl] = 0;
    snprintf(file, fcap, "%s", f);
    return true;
}

// "/<medium><folder>/cores" -> medium and folder part; false for any other folder
bool cores_dir(const char *dir, char *medium, int mcap, char *pre, int pcap)
{
    if (!dir || dir[0] != '/') {
        return false;
    }
    const char *m = dir + 1, *s1 = m + setloc_volume_len(m);
    if (*s1 != '/' || s1 == m || s1 - m >= mcap) {
        return false;
    }
    const int pl = setloc_cores_prefix(s1);
    if (pl < 0 || pl >= pcap || s1[pl + 6] != 0) {
        return false;
    }
    memcpy(medium, m, (size_t)(s1 - m));
    medium[s1 - m] = 0;
    memcpy(pre, s1, (size_t)pl);
    pre[pl] = 0;
    return true;
}

// The ROM rows packed: per row the flags, the set and the three sizes (5 x 4 bytes), then the role and the names, each with its 0 (CmRows holds 16 rows of 368
// bytes of text each; packed they take what their text needs). packed_len: the bytes; pack_into writes them.
size_t packed_len(const CmRows &r)
{
    size_t n = 0;
    for (int i = 0; i < r.n; i++) {
        n += 20 + strlen(r.role[i]) + 1 + strlen(r.names[i]) + 1;
    }
    return n;
}

void pack_into(const CmRows &r, uint8_t *p)
{
    for (int i = 0; i < r.n; i++) {
        const CmReq &q = r.req[i];
        int32_t fl = q.flags, st = q.set;
        memcpy(p, &fl, 4);
        memcpy(p + 4, &st, 4);
        memcpy(p + 8, q.sizes, 12);
        p += 20;
        size_t l = strlen(r.role[i]) + 1;
        memcpy(p, r.role[i], l);
        p += l;
        l = strlen(r.names[i]) + 1;
        memcpy(p, r.names[i], l);
        p += l;
    }
}

// The row of hostshare_table() and the value in it that an entry keeps the answer of core_setting(key, value) for; false: the .cor is asked (a setting the host
// does not share, a value its row does not map, a row past CM_SHARE)
bool share_slot(const char *key, const char *value, int *row, int *val)
{
    int nrow;
    const HostShare *t = hostshare_table(&nrow);
    *row = *val = -1;
    for (int r = 0; key && r < nrow && r < CM_SHARE && *row < 0; r++) {
        *row = !strcasecmp(t[r].key, key) ? r : -1;
    }
    for (int v = 0; value && *row >= 0 && v < t[*row].nv && v < 8 && *val < 0; v++) {
        *val = !strcasecmp(t[*row].v[v].core, value) ? v : -1;
    }
    return *row >= 0 && *val >= 0;
}

void unpack(const uint8_t *b, uint16_t len, CmRows *out)
{
    out->n = 0;
    const uint8_t *p = b, *end = b + len;
    while (b && p + 20 < end && out->n < CM_ROWS) {
        int i = out->n;
        CmReq &q = out->req[i];
        int32_t fl, st;
        memcpy(&fl, p, 4);
        memcpy(&st, p + 4, 4);
        memcpy(q.sizes, p + 8, 12);
        p += 20;
        snprintf(out->role[i], sizeof(out->role[i]), "%s", (const char *)p);
        p += strlen((const char *)p) + 1;
        snprintf(out->names[i], sizeof(out->names[i]), "%s", (const char *)p);
        p += strlen((const char *)p) + 1;
        q.core = "";
        q.folder = "";
        q.role = out->role[i];
        q.names = out->names[i];
        q.flags = fl;
        q.set = st;
        out->n++;
    }
}

}  // namespace

CoreTable::CoreTable(CmFs &in) : first(0), in_(in), e_(0), have_last_(false), dirty_(false), reads_(0), pool_(0), pool_used_(0)
{
    memset(&spare_, 0, sizeof(spare_));
    g_table = this;
    core_touch_hook() = on_touch;
}

CoreTable::~CoreTable()
{
    free(spare_.rows);                                // the entries' rows are in the pool
    free(pool_);
    free(e_);
    if (g_table == this) {
        g_table = 0;
        core_touch_hook() = 0;
    }
}

int CoreTable::entries(void) const
{
    int n = 0;
    for (int i = 0; e_ && i < CT_ROWS; i++) {
        n += e_[i].used;
    }
    return n;
}

void CoreTable::drop(CtEntry &e)
{
    if (&e == &spare_) {
        free(e.rows);
    } else if (e.used) {
        dirty_ = true;
    }
    if (&e != &spare_ && e.rows && pool_) {           // the rows of the entries above it in the pool move down, so the pool stays one piece
        uint8_t *end = e.rows + e.rows_len;
        memmove(e.rows, end, (size_t)(pool_ + pool_used_ - end));
        for (int i = 0; i < CT_ROWS; i++) {
            if (&e_[i] != &e && e_[i].rows > e.rows) {
                e_[i].rows -= e.rows_len;
            }
        }
        pool_used_ -= e.rows_len;
    }
    memset(&e, 0, sizeof(e));
}

CtEntry *CoreTable::find(const char *medium, const char *pre, const char *file)
{
    for (int i = 0; e_ && i < CT_ROWS; i++) {
        if (e_[i].used && !strcasecmp(e_[i].medium, medium) && !strcasecmp(e_[i].pre, pre) && !strcasecmp(e_[i].file, file)) {
            return &e_[i];
        }
    }
    return 0;
}

// `keep`: the read may be kept (CmFs::core_read true). A read that is not kept, or that the table has no room for (CT_ROWS entries), is put into the
// spare entry, which no lookup finds: it answers this ask, the next ask reads the .cor again. *why says why it is not kept. Null: no memory for the spare's rows.
CtEntry *CoreTable::store(const char *medium, const char *pre, const char *file, const CmCoreRead &r, bool keep, const char **why)
{
    CtEntry *e = find(medium, pre, file);
    if (e) {
        drop(*e);
        e = 0;
    }
    size_t n = r.roms ? packed_len(r.rows) : 0;
    bool norows = false;
    if (keep && !e_) {
        e_ = (CtEntry *)calloc(CT_ROWS, sizeof(CtEntry));
    }
    for (int i = 0; keep && e_ && !e && i < CT_ROWS; i++) {
        e = e_[i].used ? 0 : &e_[i];
    }
    for (int i = 0; keep && e_ && !e && i < CT_ROWS; i++) {          // full: a row nothing has listed or asked for since the load (a medium that is away) gives way
        if (!e_[i].seen) {
            drop(e_[i]);
            e = &e_[i];
        }
    }
    if (keep && !e) {
        *why = e_ ? "the table is full" : "no memory for the table";
    } else if (e && n && (!pool_ || n > CT_POOL - pool_used_)) {
        norows = true;                                  // T407: the row is kept for what F5 asks; the ROM rows are read from the .cor when asked
        n = 0;
    }
    if (!e) {
        drop(spare_);
        e = &spare_;
    }
    snprintf(e->medium, sizeof(e->medium), "%s", medium);
    snprintf(e->pre, sizeof(e->pre), "%s", pre);
    snprintf(e->file, sizeof(e->file), "%s", file);
    e->size = r.size;
    e->mtime = r.mtime;
    e->named = r.named;
    snprintf(e->name, sizeof(e->name), "%s", r.named ? r.name : "");
    e->roms = r.roms;
    if (n) {
        uint8_t *at = e == &spare_ ? (uint8_t *)malloc(n) : pool_ + pool_used_;
        if (!at) {
            *why = "no memory for its ROM rows";
            drop(*e);
            return 0;                                 // answered as a .cor that cannot be read; the next ask reads it again
        }
        pack_into(r.rows, at);
        e->rows = at;
        e->rows_len = (uint16_t)n;                    // at most CM_ROWS x (20 + 48 + CM_ROW_NAMES) bytes
        pool_used_ += e == &spare_ ? 0 : (uint32_t)n;
    }
    e->shared = r.shared;
    snprintf(e->store, sizeof(e->store), "%s", r.shared ? r.store : "");
    memcpy(e->share, r.share, sizeof(e->share));
    e->large = r.large;
    snprintf(e->version, sizeof(e->version), "%s", r.version);
    snprintf(e->bits, sizeof(e->bits), "%s", r.bits);
    e->norows = norows;
    e->seen = true;
    e->used = e != &spare_;
    dirty_ = dirty_ || e->used;
    return e;
}

// The entry of a .cor, read now when the table does not hold it. *keyed false: the path is not a .cor of a cores/ folder (the caller asks the real CmFs).
// With *keyed true it is the kept entry, or the spare (store) for a read that is not kept; null when the read gave nothing (not even the name): every answer
// is false, as the real CmFs gives it.
CtEntry *CoreTable::get(const char *cor_path, bool *keyed)
{
    char m[SETLOC_VOL_MAX], pre[SETLOC_FOLDER_MAX], f[56];
    *keyed = key_of(cor_path, m, sizeof(m), pre, sizeof(pre), f, sizeof(f));
    if (!*keyed) {
        return 0;
    }
    CtEntry *e = find(m, pre, f);
    if (e) {
        e->seen = true;
        return e;
    }
    if (!pool_) {
        pool_ = (uint8_t *)malloc(CT_POOL);           // once, before the first read's big temporaries (below and in core_read) are on the heap
    }
    CmCoreRead *r = new CmCoreRead;                   // CmRows is 6 KB: on the heap, only while the .cor is read
    reads_++;
    const uint32_t t0 = cache_now();
    const bool ok = in_.core_read(cor_path, r);
    cache_stat().cores++;
    cache_stat().core_ms += cache_now() - t0;
    const char *why = "a read failed (open, directory entry, probe or record)";
    e = ok || r->named ? store(m, pre, f, *r, ok, &why) : 0;
    if (e && e->used) {
        printf("[host] core table: %s read (%d reads)\n", cor_path, reads_);
    } else {
        printf("[host] core table: %s not kept: %s (%d reads)\n", cor_path, why, reads_);
    }
    delete r;
    return e;
}

// T419: a core starts without a listing of its folder, and its row may be that of the file before (replaced over FTP or on a PC)
void CoreTable::core_fresh(const char *cor_path)
{
    char m[SETLOC_VOL_MAX], pre[SETLOC_FOLDER_MAX], f[56];
    if (first) {
        first(*this);
    }
    CtEntry *e = key_of(cor_path, m, sizeof(m), pre, sizeof(pre), f, sizeof(f)) ? find(m, pre, f) : 0;
    if (e && !in_.core_same(cor_path, e->size, e->mtime)) {
        drop(*e);
    }
}

int CoreTable::list(const char *dir, CmEntry *out, int max)
{
    if (first) {
        first(*this);
    }
    int n = in_.list(dir, out, max);
    char m[SETLOC_VOL_MAX], pre[SETLOC_FOLDER_MAX];
    if (cores_dir(dir, m, sizeof(m), pre, sizeof(pre))) {
        check(m, pre, out, n, n >= 0 && n < max && !in_.list_cut());
    }
    return n;
}

// A listing of <medium>/cores: an entry whose .cor has another size or date goes, and one whose .cor is not in it when the listing is whole. One that failed, broke
// off or filled its buffer says nothing about what it does not show (T407 E6).
void CoreTable::check(const char *medium, const char *pre, const CmEntry *out, int n, bool whole)
{
    for (int i = 0; e_ && i < CT_ROWS; i++) {
        CtEntry &e = e_[i];
        if (!e.used || strcasecmp(e.medium, medium) || strcasecmp(e.pre, pre)) {
            continue;
        }
        const CmEntry *l = 0;
        for (int k = 0; k < n && !l; k++) {
            l = !out[k].dir && !strcasecmp(out[k].name, e.file) ? &out[k] : 0;
        }
        if (l) {
            e.seen = true;
        }
        if (!l) {
            if (whole) {
                drop(e);
            }
        } else if (!e.size && !e.mtime) {
            e.size = (uint32_t)l->size;               // only CmFs's default core_read (a bench's file system) gives no size and date: the listing's stand for the .cor
            e.mtime = l->mtime;                       // that was read (the board's HostCm::core_read keeps nothing when it cannot read them)
            dirty_ = true;
        } else if (e.size != (uint32_t)l->size || e.mtime != l->mtime) {
            drop(e);
        }
    }
}

bool CoreTable::core_known(const char *cor_path, const char *key, const char *value)
{
    char m[SETLOC_VOL_MAX], pre[SETLOC_FOLDER_MAX], f[56];
    int row, val;
    CtEntry *e = key_of(cor_path, m, sizeof(m), pre, sizeof(pre), f, sizeof(f)) ? find(m, pre, f) : 0;
    return e && (key ? e->shared && share_slot(key, value, &row, &val) : !e->norows);     // core_setting answers that question from the entry, else it asks the .cor
}

bool CoreTable::core_name(const char *cor_path, char *name, int n)
{
    bool keyed;
    CtEntry *e = get(cor_path, &keyed);
    if (!keyed) {
        reads_++;
        return in_.core_name(cor_path, name, n);
    }
    if (!e) {
        return false;
    }
    snprintf(name, n, "%s", e->name);
    return e->named;
}

bool CoreTable::core_roms(const char *cor_path, CmRows *out)
{
    bool keyed;
    CtEntry *e = get(cor_path, &keyed);
    if (!keyed) {
        reads_++;
        return in_.core_roms(cor_path, out);
    }
    out->n = 0;
    if (!e || !e->roms) {
        return false;
    }
    if (e->norows) {
        reads_++;
        return in_.core_roms(cor_path, out);
    }
    unpack(e->rows, e->rows_len, out);
    return true;
}

bool CoreTable::core_setting(const char *cor_path, const char *key, const char *value, char *store, int scap, char *def, int dcap)
{
    int row, val;
    bool keyed = false;
    CtEntry *e = share_slot(key, value, &row, &val) ? get(cor_path, &keyed) : 0;
    if (!keyed || (e && !e->shared)) {               // a setting the host does not share, or a read that did not give them: the .cor answers
        reads_++;
        return in_.core_setting(cor_path, key, value, store, scap, def, dcap);
    }
    store[0] = def[0] = 0;
    if (!e || !((e->share[row].vals >> val) & 1)) {
        return false;
    }
    snprintf(store, scap, "%s", e->store);
    snprintf(def, dcap, "%s", e->share[row].def);
    return true;
}

bool CoreTable::core_read(const char *cor_path, CmCoreRead *out)
{
    bool keyed;
    CtEntry *e = get(cor_path, &keyed);
    if (!keyed) {
        reads_++;
        return in_.core_read(cor_path, out);
    }
    if (!e) {
        return false;
    }
    if (e->norows) {
        reads_++;
        return in_.core_read(cor_path, out);
    }
    out->large = e->large;
    snprintf(out->version, sizeof(out->version), "%s", e->version);
    snprintf(out->bits, sizeof(out->bits), "%s", e->bits);
    out->size = e->size;
    out->mtime = e->mtime;
    out->named = e->named;
    snprintf(out->name, sizeof(out->name), "%s", e->name);
    out->roms = e->roms;
    out->rows.n = 0;
    if (e->roms) {
        unpack(e->rows, e->rows_len, &out->rows);
    }
    out->shared = e->shared;
    snprintf(out->store, sizeof(out->store), "%s", e->store);
    memcpy(out->share, e->share, sizeof(out->share));
    return e->used;                                   // the spare's answer is not to be kept
}

void CoreTable::touched(const char *path)
{
    char m[SETLOC_VOL_MAX], kp[SETLOC_FOLDER_MAX], f[56];
    if (key_of(path, m, sizeof(m), kp, sizeof(kp), f, sizeof(f))) {
        CtEntry *e = find(m, kp, f);
        if (!e) {
            return;                                   // not read yet: the first part that asks for it reads it
        }
        drop(*e);
        bool keyed;
        get(path, &keyed);                            // the entry again, at once; a .cor that is gone stays out
        return;
    }
    char pre[CM_PATH];                                // a folder (or a file that is no .cor of a cores/ folder): every entry below it goes
    snprintf(pre, sizeof(pre), "%s", path);
    size_t pl = strlen(pre);
    while (pl > 1 && pre[pl - 1] == '/') {
        pre[--pl] = 0;
    }
    for (int i = 0; e_ && i < CT_ROWS; i++) {
        if (!e_[i].used) {
            continue;
        }
        char p[CM_PATH];
        char cd[CM_PATH];
        cm_cores_path(e_[i].medium, e_[i].pre, cd, sizeof(cd));
        snprintf(p, sizeof(p), "%s/%s", cd, e_[i].file);
        if (!strncasecmp(p, pre, pl) && (p[pl] == '/' || p[pl] == 0 || pl == 1)) {
            drop(e_[i]);
        }
    }
}

// ---- T407: F5's side -------------------------------------------------------------------------------------------------------------------------

bool CoreTable::rc_row(const char *path, uint32_t size, uint32_t mtime, bool read, RcCor *out)
{
    memset(out, 0, sizeof(*out));
    char m[SETLOC_VOL_MAX], pre[SETLOC_FOLDER_MAX], f[56];
    if (!key_of(path, m, sizeof(m), pre, sizeof(pre), f, sizeof(f))) {
        return false;
    }
    CtEntry *e = find(m, pre, f);
    if (e && (e->size != size || e->mtime != mtime)) {
        drop(*e);
        e = 0;
    }
    if (!e) {
        bool keyed;
        e = read ? get(path, &keyed) : 0;
        if (!e) {
            return false;
        }
    }
    e->seen = true;
    out->ok = e->large;
    out->have_source = e->has_source;
    out->need_source = !e->has_source;
    snprintf(out->version, sizeof(out->version), "%s", e->version);
    snprintf(out->name, sizeof(out->name), "%s", e->name);
    snprintf(out->bits, sizeof(out->bits), "%s", e->bits);
    snprintf(out->sha, sizeof(out->sha), "%s", e->sha);
    snprintf(out->source, sizeof(out->source), "%s", e->source);
    out->kept = true;
    out->have_before = e->has_before;
    out->old_size = e->old_size;
    out->old_mtime = e->old_mtime;
    snprintf(out->before, sizeof(out->before), "%s", e->before);
    snprintf(out->skip, sizeof(out->skip), "%s", e->skip);
    return true;
}

void CoreTable::rc_before(const char *path, const RcCor &c)
{
    char m[SETLOC_VOL_MAX], pre[SETLOC_FOLDER_MAX], f[56];
    CtEntry *e = key_of(path, m, sizeof(m), pre, sizeof(pre), f, sizeof(f)) ? find(m, pre, f) : 0;
    if (!e) {
        return;
    }
    dirty_ = true;
    e->has_before = c.have_before;
    e->old_size = c.old_size;
    e->old_mtime = c.old_mtime;
    memset(e->before, 0, sizeof(e->before));             // the file on the card is compared byte for byte
    memset(e->skip, 0, sizeof(e->skip));
    snprintf(e->before, sizeof(e->before), "%s", c.before);
    snprintf(e->skip, sizeof(e->skip), "%s", c.skip);
}

void CoreTable::rc_note(const char *path, const char *source, const char *sha)
{
    char m[SETLOC_VOL_MAX], pre[SETLOC_FOLDER_MAX], f[56];
    CtEntry *e = key_of(path, m, sizeof(m), pre, sizeof(pre), f, sizeof(f)) ? find(m, pre, f) : 0;
    if (!e) {
        return;
    }
    if (source) {
        const bool has = strlen(source) < sizeof(e->source);
        const char *s = has ? source : "";
        dirty_ = dirty_ || has != e->has_source || strcmp(e->source, s);
        e->has_source = has;
        snprintf(e->source, sizeof(e->source), "%s", s);
    }
    if (sha && strcmp(e->sha, sha)) {
        dirty_ = true;
        snprintf(e->sha, sizeof(e->sha), "%s", sha);
    }
}

void CoreTable::rc_seen(const char *dir, const RcFile *f, int n, bool whole)
{
    char m[SETLOC_VOL_MAX], pre[SETLOC_FOLDER_MAX];
    if (!cores_dir(dir, m, sizeof(m), pre, sizeof(pre))) {
        return;
    }
    for (int i = 0; e_ && i < CT_ROWS; i++) {
        CtEntry &e = e_[i];
        if (!e.used || strcasecmp(e.medium, m) || strcasecmp(e.pre, pre)) {
            continue;
        }
        const RcFile *l = 0;
        for (int k = 0; k < n && !l; k++) {
            l = !f[k].dir && !strcasecmp(f[k].name, e.file) ? &f[k] : 0;
        }
        if (l && e.size == l->size && e.mtime == l->mtime) {
            e.seen = true;
        } else if (l || whole) {
            drop(e);
        }
    }
}

void CoreTable::rc_known(const char *dir, void (*put)(void *ctx, const RcFile &f), void *ctx)
{
    char m[SETLOC_VOL_MAX], pre[SETLOC_FOLDER_MAX];
    if (!cores_dir(dir, m, sizeof(m), pre, sizeof(pre))) {
        return;
    }
    for (int i = 0; e_ && i < CT_ROWS; i++) {
        const CtEntry &e = e_[i];
        if (!e.used || strcasecmp(e.medium, m) || strcasecmp(e.pre, pre)) {
            continue;
        }
        RcFile f;
        memset(&f, 0, sizeof(f));
        snprintf(f.name, sizeof(f.name), "%s", e.file);
        f.size = e.size;
        f.mtime = e.mtime;
        put(ctx, f);
        if (e.old_size && strlen(e.file) + 4 < sizeof(f.name)) { // T412: the version before
            RcFile o = f;
            strcat(o.name, ".old");
            o.size = e.old_size;
            o.mtime = e.old_mtime;
            put(ctx, o);
        }
        if (e.has_source && e.source[0]) {                       // a record: its folder is there too
            f.name[strlen(f.name) - 4] = 0;
            f.dir = true;
            f.size = f.mtime = 0;
            put(ctx, f);
        }
    }
}

const char *CoreTable::bits_of(const char *path, bool *keyed)
{
    char m[SETLOC_VOL_MAX], pre[SETLOC_FOLDER_MAX], f[56];
    *keyed = key_of(path, m, sizeof(m), pre, sizeof(pre), f, sizeof(f));
    CtEntry *e = *keyed ? find(m, pre, f) : 0;
    if (*keyed && !e) {
        bool k;
        e = get(path, &k);
    }
    return e && e->large ? e->bits : 0;
}

// ---- T407: the file on the card (cachefile.h): the rows as they lie (`rows` holds the offset in the pool). A dump of the structure: a build whose CtEntry is another one raises CT_FORMAT or has another
// size, and the file is made again.
namespace {
const char CT_MAGIC[8] = { 'T', 'R', 'X', 'C', 'O', 'R', 'E', '1' };
}  // namespace

bool CoreTable::load(FoFs &fs, const char *path)
{
    CacheHead hd;
    uint8_t *b = cache_read(fs, path, CT_MAGIC, CT_FORMAT, sizeof(CtEntry), CT_ROWS, CT_POOL, &hd);
    bool ok = b != 0;
    if (ok && !e_) {
        e_ = (CtEntry *)calloc(CT_ROWS, sizeof(CtEntry));
    }
    if (ok && !pool_) {
        pool_ = (uint8_t *)malloc(CT_POOL);
    }
    ok = ok && e_;
    const bool held = ok && entries() > 0;            // rows read before the file was (F8 asked first)
    for (uint32_t i = 0; ok && i < hd.rows; i++) {
        CtEntry r;
        memcpy(&r, b + sizeof(hd) + i * sizeof(CtEntry), sizeof(r));
        const size_t off = (size_t)(uintptr_t)r.rows;
        r.rows = 0;
        r.seen = false;
        CtEntry *to = 0;
        CtEntry *have = r.used ? find(r.medium, r.pre, r.file) : 0;
        if (have && have->size == r.size && have->mtime == r.mtime) {      // F3: the row that is there takes what only the file knows
            if (!have->sha[0]) {
                snprintf(have->sha, sizeof(have->sha), "%.64s", r.sha);
            }
            if (!have->has_source && r.has_source) {
                memcpy(have->source, r.source, sizeof(have->source));
                have->has_source = true;
            }
            if (!have->has_before && r.has_before) {
                have->has_before = true;
                have->old_size = r.old_size;
                have->old_mtime = r.old_mtime;
                memcpy(have->before, r.before, sizeof(have->before));
                memcpy(have->skip, r.skip, sizeof(have->skip));
            }
        }
        for (int k = 0; r.used && !have && k < CT_ROWS && !to; k++) {
            to = e_[k].used ? 0 : &e_[k];
        }
        if (!to) {
            continue;
        }
        if (r.rows_len && (off + r.rows_len > hd.pool || !pool_ || r.rows_len > CT_POOL - pool_used_)) {
            r.norows = true;
            r.rows_len = 0;
        } else if (r.rows_len) {
            r.rows = pool_ + pool_used_;
            memcpy(r.rows, b + sizeof(hd) + hd.rows * sizeof(CtEntry) + off, r.rows_len);
            pool_used_ += r.rows_len;
        }
        *to = r;
    }
    if (ok) {
        memcpy(last_, b + sizeof(hd) + hd.rows * sizeof(CtEntry) + hd.pool, CACHE_SUM);
        have_last_ = true;
        dirty_ = held;
    }
    free(b);
    return ok;
}

bool CoreTable::save(FoFs &fs, const char *path)
{
    if (!dirty()) {
        return true;
    }
    CacheHead hd;
    memset(&hd, 0, sizeof(hd));
    memcpy(hd.magic, CT_MAGIC, 8);
    hd.format = CT_FORMAT;
    hd.rowsize = sizeof(CtEntry);
    for (int i = 0; e_ && i < CT_ROWS; i++) {
        if (e_[i].used && e_[i].large) {                     // "not a core this host reads" is never kept
            hd.rows++;
            hd.pool += e_[i].rows_len;
        }
    }
    const size_t n = sizeof(hd) + hd.rows * sizeof(CtEntry) + hd.pool + CACHE_SUM;
    uint8_t *b = (uint8_t *)malloc(n);
    if (!b) {
        return false;
    }
    memcpy(b, &hd, sizeof(hd));
    uint8_t *row = b + sizeof(hd), *pool = row + hd.rows * sizeof(CtEntry);
    size_t off = 0;
    for (int i = 0; e_ && i < CT_ROWS; i++) {
        if (e_[i].used && e_[i].large) {
            CtEntry r = e_[i];
            if (r.rows_len) {
                memcpy(pool + off, r.rows, r.rows_len);
            }
            r.rows = (uint8_t *)(uintptr_t)off;
            r.seen = false;
            off += r.rows_len;
            memcpy(row, &r, sizeof(r));
            row += sizeof(r);
        }
    }
    const bool ok = cache_write(fs, path, b, n, last_, &have_last_);
    dirty_ = !ok;
    free(b);
    return ok;
}

// T419 D5: the table of the card is read at the first use there is a card or stick to read it from (E10: without a MultiCore folder the table lives in memory only)
static void table_in(CoreTable &t)
{
    static bool in;
    if (!in && setloc_mc_medium() != SETM_FLASH && setloc_file_ready(SETF_CORE_TABLE)) {
        in = true;
        t.load(*hostfs_fo(), setloc_cpath(SETF_CORE_TABLE));
    }
}

static CoreTable &the_table(void)
{
    static CoreTable t(*hostfs_cm());
    t.first = table_in;
    return t;
}

CoreTable &host_table(void)
{
    CoreTable &t = the_table();
    table_in(t);
    return t;
}

void host_table_save(void)
{
    CoreTable &t = host_table();
    if (setloc_mc_medium() != SETM_FLASH && t.dirty() && setloc_file_ready(SETF_CORE_TABLE) && !t.save(*hostfs_fo(), setloc_cpath(SETF_CORE_TABLE))) {
        printf("[host] core table: %s could not be written\n", setloc_cpath(SETF_CORE_TABLE));
    }
}

CmFs *host_cores(void)
{
    return &the_table();
}
