#include "kickstart.h"
#include <stdio.h>

#define KS_MAGIC_256 0x1111u
#define KS_MAGIC_512 0x1114u

static uint16_t be16(const uint8_t *p)
{
    return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}

int ks_header_version(const uint8_t *hdr, int len, uint16_t *ver, uint16_t *rev)
{
    if (!hdr || len < KS_HEAD) {
        return 0;
    }
    uint16_t magic = be16(hdr);
    if (magic != KS_MAGIC_256 && magic != KS_MAGIC_512) {
        return 0;
    }
    uint16_t v = be16(hdr + 12);
    if (v < 30 || v > 60) {              // 1.2 is 33, 3.2 is 47: anything outside is not a version
        return 0;
    }
    if (ver) {
        *ver = v;
    }
    if (rev) {
        *rev = be16(hdr + 14);
    }
    return 1;
}

int ks_pick(const KsCandidate *list, int n, uint16_t want)
{
    if (!list || n <= 0) {
        return 0;
    }
    for (int i = 0; i < n; i++) {
        if (list[i].ver == want) {
            return i;
        }
    }
    for (int i = 0; i < n; i++) {
        uint16_t v = list[i].ver;
        if (v == 0) {
            continue;
        }
        if (want >= KS_VER_AGA ? (v >= KS_VER_AGA) : (v <= KS_VER_13)) {
            return i;
        }
    }
    for (int i = 0; i < n; i++) {        // no machine of this family: any real Kickstart beats a blob
        if (list[i].ver != 0) {
            return i;
        }
    }
    return 0;
}

void ks_version_text(uint16_t ver, uint16_t rev, char *out, int n)
{
    const char *name = 0;
    switch (ver) {
    case 0:  name = "version unknown"; break;
    case 30: name = "1.0"; break;
    case 31:
    case 32: name = "1.1"; break;
    case 33: name = "1.2"; break;
    case 34: name = "1.3"; break;
    case 36: name = "2.0"; break;
    case 37: name = rev < 299 ? "2.04" : "2.05"; break;       // 37.175 is 2.04, 37.299 and up 2.05
    case 39: name = "3.0"; break;
    case 40: name = "3.1"; break;
    case 46: name = "3.1.4"; break;
    case 47: name = "3.2"; break;
    }
    if (name) {
        snprintf(out, n, "%s", name);
    } else {
        snprintf(out, n, "%u.%u", (unsigned)ver, (unsigned)rev);
    }
}
