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
