#include "corecopy.h"
#include <stdlib.h>
#include <string.h>

#define SEC 4096u
#define PAGE 256u

namespace {
struct Pins {
    FatEnt *e;
    FatScan s;
    bool ok;
    Pins(const FhIo &io)
    {
        e = (FatEnt *)calloc(FH_ENT_MAX, sizeof(FatEnt));
        const char *pin[3] = { FH_PATH_BIT, FH_PATH_APP, FH_PATH_STAMP };
        ok = e && fat_scan(io.rd, io.rctx, e, FH_ENT_MAX, &s, pin, 3) == FAT_OK;
    }
    ~Pins()
    {
        if (ok) {
            fat_scan_free(&s);
        }
        free(e);
    }
    bool file(int k) const { return ok && s.pin_found[k] && !s.pin[k].dir; }
    // a slot: one run of clusters; its data starts at *off and it holds `clusters` whole clusters
    bool slot(int k, uint32_t *off, uint32_t *bytes) const
    {
        if (!file(k) || !s.pin[k].one_run || !s.pin[k].clusters || !s.pin[k].size) {
            return false;
        }
        *off = s.g.data_off + (s.pin[k].first - 2) * s.g.csize;
        *bytes = s.pin[k].clusters * s.g.csize;
        return true;
    }
};

// ---- LhIo over the drive
struct Have {
    const FhIo *io;
    Pins *p;
};
bool h_old(void *c) { return ((Have *)c)->p->file(2); }
bool h_info(void *c, int which, uint32_t *size, uint32_t *first)
{
    Pins *p = ((Have *)c)->p;
    if (!p->file(which)) {
        return false;
    }
    *size = p->s.pin[which].size;
    *first = p->s.pin[which].first;
    return true;
}
int h_contig(void *c, uint32_t first, uint32_t size, uint32_t *addr)
{
    Have *h = (Have *)c;
    fat_result_t r = fat_contiguous(&h->p->s.g, h->io->rd, h->io->rctx, first, size, addr);
    return r == FAT_ERR_IO ? -1 : r == FAT_OK ? 0 : 1;
}
bool h_raw(void *c, uint32_t addr, void *buf, uint32_t n)
{
    Have *h = (Have *)c;
    return h->io->rd(h->io->rctx, addr, buf, n);
}

bool aligned(uint32_t off, uint32_t bytes) { return !(off % SEC) && !(bytes % SEC); }

bool all_ff(const uint8_t *p, uint32_t n)
{
    for (uint32_t i = 0; i < n; i++) {
        if (p[i] != 0xFF) {
            return false;
        }
    }
    return true;
}
}

LhResult cc_have(const FhIo &io, const char *ident, uint32_t bit_len, uint32_t stage_len, LhFound *out)
{
    Pins p(io);
    if (!p.ok) {
        return LH_IO;
    }
    Have h = { &io, &p };
    LhIo li = { &h, h_old, h_info, h_contig, h_raw, p.s.g.csize };
    return lh_decide(li, ident, bit_len, stage_len, out);
}

static bool drop_p(const FhIo &io, const Pins &p, const char **why)
{
    *why = "";
    if (!p.ok) {
        *why = "cannot read the flash drive";
        return false;
    }
    uint32_t off, bytes;
    if (!io.raw || !p.slot(0, &off, &bytes) || !aligned(off, bytes)) {
        return true;                                           // no record can have been written there (cc_finish writes only to such a slot)
    }
    const uint32_t area = off + bytes - LH_REC_AREA;
    uint8_t pg[PAGE];
    if (!io.rd(io.rctx, area, pg, sizeof(pg))) {
        *why = "cannot read the flash drive";
        return false;
    }
    if (!lh_rec_has_magic(pg, sizeof(pg))) {
        return true;
    }
    memset(pg, 0, 4);                                          // zeros over the magic: bits only go to 0, no erase
    if (!io.raw->program(area, pg, sizeof(pg), 1)) {
        *why = "the flash did not take the change of the core note: Protect Flash? Switch the power off and on";
        return false;
    }
    return true;
}

bool cc_drop(const FhIo &io, const char **why)
{
    Pins p(io);
    return drop_p(io, p, why);
}

bool cc_begin(const FhIo &io, const char **why)
{
    Pins p(io);                                                // one walk of the drive for both steps
    if (!drop_p(io, p, why)) {
        return false;
    }
    if (p.ok && p.file(2)) {
        io.fs->remove(FH_PATH_STAMP);                          // an older host's stamp: the record is not believed while it is there; it goes with the first copy of this host
    }
    return true;
}

bool cc_inplace_write(const FhIo &io, uint32_t off, uint32_t slot_bytes, const uint8_t *data, uint32_t len, fh_wprogress_t prog, void *pctx, bool *attempted, const char **why)
{
    *attempted = false;
    // the slot starts and ends on a 4 KiB sector and every sector erased lies inside it (a cluster below 4 KiB would let the last erase reach the next file)
    if (!io.raw || (off % SEC) || (slot_bytes % SEC) || (len + SEC - 1) / SEC * SEC > slot_bytes) {
        return false;
    }
    *attempted = true;
    uint8_t pg[PAGE];
    const uint32_t total = (len + SEC - 1) / SEC * SEC;        // the sectors this copy rewrites; nothing of the slot behind them is touched
    uint32_t last_rep = 0;
    // D17: a chunk is one erase (a 64 KiB or 32 KiB block where a whole block lies inside `total` and on the chip's block boundary, else one 4 KiB sector), then its pages. Every sector is
    // erased once and none outside [0, total): the unit never reaches past what is left. The record was destroyed before (cc_begin), so a cut inside a block erase leaves sectors of
    // unknown content only in what this copy rewrites, and the next start copies again.
    for (uint32_t a = 0; a < total;) {
        uint32_t unit = io.raw->erase_unit(off + a, total - a);
        if ((unit != SEC && unit != 8 * SEC && unit != 16 * SEC) || unit > total - a || ((off + a) % SEC)) {
            unit = SEC;
        }
        const char *ew = 0;
        if (!io.raw->erase(off + a, unit, &ew)) {
            *why = ew && *ew ? ew : "cannot write the flash file (flash drive full?)";
            if (prog) {
                prog(pctx, 0, len);
            }
            return false;
        }
        for (uint32_t s = a; s < a + unit; s += SEC) {
            if (s >= len) {
                break;                                          // the erased rest of the last block: nothing to write
            }
            const uint32_t n = len - s < SEC ? len - s : SEC;
            for (uint32_t o = 0; o < n; o += PAGE) {
                const uint32_t k = n - o < PAGE ? n - o : PAGE;
                memset(pg, 0xFF, sizeof(pg));
                memcpy(pg, data + s + o, k);
                if (!io.raw->program(off + s + o, pg, PAGE, 2)) {
                    *why = "cannot write the flash file (flash drive full?)";
                    if (prog) {
                        prog(pctx, 0, len);
                    }
                    return false;
                }
            }
        }
        a += unit;
        const uint32_t done = a < len ? a : len;
        if (prog && (done - last_rep >= 65536 || done == len)) {
            last_rep = done;
            prog(pctx, done, len);                             // a stop request is honoured after the write (T297 D6), as before
        }
    }
    return true;
}

bool cc_finish(const FhIo &io, const char *ident, uint32_t app_len, const uint8_t *bit, uint32_t bit_len, const uint8_t *app, const char **why)
{
    *why = "";
    Pins p(io);
    if (!p.ok) {
        *why = "cannot read the flash drive";
        return false;
    }
    uint32_t boff, bbytes, aoff = 0, abytes = 0;
    if (!io.raw || !p.slot(0, &boff, &bbytes) || !aligned(boff, bbytes) || p.s.pin[0].size < bit_len) {
        *why = "the bitstream slot cannot hold the record";
        return false;
    }
    if (!lh_rec_fits(bbytes, bit_len)) {
        *why = "the bitstream leaves no room for the record";
        return false;
    }
    if (app_len && (!p.slot(1, &aoff, &abytes) || p.s.pin[1].size < app_len)) {
        *why = "the application slot is not one run";
        return false;
    }
    uint8_t rec[LH_REC_AREA];
    const uint32_t bc = lh_crc32_update(0, bit, bit_len < LH_REC_SAMPLE ? bit_len : LH_REC_SAMPLE);
    const uint32_t ac = app_len ? lh_crc32_update(0, app, app_len < LH_REC_SAMPLE ? app_len : LH_REC_SAMPLE) : 0;
    if (lh_rec_build(ident, app_len, boff, app_len ? aoff : 0, bc, ac, rec, sizeof(rec)) <= 0) {
        *why = "the core note is longer than its area";
        return false;
    }
    const uint32_t sector = boff + bbytes - SEC, area = boff + bbytes - LH_REC_AREA;
    uint8_t cur[LH_REC_AREA];
    if (!io.rd(io.rctx, area, cur, sizeof(cur))) {
        *why = "cannot read the flash drive";
        return false;
    }
    bool ok = true;
    if (all_ff(cur, sizeof(cur))) {
        // the data of the copy left the area blank (the sector was erased by it): programmed only; the page with the magic last
        for (int k = 1; ok && k >= 0; k--) {
            if (!all_ff(rec + k * PAGE, PAGE)) {
                ok = io.raw->program(area + (uint32_t)k * PAGE, rec + k * PAGE, PAGE, true);
            }
        }
    } else {
        // the data did not reach this sector (a bitstream shorter than its slot) or a slot made by FatFS kept old bytes there: the sector is made again from what was written, once
        static uint8_t img[SEC];                                // under the drive's lock, one writer at a time
        memset(img, 0xFF, sizeof(img));
        if (bit_len > bbytes - SEC) {
            memcpy(img, bit + (bbytes - SEC), bit_len - (bbytes - SEC));
        }
        memcpy(img + (SEC - LH_REC_AREA), rec, LH_REC_AREA);
        const char *ew = 0;
        ok = io.raw->erase(sector, SEC, &ew);
        if (!ok && ew && *ew) {
            *why = ew;
        }
        const uint32_t magic_page = (SEC - LH_REC_AREA) / PAGE;
        for (uint32_t k = 0; ok && k < SEC / PAGE; k++) {
            if (k != magic_page && !all_ff(img + k * PAGE, PAGE)) {
                ok = io.raw->program(sector + k * PAGE, img + k * PAGE, PAGE, k > magic_page);
            }
        }
        if (ok) {
            ok = io.raw->program(sector + magic_page * PAGE, img + magic_page * PAGE, PAGE, true);   // the page with the magic is the last one programmed
        }
    }
    if (ok) {
        uint8_t back[LH_REC_AREA];
        ok = io.rd(io.rctx, area, back, sizeof(back)) && lh_rec_parse(back, sizeof(back), ident, boff, app_len ? aoff : 0, 0, 0, 0) == LHR_OK;
    }
    if (!ok && !*why) {
        *why = "the flash did not take the core note: Protect Flash? Switch the power off and on";
    }
    return ok;
}

uint32_t cc_differs(const FhIo &io, uint32_t off, const uint8_t *data, uint32_t len, uint32_t *first)
{
    static uint8_t b[4096];
    uint32_t bad = 0;
    *first = 0;
    for (uint32_t a = 0; a < len;) {
        const uint32_t n = len - a < sizeof(b) ? len - a : (uint32_t)sizeof(b);
        if (!io.rd(io.rctx, off + a, b, n)) {
            *first = 0;
            return len;
        }
        if (memcmp(b, data + a, n)) {
            for (uint32_t i = 0; i < n; i++) {
                if (b[i] != data[a + i] && !bad++) {
                    *first = a + i;
                }
            }
        }
        a += n;
    }
    return bad;
}

CcCopyResult cc_copy(const FhIo &io, const CcCopy &c, const char **why)
{
    *why = "";
    if (!cc_begin(io, why)) {
        return CC_COPY_FAILED;
    }
    for (int part = 0; part < (c.app_len ? 2 : 1); part++) {
        if (!c.write(c.ctx, part, why)) {
            return CC_COPY_FAILED;
        }
    }
    if (!c.ident) {
        return CC_COPY_NO_RECORD;                                // no identity text to keep: the slots are written, no record
    }
    return cc_finish(io, c.ident, c.app_len, c.bit, c.bit_len, c.app, why) ? CC_COPY_OK : CC_COPY_NO_RECORD;
}
