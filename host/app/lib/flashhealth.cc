// T327: the flash drive's health. See flashhealth.h.
#include "flashhealth.h"
#include "corecopy.h"
#include "fileops.h"
#include "flashfw.h"
#include "flashhealth_whys.h"
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

static uint32_t crc_update(uint32_t crc, const void *p, uint32_t n) { return fw_crc32_update(crc, p, n); }   // the table-driven CRC-32: a backup is read several times

// ---- the check ---------------------------------------------------------------------------------------------------------------------------------------
// the walk finds these wherever they are (fat_scan pins): the three slots, then the rewrite's marker
static const char *const slot_path[FH_SLOTS + 1] = { FH_PATH_BIT, FH_PATH_APP, FH_PATH_REC, FH_MARK_PREFIX "*" };
#define PIN_MARK FH_SLOTS

static char g_why[224];             // a composed reason (r->why points here)

static bool is_slot_path(const char *path)
{
    for (int q = 0; q < FH_SLOTS; q++) {
        if (!strcasecmp(path, slot_path[q])) {
            return true;
        }
    }
    return false;
}

// T53 8.1 D3: the bitstream slot follows the FPGA (flashhealth_board.cc: 935 clusters on a 100T). The board's definition replaces this one; a host test links this file alone and gets the 50T's.
__attribute__((weak)) uint32_t fh_board_bit_clusters(void) { return 536; }
// what the operations that take no configuration of their own (free lost clusters, compact, the restore's check) count the slots by
static FhConfig fh_default_config(void)
{
    FhConfig c = FH_DEFAULT_CONFIG;
    c.bit_clusters = fh_board_bit_clusters();
    return c;
}

bool fh_check(const FhIo &io, const FhConfig &cfg, const FhCoreApp *cores, int ncores, FhHealth *h)
{
    memset(h, 0, sizeof(*h));
    h->why = "";
    h->ent = (FatEnt *)calloc(FH_ENT_MAX, sizeof(FatEnt));
    if (!h->ent) {
        h->why = FHW_NO_MEMORY;
        return false;
    }
    fat_result_t r = fat_scan(io.rd, io.rctx, h->ent, FH_ENT_MAX, &h->scan, slot_path, FH_SLOTS + 1);
    if (r != FAT_OK) {
        h->why = fat_result_str(r);
        free(h->ent);
        h->ent = 0;
        return false;
    }
    const FatScan &s = h->scan;
    h->ok = true;
    h->csize = s.g.csize;
    h->total = s.g.nclust;
    h->used = s.used;
    h->free_sum = s.free_sum;
    h->largest_free = s.largest_free;
    h->free_runs = s.free_runs;
    h->free_second = s.free_second;
    h->lost = s.lost;
    h->lost_freeable = s.lost_freeable;
    h->lost_chains = s.lost_chains;
    h->bad = s.bad;
    h->crosslinked = s.crosslinked;
    h->chain_errors = s.chain_errors;
    h->torn_seen = s.torn;
    h->torn = s.lost ? s.torn : 0;                              // erased entries matter while chains are held by no file (the files that were there); a drive with none lost has nothing to free
    h->damaged = s.damaged + h->torn;
    h->incomplete = s.incomplete;
    h->cut = s.cut;
    h->rdonly = s.rdonly;
    h->walk_exact = !s.incomplete && !s.crosslinked && !s.chain_errors && !h->damaged;
    h->cut_rewrite = s.pin_found[PIN_MARK] && !s.pin[PIN_MARK].dir;
    const uint32_t want[FH_SLOTS] = { cfg.bit_clusters, cfg.app_clusters, cfg.rec_clusters };
    bool all_ascii = true;
    for (int i = 0; i < s.n; i++) {
        h->ent[i].dir ? h->dirs++ : h->files++;
        all_ascii = all_ascii && h->ent[i].ascii;
    }
    h->slots_ok = true;
    for (int k = 0; k < FH_SLOTS; k++) {
        FhSlotState &t = h->slot[k];
        t.path = slot_path[k];
        t.want = want[k];
        if (s.pin_found[k] && !s.pin[k].dir) {                 // found by name wherever the walk met it, past the list too
            const FatEnt &e = s.pin[k];
            t.exists = true;
            t.one_run = e.one_run;
            t.first = e.first;
            t.clusters = e.clusters;
            t.size = e.size;
            t.small = e.clusters < t.want;
            h->slot_clusters += e.clusters;
        }
        bool need_run = !t.exists || (k != FH_SLOT_REC && !t.one_run);
        if (need_run) {
            h->slots_ok = false;
            uint32_t n = t.exists ? t.clusters : t.want;
            if (n > h->need_run) {
                h->need_run = n;
            }
        }
    }
    h->core_copy = h->slot[FH_SLOT_BIT].exists || h->slot[FH_SLOT_APP].exists;       // T327 Q10: what fh_delete_core_copy removes
    h->needs_room = h->need_run > h->largest_free;
    h->other_clusters = s.used - s.lost - s.bad - h->slot_clusters;
    for (int i = 0; i < s.n; i++) {
        if (!h->ent[i].dir && !h->ent[i].one_run && !is_slot_path(h->ent[i].path)) {
            h->fragmented = true;
        }
    }
    if (h->largest_free < h->free_sum) {
        h->fragmented = true;
    }
    {
        bool seen_free = false;
        h->packed = true;
        for (uint32_t k = 0; k < s.g.nclust && h->packed; k++) {
            const uint8_t o = s.owner[k];
            if (o == FAT_OWN_LOST || o == FAT_OWN_BAD) {
                continue;
            }
            if (o == FAT_OWN_FREE) {
                seen_free = true;
            } else if (seen_free) {
                h->packed = false;                                  // a file's cluster behind a free one: a rewrite packs it down
            }
        }
    }
    h->compactable = true;
    h->not_compactable = "";
    if (s.overflow) {
        h->compactable = false;
        h->not_compactable = FHW_TOO_MANY_FILES_FOR_THE_CHECK;
    } else if (s.incomplete) {
        h->compactable = false;
        h->not_compactable = FHW_A_FOLDER_IS_NESTED_TOO_DEEP_;
    } else if (s.cut) {
        h->compactable = false;
        h->not_compactable = FHW_A_FILE_NAME_OR_PATH_IS_TOO_L;
    } else if (s.rdonly) {
        h->compactable = false;
        h->not_compactable = FHW_A_FILE_IS_READ_ONLY_IT_CANNO;
    } else if (!all_ascii) {
        h->compactable = false;
        h->not_compactable = FHW_A_FILE_NAME_HAS_A_CHARACTER_;
    } else if (h->damaged) {
        h->compactable = false;
        h->not_compactable = h->torn ? DIR_DAMAGED_TEXT : DAMAGED_TEXT;
    } else if (s.crosslinked || s.chain_errors) {
        h->compactable = false;
        h->not_compactable = FHW_THE_FILE_SYSTEM_HAS_ERRORS_B;
    }
    for (int i = 0; i < ncores; i++) {
        if (cores[i].clusters > h->over_max) {
            h->over_max = cores[i].clusters;
        }
        if (cores[i].clusters > cfg.app_clusters && h->over_n < FH_OVER_MAX) {
            h->over[h->over_n++] = cores[i];
        }
    }
    uint8_t *map = (uint8_t *)calloc(s.g.nclust, 1);
    if (map) {
        for (uint32_t k = 0; k < s.g.nclust; k++) {
            uint8_t o = s.owner[k];
            uint8_t c = FH_C_FILE;
            if (o == FAT_OWN_FREE) c = FH_C_FREE;
            else if (o == FAT_OWN_LOST) c = FH_C_LOST;
            else if (o == FAT_OWN_BAD) c = FH_C_BAD;
            else if (o >= FAT_OWN_PIN && o < FAT_OWN_PIN + FH_SLOTS) c = (uint8_t)(FH_C_BIT + (o - FAT_OWN_PIN));
            else if (o >= 4 && o < 4 + FH_ENT_MAX) c = h->ent[o - 4].dir ? FH_C_DIR : FH_C_FILE;
            map[k] = c;
        }
        h->map = map;
    }
    return true;
}

void fh_release(FhHealth *h)
{
    fat_scan_free(&h->scan);
    free(h->ent);
    free((void *)h->map);
    h->ent = 0;
    h->map = 0;
}

// The free space besides the largest run: never "free" (it holds no file that needs one run), always "N clusters in K pieces, the largest P".
static void rest_text(const FhHealth &h, char *out, int max)
{
    const uint32_t rest = h.free_sum - h.largest_free, pieces = h.free_runs ? h.free_runs - 1 : 0;
    if (!rest) {
        snprintf(out, (size_t)max, "no other pieces");
    } else {
        snprintf(out, (size_t)max, "the rest %u clusters in %u piece%s, the largest %u", (unsigned)rest, (unsigned)pieces, pieces == 1 ? "" : "s", (unsigned)h.free_second);
    }
}

void fh_summary(const FhHealth &h, char *out, int max)
{
    if (!h.ok) {
        snprintf(out, (size_t)max, "flash drive: cannot be read (%s)", h.why);
        return;
    }
    char rest[80];
    rest_text(h, rest, sizeof(rest));
    snprintf(out, (size_t)max, "flash drive: %u clusters of %u bytes, largest free run %u (%s), lost %u, slots %s (bit %s%u, app %s%u, recovery %s%u)",
             (unsigned)h.total, (unsigned)h.csize, (unsigned)h.largest_free, rest, (unsigned)h.lost, h.slots_ok ? "ok" : "NOT ok",
             h.slot[0].exists ? (h.slot[0].one_run ? "" : "split ") : "missing ", (unsigned)h.slot[0].clusters,
             h.slot[1].exists ? (h.slot[1].one_run ? "" : "split ") : "missing ", (unsigned)h.slot[1].clusters,
             h.slot[2].exists ? (h.slot[2].one_run ? "" : "split ") : "missing ", (unsigned)h.slot[2].clusters);
}

void fh_problem(const FhHealth &h, char *out, int max)
{
    out[0] = 0;
    int n = 0;
    if (!h.ok) {
        snprintf(out, (size_t)max, "The flash drive cannot be read: %s.", h.why);
        return;
    }
    char rest[80];
    rest_text(h, rest, sizeof(rest));
    if (h.cut_rewrite) {
        n += snprintf(out + n, (size_t)(max - n), "A rewrite of the flash drive was cut: its files are in its backup. ");
    }
    if (h.damaged && n < max) {
        if (h.torn) {
            n += snprintf(out + n, (size_t)(max - n), "A directory of the flash drive is damaged: %u entries were erased (files may be gone). ", (unsigned)h.torn);
        }
        if (h.damaged > h.torn && n < max) {
            n += snprintf(out + n, (size_t)(max - n), "The FAT of the flash drive is damaged: %u files end earlier than their size says. ", (unsigned)(h.damaged - h.torn));
        }
        if (n < max) {
            n += snprintf(out + n, (size_t)(max - n), "Nothing is freed or rewritten; format the drive (F8) or restore a backup. ");
        }
    } else if (!h.slots_ok && n < max) {
        n += snprintf(out + n, (size_t)(max - n), "A slot is missing or split; it needs a free run of %u clusters, the largest is %u (%s). ", (unsigned)h.need_run,
                      (unsigned)h.largest_free, rest);
    } else if (h.largest_free < h.free_sum && n < max) {
        n += snprintf(out + n, (size_t)(max - n), "The free space is split: the largest run is %u clusters, %s. ", (unsigned)h.largest_free, rest);
    }
    if (h.lost && !h.damaged && n < max) {
        n += snprintf(out + n, (size_t)(max - n), "%u clusters are held by no file. ", (unsigned)h.lost);
    }
    if (h.over_n && n < max) {
        n += snprintf(out + n, (size_t)(max - n), "%s needs %u clusters, the application slot is smaller: raise the value. ", h.over[0].name, (unsigned)h.over[0].clusters);
    }
}

// ---- the sinks -----------------------------------------------------------------------------------------------------------------------------------------
// the pending record: { magic "FHP2", token, serial, nclust, generation, crc of the first 20 bytes } in the last bytes of the region / in the file beside the backup
struct PendRec {
    uint32_t magic, token, serial, nclust, gen, crc;
};
#define PEND_MAGIC 0x32504846u
static void pend_make(PendRec *p, uint32_t token, uint32_t serial, uint32_t nclust, uint32_t gen)
{
    p->magic = PEND_MAGIC;
    p->token = token;
    p->serial = serial;
    p->nclust = nclust;
    p->gen = gen;
    p->crc = crc_update(0, p, 20);
}
static bool pend_ok(const PendRec &p) { return p.magic == PEND_MAGIC && p.crc == crc_update(0, &p, 20); }

bool FhRamSink::begin_write()
{
    len = 0;
    pos = 0;
    if (cap >= FH_RAM_TAIL) {
        memset(base + cap - FH_RAM_TAIL, 0, FH_RAM_TAIL);       // a new container is not pending
    }
    return true;
}
bool FhRamSink::append(const void *buf, uint32_t n)
{
    if (len + n > capacity()) {
        return false;
    }
    memcpy(base + len, buf, n);
    len += n;
    return true;
}
bool FhRamSink::end_write() { return true; }
bool FhRamSink::begin_read()
{
    pos = 0;
    if (!len) {
        len = capacity();                          // a new object over the region: the records say where the container ends
    }
    return cap >= 4 && !memcmp(base, "FHB2", 4);
}
int FhRamSink::read(void *buf, uint32_t n)
{
    uint64_t left = len - pos;
    uint32_t c = left < n ? (uint32_t)left : n;
    memcpy(buf, base + pos, c);
    pos += c;
    return (int)c;
}
bool FhRamSink::discard()
{
    if (cap >= FH_RAM_TAIL) {
        memset(base + cap - FH_RAM_TAIL, 0, FH_RAM_TAIL);       // not pending first
    }
    memset(base, 0, cap < 64 ? (size_t)cap : 64);   // the first record goes: no later object finds the container
    len = 0;
    return true;
}
bool FhRamSink::drop_pending()
{
    if (cap < FH_RAM_TAIL) {
        return false;
    }
    memset(base + cap - FH_RAM_TAIL, 0, FH_RAM_TAIL);
    return true;
}
bool FhRamSink::set_pending(uint32_t token, uint32_t serial, uint32_t nclust, uint32_t gen)
{
    PendRec p;
    pend_make(&p, token, serial, nclust, gen);
    if (cap < FH_RAM_TAIL) {
        return false;
    }
    memcpy(base + cap - FH_RAM_TAIL, &p, sizeof(p));
    return true;
}
bool FhRamSink::pending(uint32_t *token, uint32_t *serial, uint32_t *nclust, uint32_t *gen)
{
    PendRec p;
    if (cap < FH_RAM_TAIL) {
        return false;
    }
    memcpy(&p, base + cap - FH_RAM_TAIL, sizeof(p));
    if (!pend_ok(p)) {
        return false;
    }
    *token = p.token;
    *serial = p.serial;
    *nclust = p.nclust;
    *gen = p.gen;
    return true;
}

namespace {
struct FileSink : FhSink {
    FoFs *fs;
    char path[96], pnd[104], name[24];
    void *h;
    FileSink(FoFs *f, const char *p, const char *m) : fs(f), h(0)
    {
        snprintf(path, sizeof(path), "%s", p);
        snprintf(pnd, sizeof(pnd), "%s.pnd", p);                // the pending record: a file of its own beside the container
        snprintf(name, sizeof(name), "%s", m);
    }
    const char *where() { return name; }
    uint64_t capacity()
    {
        uint64_t b = 0;
        return fs->free_bytes(path, &b) ? b : 0;
    }
    // the pending record goes: the file is removed, else emptied (an empty record is none). false: neither worked, or the medium is not there to tell (a record that cannot be seen is not
    // known to be gone: T327 fix check, B3, case 2)
    bool clear_pending()
    {
        FoStat st;
        if (!fs->stat(pnd, &st)) {
            char dir[104];
            snprintf(dir, sizeof(dir), "%s", pnd);
            char *sl = strrchr(dir, '/');
            if (sl && sl != dir) {
                *sl = 0;
            }
            return fs->stat(dir, &st) && st.dir;                // the folder is there, the record is not: gone; the folder is not there: the medium is
        }
        if (fs->remove(pnd)) {
            return true;
        }
        void *t = fs->open_write(pnd);
        return t && fs->close(t) && fs->stat(pnd, &st) && st.size == 0;
    }
    bool drop_pending() { return clear_pending(); }
    bool begin_write() { clear_pending(); h = fs->open_write(path); return h != 0; }
    bool append(const void *buf, uint32_t n) { return h && fs->write(h, buf, n); }
    bool end_write() { bool ok = h && fs->close(h); h = 0; return ok; }
    bool begin_read() { h = fs->open_read(path); return h != 0; }
    int read(void *buf, uint32_t n) { return h ? fs->read(h, buf, n) : -1; }
    void end_read() { if (h) fs->close(h); h = 0; }
    bool discard()
    {
        const bool pc = clear_pending();                         // first: a container that is not pending is never written back without its marker
        FoStat st;
        if (!fs->stat(path, &st) || fs->remove(path)) {
            return pc;
        }
        void *t = fs->open_write(path);                 // it cannot be removed: emptied, it is no container any more
        return pc && t && fs->close(t) && fs->stat(path, &st) && st.size == 0;
    }
    bool set_pending(uint32_t token, uint32_t serial, uint32_t nclust, uint32_t gen)
    {
        PendRec p;
        pend_make(&p, token, serial, nclust, gen);
        void *t = fs->open_write(pnd);
        bool ok = t && fs->write(t, &p, sizeof(p));
        if (t) {
            ok = fs->close(t) && ok;
        }
        return ok;
    }
    bool pending(uint32_t *token, uint32_t *serial, uint32_t *nclust, uint32_t *gen)
    {
        void *t = fs->open_read(pnd);
        if (!t) {
            return false;
        }
        PendRec p;
        const int n = fs->read(t, &p, sizeof(p));
        fs->close(t);
        if (n != (int)sizeof(p) || !pend_ok(p)) {
            return false;
        }
        *token = p.token;
        *serial = p.serial;
        *nclust = p.nclust;
        *gen = p.gen;
        return true;
    }
};
}

FhSink *fh_file_sink(FoFs *fs, const char *path, const char *medium_name) { return new FileSink(fs, path, medium_name); }

// ---- the container ---------------------------------------------------------------------------------------------------------------------------------
// record: { magic, type, plen, size, date and time, attributes, hcrc } (28 bytes, hcrc over the first 24), the path padded to 4, then the payload. The first record is RT_VOL (size = the volume's
// clusters, payload its serial number); RT_DIR has none; RT_FILE `size` bytes and the CRC-32 of them; RT_END (size = the records between RT_VOL and it) carries the token:
// the CRC-32 of every byte before it. The drive's marker names the token, so only this drive's cut rewrite is written back from it.
#define REC_MAGIC 0x32424846u        // "FHB2" (FHB1 had no date, time and attributes)
enum { RT_DIR = 1, RT_FILE = 2, RT_END = 3, RT_VOL = 4 };
struct RecHdr {
    uint32_t magic, type, plen, size;
    uint32_t aux;                    // date << 16 | time of a file or folder
    uint32_t attr;
    uint32_t hcrc;
};
#define HDR_CRC_LEN ((uint32_t)offsetof(RecHdr, hcrc))

namespace {
struct Wr {                          // the writing side: every byte goes into the token
    FhSink *k;
    uint32_t crc;
    bool put(const void *b, uint32_t n) { crc = crc_update(crc, b, n); return k->append(b, n); }
};
struct Rd {                          // the reading side: the same token
    FhSink *k;
    uint32_t crc;
    bool all(void *buf, uint32_t n)
    {
        uint8_t *p = (uint8_t *)buf;
        uint32_t left = n;
        while (left) {
            int g = k->read(p, left);
            if (g <= 0) {
                return false;
            }
            p += g;
            left -= (uint32_t)g;
        }
        crc = crc_update(crc, buf, n);
        return true;
    }
};
struct VolInfo {
    uint32_t serial, nclust, records, token;
};
}

static bool put_hdr(Wr &w, uint32_t type, const char *path, uint32_t size, const FatEnt *meta = 0)
{
    RecHdr h;
    uint32_t plen = path ? (uint32_t)strlen(path) : 0;
    h.magic = REC_MAGIC;
    h.type = type;
    h.plen = plen;
    h.size = size;
    h.aux = meta ? ((uint32_t)meta->fdate << 16) | meta->ftime : 0;
    h.attr = meta ? meta->attr : 0;
    h.hcrc = crc_update(0, &h, HDR_CRC_LEN);
    if (!w.put(&h, sizeof(h))) {
        return false;
    }
    if (plen) {
        uint8_t pad[4] = { 0, 0, 0, 0 };
        return w.put(path, plen) && w.put(pad, (4 - plen % 4) % 4);
    }
    return true;
}

static bool get_hdr(Rd &r, RecHdr *h, char *path, uint32_t pmax)
{
    if (!r.all(h, sizeof(*h)) || h->magic != REC_MAGIC || h->hcrc != crc_update(0, h, HDR_CRC_LEN) || h->plen >= pmax) {
        return false;
    }
    uint32_t pad = (4 - h->plen % 4) % 4;
    if (h->plen && !r.all(path, h->plen)) {
        return false;
    }
    path[h->plen] = 0;
    uint8_t skip[4];
    return !pad || r.all(skip, pad);
}

// Reads one file record's data through `fn` (may be null: only the CRC), checks the trailer.
typedef bool (*data_fn)(void *ctx, const uint8_t *buf, uint32_t n);
static bool get_data(Rd &r, uint32_t size, uint8_t *buf, uint32_t bmax, data_fn fn, void *ctx)
{
    uint32_t crc = 0;
    for (uint32_t done = 0; done < size;) {
        uint32_t n = size - done < bmax ? size - done : bmax;
        if (!r.all(buf, n)) {
            return false;
        }
        crc = crc_update(crc, buf, n);
        if (fn && !fn(ctx, buf, n)) {
            return false;
        }
        done += n;
    }
    uint32_t want;
    return r.all(&want, 4) && want == crc;
}

#define IOBUF 8192u

// The first record: the volume the container was made from.
static bool get_vol(Rd &r, VolInfo *v)
{
    RecHdr h;
    char path[8];
    return get_hdr(r, &h, path, sizeof(path)) && h.type == RT_VOL && (v->nclust = h.size, r.all(&v->serial, 4));
}

// A container that is whole: its volume record, every header and every file's CRC right, closed by its end record whose count and token are right. The sink is read from
// its start (begin_read is the caller's).
static bool verify_container(FhSink &k, VolInfo *v)
{
    memset(v, 0, sizeof(*v));
    uint8_t *buf = (uint8_t *)malloc(IOBUF);
    if (!buf) {
        return false;
    }
    Rd r = { &k, 0 };
    char path[FAT_PATH_MAX + 8];
    RecHdr h;
    uint32_t n = 0;
    bool ok = false;
    if (get_vol(r, v)) {
        for (;;) {
            uint32_t before = r.crc;
            if (!get_hdr(r, &h, path, sizeof(path))) {
                break;
            }
            if (h.type == RT_END) {
                uint32_t token;
                ok = h.size == n && r.all(&token, 4) && token == before;
                v->token = before;
                break;
            }
            if ((h.type != RT_FILE && h.type != RT_DIR) || (h.type == RT_FILE && !get_data(r, h.size, buf, IOBUF, 0, 0))) {
                break;
            }
            n++;
        }
    }
    free(buf);
    v->records = n;
    return ok;
}

static bool read_container(FhSink &sink, VolInfo *v)
{
    if (!sink.begin_read()) {
        return false;
    }
    bool ok = verify_container(sink, v);
    sink.end_read();
    return ok;
}

bool fh_backup_pending(FhSink &sink)
{
    VolInfo v;
    return read_container(sink, &v);
}

// ---- the marker of a rewrite on the drive ----------------------------------------------------------------------------------------------------------
// An empty file: it takes no cluster, so the write-back packs the files as if it were not there; what it says is in its name.
struct Mark {
    uint32_t token, serial, keeps;
    char path[FAT_PATH_MAX];
};

static bool is_mark(const char *path)
{
    return !strncasecmp(path, FH_MARK_PREFIX, sizeof(FH_MARK_PREFIX) - 1) || !strncasecmp(path, FH_DONE_PREFIX, sizeof(FH_DONE_PREFIX) - 1) ||
           !strncasecmp(path, FH_TORN_PREFIX, sizeof(FH_TORN_PREFIX) - 1);   // the rewrite's marker, the done marker and the settled count: no files of the person's
}
// T239.4.2 D11: the TLS sessions hold keys and stay on the flash drive: the backup on SD or USB never carries them (a compaction drops them; the next
// connection makes a full handshake)
static bool is_secret(const char *path) { return !strcasecmp(path, FH_PATH_SECRET); }

static bool mark_read(const FhIo &io, Mark *m)
{
    FatScan s;
    const char *pin[1] = { FH_MARK_PREFIX "*" };
    if (fat_scan(io.rd, io.rctx, 0, 0, &s, pin, 1) != FAT_OK) {
        return false;
    }
    const bool found = s.pin_found[0] && !s.pin[0].dir;
    if (found) {
        snprintf(m->path, sizeof(m->path), "%s", s.pin[0].path);
    }
    fat_scan_free(&s);
    unsigned t = 0, v = 0, k = 9;
    char end[8] = "";
    return found && sscanf(m->path + sizeof(FH_MARK_PREFIX) - 1, "%8x-%8x-%1u%4s", &t, &v, &k, end) == 4 && !strcmp(end, ".mrk") && k <= 1 &&
           (m->token = t, m->serial = v, m->keeps = k, true);
}

static bool mark_write(const FhIo &io, uint32_t token, uint32_t serial, bool keeps)
{
    char path[48];
    snprintf(path, sizeof(path), FH_MARK_PREFIX "%08x-%08x-%u.mrk", (unsigned)token, (unsigned)serial, keeps ? 1u : 0u);
    bool no_run = false;
    void *h = io.fs->create(path, 0, &no_run);
    return h && io.fs->close(h);
}

// Removes the marker (and a half-written one): every file whose name starts with the prefix.
static void mark_remove(const FhIo &io)
{
    for (int i = 0; i < 4; i++) {
        FatScan s;
        const char *pin[1] = { FH_MARK_PREFIX "*" };
        if (fat_scan(io.rd, io.rctx, 0, 0, &s, pin, 1) != FAT_OK) {
            return;
        }
        char p[FAT_PATH_MAX];
        const bool found = s.pin_found[0] && !s.pin[0].dir;
        snprintf(p, sizeof(p), "%s", found ? s.pin[0].path : "");
        fat_scan_free(&s);
        if (!found || !io.fs->remove(p)) {
            return;
        }
    }
}

// The done marker (T327 fix check, B3): "/fhdone-<generation>.mrk", an empty file in the root, written by a rewrite that finished. The generation of a rewrite is the done marker's plus one, and its
// pending record carries it: a pending record whose generation the done marker has reached is of a rewrite that finished and is never written back, whatever the drive holds now. This is what
// the backup place cannot say when it is out of reach at the end (a card pulled: its record stays) and what a later change of the drive (a file that changed size) cannot undo.
// done_read: the highest generation of every "/fhdone-*" entry of the root (0: none; a generation is never 0). More than one is there while done_write is between its two steps, or when
// the drive refused to delete an older one: the highest says where the drive is, never the first the walk meets.
static bool done_find(const FhIo &io, char *path, int max, uint32_t *gen)
{
    FatScan s;
    const char *pin[1] = { FH_DONE_PREFIX "+" };
    if (fat_scan(io.rd, io.rctx, 0, 0, &s, pin, 1) != FAT_OK) {
        return false;
    }
    const bool found = s.pin_found[0] && !s.pin[0].dir;
    snprintf(path, (size_t)max, "%s", found ? s.pin[0].path : "");
    fat_scan_free(&s);
    unsigned g = 0;
    char end[8] = "";
    if (!found || sscanf(path + sizeof(FH_DONE_PREFIX) - 1, "%8x%4s", &g, end) != 2 || strcmp(end, ".mrk")) {
        *gen = 0;
        return found;                                           // a file of that prefix that is no done marker: found, generation 0
    }
    *gen = g;
    return true;
}
static uint32_t done_read(const FhIo &io)
{
    char p[FAT_PATH_MAX];
    uint32_t g = 0;
    return done_find(io, p, sizeof(p), &g) ? g : 0;
}

// Replaces the done marker by one of `gen`: the new one is made FIRST, the older ones go after it (by name: every generation below, up to 8 back; the marker is empty, so a name that is not there
// costs a lookup). A cut between the two steps leaves both, and the highest counts; the other order left a window with none, in which a pending record of an older rewrite on a card looked due.
// false: the new one could not be made (what is there stays). An older one the drive refuses to delete stays too, harmless.
static void done_prune(const FhIo &io, uint32_t gen)
{
    for (uint32_t g = gen - 1; g >= 1 && g + 8 > gen; g--) {
        char old[32];
        snprintf(old, sizeof(old), FH_DONE_PREFIX "%08x.mrk", (unsigned)g);
        io.fs->remove(old);
    }
}
static bool done_create(const FhIo &io, const char *path)
{
    bool no_run = false;
    void *h = io.fs->create(path, 0, &no_run);
    return h && io.fs->close(h);
}
static bool done_write(const FhIo &io, uint32_t gen)
{
    char path[32];
    snprintf(path, sizeof(path), FH_DONE_PREFIX "%08x.mrk", (unsigned)gen);
    if (done_read(io) >= gen) {                                 // already there (a cut between the two steps was finished by a restore): only the older ones are left
        done_prune(io, gen);
        return true;
    }
    if (!done_create(io, path)) {
        return false;
    }
    done_prune(io, gen);
    return true;
}

// Does the drive hold every file of the container with the size the container says? (The data is not compared: the question is whether a rewrite that lost its marker got as far
// as writing every file, or was cut before it.) The sink is read from its start.
static bool drive_has_all(const FhIo &io, FhSink &sink)
{
    FhHealth h;
    FhConfig cfg = fh_default_config();
    if (!fh_check(io, cfg, 0, 0, &h)) {
        fh_release(&h);
        return false;
    }
    uint8_t *buf = (uint8_t *)malloc(IOBUF);
    bool all = buf != 0 && sink.begin_read();
    if (all) {
        Rd r = { &sink, 0 };
        char path[FAT_PATH_MAX + 8];
        RecHdr hd;
        VolInfo vi;
        all = get_vol(r, &vi);
        while (all && get_hdr(r, &hd, path, sizeof(path)) && hd.type != RT_END) {
            if (hd.type == RT_FILE) {
                bool there = false;
                for (int i = 0; i < h.scan.n && !there; i++) {
                    there = !h.ent[i].dir && h.ent[i].size == hd.size && !strcasecmp(h.ent[i].path, path);
                }
                all = there && get_data(r, hd.size, buf, IOBUF, 0, 0);
            } else if (hd.type != RT_DIR) {
                all = false;
            }
        }
        sink.end_read();
    }
    free(buf);
    fh_release(&h);
    return all;
}

bool fh_restore_due(const FhIo &io, FhSink &sink)
{
    FatGeo g;
    Mark m;
    VolInfo v;
    // the marker first (a walk of the drive), the container (read whole, maybe from a card) only when there is one
    if (fat_geometry(io.rd, io.rctx, &g) != FAT_OK || !read_container(sink, &v)) {
        return false;
    }
    if (v.serial != g.serial || v.nclust != g.nclust) {
        return false;
    }
    if (mark_read(io, &m)) {
        return m.serial == g.serial && m.token == v.token;
    }
    // no marker: a cut inside the root directory's sector took it (finding 3). The container's own pending record says the files are only in it; it counts while the drive lacks one
    // of its files - a rewrite that was whole but could not clear its backup place leaves a pending record behind, and must not write old files over new ones at every start
    uint32_t pt, ps, pn, pg;
    if (!sink.pending(&pt, &ps, &pn, &pg) || pt != v.token || ps != g.serial || pn != g.nclust) {
        return false;
    }
    if (pg <= done_read(io)) {                                  // a rewrite of this generation, or a later one, finished on this drive: the record is stale (B3)
        return false;
    }
    return !drive_has_all(io, sink);
}

static void finish_rewrite(const FhIo &io, FhSink &sink, FhResult *r);

// Retires the pending record of a rewrite that was whole: this volume's record, newer than the drive's done marker, no marker on the drive and every file of the backup on it (a cut whose torn root
// sector took only the marker entry). Not due, but nothing else would ever clear it: after the person changed a file's size drive_has_all would turn false and the old backup would be written
// over the newer files. It is finished the way a whole rewrite ends (finish_rewrite): done marker first, then the record. true: it was retired.
bool fh_retire_stale(const FhIo &io, FhSink &sink)
{
    FatGeo g;
    Mark m;
    VolInfo v;
    uint32_t pt, ps, pn, pg;
    // the pending record first (a few bytes): the container is read only for a record of this volume newer than the done marker, so a start with nothing pending reads no container
    if (fat_geometry(io.rd, io.rctx, &g) != FAT_OK || mark_read(io, &m)) {
        return false;
    }
    if (!sink.pending(&pt, &ps, &pn, &pg) || ps != g.serial || pn != g.nclust || pg <= done_read(io)) {
        return false;
    }
    if (!read_container(sink, &v) || v.serial != g.serial || v.nclust != g.nclust || pt != v.token || !drive_has_all(io, sink)) {
        return false;
    }
    FhResult r;
    memset(&r, 0, sizeof(r));
    finish_rewrite(io, sink, &r);
    return true;
}

// The settled count of erased directory entries (FH_TORN_PREFIX): the boot check waits for a late medium on a drive with erased entries and no marker (B6), once per count - the erased entries
// stay after a restore and would hold every later start for the wait. A tear that adds entries is a new count and is waited for again.
static uint32_t torn_read(const FhIo &io)
{
    FatScan s;
    const char *pin[1] = { FH_TORN_PREFIX "+" };
    if (fat_scan(io.rd, io.rctx, 0, 0, &s, pin, 1) != FAT_OK) {
        return 0;
    }
    unsigned n = 0;
    char end[8] = "";
    const bool ok = s.pin_found[0] && !s.pin[0].dir && sscanf(s.pin[0].path + sizeof(FH_TORN_PREFIX) - 1, "%8x%4s", &n, end) == 2 && !strcmp(end, ".mrk");
    fat_scan_free(&s);
    return ok ? n : 0;
}
bool fh_torn_settled(const FhIo &io, uint32_t torn) { return torn && torn_read(io) == torn; }
void fh_torn_settle(const FhIo &io, uint32_t torn)
{
    const uint32_t old = torn_read(io);
    char path[32];
    snprintf(path, sizeof(path), FH_TORN_PREFIX "%08x.mrk", (unsigned)torn);
    if (!torn || old == torn) {
        return;
    }
    bool no_run = false;
    void *h = io.fs->create(path, 0, &no_run);
    if (h && io.fs->close(h) && old) {
        snprintf(path, sizeof(path), FH_TORN_PREFIX "%08x.mrk", (unsigned)old);
        io.fs->remove(path);
    }
}

// A pending record of this volume that the drive's done marker has reached (its generation <= the marker's) belongs to a rewrite that finished: it can never be due, and it goes with its
// backup now, not when the marker happens to vanish. Not while the rewrite's marker is on the drive (the marker alone says a backup is wanted). true: it went.
bool fh_drop_stale(const FhIo &io, FhSink &sink)
{
    FatGeo g;
    Mark m;
    uint32_t pt, ps, pn, pg;
    if (!sink.pending(&pt, &ps, &pn, &pg) || fat_geometry(io.rd, io.rctx, &g) != FAT_OK || ps != g.serial || pn != g.nclust || mark_read(io, &m) || pg > done_read(io)) {
        return false;
    }
    const bool pc = sink.drop_pending();                        // the record first: a cut between the two leaves a container nobody asks for, never a record over nothing
    return sink.discard() && pc;
}

// the backup place carries a pending record (the container is read only then: a place without one is not a cut rewrite's, unless the marker says so)
static bool backup_pending_flag(FhSink &sink)
{
    uint32_t a, b, c, d;
    return sink.pending(&a, &b, &c, &d);
}
static bool backup_pending(const FhIo &io, FhSink &sink) { return backup_pending_flag(sink) && fh_restore_due(io, sink); }

bool fh_cut_in_ram(const FhIo &io)
{
    Mark m;
    return mark_read(io, &m) && !m.keeps;
}

void fh_forget_cut(const FhIo &io) { mark_remove(io); }

// The marker is there and whole: a rewrite was cut after its backup was complete. A marker that is not whole was cut while it was written, before the drive was touched:
// it goes.
static bool cut_pending(const FhIo &io, const FhHealth &h)
{
    Mark m;
    if (!h.ok || !h.cut_rewrite) {
        return false;
    }
    if (mark_read(io, &m)) {
        return true;
    }
    fh_forget_cut(io);
    return false;
}

// ---- the operations ----------------------------------------------------------------------------------------------------------------------------------
static bool fs_copy_out(const FhIo &io, const char *path, uint32_t size, Wr &w, uint8_t *buf)
{
    void *h = io.fs->open_read(path);
    if (!h && size) {
        return false;
    }
    uint32_t crc = 0;
    bool ok = true;
    for (uint32_t done = 0; ok && done < size;) {
        uint32_t n = size - done < IOBUF ? size - done : IOBUF;
        int g = io.fs->read(h, buf, n);
        if (g != (int)n) {
            ok = false;
            break;
        }
        crc = crc_update(crc, buf, n);
        ok = w.put(buf, n);
        done += n;
    }
    if (h) {
        io.fs->close(h);
    }
    return ok && w.put(&crc, 4);
}

static void rparam(FhResult *r)
{
    memset(r, 0, sizeof(*r));
    r->why = "";
}

static int prog_call(fh_progress_t p, void *c, int pct, const char *w) { return p ? p(c, pct, w) : 0; }

static bool writer_free(const FhIo &io, const char **why)
{
    const char *w = io.fs->writer();
    if (w) {
        snprintf(g_why, sizeof(g_why), FHW_WRITER_FMT, w);
        *why = g_why;
        return false;
    }
    return true;
}

// The records go out in the order they are written back: the volume, folders, then the slots (bitstream, application, recovery copy), then every other file. The marker of a
// rewrite is not a file of the drive's. *records: how many between the volume record and the end; *token: the end record's.
static bool backup_all(const FhIo &io, const FhHealth &h, FhSink &k, fh_progress_t prog, void *pctx, uint32_t *records, uint32_t *token, const char **why)
{
    uint8_t *buf = (uint8_t *)malloc(IOBUF);
    if (!buf) {
        *why = FHW_NO_MEMORY;
        return false;
    }
    const FatScan &s = h.scan;
    Wr w = { &k, 0 };
    bool ok = k.begin_write() && put_hdr(w, RT_VOL, 0, s.g.nclust) && w.put(&s.g.serial, 4);
    uint32_t n = 0;
    for (int i = 0; ok && i < s.n; i++) {
        if (h.ent[i].dir) {
            ok = put_hdr(w, RT_DIR, h.ent[i].path, 0, &h.ent[i]);
            n++;
        }
    }
    int order[FH_ENT_MAX], m = 0;
    for (int q = 0; q < FH_SLOTS; q++) {
        for (int i = 0; i < s.n; i++) {
            if (!h.ent[i].dir && !strcasecmp(h.ent[i].path, slot_path[q])) {
                order[m++] = i;
            }
        }
    }
    for (int i = 0; i < s.n; i++) {
        if (!h.ent[i].dir && !is_slot_path(h.ent[i].path) && !is_mark(h.ent[i].path) && !is_secret(h.ent[i].path)) {
            order[m++] = i;
        }
    }
    for (int j = 0; ok && j < m; j++) {
        const FatEnt &e = h.ent[order[j]];
        ok = put_hdr(w, RT_FILE, e.path, e.size, &e) && fs_copy_out(io, e.path, e.size, w, buf);
        n++;
        if (ok && prog_call(prog, pctx, 40 * (j + 1) / (m + 1), "Backing up the flash drive")) {
            *why = FHW_STOPPED;
            ok = false;
        }
    }
    *token = w.crc;
    ok = ok && put_hdr(w, RT_END, 0, n) && w.put(token, 4);
    ok = k.end_write() && ok;
    free(buf);
    *records = n;
    if (!ok && !*why[0]) {
        *why = FHW_THE_BACKUP_COULD_NOT_BE_WRIT;
    }
    return ok;
}

struct WriteCtx {
    FhFs *fs;
    void *h;
};
static bool write_cb(void *ctx, const uint8_t *buf, uint32_t n)
{
    WriteCtx *w = (WriteCtx *)ctx;
    return w->fs->write(w->h, buf, n);
}

// Empties the drive: every file, then every folder deepest first; the marker of the rewrite stays. Every entry is checked before the first delete: a name the walk cut, a
// read-only entry or a drive with more entries than the list stops it with nothing deleted. The volume's lost clusters stay (the caller freed them first when it could).
static bool wipe(const FhIo &io, const FhHealth &h)
{
    const FatScan &s = h.scan;
    if (s.overflow || s.incomplete) {
        return false;
    }
    for (int i = 0; i < s.n; i++) {
        if (h.ent[i].cut || h.ent[i].rdonly) {
            return false;
        }
    }
    bool ok = true;
    for (int i = 0; i < s.n; i++) {
        if (!h.ent[i].dir && !is_mark(h.ent[i].path)) {
            ok = io.fs->remove(h.ent[i].path) && ok;
        }
    }
    for (int i = s.n - 1; i >= 0; i--) {
        if (h.ent[i].dir) {
            ok = io.fs->remove(h.ent[i].path) && ok;
        }
    }
    return ok;
}

// Writes every record of the container back (the sink is read from its start; begin_read is the caller's). Only a container that ends in its end record, with as many records
// as it was made with, is a success: a backup that ends early (a medium pulled, a read error) is a failure, never "compacted".
static bool apply_container(const FhIo &io, FhSink &k, uint32_t records, fh_progress_t prog, void *pctx, uint32_t *files, const char **why)
{
    uint8_t *buf = (uint8_t *)malloc(IOBUF);
    if (!buf) {
        *why = FHW_NO_MEMORY;
        return false;
    }
    Rd r = { &k, 0 };
    char path[FAT_PATH_MAX + 8];
    RecHdr h;
    VolInfo v;
    bool ok = get_vol(r, &v), ended = false;
    uint32_t n = 0;
    // the folders' dates are set last: a file written into a folder changes it
    struct DirMeta { char path[FAT_PATH_MAX]; FhMeta m; };
    DirMeta *dirs = (DirMeta *)calloc(FH_ENT_MAX, sizeof(DirMeta));
    int ndirs = 0;
    io.fs->bottom();
    while (ok && get_hdr(r, &h, path, sizeof(path))) {
        if (h.type == RT_END) {
            ended = h.size == n && n == records;
            break;
        }
        if (h.type == RT_DIR) {
            ok = io.fs->mkdir(path);
            if (!ok) *why = FHW_A_FOLDER_CANNOT_BE_MADE_AGAI;
            if (ok && dirs && ndirs < FH_ENT_MAX) {
                snprintf(dirs[ndirs].path, sizeof(dirs[ndirs].path), "%s", path);
                dirs[ndirs].m = FhMeta{ (uint16_t)(h.aux >> 16), (uint16_t)h.aux, (uint8_t)h.attr };
                ndirs++;
            }
        } else if (h.type == RT_FILE) {
            bool no_run = false;
            void *f = io.fs->create(path, h.size, &no_run);
            if (!f) {
                *why = no_run ? FHW_NO_FREE_RUN_FOR_A_FILE_WHILE : FHW_A_FILE_CANNOT_BE_MADE_AGAIN;
                ok = false;
                break;
            }
            WriteCtx w = { io.fs, f };
            bool got = get_data(r, h.size, buf, IOBUF, write_cb, &w);
            ok = io.fs->close(f) && got;
            if (!ok) *why = FHW_A_FILE_CANNOT_BE_WRITTEN_BAC;
            if (ok && !strcmp(path, FH_PATH_BIT)) {
                // T358: the bitstream slot came back with its record (the tail of its last sector) before the application slot did: the record goes, the next start copies
                const char *dw = "";
                if (!cc_drop(io, &dw)) {
                    *why = dw;
                    ok = false;
                }
            }
            if (ok) {
                io.fs->set_meta(path, FhMeta{ (uint16_t)(h.aux >> 16), (uint16_t)h.aux, (uint8_t)h.attr });   // best effort: the bytes are the data, the date is a nicety
            }
            if (files) (*files)++;
        } else {
            ok = false;
        }
        n++;
        if (ok && prog_call(prog, pctx, 40 + 60 * (int)n / (int)(records + 1), FH_PHASE_WRITE)) {
            // a stop request is not honoured while the drive is written back: the backup is the only copy
        }
    }
    free(buf);
    for (int i = 0; ok && i < ndirs; i++) {
        io.fs->set_meta(dirs[i].path, dirs[i].m);
    }
    free(dirs);
    if (ok && !ended) {
        *why = FHW_THE_BACKUP_ENDS_BEFORE_ITS_L;
        ok = false;
    }
    return ok;
}

static bool scan_ok_for_write(const FhHealth &h, const char **why)
{
    if (!h.ok) {
        *why = h.why;
        return false;
    }
    if (!h.compactable) {
        *why = h.not_compactable;
        return false;
    }
    return true;
}

// Frees every lost chain the check found freeable (a chain that touches no file). false: one could not be freed.
static bool free_heads(const FhIo &io, const FhHealth &h)
{
    bool ok = true;
    for (uint32_t i = 0; i < h.scan.nlost_head; i++) {
        ok = io.fs->free_chain(h.scan.lost_head[i]) && ok;
    }
    return ok;
}

// The end of a whole rewrite: the marker goes first, then the backup; a backup that cannot be removed is said (the marker is gone, so it is never written back). A marker that stays
// (the drive refused the delete) is said too (review 2, finding 7): its backup is discarded all the same - the drive is whole, and a backup kept for a whole drive would write old files over
// the person's new ones at every start.
static void finish_rewrite(const FhIo &io, FhSink &sink, FhResult *r)
{
    // 1 the done marker: the drive says this rewrite is over, wherever its backup place is by now. 2 the pending record goes BEFORE the marker (a cut between them leaves the marker with
    // its backup: the next start writes the same files again; the other order left a pending record over a drive that moved on). 3 the marker. 4 the backup.
    uint32_t pt, ps, pn, pg = 0;
    bool done = true;
    if (sink.pending(&pt, &ps, &pn, &pg) && pg) {
        done = done_write(io, pg);
    }
    const bool pc = sink.drop_pending();
    mark_remove(io);
    Mark m;
    const bool stuck = mark_read(io, &m);
    if (stuck) {
        r->why = FHW_MARKER;
    }
    if (!sink.discard() || !pc) {
        r->why = done ? FHW_BAK_DEL : FHW_BAK_DEL2;
    }
}

bool fh_restore(const FhIo &io, FhSink &sink, fh_progress_t prog, void *pctx, FhResult *r)
{
    rparam(r);
    VolInfo v;
    if (!fh_restore_due(io, sink) || !read_container(sink, &v)) {
        r->why = FHW_NO_BACKUP_OF_A_CUT_REWRITE_O;
        return false;
    }
    if (!writer_free(io, &r->why)) {
        return false;
    }
    FhConfig cfg = fh_default_config();
    FhHealth h;
    fh_check(io, cfg, 0, 0, &h);
    if (!h.ok) {
        r->why = h.why;
        fh_release(&h);
        return false;
    }
    r->largest_before = h.largest_free;
    fh_release(&h);
    // every file of the backup goes from the drive (a half-written one included) and is written whole again; a file the backup does not hold stays
    uint8_t *buf = (uint8_t *)malloc(IOBUF);
    if (!buf || !sink.begin_read()) {
        free(buf);
        r->why = FHW_THE_BACKUP_CANNOT_BE_READ;
        return false;
    }
    Rd rd = { &sink, 0 };
    char path[FAT_PATH_MAX + 8];
    RecHdr hd;
    VolInfo vv;
    bool ok = get_vol(rd, &vv);
    while (ok && get_hdr(rd, &hd, path, sizeof(path)) && hd.type != RT_END) {
        if (hd.type == RT_FILE) {
            io.fs->remove(path);
            ok = get_data(rd, hd.size, buf, IOBUF, 0, 0);
        }
    }
    sink.end_read();
    free(buf);
    // the clusters a cut left in no file (the file that was being written, a FAT torn in the middle) are given back before the write-back needs them
    fh_check(io, cfg, 0, 0, &h);
    if (h.ok && h.lost_freeable) {
        free_heads(io, h);
    }
    fh_release(&h);
    if (!ok || !sink.begin_read()) {
        r->why = FHW_THE_BACKUP_CANNOT_BE_READ;
        return false;
    }
    ok = apply_container(io, sink, v.records, prog, pctx, &r->files, &r->why);
    sink.end_read();
    if (ok) {
        r->ok = true;
        r->restored = true;
        finish_rewrite(io, sink, r);
        fh_check(io, cfg, 0, 0, &h);
        r->largest_after = h.largest_free;
        fh_release(&h);
    }
    return ok;
}

bool fh_free_lost(const FhIo &io, FhResult *r)
{
    rparam(r);
    FhConfig cfg = fh_default_config();
    FhHealth h;
    fh_check(io, cfg, 0, 0, &h);
    if (!h.ok || !h.walk_exact) {
        r->why = !h.ok ? h.why : h.incomplete ? FHW_A_FOLDER_IS_TOO_DEEP_NO_CLUS : h.damaged ? (h.torn ? DIR_DAMAGED_TEXT : DAMAGED_TEXT) : FHW_THE_FILE_SYSTEM_HAS_ERRORS_B;
        fh_release(&h);
        return false;
    }
    if (!writer_free(io, &r->why)) {
        fh_release(&h);
        return false;
    }
    r->largest_before = h.largest_free;
    bool ok = free_heads(io, h);
    uint32_t n = h.scan.lost_freeable;
    fh_release(&h);
    fh_check(io, cfg, 0, 0, &h);
    r->freed = n;
    r->largest_after = h.largest_free;
    r->ok = ok && h.ok;
    if (!r->ok) {
        r->why = FHW_A_LOST_CHAIN_COULD_NOT_BE_FR;
    }
    fh_release(&h);
    return r->ok;
}

// A failure after the drive was emptied: the files are written back from the backup at once; when that fails too, they stay in it (r->backup_left).
static void after_failure(const FhIo &io, FhSink &sink, fh_progress_t prog, void *pctx, FhResult *r)
{
    char first[96];
    snprintf(first, sizeof(first), "%s", r->why);
    FhResult rr;
    if (fh_restore(io, sink, prog, pctx, &rr)) {
        r->restored = true;
        r->files = rr.files;
        snprintf(g_why, sizeof(g_why), "%s; every file was written back from the backup", first);
    } else {
        r->backup_left = true;
        if (sink.keeps()) {
            snprintf(g_why, sizeof(g_why), "%s; the files are in the backup on the %s: the next start writes them back", first, sink.where());
        } else {
            snprintf(g_why, sizeof(g_why), "%s; the files are only in DDR2: do not power off, Compact writes them back", first);
        }
    }
    r->why = g_why;
}

bool fh_compact(const FhIo &io, FhSink &sink, fh_progress_t prog, void *pctx, FhResult *r)
{
    rparam(r);
    FhConfig cfg = fh_default_config();
    FhHealth h;
    fh_check(io, cfg, 0, 0, &h);
    if (!scan_ok_for_write(h, &r->why)) {
        fh_release(&h);
        return false;
    }
    if (cut_pending(io, h) || backup_pending(io, sink)) {      // the backup of a cut rewrite is the only whole copy: it is written back, never overwritten (the marker, or the backup's own pending record)
        r->why = FHW_A_REWRITE_WAS_CUT_WRITE_ITS_;
        fh_release(&h);
        return false;
    }
    if (!writer_free(io, &r->why)) {
        fh_release(&h);
        return false;
    }
    r->largest_before = h.largest_free;
    if (h.lost_freeable) {                                     // the lost clusters first: nothing is rewritten around them
        free_heads(io, h);
        r->freed = h.lost_freeable;
        fh_release(&h);
        fh_check(io, cfg, 0, 0, &h);
        if (!scan_ok_for_write(h, &r->why)) {
            fh_release(&h);
            return false;
        }
    }
    // a lost cluster no chain frees and a file in pieces are no reason to rewrite the drive; nor is a free tail that only those split: the rewrite packs the files down and leaves them where
    // they are (review 2, finding 11: else every boot rewrote the whole drive again for the same slot)
    bool tidy = h.largest_free == h.free_sum || h.packed;
    for (int q = 0; q < FH_SLOTS; q++) {
        tidy = tidy && (!h.slot[q].exists || h.slot[q].one_run || q == FH_SLOT_REC);
    }
    if (tidy) {
        r->ok = true;
        r->largest_after = h.largest_free;
        r->split = h.largest_free < h.free_sum;
        fh_release(&h);
        return true;
    }
    uint64_t need = 64;
    for (int i = 0; i < h.scan.n; i++) {
        need += h.ent[i].size + 160;
    }
    uint64_t cap = sink.capacity();
    if (cap && cap < need) {
        r->why = FHW_THE_BACKUP_PLACE_IS_TOO_SMAL;
        fh_release(&h);
        return false;
    }
    uint32_t records = 0, token = 0;
    VolInfo v;
    bool ok = backup_all(io, h, sink, prog, pctx, &records, &token, &r->why);
    if (ok && (!read_container(sink, &v) || v.records != records || v.token != token)) {
        r->why = FHW_THE_BACKUP_DID_NOT_READ_BACK;     // read back before anything is deleted
        ok = false;
    }
    if (ok && !sink.set_pending(token, h.scan.g.serial, h.scan.g.nclust, done_read(io) + 1)) {       // the second witness, before the first: a cut inside the marker's own sector may take the root's entries
        r->why = FHW_THE_BACKUP_PLACE_CANNOT_TAKE;
        ok = false;
    }
    if (ok && !mark_write(io, token, h.scan.g.serial, sink.keeps())) {
        r->why = FHW_THE_DRIVE_CANNOT_TAKE_THE_MA;
        ok = false;
    }
    if (!ok) {
        sink.discard();                                       // nothing was deleted yet
        fh_release(&h);
        return false;
    }
    // from here the backup is the only whole copy: the page stops offering <- (the answer of this call is not looked at)
    prog_call(prog, pctx, 40, FH_PHASE_WRITE);
    ok = wipe(io, h);
    fh_release(&h);
    if (!ok) {
        r->why = FHW_THE_DRIVE_COULD_NOT_BE_EMPTI;
    } else if (!sink.begin_read()) {
        r->why = FHW_THE_BACKUP_CANNOT_BE_READ;
        ok = false;
    } else {
        ok = apply_container(io, sink, records, prog, pctx, &r->files, &r->why);
        sink.end_read();
    }
    if (!ok) {
        after_failure(io, sink, prog, pctx, r);
        return false;
    }
    r->compacted = true;
    finish_rewrite(io, sink, r);
    fh_check(io, cfg, 0, 0, &h);
    r->largest_after = h.largest_free;
    r->ok = true;
    fh_release(&h);
    return true;
}

static bool file_there(const FhIo &io, const char *path)
{
    void *h = io.fs->open_read(path);
    if (h) {
        io.fs->close(h);
    }
    return h != 0;
}

int fh_delete_core_copy(const FhIo &io)
{
    // T327 Q10 review: decided here, from the drive before and after; the stamp alone going is no success (remove() is false for a path that is not there, and a read-only file refuses it)
    const bool had = file_there(io, FH_PATH_APP) || file_there(io, FH_PATH_BIT);
    const char *dw = "";
    if (!cc_drop(io, &dw)) {                                   // T358: the record goes first: it lies in the bitstream slot's last sector, which a slot made new at the same place would keep
        return had ? FH_DEL_REFUSED : FH_DEL_NONE;
    }
    io.fs->remove(FH_PATH_STAMP);                              // the stamp first: a stamp without its files is not believed, files without a stamp are written again
    io.fs->remove(FH_PATH_APP);
    io.fs->remove(FH_PATH_BIT);
    const bool kept = file_there(io, FH_PATH_APP) || file_there(io, FH_PATH_BIT);
    return !had ? FH_DEL_NONE : kept ? FH_DEL_REFUSED : FH_DEL_REMOVED;
}

// A slot is made new: its stamp goes first (a stamp must never name what a new slot holds), the old file goes, the new one is reserved (FhFs::create never overwrites).
static bool make_slot(const FhIo &io, int q, uint32_t clusters, uint32_t csize, bool exists, bool *no_run)
{
    *no_run = false;
    const char *dw = "";
    if (q != FH_SLOT_REC && !cc_drop(io, &dw)) {               // T358: the core record (bitstream slot's last sector) never names what a slot made new holds
        return false;
    }
    io.fs->remove(q == FH_SLOT_REC ? FH_PATH_RSTAMP : FH_PATH_STAMP);
    if (exists && !io.fs->remove(slot_path[q])) {
        return false;
    }
    io.fs->mkdir(q == FH_SLOT_REC ? "/trx" : "/legacy");
    void *f = io.fs->create(slot_path[q], clusters * csize, no_run);
    const bool made = f && io.fs->close(f);
    return made && (q == FH_SLOT_REC || cc_drop(io, &dw));     // the new file may lie over the old one's sectors: a record that survived there is destroyed at once
}

bool fh_ensure(const FhIo &io, const FhConfig &cfg, FhSink *sink, fh_progress_t prog, void *pctx, FhResult *r)
{
    rparam(r);
    {
        FhHealth h0;
        fh_check(io, cfg, 0, 0, &h0);
        const bool cut = cut_pending(io, h0), incomplete = h0.ok && h0.incomplete;
        fh_release(&h0);
        const bool due = sink && (cut || backup_pending_flag(*sink)) && fh_restore_due(io, *sink);   // with the marker, or pending on the backup place alone (finding 3)
        if (cut || due) {
            if (!due) {
                r->why = "a rewrite of the flash drive was cut and its backup is not here: put the medium with flashdrive.bak in and restart";
                return false;
            }
            FhResult rr;
            if (!fh_restore(io, *sink, prog, pctx, &rr)) {
                *r = rr;
                return false;
            }
            r->restored = true;
            r->files = rr.files;
        } else if (incomplete) {
            r->why = "a folder of the flash drive is nested deeper than the check walks: nothing is changed";
            return false;
        }
    }
    bool first = true, upgraded = false;
    for (int attempt = 0; attempt < 6; attempt++) {
        FhHealth h;
        fh_check(io, cfg, 0, 0, &h);
        if (!h.ok) {
            r->why = h.why;
            fh_release(&h);
            return false;
        }
        if (h.damaged) {                                         // review 2, finding 1: a torn FAT: no slot is made, nothing is freed or rewritten (a cut rewrite was restored above)
            r->why = h.torn ? DIR_DAMAGED_TEXT : DAMAGED_TEXT;
            fh_release(&h);
            return false;
        }
        if (first) {
            r->largest_before = h.largest_free;
            first = false;
        }
        r->largest_after = h.largest_free;
        bool missing[FH_SLOTS], any = false;
        for (int q = 0; q < FH_SLOTS; q++) {
            const FhSlotState &t = h.slot[q];
            missing[q] = !t.exists || (q != FH_SLOT_REC && !t.one_run);     // a split bitstream or application slot is no slot (IPROG and the boot ROM read one run)
            any = any || missing[q];
        }
        if (!any) {
            // best effort, once: a slot smaller than the setting is made at the setting when a free run of it is there; it never rewrites the drive
            bool no_run = false;
            for (int q = 0; q < FH_SLOT_REC && !upgraded; q++) {
                const FhSlotState &t = h.slot[q];
                if (t.small && h.largest_free >= t.want && writer_free(io, &r->why)) {
                    if (!make_slot(io, q, t.want, h.csize, true, &no_run)) {
                        make_slot(io, q, t.clusters, h.csize, false, &no_run);    // the run it held is free again
                    }
                }
            }
            if (!upgraded) {
                upgraded = true;
                fh_release(&h);
                continue;                                         // look again
            }
            r->ok = true;
            r->why = "";
            fh_release(&h);
            return true;
        }
        if (!writer_free(io, &r->why)) {
            fh_release(&h);
            return false;
        }
        // the missing slots, the largest first
        int order[FH_SLOTS] = { 0, 1, 2 };
        for (int i = 0; i < FH_SLOTS; i++) {
            for (int j = i + 1; j < FH_SLOTS; j++) {
                if (h.slot[order[j]].want > h.slot[order[i]].want) {
                    int t = order[i];
                    order[i] = order[j];
                    order[j] = t;
                }
            }
        }
        bool no_run = false, failed = false;
        for (int i = 0; i < FH_SLOTS && !failed; i++) {
            const int q = order[i];
            if (missing[q] && !make_slot(io, q, h.slot[q].want, h.csize, h.slot[q].exists, &no_run)) {
                failed = true;
            }
        }
        fh_release(&h);
        if (!failed) {
            continue;                                            // look again: the slots are checked as they stand
        }
        if (!no_run) {
            r->why = "a slot cannot be made";
            return false;
        }
        if (!r->deleted_copy) {                                  // D8 step 1
            fh_delete_core_copy(io);
            r->deleted_copy = true;
            continue;
        }
        if (sink && !r->compacted) {                             // D8 step 2, only when a rewrite can hold every missing slot
            fh_check(io, cfg, 0, 0, &h);
            uint32_t need = 0, have = h.free_sum + h.lost_freeable;
            for (int q = 0; q < FH_SLOTS; q++) {
                need += h.slot[q].exists ? 0 : h.slot[q].want;
            }
            fh_release(&h);
            if (have < need) {
                snprintf(g_why, sizeof(g_why), "the slots need %u clusters, the flash drive has %u in all: delete files from it", (unsigned)need, (unsigned)have);
                r->why = g_why;
                return false;
            }
            FhResult cr;
            bool ok = fh_compact(io, *sink, prog, pctx, &cr);
            r->files += cr.files;
            r->compacted = cr.compacted;
            r->freed += cr.freed;
            r->restored = r->restored || cr.restored;
            r->backup_left = cr.backup_left;
            if (!ok) {
                r->why = cr.why;
                return false;
            }
            if (!cr.compacted) {
                r->compacted = true;                              // it was tidy already: nothing more to try
            }
            continue;
        }
        r->why = sink ? "no room for the slots even after the drive was rewritten" : "no free run for the slots: rewrite the drive (F8, Flash Health) or delete files";
        return false;
    }
    r->why = "the slots could not be made";
    return false;
}

// ---- the start and the update write into the slots ----------------------------------------------------------------------------------------------
bool fh_write_slot(const FhIo &io, const char *path, uint32_t want_bytes, const uint8_t *data, uint32_t len, fh_wprogress_t prog, void *pctx, bool *no_run, const char **why)
{
    *no_run = false;
    *why = "";
    FatEnt *e = (FatEnt *)calloc(FH_ENT_MAX, sizeof(FatEnt));
    FatScan s;
    const char *pin[1] = { path };
    if (!e || fat_scan(io.rd, io.rctx, e, FH_ENT_MAX, &s, pin, 1) != FAT_OK) {
        free(e);
        *why = "cannot read the flash drive";
        return false;
    }
    // the slot is found by its name wherever it is in the walk (past the list of entries too): a slot that is there is never made again by mistake
    bool inplace = s.pin_found[0] && !s.pin[0].dir && s.pin[0].one_run && s.pin[0].size >= len;
    const uint32_t data_off = inplace ? s.g.data_off + (s.pin[0].first - 2) * s.g.csize : 0;
    const uint32_t slot_bytes = inplace ? s.pin[0].clusters * s.g.csize : 0;
    fat_scan_free(&s);
    free(e);
    void *f;
    if (inplace) {
        // T358 D1: a slot that exists is written by sector, beside FatFS: no directory entry and no FAT entry changes (every one is an erase of its 4 KiB sector). The core record is
        // destroyed by cc_begin before the first slot is written; nothing here changes it.
        bool attempted = false;
        bool ok = cc_inplace_write(io, data_off, slot_bytes, data, len, prog, pctx, &attempted, why);
        if (attempted) {
            return ok;
        }
        f = io.fs->open_inplace(path);
    } else {
        if (!cc_drop(io, why)) {                                 // T358: the record of the slot about to be removed
            return false;
        }
        io.fs->remove(path);                                     // create() never overwrites: a file that cannot be removed stops the write
        char dir[FAT_PATH_MAX];
        snprintf(dir, sizeof(dir), "%s", path);
        char *sl = strrchr(dir, '/');
        if (sl && sl != dir) {
            *sl = 0;
            io.fs->mkdir(dir);
        }
        f = io.fs->create(path, len > want_bytes ? len : want_bytes, no_run);
        if (f && !cc_drop(io, why)) {                            // the new file may lie over sectors that still hold a record: destroyed before any data is written
            io.fs->close(f);
            return false;
        }
    }
    if (!f) {
        *why = *no_run ? "no free run for the file" : "cannot create the file in the flash drive";
        return false;
    }
    bool ok = true;
    for (uint32_t done = 0; ok && done < len;) {
        uint32_t n = len - done > 65536 ? 65536 : len - done;
        ok = io.fs->write(f, data + done, n);
        done += n;
        if (prog && prog(pctx, ok ? done : 0, len)) {
            // a stop request is honoured after the write (T297 D6), as before
        }
    }
    ok = io.fs->close(f) && ok;
    if (!ok) {
        io.fs->remove(path);
        *why = "cannot write the flash file (flash drive full?)";
    }
    return ok;
}
