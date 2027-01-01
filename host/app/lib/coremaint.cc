#include "coremaint.h"
#include "corerepair.h"
#include "sha256.h"
#include "romsums.h"
#include "descrec.h"
#include "hostshare.h"
#include "setloc.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

static const CmReq cm_reqs[] = {
#include "romreq_table.inc"
};
#define CM_NREQ ((int)(sizeof(cm_reqs) / sizeof(cm_reqs[0])))

// ---- what a core needs ---------------------------------------------------------------------------------------------------------------

// Appends at most `n` characters of `s` to out[o..] (cap bytes in all, always terminated) and returns the new length. No "%.*s" in a format: the board's
// printf (vendor/gideon/software/system/small_printf.cc) takes the precision for its floating point and prints what lies at the length's address (T294 board test).
static int put_n(char *out, int cap, int o, const char *s, int n)
{
    while (n-- > 0 && *s && o < cap - 1) {
        out[o++] = *s++;
    }
    if (o < cap) {
        out[o] = 0;
    }
    return o;
}

static bool ends_with(const char *s, const char *ext)
{
    size_t n = strlen(s), e = strlen(ext);
    return n > e && !strcasecmp(s + n - e, ext);
}

static bool size_in(const CmReq &r, uint64_t size)
{
    for (int i = 0; i < 3 && r.sizes[i]; i++) {
        if (r.sizes[i] == size) {
            return true;
        }
    }
    return false;
}

// The file of the row that is in the folder: a name of the row (case-blind) with an allowed size; for a ROM set any file of the extension.
static bool row_present(const CmReq &r, const CmEntry *e, int n)
{
    for (int i = 0; i < n; i++) {
        if (e[i].dir || !size_in(r, e[i].size)) {
            continue;
        }
        if (r.flags & 4) {
            if (ends_with(e[i].name, r.names)) {
                return true;
            }
            continue;
        }
        const char *p = r.names;
        while (*p) {
            const char *bar = strchr(p, '|');
            size_t l = bar ? (size_t)(bar - p) : strlen(p);
            if (strlen(e[i].name) == l && !strncasecmp(e[i].name, p, l)) {
                return true;
            }
            p = bar ? bar + 1 : p + l;
        }
    }
    return false;
}

// T258: an image that is not there as a file is there when every part that names it is (at least one part names it). `image` is the row's number among the core's rows, from 1.
static bool parts_present(const CmReq *reqs, int nreq, const char *core, int image, const CmEntry *e, int n)
{
    int parts = 0;
    for (int i = 0; i < nreq; i++) {
        const CmReq &r = reqs[i];
        if (core && strcasecmp(r.core, core)) {
            continue;
        }
        if ((r.flags & 8) && (r.flags >> 4) == image) {
            parts++;
            if (!row_present(r, e, n)) {
                return false;
            }
        }
    }
    return parts > 0;
}

static void add_text(char *out, int len, const char *s)
{
    size_t l = strlen(out);
    if (l && l + 2 < (size_t)len) {
        strcat(out, ", ");
        l += 2;
    }
    if (l < (size_t)len - 1) {
        strncat(out, s, (size_t)len - 1 - l);
    }
}

static void first_name(const CmReq &r, char *out, int len)
{
    const char *bar = strchr(r.names, '|');
    size_t l = bar ? (size_t)(bar - r.names) : strlen(r.names);
    if (l >= (size_t)len) {
        l = (size_t)len - 1;
    }
    memcpy(out, r.names, l);
    out[l] = 0;
}

// ---- T294 D5, review S4: the missing rows of a core for the setup wizard's foot ----------------------------------------------------------------
// Kept structured (coremaint.h CM_MISS) so that the foot shows every role with its first name and the other accepted names only while they fit (cm_miss_text).
struct MissRow { const CmReq *r; bool set; };

// The k-th accepted name of a row (its '|' list; a ROM set: "one <ext> file"); false past the last.
static bool row_name(const CmReq &r, int k, char *out, int len)
{
    if (r.flags & 4) {
        if (k) {
            return false;
        }
        snprintf(out, len, "one %s file", r.names);
        return true;
    }
    const char *p = r.names;
    for (int i = 0; i < k && p; i++) {
        p = strchr(p, '|');
        p = p ? p + 1 : 0;
    }
    if (!p || !*p) {
        return false;
    }
    const char *bar = strchr(p, '|');
    size_t l = bar ? (size_t)(bar - p) : strlen(p);
    if (l >= (size_t)len) {
        l = (size_t)len - 1;
    }
    memcpy(out, p, l);
    out[l] = 0;
    return true;
}

static int row_count(const CmReq &r)
{
    int c = 1;
    for (const char *q = r.names; !(r.flags & 4) && *q; q++) {
        c += *q == '|';
    }
    return c;
}

// "<role>\t<count>\t<first>" of a row
static int miss_head(const MissRow &m, char *out, int len)
{
    char nm[CM_ROW_NAMES];
    if (!row_name(*m.r, 0, nm, sizeof(nm))) {
        nm[0] = 0;
    }
    return snprintf(out, len, "%s%s\t%d\t%s", m.r->role, m.set ? " (one complete set)" : "", row_count(*m.r), nm);
}

// The rows into `out`, a line each: every row's head first (as many rows as the buffer holds), then the other names, row by row in order, while they fit.
static void miss_write(const MissRow *rows, int n, char *out, int len)
{
    int used = 0, fit = 0, extra[CM_MISS_ROWS] = { 0 };
    for (; fit < n; fit++) {
        char h[CM_ROW_NAMES + 96];
        int hl = miss_head(rows[fit], h, sizeof(h)) + 1;
        if (used + hl >= len) {
            break;
        }
        used += hl;
    }
    bool room = true;
    for (int i = 0; i < fit && room; i++) {
        char nm[CM_ROW_NAMES];
        for (int k = 1; row_name(*rows[i].r, k, nm, sizeof(nm)); k++) {
            int l = 1 + (int)strlen(nm);
            if (used + l >= len) {
                room = false;
                break;
            }
            used += l;
            extra[i]++;
        }
    }
    int o = 0;
    out[0] = 0;
    for (int i = 0; i < fit; i++) {
        o += miss_head(rows[i], out + o, len - o);
        char nm[CM_ROW_NAMES];
        for (int k = 1; k <= extra[i] && row_name(*rows[i].r, k, nm, sizeof(nm)); k++) {
            o += snprintf(out + o, len - o, "|%s", nm);
        }
        o += snprintf(out + o, len - o, "\n");
    }
}

int cm_miss_text(const char *missing, char *out, int cap, int budget)
{
    struct R { const char *role; int rl, count, nstored; const char *names; int nl; } r[CM_MISS_ROWS];
    int n = 0;
    for (const char *p = missing; *p && n < CM_MISS_ROWS;) {
        const char *e = strchr(p, '\n');
        const char *t1 = strchr(p, '\t');
        const char *t2 = t1 ? strchr(t1 + 1, '\t') : 0;
        if (!e || !t1 || !t2 || t2 > e) {
            break;
        }
        R &x = r[n++];
        x.role = p;
        x.rl = (int)(t1 - p);
        x.count = atoi(t1 + 1);
        x.names = t2 + 1;
        x.nl = (int)(e - x.names);
        x.nstored = 1;
        for (const char *q = x.names; q < e; q++) {
            x.nstored += *q == '|';
        }
        p = e + 1;
    }
    // every row as "role: first"; then, in order, a row with all its names in place of its first while the text stays in budget; then "(+N more names)" after a
    // row that shows only its first, while that fits too
    int base[CM_MISS_ROWS], full[CM_MISS_ROWS];
    bool wide[CM_MISS_ROWS], hint[CM_MISS_ROWS];
    int total = n > 1 ? 2 * (n - 1) : 0;
    for (int i = 0; i < n; i++) {
        const char *bar = (const char *)memchr(r[i].names, '|', (size_t)r[i].nl);
        base[i] = r[i].rl + 2 + (bar ? (int)(bar - r[i].names) : r[i].nl);
        full[i] = r[i].rl + 2 + (r[i].nl - (r[i].nstored - 1)) + (r[i].nstored > 1 ? 2 * (r[i].nstored - 2) + 4 : 0);
        wide[i] = hint[i] = false;
        total += base[i];
    }
    for (int i = 0; i < n; i++) {
        if (budget >= 0 && r[i].count > 1 && r[i].nstored == r[i].count && (budget == 0 || total - base[i] + full[i] <= budget)) {
            wide[i] = true;
            total += full[i] - base[i];
        }
    }
    for (int i = 0; i < n; i++) {
        char h[32];
        int hl = budget < 0 ? snprintf(h, sizeof(h), " (or another name)") : snprintf(h, sizeof(h), " (+%d more name%s)", r[i].count - 1, r[i].count == 2 ? "" : "s");
        if (!wide[i] && r[i].count > 1 && (budget <= 0 || total + hl <= budget)) {
            hint[i] = true;
            total += hl;
        }
    }
    int o = 0;
    out[0] = 0;
    for (int i = 0; i < n && o < cap - 1; i++) {
        o = put_n(out, cap, o, i ? "; " : "", 2);                  // "; " between rows
        if (r[i].nstored == 1 && r[i].nl > 4 && !strncmp(r[i].names, "one ", 4)) {
            o = put_n(out, cap, o, "one ", 4);                      // a ROM set (row_name: "one .rom file"): "one Kickstart .rom file", not "Kickstart: one .rom file"
            o = put_n(out, cap, o, r[i].role, r[i].rl);
            o = put_n(out, cap, o, " ", 1);
            o = put_n(out, cap, o, r[i].names + 4, r[i].nl - 4);
            continue;
        }
        o = put_n(out, cap, o, r[i].role, r[i].rl);
        o = put_n(out, cap, o, ": ", 2);
        const char *q = r[i].names, *e = r[i].names + r[i].nl;
        for (int k = 0; o < cap - 1 && q < e && (k == 0 || wide[i]); k++) {
            const char *bar = (const char *)memchr(q, '|', (size_t)(e - q));
            int l = bar ? (int)(bar - q) : (int)(e - q);
            const char *sep = k == 0 ? "" : k == r[i].count - 1 ? " or " : ", ";
            o = put_n(out, cap, o, sep, (int)strlen(sep));
            o = put_n(out, cap, o, q, l);
            q = bar ? bar + 1 : e;
        }
        if (hint[i] && o < cap - 1) {
            char h[32];
            if (budget < 0) {
                snprintf(h, sizeof(h), " (or another name)");
            } else {
                snprintf(h, sizeof(h), " (+%d more name%s)", r[i].count - 1, r[i].count == 2 ? "" : "s");
            }
            o = put_n(out, cap, o, h, (int)strlen(h));
        }
    }
    return o < cap ? o : cap - 1;
}

// `core` null: every row of `reqs` is the core's (the rows of a record); else the rows of the table whose manifest name is `core`.
// `full` (T294 D5): a missing row is its role with every name it accepts, not its first name.
static void rom_status(const CmReq *reqs, int nreq, const char *core, const CmEntry *entries, int n, int *need, int *have, char *missing, int missing_len,
                       bool full = false)
{
    *need = *have = 0;
    missing[0] = 0;
    MissRow miss[CM_MISS_ROWS];                       // full: the missing rows, written structured at the end (miss_write)
    int nmiss = 0;
    bool any_set = false, set_done = false;
    int best_missing = 1000, best_bit = -1;
    char best_name[56] = "";
    for (int bit = 0; bit < 8; bit++) {
        int rows = 0, miss = 0;
        char first[56] = "";
        for (int i = 0; i < nreq; i++) {
            const CmReq &r = reqs[i];
            if ((core && strcasecmp(r.core, core)) || !(r.set & (1 << bit))) {
                continue;
            }
            rows++;
            if (!row_present(r, entries, n)) {
                miss++;
                if (!first[0]) {
                    first_name(r, first, sizeof(first));
                }
            }
        }
        if (rows) {
            any_set = true;
            if (!miss) {
                set_done = true;
            } else if (miss < best_missing) {
                best_missing = miss;
                best_bit = bit;
                snprintf(best_name, sizeof(best_name), "%s", first);
            }
        }
    }
    int ordinal = 0;                                  // the row's number among this core's rows, from 1 (a part names the row it belongs to by it)
    for (int i = 0; i < nreq; i++) {
        const CmReq &r = reqs[i];
        if (core && strcasecmp(r.core, core)) {
            continue;
        }
        ordinal++;
        if (r.set || !(r.flags & 1) || (r.flags & 8)) {
            continue;
        }
        (*need)++;
        if (row_present(r, entries, n) || parts_present(reqs, nreq, core, ordinal, entries, n)) {
            (*have)++;
        } else if (full) {
            if (nmiss < CM_MISS_ROWS) {
                miss[nmiss++] = { &r, false };
            }
        } else {
            char nm[56], t[80];
            first_name(r, nm, sizeof(nm));
            snprintf(t, sizeof(t), "%s", (r.flags & 4) ? r.role : nm);
            add_text(missing, missing_len, t);
        }
    }
    if (any_set) {
        (*need)++;
        if (set_done) {
            (*have)++;
        } else if (full) {
            for (int i = 0; i < nreq && best_bit >= 0; i++) {        // the missing rows of the set that lacks the fewest
                const CmReq &r = reqs[i];
                if ((core && strcasecmp(r.core, core)) || !(r.set & (1 << best_bit)) || row_present(r, entries, n)) {
                    continue;
                }
                if (nmiss < CM_MISS_ROWS) {
                    miss[nmiss++] = { &r, true };
                }
            }
        } else {
            char t[100];
            snprintf(t, sizeof(t), "%s (one complete set)", best_name);
            add_text(missing, missing_len, t);
        }
    }
    if (full) {
        miss_write(miss, nmiss, missing, missing_len);
    }
}

// T318: the table has rows for the core named `core` (a manifest name; "" never has)
static bool table_knows(const char *core)
{
    for (int i = 0; core[0] && i < CM_NREQ; i++) {
        if (!strcasecmp(cm_reqs[i].core, core)) {
            return true;
        }
    }
    return false;
}

void cm_rom_status(const char *core_name, const CmEntry *entries, int n, int *need, int *have, char *missing, int missing_len)
{
    rom_status(cm_reqs, CM_NREQ, core_name, entries, n, need, have, missing, missing_len);
}

void cm_rom_status_rows(const CmRows &rows, const CmEntry *entries, int n, int *need, int *have, char *missing, int missing_len)
{
    rom_status(rows.req, rows.n, 0, entries, n, need, have, missing, missing_len);
}

void cm_rom_missing_rows(const CmRows &rows, const CmEntry *entries, int n, int *need, int *have, char *missing, int missing_len)
{
    rom_status(rows.req, rows.n, 0, entries, n, need, have, missing, missing_len, true);
}

static bool row_add(CmRows *o, const char *role, const char *const *names, int nnames, const uint32_t *sizes, int flags, int set)
{
    if (o->n >= CM_ROWS) {
        return false;
    }
    int i = o->n;
    snprintf(o->role[i], sizeof(o->role[i]), "%s", role);
    char *p = o->names[i];
    p[0] = 0;
    size_t l = 0;
    for (int k = 0; k < nnames && names[k]; k++) {
        size_t nl = strlen(names[k]);
        if (l + (l ? 1 : 0) + nl + 1 > CM_ROW_NAMES) {
            return false;                         // a name that does not fit whole would match a wrong file: refuse the row
        }
        if (l) {
            p[l++] = '|';
        }
        memcpy(p + l, names[k], nl + 1);
        l += nl;
    }
    CmReq &r = o->req[i];
    r.core = "";
    r.folder = "";
    r.role = o->role[i];
    r.names = o->names[i];
    for (int k = 0; k < 3; k++) {
        r.sizes[k] = sizes ? sizes[k] : 0;
    }
    r.flags = flags;
    r.set = set;
    o->n++;
    return true;
}

// The rows of a parsed record (cm_rows_from_record, cm_read_record)
static bool rows_of(const DescRecord *d, CmRows *out)
{
    out->n = 0;
    bool ok = d->has_core && d->sec;
    for (int i = 0; ok && i < d->sec->nroms; i++) {
        const RomSpec &r = d->sec->roms[i];
        ok = row_add(out, r.role, r.names, ROM_NAMES_MAX, r.sizes, (r.required ? 1 : 0) | (r.shared ? 2 : 0) | (r.into ? 8 | (r.into << 4) : 0), r.set);
    }
    if (ok && d->sec->has_romset) {
        const RomSetSpec &q = d->sec->romset;
        ok = row_add(out, q.role, &q.ext, 1, q.sizes, 1 | 4 | (d->sec->romset_version ? (q.want ? q.want : 1) << 4 : 0), 0);
    }
    if (!ok) {
        out->n = 0;
    }
    return ok;
}

// The first choice setting `key` of a parsed record whose values hold `value`; null when there is none or the record has no core store (cm_setting_from_record)
static const Setting *setting_of(const DescRecord *d, const char *key, const char *value)
{
    if (!d->has_core || !d->sec || !d->sec->ident.store || !d->sec->ident.store[0]) {
        return 0;
    }
    for (int i = 0; i < d->ncsettings; i++) {
        const Setting &s = d->csettings[i];
        if (s.kind || !s.key || strcasecmp(s.key, key) || !s.values) {
            continue;
        }
        for (int v = 0; v < s.nvalues; v++) {
            if (s.values[v] && !strcasecmp(s.values[v], value)) {
                return &s;
            }
        }
    }
    return 0;
}

static const char *def_label(const Setting &s) { return s.def >= 0 && s.def < s.nvalues && s.values[s.def] ? s.values[s.def] : ""; }

bool cm_row_present(const CmReq &r, const CmEntry *e, int n) { return row_present(r, e, n); }
bool cm_row_parts_present(const CmRows &rows, int image, const CmEntry *e, int n) { return parts_present(rows.req, rows.n, 0, image, e, n); }
bool cm_row_size(const CmReq &r, uint64_t size) { return size_in(r, size); }
bool cm_row_name(const CmReq &r, int k, char *out, int len) { return !(r.flags & 4) && row_name(r, k, out, len); }
int cm_row_takes(const CmReq &r, const char *name, uint64_t size)
{
    char nm[CM_ROW_NAMES];
    if (!size_in(r, size)) {
        return -1;
    }
    if (r.flags & 4) {
        return ends_with(name, r.names) ? 0 : -1;
    }
    for (int k = 0; row_name(r, k, nm, sizeof(nm)); k++) {
        if (!strcasecmp(nm, name)) {
            return k;
        }
    }
    return -1;
}

bool cm_rows_of_core(CmFs &list, const char *cor_path, CmRows *out)
{
    if (list.core_roms(cor_path, out)) {
        return true;
    }
    char name[48];
    out->n = 0;
    if (!list.core_name(cor_path, name, sizeof(name)) || !name[0]) {
        return false;
    }
    for (int i = 0; i < CM_NREQ && out->n < CM_ROWS; i++) {
        if (!strcasecmp(cm_reqs[i].core, name)) {
            out->req[out->n++] = cm_reqs[i];                 // its texts are the table's constants
        }
    }
    return out->n > 0;
}

bool cm_rows_from_record(const uint8_t *rec, uint32_t n, CmRows *out)
{
    out->n = 0;
    DescRecord *d = new DescRecord;                  // large (the tables of a menu): on the heap, and only while a core is read
    char why[120];
    bool ok = descrec_parse(rec, n, d, why, sizeof(why)) == 0 && rows_of(d, out);
    delete d;
    return ok;
}

bool cm_folder_from_record(const uint8_t *rec, uint32_t n, char *out, int len, bool *own_board)
{
    DescRecord *d = new DescRecord;                  // as cm_rows_from_record: on the heap, only while it is read
    char why[120];
    const bool ok = descrec_parse(rec, n, d, why, sizeof(why)) == 0 && d->has_core && d->sec && d->sec->ident.folder;
    snprintf(out, (size_t)len, "%s", ok ? d->sec->ident.folder : "");
    *own_board = ok && (d->sec->ident.flags & 2);    // board_caps (descrec.h)
    delete d;
    return ok;
}

bool cm_setting_from_record(const uint8_t *rec, uint32_t n, const char *key, const char *value, char *store, int scap, char *def, int dcap)
{
    store[0] = def[0] = 0;
    DescRecord *d = new DescRecord;                  // as cm_rows_from_record: on the heap, only while it is read
    char why[120];
    const Setting *s = descrec_parse(rec, n, d, why, sizeof(why)) == 0 ? setting_of(d, key, value) : 0;
    if (s) {
        snprintf(store, scap, "%s", d->sec->ident.store);
        snprintf(def, dcap, "%s", def_label(*s));
    }
    delete d;
    return s != 0;
}

void cm_read_record(const uint8_t *rec, uint32_t n, CmCoreRead *out)
{
    out->roms = false;
    out->shared = true;                              // the answers are known: a record that does not parse answers every setting false, as cm_setting_from_record does
    out->rows.n = 0;
    out->store[0] = 0;
    memset(out->share, 0, sizeof(out->share));
    DescRecord *d = new DescRecord;                  // as cm_rows_from_record: on the heap, only while it is read
    char why[120];
    if (descrec_parse(rec, n, d, why, sizeof(why)) == 0) {
        out->roms = rows_of(d, &out->rows);
        if (d->has_core && d->sec && d->sec->ident.store) {
            snprintf(out->store, sizeof(out->store), "%s", d->sec->ident.store);
        }
        int nrow;
        const HostShare *t = hostshare_table(&nrow);
        for (int r = 0; r < nrow && r < CM_SHARE; r++) {
            for (int v = 0; v < t[r].nv && v < 8; v++) {
                const Setting *s = setting_of(d, t[r].key, t[r].v[v].core);
                if (s && !out->share[r].vals) {
                    snprintf(out->share[r].def, sizeof(out->share[r].def), "%s", def_label(*s));
                }
                out->share[r].vals |= s ? (uint8_t)(1u << v) : 0;
            }
        }
    }
    delete d;
}


// ---- the scan ------------------------------------------------------------------------------------------------------------------------

struct Cand {                    // a ROM file looked at for duplicates
    char path[CM_PATH];
    char name[56];
    uint64_t size;
    bool old;                    // in an old place (<medium>/roms, <cores>/roms), not in a core folder
    uint32_t mtime;
    uint8_t sha[20];             // SHA-1 (romsums.h)
    bool hashed;
};
static Cand cand[CM_FILES];
static int ncand;
static CmEntry le0[CM_DIR];      // the listing of a medium's cores folder
static CmRows g_rows;            // the ROM rows of the core being read (cm_scan, cm_rom_list)
static CmEntry le2[CM_SUB];      // a folder below it
static CmEntry lroms[CM_SUB];
static bool g_cut;               // a listing filled its buffer: the folder may hold more than was read

// Every listing of the scan goes through here: a full buffer, or a damaged entry, means the rest of the folder was not read.
static int lst(CmFs &list, const char *dir, CmEntry *out, int max)
{
    int n = list.list(dir, out, max);
    if (n >= max || (n >= 0 && list.list_cut())) {
        g_cut = true;
    }
    return n;
}

namespace {
// The block's SetIo over any "is this folder there" function: the one question setloc_cores_dirs asks
class DirsIo : public SetIo {
public:
    DirsIo(bool (*there)(void *, const char *), void *ctx) : there_(there), ctx_(ctx) { }
    int read(const char *, char *, int) override { return -2; }
    int read_at(const char *, uint32_t, void *, int) override { return -1; }
    bool write(const char *, const char *, const void *, int) override { return false; }
    bool exists(const char *path) override { return there_(ctx_, path); }
    bool remove(const char *) override { return false; }
private:
    bool (*there_)(void *, const char *);
    void *ctx_;
};
bool cmfs_dir_there(void *ctx, const char *path)
{
    return ((CmFs *)ctx)->dir_exists(path);
}
}

int cm_cores_dirs_fn(bool (*there)(void *ctx, const char *dir), void *ctx, const char *medium, char out[2][CM_PATH])
{
    DirsIo io(there, ctx);
    char root[SETLOC_PATH_MAX], d[2][SETLOC_PATH_MAX];
    snprintf(root, sizeof(root), "/%s", medium);
    const int n = setloc_cores_dirs(io, root, d);
    for (int i = 0; i < n; i++) {
        snprintf(out[i], CM_PATH, "%s", d[i]);
    }
    return n;
}

int cm_cores_dirs(CmFs &list, const char *medium, char out[2][CM_PATH])
{
    return cm_cores_dirs_fn(cmfs_dir_there, &list, medium, out);
}

void cm_cores_path(const char *medium, const char *pre, char *out, int cap)
{
    snprintf(out, (size_t)cap, "/%s%s/cores", medium, pre);
}

void cm_cores_pre(const char *medium, const char *cores, char *pre, int cap)
{
    const char *p = cores + 1 + strlen(medium);                    // "/MultiCore/cores", "/TRX64/more/cores" (D16)
    const size_t l = strlen(p) >= 6 ? strlen(p) - 6 : 0;           // less "/cores"
    pre[0] = 0;
    if (l < (size_t)cap) {
        memcpy(pre, p, l);
        pre[l] = 0;
    }
}

static void add_cand(CmReport *rep, const char *dir, const CmEntry &e, bool old)
{
    if (ncand >= CM_FILES) {
        rep->truncated = true;
        return;
    }
    Cand &c = cand[ncand++];
    snprintf(c.path, sizeof(c.path), "%s/%s", dir, e.name);
    snprintf(c.name, sizeof(c.name), "%s", e.name);
    c.size = e.size;
    c.mtime = e.mtime;
    c.old = old;
    c.hashed = false;
}

static CmOrphan *add_orphan(CmReport *rep, const char *path, int kind, bool dir, uint64_t size, bool deletable, const char *why)
{
    if (rep->norph >= CM_ORPHANS) {
        rep->truncated = true;
        return 0;
    }
    CmOrphan &o = rep->orph[rep->norph++];
    snprintf(o.path, sizeof(o.path), "%s", path);
    o.kind = (uint8_t)kind;
    o.dir = dir;
    o.size = size;
    o.deletable = deletable;
    o.copy[0] = 0;
    snprintf(o.why, sizeof(o.why), "%s", why);
    return &o;
}

// A folder with no .cor: everything in it belongs to no core, except what a core would keep for the person - the files of saves/. A folder
// that holds such a file stays too. Returns true when something in it is kept.
static bool orphan_folder(CmFs &list, CmReport *rep, const char *path, int depth, bool in_saves)
{
    static CmEntry sub[3][CM_SUB];
    CmEntry *mine = sub[depth];
    int n = lst(list, path, le2, CM_SUB);
    if (n < 0) {                                         // a folder that is there and cannot be listed (read error, no memory): not an empty one
        g_cut = true;
        n = 0;
    }
    memcpy(mine, le2, sizeof(CmEntry) * (size_t)n);
    CmOrphan *me = add_orphan(rep, path, CMK_FOLDER, true, 0, !in_saves, in_saves ? "saves are kept" : "folder of no core");
    bool kept = false;
    for (int i = 0; i < n; i++) {
        char p[CM_PATH];
        snprintf(p, sizeof(p), "%s/%s", path, mine[i].name);
        if (mine[i].dir) {
            if (depth < 2) {
                kept = orphan_folder(list, rep, p, depth + 1, in_saves || !strcasecmp(mine[i].name, "saves")) || kept;
            }
        } else {
            add_orphan(rep, p, CMK_FOLDER, false, mine[i].size, !in_saves, in_saves ? "a save is kept" : "belongs to no core");
            kept = kept || in_saves;
        }
    }
    if (me && kept) {
        me->deletable = false;
        snprintf(me->why, sizeof(me->why), "holds saves, kept");
    }
    return kept || in_saves;
}

// T412 D4: the core `stem` was cut in an update: it comes back at the next start or in F5, with its folder
static bool cut_core(FoFs &fs, const char *stem, size_t len)
{
    char cor[CM_PATH];
    if (len + 5 > sizeof(cor)) {
        return false;
    }
    memcpy(cor, stem, len);
    strcpy(cor + len, ".cor");
    return core_cut(fs, cor);
}

// A folder of cores/ that holds a .cor of its own (the one-folder-per-core layout of T112) is a core's folder, not an orphan.
static bool folder_has_cor(CmFs &list, const char *path)
{
    int n = lst(list, path, le2, CM_SUB);
    if (n < 0) {
        g_cut = true;                                    // not read: it may hold a .cor
    }
    for (int i = 0; i < n; i++) {
        if (!le2[i].dir && (ends_with(le2[i].name, ".cor") || ends_with(le2[i].name, ".cfw") || ends_with(le2[i].name, ".ue2"))) {
            return true;
        }
    }
    return false;
}

static void old_roms_dir(CmFs &list, CmReport *rep, const char *dir)
{
    CmEntry *e = lroms;
    int n = lst(list, dir, e, CM_SUB);
    for (int i = 0; i < n; i++) {
        if (!e[i].dir) {
            add_cand(rep, dir, e[i], true);
        }
    }
    static CmEntry sub[CM_SUB];
    for (int i = 0; i < n; i++) {
        if (!e[i].dir) {
            continue;
        }
        char p[CM_PATH];
        snprintf(p, sizeof(p), "%s/%s", dir, e[i].name);
        int m = lst(list, p, sub, CM_SUB);
        for (int k = 0; k < m; k++) {
            if (!sub[k].dir) {
                add_cand(rep, p, sub[k], true);
            }
        }
    }
}

static int g_step, g_steps;                                // the steps of the phase "Reading cores" (the .cor files of every medium) and the one that is running
static bool g_stopped;                                     // CmFs::progress asked to end the scan

static void scan_medium(CmFs &list, FoFs &fs, CmReport *rep, const char *medium, const char *cores)
{
    char pre[SETLOC_FOLDER_MAX];
    cm_cores_pre(medium, cores, pre, sizeof(pre));
    CmEntry *e = le0;
    int n = lst(list, cores, e, CM_DIR);
    if (n < 0) {
        return;
    }
    for (int i = 0; i < n; i++) {                       // the cores first: the folders and the other files are judged against them
        if (e[i].dir || !ends_with(e[i].name, ".cor")) {
            continue;
        }
        rep->cores_found++;
        if (rep->ncores >= CM_CORES) {                  // counted on, so that the page can say how many there are
            rep->truncated = true;
            g_cut = true;
            continue;
        }
        char path[CM_PATH], base[56];
        snprintf(path, sizeof(path), "%s/%s", cores, e[i].name);
        if (!list.core_known(path) && list.progress("Reading cores", ++g_step, g_steps, e[i].name)) {   // T319: a core the table holds is no step
            g_stopped = true;
            return;
        }
        CmCore &c = rep->core[rep->ncores++];
        memset(&c, 0, sizeof(c));
        snprintf(c.medium, sizeof(c.medium), "%s", medium);
        snprintf(c.pre, sizeof(c.pre), "%s", pre);
        snprintf(c.file, sizeof(c.file), "%s", e[i].name);
        snprintf(base, sizeof(base), "%s", e[i].name);
        base[strlen(base) - 4] = 0;
        if (!list.core_name(path, c.name, sizeof(c.name))) {
            c.name[0] = 0;
        }
        for (int k = 0; k < n; k++) {
            c.folder = c.folder || (e[k].dir && !strcasecmp(e[k].name, base));
        }
        if (!c.folder) {
            continue;
        }
        char dir[CM_PATH];
        snprintf(dir, sizeof(dir), "%s/%s/roms", cores, base);
        int m = lst(list, dir, lroms, CM_SUB);
        if (m < 0) {
            m = 0;
        }
        CmRows &rows = g_rows;                           // a record core states its own needs (record 6); the table is for the cores that have none
        if (list.core_roms(path, &rows)) {
            c.known = true;
            cm_rom_status_rows(rows, lroms, m, &c.need, &c.have, c.missing, sizeof(c.missing));
        } else {
            c.known = table_knows(c.name);
            cm_rom_status(c.name, lroms, m, &c.need, &c.have, c.missing, sizeof(c.missing));
        }
        for (int k = 0; k < m; k++) {
            if (!lroms[k].dir) {
                add_cand(rep, dir, lroms[k], false);
            }
        }
        snprintf(dir, sizeof(dir), "%s/%s/saves", cores, base);
        m = lst(list, dir, lroms, CM_SUB);
        for (int k = 0; k < m; k++) {
            c.saves += !lroms[k].dir;
        }
    }
    for (int i = 0; i < n; i++) {
        char path[CM_PATH];
        snprintf(path, sizeof(path), "%s/%s", cores, e[i].name);
        char stem[56];
        snprintf(stem, sizeof(stem), "%s", e[i].name);
        char *dot = strrchr(stem, '.');
        if (e[i].dir) {
            if (!strcasecmp(e[i].name, "roms")) {
                old_roms_dir(list, rep, path);           // beside the cores, shared by all of them: the old place
                continue;
            }
            if (!strcasecmp(e[i].name, "apps")) {
                continue;                                // #43: the applications every core reads (APP_SHARED_FOLDER, coreapp/src/appindex.h): not a core's folder, not an orphan
            }
            bool has_cor = false;
            for (int k = 0; k < n && !has_cor; k++) {
                has_cor = !e[k].dir && ends_with(e[k].name, ".cor") && strlen(e[k].name) == strlen(e[i].name) + 4 &&
                          !strncasecmp(e[k].name, e[i].name, strlen(e[i].name));
            }
            if (!has_cor && !folder_has_cor(list, path) && !cut_core(fs, path, strlen(path))) {
                orphan_folder(list, rep, path, 0, false);
            }
            continue;
        }
        if (ends_with(e[i].name, ".cor") || ends_with(e[i].name, ".cfw") || ends_with(e[i].name, ".ue2")) {   // a firmware file is a source for P (T292 D4): never offered for deletion
            continue;
        }
        bool belongs = false;
        if (dot && (!strcasecmp(dot, ".cfg") || !strcasecmp(dot, ".icon"))) {
            belongs = cut_core(fs, path, strlen(path) - strlen(dot));
            for (int k = 0; k < n && !belongs; k++) {
                belongs = !e[k].dir && (ends_with(e[k].name, ".cor") || ends_with(e[k].name, ".cfw") || ends_with(e[k].name, ".ue2")) && strlen(e[k].name) == strlen(e[i].name) - strlen(dot) + 4 &&
                          !strncasecmp(e[k].name, e[i].name, strlen(e[i].name) - strlen(dot));
            }
        } else if (ends_with(e[i].name, ".settings.bin") || ends_with(e[i].name, ".settings.tmp")) {
            const size_t own = strlen(e[i].name) - 13;   // T304 D4: the settings seesaw's file of a firmware file lies beside it, "<name>.<ext>.settings.bin" (cfgseesaw.h CS_FW_FILE)
            for (int k = 0; k < n && !belongs; k++) {
                belongs = !e[k].dir && (ends_with(e[k].name, ".cfw") || ends_with(e[k].name, ".ue2")) && strlen(e[k].name) == own && !strncasecmp(e[k].name, e[i].name, own);
            }
        }
        if (ends_with(e[i].name, ".cor.old") || ends_with(e[i].name, ".cor.part")) {     // T412: the version before of the core beside it; the two without a .cor are a cut update, which is repaired
            const size_t own = strlen(e[i].name) - (ends_with(e[i].name, ".old") ? 4 : 5);
            for (int k = 0; k < n && !belongs; k++) {
                belongs = k != i && !e[k].dir && !strncasecmp(e[k].name, e[i].name, own) && (!e[k].name[own] || !strcasecmp(e[k].name + own, ".old") || !strcasecmp(e[k].name + own, ".part"));
            }
        }
        if (!belongs) {
            add_orphan(rep, path, CMK_FILE, false, e[i].size, true, "belongs to no core");
        }
    }
}

static bool scan_all(CmFs &list, FoFs &fs, CmReport *rep)
{
    memset(rep, 0, sizeof(*rep));
    ncand = 0;
    g_step = g_steps = 0;
    g_stopped = false;
    g_cut = false;
    static CmEntry media[8];
    int nm = list.list("/", media, 8);
    for (int i = 0; i < nm; i++) {                      // the steps of the first phase: one per .cor
        if (!media[i].dir || !strcasecmp(media[i].name, "flash")) {
            continue;
        }
        char dirs[2][CM_PATH];
        const int nd = cm_cores_dirs(list, media[i].name, dirs);
        for (int d = 0; d < nd; d++) {
            const char *cores = dirs[d];
            int n = list.list(cores, le0, CM_DIR);
            for (int k = 0; k < n; k++) {
                char path[CM_PATH];
                snprintf(path, sizeof(path), "%s/%s", cores, le0[k].name);
                g_steps += !le0[k].dir && ends_with(le0[k].name, ".cor") && !list.core_known(path);   // T319: the .cor files that are read
            }
        }
    }
    for (int i = 0; i < nm; i++) {
        if (!media[i].dir || !strcasecmp(media[i].name, "flash")) {
            continue;
        }
        char dirs[2][CM_PATH];
        const int nd = cm_cores_dirs(list, media[i].name, dirs);
        for (int d = 0; d < nd; d++) {
            scan_medium(list, fs, rep, media[i].name, dirs[d]);
            if (g_stopped) {
                return false;
            }
        }
        char roms[CM_PATH];
        snprintf(roms, sizeof(roms), "/%s/roms", media[i].name);
        old_roms_dir(list, rep, roms);
    }
    // duplicates: only files of one size can be equal, so only those are looked at; a remembered sum is taken (the page only shows it: cm_delete compares the bytes)
    static bool need[CM_FILES];
    int to_hash = 0, hashed_n = 0;
    for (int i = 0; i < ncand; i++) {
        bool same_size = false;
        for (int k = 0; k < ncand && !same_size; k++) {
            same_size = k != i && cand[k].size == cand[i].size && cand[i].size > 0;
        }
        need[i] = false;
        if (same_size) {
            cand[i].hashed = rom_sums().peek(fs, cand[i].path, (uint32_t)cand[i].size, cand[i].mtime, true, cand[i].sha);
            need[i] = !cand[i].hashed;
            to_hash += need[i];
        }
    }
    for (int i = 0; i < ncand; i++) {
        if (need[i]) {
            if (list.progress("Comparing ROM files", ++hashed_n, to_hash, cand[i].name)) {
                return false;
            }
            cand[i].hashed = rom_sums().read(fs, cand[i].path, (uint32_t)cand[i].size, cand[i].mtime, cand[i].sha);
        }
    }
    static bool grouped[CM_FILES];
    memset(grouped, 0, sizeof(grouped));
    for (int i = 0; i < ncand; i++) {
        bool copy_in_core = false;                      // an old file whose content is in a core folder
        if (!cand[i].hashed) {
            if (cand[i].old) {
                add_orphan(rep, cand[i].path, CMK_OLD_ROMS, false, cand[i].size, false, "old place, no copy in a core folder");
            }
            continue;
        }
        if (!grouped[i]) {
            int members[CM_FILES], nmem = 0;
            for (int k = i; k < ncand; k++) {
                if (cand[k].hashed && cand[k].size == cand[i].size && !memcmp(cand[k].sha, cand[i].sha, 20)) {
                    members[nmem++] = k;
                    grouped[k] = true;
                }
            }
            if (nmem > 1 && rep->ndups < CM_DUPS) {
                CmDup &d = rep->dup[rep->ndups++];
                snprintf(d.name, sizeof(d.name), "%s", cand[i].name);
                d.size = cand[i].size;
                d.n = nmem;
                for (int k = 0; k < nmem && k < 3; k++) {
                    snprintf(d.where[k], sizeof(d.where[k]), "%s", cand[members[k]].path);
                }
            } else if (nmem > 1) {
                rep->truncated = true;
            }
        }
        if (cand[i].old) {
            const char *copy = 0;
            for (int k = 0; k < ncand && !copy_in_core; k++) {
                copy_in_core = !cand[k].old && cand[k].hashed && cand[k].size == cand[i].size && !memcmp(cand[k].sha, cand[i].sha, 20);
                copy = copy_in_core ? cand[k].path : 0;
            }
            CmOrphan *o = add_orphan(rep, cand[i].path, CMK_OLD_ROMS, false, cand[i].size, copy_in_core,
                                     copy_in_core ? "a copy is in a core folder" : "old place, no copy in a core folder");
            if (o && copy) {
                snprintf(o->copy, sizeof(o->copy), "%s", copy);
            }
        }
    }
    rep->incomplete = g_cut;
    for (int i = 0; i < rep->norph; i++) {
        if (rep->incomplete) {                           // a folder was not read to its end: what looks like it belongs to no core may belong to one
            rep->orph[i].deletable = false;
        }
        if (rep->orph[i].deletable) {
            rep->ndelete++;
            rep->delete_bytes += rep->orph[i].size;
        }
    }
    return true;
}

// T419 D7: the sums read are written once, also after a stopped scan
bool cm_scan(CmFs &list, FoFs &fs, CmReport *rep)
{
    const bool whole = scan_all(list, fs, rep);
    rom_sums().save(fs);
    return whole;
}

// T294 D5: the per-core part of scan_medium, for every medium, with the full names of what is missing.
bool cm_rom_list(CmFs &list, CmRomList *out)
{
    out->n = out->found = 0;
    static CmEntry media[8];
    int nm = list.list("/", media, 8);
    int steps = 0, step = 0, total = 0;
    for (int pass = 0; pass < 2; pass++) {                  // the first pass counts the steps (one per .cor that is read), the second reads
        out->found = total;                                 // review nit: a scan stopped with ESC still says how many cores there are
        for (int i = 0; i < nm; i++) {
            if (!media[i].dir || !strcasecmp(media[i].name, "flash")) {
                continue;
            }
            char dirs[2][CM_PATH];
            const int nd = cm_cores_dirs(list, media[i].name, dirs);
            for (int dd = 0; dd < nd; dd++) {
                const char *cores = dirs[dd];
                char pre[SETLOC_FOLDER_MAX];
                cm_cores_pre(media[i].name, cores, pre, sizeof(pre));
                int n = list.list(cores, le0, CM_DIR);
                for (int k = 0; k < n; k++) {
                    if (le0[k].dir || !ends_with(le0[k].name, ".cor")) {
                        continue;
                    }
                    char path[CM_PATH], base[56];
                    snprintf(path, sizeof(path), "%s/%s", cores, le0[k].name);
                    const bool known_here = list.core_known(path);        // T319: a core the table holds is no step
                    if (pass == 0) {
                        total++;
                        steps += !known_here;
                        continue;
                    }
                    if (out->n >= CM_CORES) {
                        continue;
                    }
                    if (!known_here && list.progress("Reading cores", ++step, steps, le0[k].name)) {
                        return false;
                    }
                    CmRomCore &c = out->core[out->n++];
                    memset(&c, 0, sizeof(c));
                    snprintf(c.medium, sizeof(c.medium), "%s", media[i].name);
                    snprintf(c.pre, sizeof(c.pre), "%s", pre);
                    snprintf(c.file, sizeof(c.file), "%s", le0[k].name);
                    snprintf(base, sizeof(base), "%s", le0[k].name);
                    base[strlen(base) - 4] = 0;
                    if (!list.core_name(path, c.name, sizeof(c.name))) {
                        c.name[0] = 0;
                    }
                    for (int j = 0; j < n; j++) {
                        c.folder = c.folder || (le0[j].dir && !strcasecmp(le0[j].name, base));
                    }
                    char dir[CM_PATH];
                    snprintf(dir, sizeof(dir), "%s/%s/roms", cores, base);
                    int m = c.folder ? list.list(dir, lroms, CM_SUB) : 0;
                    if (m < 0) {
                        m = 0;
                    }
                    CmRows &rows = g_rows;
                    int need, have;
                    if (list.core_roms(path, &rows)) {
                        c.known = true;
                        rom_status(rows.req, rows.n, 0, lroms, m, &need, &have, c.missing, sizeof(c.missing), true);
                    } else {
                        c.known = table_knows(c.name);
                        rom_status(cm_reqs, CM_NREQ, c.name, lroms, m, &need, &have, c.missing, sizeof(c.missing), true);
                    }
                    c.need = (uint8_t)need;
                    c.have = (uint8_t)have;
                }
            }
        }
    }
    return true;
}

// ---- delete --------------------------------------------------------------------------------------------------------------------------

// strcasestr is not in the board's C library (run 1030)
static const char *find_ci(const char *s, const char *sub)
{
    size_t n = strlen(sub);
    for (; *s; s++) {
        if (!strncasecmp(s, sub, n)) {
            return s;
        }
    }
    return NULL;
}

bool cm_may_delete(FoFs &fs, const char *path)
{
    if (ends_with(path, ".cor") || ends_with(path, ".cfw") || !strncasecmp(path, "/flash/", 7)) {   // the flash is Gideon's firmware's (D3)
        return false;
    }
    const char *c = find_ci(path, "/cores/");
    if (c) {
        const char *rest = c + 7;
        const char *slash = strchr(rest, '/');
        if (!strncasecmp(rest, "apps", 4) && (rest[4] == 0 || rest[4] == '/')) {         // #43: the shared applications folder is never removed from a report
            return false;
        }
        static const char *const beside[] = { ".cor.old", ".cor.part", ".cfg", ".icon" };
        for (int i = 0; i < 4; i++) {          // a file beside a .cor: not when that .cor is there now or comes back (T412 D4); the report may be older than the card's content
            const size_t pre = ends_with(path, beside[i]) ? strlen(path) - strlen(beside[i]) : 0;
            char cor[CM_PATH];
            FoStat st;
            if (pre && pre + 5 <= sizeof(cor)) {
                memcpy(cor, path, pre);
                strcpy(cor + pre, ".cor");
                if ((fs.stat(cor, &st) && !st.dir) || cut_core(fs, path, pre)) {
                    return false;
                }
            }
        }
        if (slash) {                                     // inside a folder of cores/: not when a .cor of that name is there
            char cor[CM_PATH];
            size_t pre = (size_t)(slash - path);
            if (pre + 5 >= sizeof(cor)) {
                return false;
            }
            memcpy(cor, path, pre);
            strcpy(cor + pre, ".cor");
            FoStat st;
            if (fs.stat(cor, &st) || cut_core(fs, path, pre)) {
                return false;
            }
            char own[CM_PATH];                           // the one-folder layout: <folder>/<folder>.cor
            size_t comp = (size_t)(slash - rest);
            if (pre + 1 + comp + 5 < sizeof(own)) {
                memcpy(own, path, pre);
                own[pre] = '/';
                memcpy(own + pre + 1, rest, comp);
                strcpy(own + pre + 1 + comp, ".cor");
                if (fs.stat(own, &st)) {
                    return false;
                }
            }
        }
        char cor[CM_PATH];                               // a folder directly in cores/ whose .cor is there is that core's own folder
        FoStat st;
        if (strlen(path) + 5 < sizeof(cor)) {
            snprintf(cor, sizeof(cor), "%s.cor", path);
            if (fs.stat(cor, &st) || cut_core(fs, path, strlen(path))) {
                return false;
            }
        }
        return true;
    }
    // the old medium roms folder: /<medium>/roms/...
    const char *s = path[0] == '/' ? path + 1 + setloc_volume_len(path + 1) : 0;
    return s && !strncasecmp(s, "/roms/", 6);
}

// n bytes, or less at the file's end; -1: it cannot be read
static int read_full(FoFs &fs, void *h, uint8_t *b, int n)
{
    int got = 0, r = 1;
    while (got < n && (r = fs.read(h, b + got, (uint32_t)(n - got))) > 0) {
        got += r;
    }
    return r < 0 ? -1 : got;
}

// T419 D4: both files byte by byte. False: not equal, or one cannot be read.
static bool same_bytes(FoFs &fs, const char *a, const char *b)
{
    static uint8_t x[2048], y[2048];
    void *f = fs.open_read(a);
    void *g = f ? fs.open_read(b) : 0;
    bool same = g != 0;
    for (int n = 1; same && n > 0;) {
        n = read_full(fs, f, x, (int)sizeof(x));
        same = n >= 0 && read_full(fs, g, y, (int)sizeof(y)) == n && !memcmp(x, y, (size_t)n);
    }
    if (f) {
        fs.close(f);
    }
    if (g) {
        fs.close(g);
    }
    return same;
}

void cm_delete(FoFs &fs, const CmReport &rep, CmDelete *out)
{
    memset(out, 0, sizeof(*out));
    for (int pass = 0; pass < 2; pass++) {               // files, then the folders (children come after their parent in the list: backwards)
        for (int j = 0; j < rep.norph; j++) {
            int i = pass ? rep.norph - 1 - j : j;
            const CmOrphan &o = rep.orph[i];
            if (!o.deletable || o.dir != (pass == 1)) {
                continue;
            }
            if (!cm_may_delete(fs, o.path)) {
                out->refused++;
                continue;
            }
            // T419 D4: an old ROM file goes only while the copy holds the same bytes, whatever the remembered sums say
            if (o.kind == CMK_OLD_ROMS && !(o.copy[0] && same_bytes(fs, o.path, o.copy))) {
                rom_sums().forget(o.path);
                rom_sums().forget(o.copy);
                out->refused++;
                continue;
            }
            if (fo_delete(fs, o.path) == FO_OK) {
                out->deleted++;
                out->bytes += o.size;
            } else {
                out->failed++;
            }
        }
    }
    rom_sums().save(fs);
}
