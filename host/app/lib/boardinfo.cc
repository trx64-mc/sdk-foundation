#include "boardinfo.h"
#include "flashregion.h"
#include <stdio.h>
#include <string.h>

static const char *fpga_name(uint32_t caps)
{
    switch ((caps >> FWR_TYPE_SHIFT) & FWR_TYPE_MASK) {
    case FWR_TYPE_50T: return "XC7A50T";
    case FWR_TYPE_100T: return "XC7A100T";
    }
    return 0;
}

static void hexn(char *p, const uint8_t *b, int n)          // the bytes, the last one first (the numbers are little endian), lower case; by hand: the board's printf has no padded forms in lower case
{
    static const char hx[] = "0123456789abcdef";
    for (int i = 0; i < n; i++) {
        p[2 * i] = hx[b[n - 1 - i] >> 4];
        p[2 * i + 1] = hx[b[n - 1 - i] & 15];
    }
    p[2 * n] = 0;
}

static const char *maker_name(uint8_t m)
{
    switch (m) {
    case 0xEF: return "Winbond";
    case 0xC2: return "Macronix";
    case 0x20: return "Micron";
    case 0x01: return "Infineon";
    case 0x9D: return "ISSI";
    case 0xC8: return "GigaDevice";
    }
    return 0;
}

static void flash_text(const BoardRaw &r, char *out, int n)
{
    if (!r.jedec_ok) {
        snprintf(out, n, "not available");
        return;
    }
    const uint8_t m = r.jedec[0], ty = r.jedec[1], cap = r.jedec[2];
    // the JEDEC capacity code of every maker named here is the size as a power of two (2^cap bytes): 0x18 = 16 MB; the W25Q name follows Winbond's own (0x40 type, 0x14..0x18 = 8 .. 128 Mbit)
    char size[16] = "";
    if (cap >= 0x14 && cap <= 0x1B) {
        const unsigned mb = (1u << cap) >> 20;
        if (mb) {
            snprintf(size, sizeof(size), ", %u MB", mb);
        } else {
            snprintf(size, sizeof(size), ", %u KB", (1u << cap) >> 10);
        }
    }
    if (m == 0xEF && ty == 0x40 && cap >= 0x14 && cap <= 0x18) {
        static const char *const w[] = { "W25Q80", "W25Q16", "W25Q32", "W25Q64", "W25Q128" };
        snprintf(out, n, "Winbond %s%s", w[cap - 0x14], size);
        return;
    }
    const char *mk = maker_name(m);
    if (mk) {
        snprintf(out, n, "%s, ID %02x %02x%s", mk, ty, cap, size);
    } else {
        snprintf(out, n, "ID %02x %02x %02x%s", m, ty, cap, size);
    }
}

void boardinfo_text(const BoardRaw &r, BoardText *t)
{
    memset(t, 0, sizeof(*t));
    const char *p = fpga_name(r.caps);
    if (p) {
        snprintf(t->fpga, sizeof(t->fpga), "%s", p);
    } else {
        snprintf(t->fpga, sizeof(t->fpga), "unknown (type %u)", (unsigned)((r.caps >> FWR_TYPE_SHIFT) & FWR_TYPE_MASK));
    }
    if (r.dna_ok) {
        uint8_t b[8];
        memcpy(b, r.dna, 8);
        b[7] &= 1;                                          // 57 bits: bit 56 is bit 0 of byte 7, bits 63:57 are 0 in the gateware
        char h[17];
        hexn(h, b, 8);
        snprintf(t->fpga_id, sizeof(t->fpga_id), "%s", h + 1);   // 16 digits of 8 bytes; the top digit is 0 for 57 bits: the 15 digits that remain
        t->fpga_id_ok = true;
    } else {
        snprintf(t->fpga_id, sizeof(t->fpga_id), "not available");
    }
    flash_text(r, t->flash, sizeof(t->flash));
    if (r.serial_ok) {
        hexn(t->flash_id, r.serial, 8);
        t->flash_id_ok = true;
    } else {
        snprintf(t->flash_id, sizeof(t->flash_id), "not available");
    }
}

int boardinfo_report_line(const BoardRaw &r, char *out, int cap)
{
    BoardText t;
    boardinfo_text(r, &t);
    const FwRegions *g = fw_regions_for_caps(r.caps);
    if (!g) {
        return snprintf(out, cap, "%s, flash %s; no supported part: nothing is written", t.fpga, t.flash);
    }
    return snprintf(out, cap, "%s, flash %s; bitstream 0x%06x, recovery 0x%06x, record 0x%06x, application 0x%06x (%u KB), drive 0x%06x",
                    t.fpga, t.flash, (unsigned)0, (unsigned)g->recovery_addr, (unsigned)g->record_addr, (unsigned)g->app_addr, (unsigned)(g->app_slot >> 10), (unsigned)g->drive_addr);
}
