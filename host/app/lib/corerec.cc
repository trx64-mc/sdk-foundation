#include "corerec.h"
#include <stdio.h>
#include <string.h>

uint32_t lh_crc32_update(uint32_t crc, const void *data, uint32_t len)
{
    const uint8_t *p = (const uint8_t *)data;
    crc = ~crc;
    for (uint32_t i = 0; i < len; i++) {
        crc ^= p[i];
        for (int k = 0; k < 8; k++) {
            crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
        }
    }
    return ~crc;
}

int lh_stamp_build(const char *ident, uint32_t app_len, char *out, int max)
{
    int n = snprintf(out, max, "%sapp len %u\n", ident, (unsigned)app_len);
    return (n < 0 || n >= max) ? -1 : n;
}

bool lh_stamp_parse(const char *text, uint32_t n, const char *ident, uint32_t *app_len)
{
    uint32_t il = (uint32_t)strlen(ident);
    // "app len " (8) + digits + "\n"
    if (n < il + 8 + 2 || memcmp(text, ident, il) || memcmp(text + il, "app len ", 8)) {
        return false;
    }
    const char *d = text + il + 8;
    uint32_t len = 0, nd = 0;
    while (d < text + n && *d >= '0' && *d <= '9' && nd < 9) {
        len = len * 10 + (uint32_t)(*d - '0');
        d++;
        nd++;
    }
    if (!nd || d != text + n - 1 || *d != '\n') {
        return false;                                          // nothing may follow the application line
    }
    if (app_len) {
        *app_len = len;
    }
    return true;
}

static void put32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }
static uint32_t get32(const uint8_t *p) { return p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }

bool lh_rec_fits(uint32_t slot_bytes, uint32_t bit_len)
{
    return slot_bytes >= LH_REC_AREA && bit_len <= slot_bytes - LH_REC_AREA;
}

int lh_rec_build(const char *ident, uint32_t app_len, uint32_t bit_addr, uint32_t app_addr, uint32_t bit_crc, uint32_t app_crc, uint8_t *out, uint32_t max)
{
    char text[LH_REC_AREA];
    int tn = lh_stamp_build(ident, app_len, text, sizeof(text));
    if (tn <= 0 || max < LH_REC_AREA || LH_REC_HEAD + (uint32_t)tn + 4 > LH_REC_AREA) {
        return -1;
    }
    memset(out, 0xFF, LH_REC_AREA);
    put32(out, LH_REC_MAGIC);
    put32(out + 4, 16 + (uint32_t)tn);
    put32(out + 8, bit_addr);
    put32(out + 12, app_addr);
    put32(out + 16, bit_crc);
    put32(out + 20, app_crc);
    memcpy(out + LH_REC_HEAD, text, (size_t)tn);
    uint32_t n = LH_REC_HEAD + (uint32_t)tn;
    put32(out + n, lh_crc32_update(0, out, n));
    return (int)(n + 4);
}

bool lh_rec_has_magic(const uint8_t *area, uint32_t n)
{
    return n >= 4 && get32(area) == LH_REC_MAGIC;
}

LhRecState lh_rec_parse(const uint8_t *area, uint32_t n, const char *ident, uint32_t bit_addr, uint32_t app_addr, uint32_t *app_len, uint32_t *bit_crc, uint32_t *app_crc)
{
    if (n < LH_REC_HEAD + 4 || get32(area) != LH_REC_MAGIC) {
        return LHR_NONE;
    }
    uint32_t pl = get32(area + 4);
    if (pl < 17 || pl > LH_REC_AREA) {
        return LHR_NONE;
    }
    uint32_t tn = pl - 16, end = LH_REC_HEAD + tn;
    if (end + 4 > n || get32(area + end) != lh_crc32_update(0, area, end)) {
        return LHR_NONE;                                       // torn or damaged
    }
    if (get32(area + 8) != bit_addr || get32(area + 12) != app_addr) {
        return LHR_OTHER;
    }
    uint32_t al = 0;
    if (!lh_stamp_parse((const char *)area + LH_REC_HEAD, tn, ident, &al)) {
        return LHR_OTHER;
    }
    if (app_len) {
        *app_len = al;
    }
    if (bit_crc) {
        *bit_crc = get32(area + 16);
    }
    if (app_crc) {
        *app_crc = get32(area + 20);
    }
    return LHR_OK;
}

const char *lh_result_str(LhResult r)
{
    switch (r) {
    case LH_HAVE: return "in flash";
    case LH_NO_STAMP: return "no record";
    case LH_STAMP_OTHER: return "the record names another core or has another format";
    case LH_NO_BIT: return "the bitstream file is missing or has another length";
    case LH_NO_APP: return "the application file is missing or has another length";
    case LH_BIT_RUN: return "the bitstream file is not one run of clusters";
    case LH_APP_RUN: return "the application file is not one run of clusters";
    case LH_IO: return "cannot read the flash drive";
    case LH_OLD_STAMP: return "a stamp file of an older host is there";
    case LH_NO_ROOM: return "the bitstream leaves no room for the record";
    case LH_SLOT_CHANGED: return "a slot is not what the record saw";
    }
    return "?";
}

// One file: length and one run of clusters. Nothing of its data is read.
static LhResult file_place(const LhIo &io, int which, uint32_t len, uint32_t *addr, uint32_t *size)
{
    uint32_t sz = 0, first = 0;
    if (!io.file_info(io.ctx, which, &sz, &first) || sz < len) {   // T327 D1: a slot holds more than the core (its length is the record's)
        return which ? LH_NO_APP : LH_NO_BIT;
    }
    int c = io.contiguous(io.ctx, first, sz, addr);
    if (c < 0) {
        return LH_IO;
    }
    if (c > 0) {
        return which ? LH_APP_RUN : LH_BIT_RUN;
    }
    if (size) {
        *size = sz;
    }
    return LH_HAVE;
}

// CRC-32 of the first min(LH_REC_SAMPLE, len) bytes at addr
static bool sample_crc(const LhIo &io, uint32_t addr, uint32_t len, uint32_t *crc)
{
    uint8_t b[256];
    uint32_t n = len < LH_REC_SAMPLE ? len : LH_REC_SAMPLE, c = 0;
    for (uint32_t o = 0; o < n; o += sizeof(b)) {
        uint32_t k = n - o < sizeof(b) ? n - o : (uint32_t)sizeof(b);
        if (!io.read_raw(io.ctx, addr + o, b, k)) {
            return false;
        }
        c = lh_crc32_update(c, b, k);
    }
    *crc = c;
    return true;
}

LhResult lh_decide(const LhIo &io, const char *ident, uint32_t bit_len, uint32_t stage_len, LhFound *out)
{
    LhFound f;
    memset(&f, 0, sizeof(f));
    if (out) {
        *out = f;
    }
    if (io.old_stamp && io.old_stamp(io.ctx)) {
        return LH_OLD_STAMP;                                   // an older host ran (or is still the one that wrote the files): its stamp file is no record of ours
    }
    uint32_t bsz = 0;
    LhResult r = file_place(io, 0, bit_len, &f.bit_addr, &bsz);
    if (r != LH_HAVE) {
        return r;
    }
    const uint32_t cs = io.csize ? io.csize : 4096, slot = (bsz + cs - 1) / cs * cs;
    if (!lh_rec_fits(slot, bit_len)) {
        return LH_NO_ROOM;
    }
    if (stage_len) {                                           // T297 D16: stage_len 0, the application is not in the flash
        r = file_place(io, 1, stage_len, &f.app_addr, 0);
        if (r != LH_HAVE) {
            return r;
        }
    }
    uint8_t area[LH_REC_AREA];
    if (!io.read_raw(io.ctx, f.bit_addr + slot - LH_REC_AREA, area, sizeof(area))) {
        return LH_IO;
    }
    uint32_t al = 0, bc = 0, ac = 0;
    LhRecState rs = lh_rec_parse(area, sizeof(area), ident, f.bit_addr, f.app_addr, &al, &bc, &ac);
    if (rs == LHR_NONE) {
        return LH_NO_STAMP;
    }
    if (rs == LHR_OTHER || al != stage_len) {
        return LH_STAMP_OTHER;
    }
    uint32_t c = 0;
    if (!sample_crc(io, f.bit_addr, bit_len, &c)) {
        return LH_IO;
    }
    if (c != bc) {
        return LH_SLOT_CHANGED;
    }
    if (stage_len) {
        if (!sample_crc(io, f.app_addr, stage_len, &c)) {
            return LH_IO;
        }
        if (c != ac) {
            return LH_SLOT_CHANGED;
        }
    }
    if (out) {
        *out = f;
    }
    return LH_HAVE;
}
