#include "mediasniff.h"
#include <string.h>
#include <stdlib.h>

static uint32_t rd16(const uint8_t *p) { return p[0] | (p[1] << 8); }
static uint32_t rd32(const uint8_t *p) { return p[0] | (p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }

const char *media_type_name(MediaType t)
{
    switch (t) {
    case MT_NONE: return "blank";
    case MT_FAT12: return "FAT12";
    case MT_FAT16: return "FAT16";
    case MT_FAT32: return "FAT32";
    case MT_EXFAT: return "exFAT";
    case MT_GPT: return "GPT";
    case MT_MULTI: return "several partitions";
    case MT_OTHER: return "other";
    default: return "unreadable";
    }
}

// One sector is read at a time into a buffer that belongs to one call of media_sniff (its parameter `g_sec` below): two tasks sniffing at once share nothing (T358 review F3: a static buffer was shared by every caller).

static void label_from(char *dst, const uint8_t *src, int n)
{
    int l = 0;
    for (int i = 0; i < n; i++) {
        dst[i] = (src[i] >= 0x20 && src[i] < 0x7F) ? (char)src[i] : '?';
    }
    l = n;
    while (l > 0 && dst[l - 1] == ' ') {
        l--;
    }
    dst[l] = 0;
    if (!strcmp(dst, "NO NAME")) {
        dst[0] = 0;
    }
}

// Is the sector a FAT boot sector (BPB sane, 0x55AA)? The type comes from the cluster count, as the specification says, not from the text.
static bool fat_type(const uint8_t *b, uint32_t ss, MediaType *t, char *label, uint32_t *cluster_bytes, uint32_t *serial = 0)
{
    if (rd16(b + 510) != 0xAA55 || (b[0] != 0xEB && b[0] != 0xE9 && b[0] != 0xE8)) {
        return false;
    }
    uint32_t bps = rd16(b + 11), spc = b[13], rsvd = rd16(b + 14), nfat = b[16], root = rd16(b + 17);
    uint32_t tot = rd16(b + 19) ? rd16(b + 19) : rd32(b + 32);
    uint32_t fatsz = rd16(b + 22) ? rd16(b + 22) : rd32(b + 36);
    if (bps < 512 || bps > 4096 || (bps & (bps - 1)) || !spc || (spc & (spc - 1)) || spc > 128 || !rsvd || nfat < 1 || nfat > 2 || !fatsz || !tot) {
        return false;
    }
    (void)ss;
    uint32_t rootsec = (root * 32 + bps - 1) / bps;
    if (rsvd + nfat * fatsz + rootsec >= tot) {
        return false;
    }
    uint32_t clusters = (tot - (rsvd + nfat * fatsz + rootsec)) / spc;
    *cluster_bytes = bps * spc;
    if (clusters < 4085) {
        *t = MT_FAT12;
    } else if (clusters < 65525) {
        *t = MT_FAT16;
    } else {
        *t = MT_FAT32;
    }
    if (*t == MT_FAT32) {
        if (b[66] == 0x29) {
            label_from(label, b + 71, 11);
            if (serial) {
                *serial = rd32(b + 67);        // BS_VolID: FatFs' f_getlabel gives the same four bytes (ff.c, FAT32 at 67)
            }
        }
    } else if (b[38] == 0x29) {
        label_from(label, b + 43, 11);
        if (serial) {
            *serial = rd32(b + 39);            // FAT12/16 at 39
        }
    }
    return true;
}

static bool is_exfat(const uint8_t *b)
{
    return !memcmp(b + 3, "EXFAT   ", 8) && rd16(b + 510) == 0xAA55;
}

// The volume label entry (type 0x83) in the first sectors of the root directory. The VBR is in g_sec on entry.
static bool exfat_info(MediaRead rd, void *ctx, uint8_t *g_sec, uint32_t vol, uint32_t ss, char *label, uint32_t *cluster_bytes)
{
    uint32_t heap = rd32(g_sec + 88), root = rd32(g_sec + 96);
    uint32_t sshift = g_sec[108], cshift = g_sec[109];
    if (sshift < 9 || sshift > 12 || cshift > 25 || root < 2) {
        return false;
    }
    *cluster_bytes = (1u << sshift) << cshift;
    uint32_t first = vol + heap + ((root - 2) << cshift);
    uint32_t n = 1u << cshift;
    if (n > 8) {
        n = 8;
    }
    for (uint32_t s = 0; s < n; s++) {
        if (!rd(ctx, first + s, g_sec)) {
            return true;                      // the type is known; only the label is missing
        }
        for (uint32_t o = 0; o + 32 <= ss; o += 32) {
            uint8_t t = g_sec[o];
            if (t == 0x00) {
                return true;
            }
            if (t == 0x83) {
                int cnt = g_sec[o + 1] > 11 ? 11 : g_sec[o + 1];
                for (int i = 0; i < cnt; i++) {
                    uint32_t ch = rd16(g_sec + o + 2 + 2 * i);
                    label[i] = (ch >= 0x20 && ch < 0x7F) ? (char)ch : '?';
                }
                label[cnt] = 0;
                return true;
            }
        }
    }
    return true;
}

// The volume at `lba` (sector 0 of the medium for a super floppy, a partition start otherwise).
static void volume_at(MediaRead rd, void *ctx, uint8_t *g_sec, uint32_t lba, uint32_t ss, MediaSniff *o)
{
    if (!rd(ctx, lba, g_sec)) {
        o->type = MT_ERROR;
        return;
    }
    MediaType t;
    uint32_t cb = 0;
    if (is_exfat(g_sec)) {
        o->type = MT_EXFAT;
        o->serial = rd32(g_sec + 100);          // BPB_VolIDEx (exFAT) - read before exfat_info reuses the buffer
        exfat_info(rd, ctx, g_sec, lba, ss, o->label, &cb);
        o->cluster_bytes = cb;
    } else if (fat_type(g_sec, ss, &t, o->label, &cb, &o->serial)) {
        o->type = t;
        o->cluster_bytes = cb;
    } else {
        o->type = MT_OTHER;
    }
}

static bool usable(MediaType t) { return t == MT_FAT12 || t == MT_FAT16 || t == MT_FAT32 || t == MT_EXFAT; }

// The partition list the file manager builds (vendor/gideon/software/filesystem/disk.cc, Disk::Init and read_ebr): each non-empty entry of the MBR but type 0xEE registers one partition, in table order; an extended
// entry (0x05, 0x0F) is followed into its table, whose entries lie at `lba + start` (the vendor's rule, kept as it is). The index of a partition in this order is its PartN.
struct Reg { uint32_t start, len; };
static void walk_table(MediaRead rd, void *ctx, uint8_t *g_sec, uint32_t lba, const uint8_t *tbl, bool is_ebr, Reg *reg, int *n, int depth)
{
    uint8_t ent[64];
    memcpy(ent, tbl, 64);
    for (int p = 0; p < 4; p++) {
        const uint8_t *e = ent + p * 16;
        const uint8_t t = e[4];
        if (!t || (!is_ebr && t == 0xEE)) {
            continue;
        }
        const uint32_t st = rd32(e + 8), len = rd32(e + 12);
        if (t == 0x0F || t == 0x05) {
            if (depth < 6 && rd(ctx, is_ebr ? lba + st : st, g_sec) && rd16(g_sec + 510) == 0xAA55) {
                const uint32_t at = is_ebr ? lba + st : st;
                uint8_t sub[64];
                memcpy(sub, g_sec + 446, 64);
                walk_table(rd, ctx, g_sec, at, sub, true, reg, n, depth + 1);
            }
        } else if (*n < 16) {
            reg[*n].start = (is_ebr ? lba : 0) + st;
            reg[*n].len = len;
            (*n)++;
        }
    }
}

static void list_volumes(MediaRead rd, void *ctx, uint8_t *g_sec, uint32_t ss, const uint8_t *mbr_tbl, MediaSniff *o)
{
    Reg reg[16];
    int n = 0;
    walk_table(rd, ctx, g_sec, 0, mbr_tbl, false, reg, &n, 0);
    o->nreg = n;
    o->nvol = 0;
    for (int i = 0; i < n && o->nvol < MEDIA_VOL_MAX; i++) {
        MediaSniff v;
        memset(&v, 0, sizeof(v));
        volume_at(rd, ctx, g_sec, reg[i].start, ss, &v);
        if (usable(v.type)) {
            MediaVol &m = o->vol[o->nvol++];
            m.index = i;
            m.type = v.type;
            m.start = reg[i].start;
            m.len = reg[i].len;
            m.serial = v.serial;
        }
    }
}

static void sniff_with(MediaRead rd, void *ctx, uint8_t *g_sec, uint32_t sectors, uint32_t sector_size, MediaSniff *o)
{
    if (!rd(ctx, 0, g_sec)) {
        o->type = MT_ERROR;
        return;
    }
    if (rd16(g_sec + 510) != 0xAA55) {
        return;                                   // blank (or a volume with no signature: not one the host mounts)
    }
    // sector 0 is a volume itself (no partition table): "EXFAT   " or a FAT boot sector
    {
        MediaType t;
        char lb[16] = "";
        uint32_t cb = 0;
        bool ex = is_exfat(g_sec);
        if (ex || fat_type(g_sec, sector_size, &t, lb, &cb)) {
            volume_at(rd, ctx, g_sec, 0, sector_size, o);
            o->parts = 1;
            o->mbr = false;
            o->part_start = 0;
            o->part_len = sectors;
            o->nreg = o->nvol = 1;
            o->vol[0].index = 0;
            o->vol[0].type = o->type;
            o->vol[0].start = 0;
            o->vol[0].len = sectors;
            o->vol[0].serial = o->serial;
            return;
        }
    }
    uint8_t ent[64];
    memcpy(ent, g_sec + 446, 64);
    int used = 0, first = -1;
    int first_i;
    bool gpt = false;
    for (int i = 0; i < 4; i++) {
        if (ent[i * 16 + 4]) {
            used++;
            if (ent[i * 16 + 4] == 0xEE) {
                gpt = true;
            } else if (first < 0) {
                first = i;
            }
        }
    }
    first_i = first < 0 ? 0 : first;
    o->mbr = true;
    if (gpt) {
        o->type = MT_GPT;
        if (rd(ctx, 1, g_sec) && !memcmp(g_sec, "EFI PART", 8)) {
            uint32_t arr = rd32(g_sec + 0x48), cnt = rd32(g_sec + 0x50), esz = rd32(g_sec + 0x54);
            if (esz >= 128 && esz <= sector_size && !(esz & (esz - 1)) && cnt) {
                uint32_t per = sector_size / esz, seen = 0;
                for (uint32_t s = 0; s < 4 && seen < cnt; s++) {
                    if (!rd(ctx, arr + s, g_sec)) {
                        break;
                    }
                    for (uint32_t k = 0; k < per && seen < cnt; k++, seen++) {
                        const uint8_t *e = g_sec + k * esz;
                        bool nz = false;
                        for (int j = 0; j < 16; j++) {
                            nz = nz || e[j];
                        }
                        o->parts += nz;
                    }
                }
            }
        }
        return;
    }
    o->parts = used;
    if (used == 0) {
        return;                                   // 0x55AA and an empty table: blank
    }
    {
        uint8_t tbl[64];
        memcpy(tbl, ent, 64);
        list_volumes(rd, ctx, g_sec, sector_size, tbl, o);
    }
    if (used > 1) {
        o->type = MT_MULTI;
        // the volume FatFs mounts on this medium is the first partition's: its serial, the type stays "several partitions"
        MediaSniff fv;
        memset(&fv, 0, sizeof(fv));
        volume_at(rd, ctx, g_sec, rd32(ent + first_i * 16 + 8), sector_size, &fv);
        o->serial = fv.type == MT_ERROR ? 0 : fv.serial;
        return;
    }
    uint32_t start = rd32(ent + first * 16 + 8), len = rd32(ent + first * 16 + 12);
    o->part_start = start;
    o->part_len = len;
    volume_at(rd, ctx, g_sec, start, sector_size, o);
}

void media_sniff(MediaRead rd, void *ctx, uint32_t sectors, uint32_t sector_size, MediaSniff *o)
{
    memset(o, 0, sizeof(*o));
    o->sectors = sectors;
    o->type = MT_NONE;
    if (sector_size < 512 || sector_size > 4096) {
        o->type = MT_ERROR;
        return;
    }
    uint8_t *sec = (uint8_t *)malloc(sector_size);          // this call's own buffer: no state outside it
    if (!sec) {
        o->type = MT_ERROR;
        return;
    }
    sniff_with(rd, ctx, sec, sectors, sector_size, o);
    free(sec);
}
