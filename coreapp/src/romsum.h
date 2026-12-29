// The checksums of the known dumps of a core's ROMs (T378, #517): `sha1` of a [[rom]] or of the [romset] in the core's description. They are record 11 of the .cor (tools/cor_pack.py writes it),
// not a part of record 6: every reader since host 0.3.5 skips a record type above 10, and refuses an unknown section or a longer ROM entry inside record 6.
// The record: "TRXS", u32 version 1, u32 count (1 .. ROMSUM_MAX), then per dump 48 bytes: the SHA-1 (20), u8 the ROM (the index of the [[rom]], ROMSUM_SET for the rom set), 3 bytes 0,
// the label (24, printable ASCII, NUL padded, "" none). The dumps of one ROM stand in the order of its list, the preferred one first. A sum never refuses a file: it names a dump.
// Pure and header-only: the host application (the ROM import) and the core application (the version the menu shows) include it, no build list names it.
#ifndef COREAPP_ROMSUM_H
#define COREAPP_ROMSUM_H

#include <stdint.h>
#include <string.h>

#define ROMSUM_MAX 128
#define ROMSUM_LABEL 24
#define ROMSUM_SET 255
#define ROMSUM_HEAD 12
#define ROMSUM_ENTRY 48
#define ROMSUM_MAX_SIZE (ROMSUM_HEAD + ROMSUM_MAX * ROMSUM_ENTRY)

struct RomSum {
    uint8_t sha1[20];
    uint8_t rom;
    char label[ROMSUM_LABEL];
};

// The dumps of a record in out (room for `max`); their count, 0 for a record that is damaged or of another version (the ROMs are then found by name and size, as without it).
static inline int romsum_parse(const uint8_t *p, uint32_t n, RomSum *out, int max)
{
    if (n < ROMSUM_HEAD || memcmp(p, "TRXS", 4) || p[4] != 1 || p[5] || p[6] || p[7] || p[9] || p[10] || p[11]) {
        return 0;
    }
    const int cnt = p[8];
    if (cnt < 1 || cnt > ROMSUM_MAX || cnt > max || n != (uint32_t)(ROMSUM_HEAD + cnt * ROMSUM_ENTRY)) {
        return 0;
    }
    for (int i = 0; i < cnt; i++) {
        const uint8_t *e = p + ROMSUM_HEAD + i * ROMSUM_ENTRY;
        memcpy(out[i].sha1, e, 20);
        out[i].rom = e[20];
        memcpy(out[i].label, e + 24, ROMSUM_LABEL);
        if (out[i].label[ROMSUM_LABEL - 1]) {
            return 0;
        }
        for (const char *c = out[i].label; *c; c++) {
            if (*c < 32 || *c > 126) {
                return 0;
            }
        }
    }
    return cnt;
}

// The place of `sha1` in the list of the ROM `rom` (0 = the first dump of its list) and the dump's index in *at; -1: not listed.
static inline int romsum_find(const RomSum *s, int n, int rom, const uint8_t sha1[20], int *at = 0)
{
    int place = 0;
    for (int i = 0; i < n; i++) {
        if (s[i].rom != rom) {
            continue;
        }
        if (!memcmp(s[i].sha1, sha1, 20)) {
            if (at) {
                *at = i;
            }
            return place;
        }
        place++;
    }
    return -1;
}

static inline bool romsum_has(const RomSum *s, int n, int rom)
{
    for (int i = 0; i < n; i++) {
        if (s[i].rom == rom) {
            return true;
        }
    }
    return false;
}

// SHA-1 (FIPS 180-4), streamed
struct Sha1 {
    uint32_t h[5];
    uint64_t len;
    uint8_t b[64];
};

static inline void sha1_begin(Sha1 *s)
{
    static const uint32_t iv[5] = { 0x67452301u, 0xEFCDAB89u, 0x98BADCFEu, ~0xEFCDAB89u, 0xC3D2E1F0u };
    memcpy(s->h, iv, sizeof(iv));
    s->len = 0;
}

static inline uint32_t sha1_rol(uint32_t v, int n) { return v << n | v >> (32 - n); }

static inline void sha1_block(uint32_t h[5], const uint8_t *p)
{
    uint32_t w[16], a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
    for (int i = 0; i < 80; i++) {
        uint32_t x;
        if (i < 16) {
            x = (uint32_t)p[4 * i] << 24 | (uint32_t)p[4 * i + 1] << 16 | (uint32_t)p[4 * i + 2] << 8 | p[4 * i + 3];
        } else {
            x = sha1_rol(w[(i + 13) & 15] ^ w[(i + 8) & 15] ^ w[(i + 2) & 15] ^ w[i & 15], 1);
        }
        w[i & 15] = x;
        const uint32_t f = i < 20 ? (b & c) | (~b & d) : i < 40 ? b ^ c ^ d : i < 60 ? (b & c) | (b & d) | (c & d) : b ^ c ^ d;
        const uint32_t k = i < 20 ? 0x5A827999u : i < 40 ? 0x6ED9EBA1u : i < 60 ? 0x8F1BBCDCu : 0xCA62C1D6u;
        const uint32_t t = sha1_rol(a, 5) + f + e + k + x;
        e = d;
        d = c;
        c = sha1_rol(b, 30);
        b = a;
        a = t;
    }
    h[0] += a;
    h[1] += b;
    h[2] += c;
    h[3] += d;
    h[4] += e;
}

static inline void sha1_add(Sha1 *s, const uint8_t *p, uint32_t n)
{
    uint32_t at = (uint32_t)s->len & 63;
    s->len += n;
    while (n) {
        if (!at && n >= 64) {
            sha1_block(s->h, p);
            p += 64;
            n -= 64;
            continue;
        }
        const uint32_t k = n < 64 - at ? n : 64 - at;
        memcpy(s->b + at, p, k);
        at += k;
        p += k;
        n -= k;
        if (at == 64) {
            sha1_block(s->h, s->b);
            at = 0;
        }
    }
}

static inline void sha1_end(Sha1 *s, uint8_t out[20])
{
    const uint64_t bits = s->len * 8;
    uint8_t pad[72] = { 0x80 };
    const uint32_t at = (uint32_t)s->len & 63, k = (at < 56 ? 56 : 120) - at;
    for (int i = 0; i < 8; i++) {
        pad[k + i] = (uint8_t)(bits >> (56 - 8 * i));
    }
    sha1_add(s, pad, k + 8);
    for (int i = 0; i < 20; i++) {
        out[i] = (uint8_t)(s->h[i / 4] >> (24 - 8 * (i & 3)));
    }
}

// The label of the dump that `data` is, for the ROM `rom`: "" for a listed one without a label too; null when it is not listed (nothing is hashed for a ROM without a list).
static inline const char *romsum_label(const RomSum *s, int n, int rom, const uint8_t *data, uint32_t size)
{
    uint8_t d[20];
    int at;
    if (!romsum_has(s, n, rom)) {
        return 0;
    }
    Sha1 h;
    sha1_begin(&h);
    sha1_add(&h, data, size);
    sha1_end(&h, d);
    return romsum_find(s, n, rom, d, &at) < 0 ? 0 : s[at].label;
}

#endif
