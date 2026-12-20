#include "bitpatch.h"
#include <string.h>

#define SYNC_WORD 0xAA995566u
#define POLY      0x82F63B78u

static uint32_t tab[256];
static uint32_t tab5[32];

static void tables(void)
{
    if (tab[1]) {
        return;
    }
    for (uint32_t i = 0; i < 256; i++) {
        uint32_t c = i;
        for (int k = 0; k < 8; k++) {
            c = (c & 1) ? (c >> 1) ^ POLY : c >> 1;
        }
        tab[i] = c;
    }
    for (uint32_t i = 0; i < 32; i++) {              // five zero bits through a state that holds i in its low bits
        uint32_t c = i;
        for (int k = 0; k < 5; k++) {
            c = (c & 1) ? (c >> 1) ^ POLY : c >> 1;
        }
        tab5[i] = c;
    }
}

uint32_t bitpatch_crc_step(uint32_t c, uint32_t w, uint32_t reg)
{
    tables();
    c = tab[(c ^ w) & 0xFF] ^ (c >> 8);
    c = tab[(c ^ (w >> 8)) & 0xFF] ^ (c >> 8);
    c = tab[(c ^ (w >> 16)) & 0xFF] ^ (c >> 8);
    c = tab[(c ^ (w >> 24)) & 0xFF] ^ (c >> 8);
    return (c >> 5) ^ tab5[(c ^ reg) & 31];
}

const char *bitpatch_result_str(bp_result_t r)
{
    switch (r) {
    case BP_PATCHED: return "patched";
    case BP_ALREADY: return "already fast";
    case BP_NO_SYNC: return "no sync word";
    case BP_NO_BSPI: return "no BSPI write";
    case BP_NO_COR0: return "no COR0 write";
    case BP_BAD_STREAM: return "stream not understood";
    case BP_CRC_MISMATCH: return "the stream's own CRC does not reproduce";
    default: return "no CRC check after COR0";
    }
}

static uint32_t rd(const uint8_t *p) { return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3]; }
static void wr(uint8_t *p, uint32_t v) { p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v; }

struct Walk {
    uint32_t bspi_off, cor0_off;            // byte offsets of the data words, 0 = none
    uint32_t n_checks, checks_after_cor0;
    bool crc_ok;                            // every check word reproduced (fix = false)
    bool desync;
};

// One walk over the packets. fix = false: verify (and find BSPI / COR0). fix = true: the check words are rewritten with the CRC the stream now has.
static bp_result_t walk(uint8_t *bit, uint32_t len, bool fix, Walk &w)
{
    tables();
    uint32_t i = 0, v = 0;
    for (;; i++) {                                       // a .bit file has a text header: the sync word is not aligned to the file
        if (i >= 1024 || i + 4 > len) {
            return BP_NO_SYNC;
        }
        v = rd(bit + i);
        if (v == SYNC_WORD) {
            break;
        }
    }
    i += 4;
    uint32_t crc = 0, reg = 0;
    w.crc_ok = true;
    while (i + 4 <= len) {
        uint32_t h = rd(bit + i);
        i += 4;
        uint32_t t = h >> 29, op, cnt;
        if (t == 1) {
            op = (h >> 27) & 3;
            reg = (h >> 13) & 0x3FFF;
            cnt = h & 0x7FF;
        } else if (t == 2) {
            op = (h >> 27) & 3;
            cnt = h & 0x07FFFFFFu;
        } else {
            return BP_BAD_STREAM;
        }
        if (op != 2) {                                   // NOP (0) and reads (1) carry no data words in the stream
            continue;
        }
        if (cnt > (len - i) / 4) {
            return BP_BAD_STREAM;
        }
        for (uint32_t k = 0; k < cnt; k++, i += 4) {
            uint32_t d = rd(bit + i);
            if (reg == BP_REG_CRC) {
                w.n_checks++;
                if (w.cor0_off) {
                    w.checks_after_cor0++;
                }
                if (d != crc) {
                    if (fix) {
                        wr(bit + i, crc);
                    } else {
                        w.crc_ok = false;
                    }
                }
                crc = 0;
                continue;
            }
            if (reg == BP_REG_CMD && d == BP_CMD_RCRC) {
                crc = 0;
                continue;
            }
            if (reg == BP_REG_BSPI && !w.bspi_off) {
                w.bspi_off = i;
            } else if (reg == BP_REG_COR0 && !w.cor0_off) {
                w.cor0_off = i;
            }
            crc = bitpatch_crc_step(crc, d, reg);
            if (reg == BP_REG_CMD && d == BP_CMD_DESYNC) {
                w.desync = true;
                return BP_PATCHED;
            }
        }
    }
    return BP_PATCHED;                                   // the stream ended without a DESYNC: a file cut short is judged by the checks
}

bp_result_t bitpatch_fast(uint8_t *bit, uint32_t len, uint32_t oscfsel)
{
    Walk w;
    memset(&w, 0, sizeof(w));
    bp_result_t r = walk(bit, len, false, w);
    if (r != BP_PATCHED) {
        return r;
    }
    if (!w.bspi_off) {
        return BP_NO_BSPI;
    }
    if (!w.cor0_off) {
        return BP_NO_COR0;
    }
    if (!w.desync || !w.n_checks || !w.crc_ok) {
        return w.n_checks && !w.crc_ok ? BP_CRC_MISMATCH : BP_BAD_STREAM;
    }
    if (!w.checks_after_cor0) {
        return BP_NO_CHECK;
    }
    uint32_t bspi = rd(bit + w.bspi_off), cor0 = rd(bit + w.cor0_off);
    uint32_t nb = (bspi & ~0x3FFu) | (BP_BSPI_X2 & 0x3FFu);
    uint32_t nc = (cor0 & ~BP_COR0_OSC_MASK) | ((oscfsel << BP_COR0_OSC_SHIFT) & BP_COR0_OSC_MASK);
    if (nb == bspi && nc == cor0) {
        return BP_ALREADY;
    }
    wr(bit + w.bspi_off, nb);
    wr(bit + w.cor0_off, nc);
    Walk w2;
    memset(&w2, 0, sizeof(w2));
    walk(bit, len, true, w2);                            // rewrites the check words (the first walk proved the stream is understood)
    return BP_PATCHED;
}
