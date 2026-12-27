#include "faststart.h"
#include "flashregion.h"
#include <string.h>

static uint32_t le32(const uint8_t *p) { return p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }
static void put32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }

uint32_t faststart_crc32(uint32_t crc, const uint8_t *p, uint32_t n)
{
    static uint32_t table[256];
    if (!table[1]) {
        for (uint32_t i = 0; i < 256; i++) {
            uint32_t v = i;
            for (int k = 0; k < 8; k++) {
                v = (v & 1) ? (v >> 1) ^ 0xEDB88320u : v >> 1;
            }
            table[i] = v;
        }
    }
    crc = ~crc;
    while (n--) {
        crc = table[(crc ^ *p++) & 0xFF] ^ (crc >> 8);
    }
    return ~crc;
}

uint32_t faststart_crc(const uint8_t *rec, uint32_t hand_len)
{
    return faststart_crc32(faststart_crc32(0, rec, FSR_CRC_HDR), rec + FSR_HDR, hand_len);
}

const char *faststart_result_str(FsResult r)
{
    switch (r) {
    case FS_OK: return "ok";
    case FS_SHORT: return "record too short";
    case FS_MAGIC: return "no fast-start record";
    case FS_VERSION: return "record of another version";
    case FS_CRC: return "record CRC differs";
    case FS_USED: return "one-shot record already used";
    default: return "record out of range";
    }
}

FsResult faststart_check(const FastStart &f)
{
    if (f.kind != FSR_PERSISTENT && f.kind != FSR_ONESHOT) {
        return FS_RANGE;
    }
    if (f.hand_len > FSR_HAND_MAX || (f.hand_len & 127)) {
        return FS_RANGE;
    }
    if (f.app_len == 0 || f.app_len > FSR_APP_MAX || (f.app_len & 127)) {
        return FS_RANGE;
    }
    if ((f.app_dest & 3) || f.app_dest < FSR_APP_DEST_MIN || f.app_dest > FSR_DDR_APP_END - f.app_len) {
        return FS_RANGE;
    }
    if (f.app_addr < fw_reg().drive_addr || f.app_addr > FSR_FLASH_END || f.app_len > FSR_FLASH_END - f.app_addr || (f.app_addr & 3)) {
        return FS_RANGE;
    }
    if (f.bit_addr < fw_reg().drive_addr || f.bit_addr >= FSR_FLASH_END || (f.bit_addr & 3)) {
        return FS_RANGE;
    }
    return FS_OK;
}

uint32_t faststart_encode(const FastStart &f, uint8_t *out, uint32_t cap)
{
    if (faststart_check(f) != FS_OK || cap < FSR_HDR + f.hand_len) {
        return 0;
    }
    memset(out, 0, FSR_HDR);
    put32(out + 0, FSR_MAGIC);
    out[4] = FSR_VERSION;
    out[5] = f.kind;
    out[6] = f.clocks ? FSR_F_CLOCKS : 0;
    put32(out + 8, f.bit_addr);
    put32(out + 12, f.bit_len);
    put32(out + 16, f.app_addr);
    put32(out + 20, f.app_len);
    put32(out + 24, f.app_dest);
    put32(out + 28, f.hand_len);
    out[32] = f.clk_chan[0];
    out[33] = f.clk_chan[1];
    memcpy(out + 36, f.clk[0], 8);
    memcpy(out + 44, f.clk[1], 8);
    put32(out + FSR_OFF_USED, 0xFFFFFFFFu);
    memcpy(out + FSR_HDR, f.hand, f.hand_len);
    put32(out + FSR_OFF_CRC, faststart_crc(out, f.hand_len));
    return FSR_HDR + f.hand_len;
}

bool faststart_oneshot_pending(const uint8_t *in, uint32_t n)
{
    return n >= FSR_HDR && le32(in) == FSR_MAGIC && in[5] == FSR_ONESHOT && le32(in + FSR_OFF_USED) != 0;   // the boot ROM marks used with 0 and takes anything else as unused
}

FsResult faststart_parse(const uint8_t *in, uint32_t n, FastStart *out, bool *used)
{
    if (used) {
        *used = false;
    }
    if (n < FSR_HDR) {
        return FS_SHORT;
    }
    if (le32(in) != FSR_MAGIC) {
        return FS_MAGIC;
    }
    bool u = le32(in + FSR_OFF_USED) != 0xFFFFFFFFu;
    if (used) {
        *used = u;
    }
    if (in[4] != FSR_VERSION) {
        return FS_VERSION;
    }
    uint32_t hl = le32(in + 28);
    if (hl > FSR_HAND_MAX || (hl & 127)) {
        return FS_RANGE;
    }
    if (n < FSR_HDR + hl) {
        return FS_SHORT;
    }
    if (faststart_crc(in, hl) != le32(in + FSR_OFF_CRC)) {
        return FS_CRC;
    }
    FastStart f;
    memset(&f, 0, sizeof(f));
    f.kind = in[5];
    f.clocks = (in[6] & FSR_F_CLOCKS) != 0;
    f.bit_addr = le32(in + 8);
    f.bit_len = le32(in + 12);
    f.app_addr = le32(in + 16);
    f.app_len = le32(in + 20);
    f.app_dest = le32(in + 24);
    f.hand_len = hl;
    f.clk_chan[0] = in[32];
    f.clk_chan[1] = in[33];
    memcpy(f.clk[0], in + 36, 8);
    memcpy(f.clk[1], in + 44, 8);
    memcpy(f.hand, in + FSR_HDR, hl);
    FsResult r = faststart_check(f);
    if (r != FS_OK) {
        return r;
    }
    if (f.kind == FSR_ONESHOT && u) {
        return FS_USED;
    }
    *out = f;
    return FS_OK;
}
