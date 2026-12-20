#include "legacyhave.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int legacy_stamp_text(const CfwInfo &ci, uint32_t file_mtime, char *out, int max, const char *patch_sha, bool bit_only)
{
    int n;
    if (ci.from_cor && bit_only) {
        n = snprintf(out, max, "cor4b|%s|%u|%s\n", ci.id, (unsigned)ci.bit_len, ci.bit_sha);
    } else if (ci.from_cor) {
        // T290: a vendor firmware's copy is patched (cor4); an own core's copy is not (cor4o).
        // The application's SHA-256 is part of the identity: a .cor with a new application and the same bitstream (every promote, every core-app-only change) is another core.
        n = snprintf(out, max, "%s|%s|%u|%s|%s\n", cfw_vendor(ci) ? "cor4" : "cor4o", ci.id, (unsigned)ci.bit_len, ci.bit_sha, ci.app_sha);
    } else {
        n = snprintf(out, max, "cfw4|%u|%u|%u|%u\n", (unsigned)ci.file_size, (unsigned)file_mtime, (unsigned)ci.bit_off, (unsigned)ci.bit_len);
    }
    if (n > 0 && n < max && patch_sha && patch_sha[0]) {
        int m = snprintf(out + n, max - n, "patch|%s\n", patch_sha);
        n = m < 0 ? -1 : n + m;
    }
    return (n < 0 || n >= max) ? -1 : n;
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

const char *lh_result_str(LhResult r)
{
    switch (r) {
    case LH_HAVE: return "in flash";
    case LH_NO_STAMP: return "no stamp";
    case LH_STAMP_OTHER: return "the stamp names another core or has another format";
    case LH_NO_BIT: return "the bitstream file is missing or has another length";
    case LH_NO_APP: return "the application file is missing or has another length";
    case LH_BIT_RUN: return "the bitstream file is not one run of clusters";
    case LH_APP_RUN: return "the application file is not one run of clusters";
    case LH_IO: return "cannot read the flash drive";
    }
    return "?";
}

// One file: length and one run of clusters. Nothing of its data is read.
static LhResult file_place(const LhIo &io, int which, uint32_t len, uint32_t *addr)
{
    uint32_t size = 0, first = 0;
    if (!io.file_info(io.ctx, which, &size, &first) || size < len) {   // T327 D1: a slot holds more than the core (its length is the stamp's)
        return which ? LH_NO_APP : LH_NO_BIT;
    }
    int c = io.contiguous(io.ctx, first, size, addr);
    if (c < 0) {
        return LH_IO;
    }
    if (c > 0) {
        return which ? LH_APP_RUN : LH_BIT_RUN;
    }
    return LH_HAVE;
}

LhResult lh_decide(const LhIo &io, const char *ident, uint32_t bit_len, uint32_t stage_len, LhFound *out)
{
    static char txt[512];
    uint32_t n = 0;
    LhFound f;
    memset(&f, 0, sizeof(f));
    if (!io.stamp_read(io.ctx, txt, sizeof(txt), &n)) {
        return LH_NO_STAMP;
    }
    uint32_t al = 0;
    if (!lh_stamp_parse(txt, n, ident, &al) || al != stage_len) {
        return LH_STAMP_OTHER;
    }
    LhResult r = file_place(io, 0, bit_len, &f.bit_addr);
    if (r == LH_HAVE && stage_len) {                           // T297 D16: stage_len 0, the application is not in the flash
        r = file_place(io, 1, stage_len, &f.app_addr);
    }
    if (out) {
        *out = f;
    }
    return r;
}
