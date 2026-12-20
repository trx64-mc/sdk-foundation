#include "txu.h"
#include "cfw.h"
#include "sha256.h"
#include <string.h>
#include <stdio.h>
#include <strings.h>

static uint32_t le32(const uint8_t *p) { return p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }

#define TXU_CHUNK 4096u
static uint8_t tx_buf[TXU_CHUNK] __attribute__((aligned(4)));        // the member's bytes on their way (stage, write, read-back)

const char *txu_result_str(txu_result_t r)
{
    switch (r) {
    case TXU_OK: return "ok";
    case TXU_ERR_IO: return "the file cannot be read";
    case TXU_ERR_NOT_TXU: return "not a MultiCore update file";
    case TXU_ERR_FORMAT: return "the update file is damaged or incomplete";
    case TXU_ERR_CRC: return "the header of the update file does not match its checksum";
    case TXU_ERR_ORIGIN: return "the update file does not come from TRX";
    }
    return "?";
}

bool txu_is_name(const char *name)
{
    size_t l = name ? strlen(name) : 0;
    return l >= 4 && !strcasecmp(name + l - 4, ".txu");
}

char txu_running_version[32];

// T239.4.2 D9: the member's block at `at`, the first part at `first` (txu.h). Only a member and its padding may lie between them.
static txu_result_t member_probe(CorSource &src, uint32_t at, uint32_t first, TxuInfo *ci)
{
    uint8_t m[TXU_MEMBER_HDR];
    if (first - at < TXU_MEMBER_HDR) {
        return TXU_ERR_FORMAT;
    }
    if (!src.read(at, m, TXU_MEMBER_HDR)) {
        return TXU_ERR_IO;
    }
    if (memcmp(m, TXU_MEMBER_MAGIC, 4) || le32(m + 4) != TXU_MEMBER_HDR) {
        return TXU_ERR_FORMAT;
    }
    if (fw_crc32(m, TXU_MEMBER_HDR - 4) != le32(m + TXU_MEMBER_HDR - 4)) {
        return TXU_ERR_CRC;
    }
    uint32_t size = le32(m + 8), off = at + TXU_MEMBER_HDR;
    if (size == 0 || size > TXU_MEMBER_MAX || first - off < size || first - off - size != ((0u - size) & 3u)) {
        return TXU_ERR_FORMAT;
    }
    const char *name = (const char *)m + 12;
    size_t nl = strnlen(name, TXU_MEMBER_NAME);
    if (nl == 0 || nl == TXU_MEMBER_NAME || strpbrk(name, "/\\:") || name[0] == '.') {
        return TXU_ERR_FORMAT;
    }
    memcpy(ci->member.name, name, nl + 1);
    ci->member.off = off;
    ci->member.size = size;
    memcpy(ci->member.sha, m + 44, 32);
    ci->has_member = true;
    return TXU_OK;
}

txu_result_t txu_probe(CorSource &src, TxuInfo *ci)
{
    memset(ci, 0, sizeof(*ci));
    ci->file_size = src.size();
    if (ci->file_size < 4) {
        return TXU_ERR_NOT_TXU;
    }
    uint8_t h[TXU_HDR_FIXED + 2 * TXU_PART_BYTES + 4];
    uint32_t n = ci->file_size < sizeof(h) ? ci->file_size : (uint32_t)sizeof(h);
    if (!src.read(0, h, n)) {
        return TXU_ERR_IO;
    }
    if (memcmp(h, "TXU1", 4)) {
        return TXU_ERR_NOT_TXU;
    }
    if (n < TXU_HDR_FIXED) {
        return TXU_ERR_FORMAT;
    }
    uint32_t hdr_len = le32(h + 4), flags = le32(h + 8), np = le32(h + 24);
    if (np < 1 || np > 2 || hdr_len != TXU_HDR_FIXED + TXU_PART_BYTES * np || n < hdr_len || flags != 0) {
        return TXU_ERR_FORMAT;
    }
    if (fw_crc32(h, hdr_len - 4) != le32(h + hdr_len - 4)) {
        return TXU_ERR_CRC;
    }
    memcpy(ci->origin, h + 28, 8);
    memcpy(ci->version, h + 36, 24);
    memcpy(ci->commit, h + 60, 16);
    ci->origin[8] = ci->version[24] = ci->commit[16] = 0;
    if (strcmp(ci->origin, "trx")) {
        return TXU_ERR_ORIGIN;
    }
    ci->host_key = le32(h + 12);
    ci->iface_provided = le32(h + 16);
    ci->iface_needed = le32(h + 20);
    ci->nparts = (int)np;
    uint32_t end = hdr_len;
    for (uint32_t i = 0; i < np; i++) {
        const uint8_t *p = h + (TXU_HDR_FIXED - 4) + i * TXU_PART_BYTES;
        TxuPart &t = ci->part[i];
        t.kind = le32(p);
        t.off = le32(p + 4);
        t.size = le32(p + 8);
        t.addr = le32(p + 12);
        memcpy(t.sha, p + 16, 32);
        uint32_t slot = t.kind == TXU_KIND_HOST ? FW_BIT_SLOT : FW_APP_SLOT;
        uint32_t addr = t.kind == TXU_KIND_HOST ? FW_BIT_ADDR : FW_APP_ADDR;
        if ((t.kind != TXU_KIND_HOST && t.kind != TXU_KIND_APP) || t.addr != addr || t.size == 0 || t.size > slot || (t.off & 3) || t.off < end ||
            t.off > ci->file_size || ci->file_size - t.off < t.size) {
            return TXU_ERR_FORMAT;
        }
        for (uint32_t k = 0; k < i; k++) {
            if (ci->part[k].kind == t.kind) {
                return TXU_ERR_FORMAT;                        // a kind twice
            }
        }
        end = t.off + t.size;
    }
    if (end != ci->file_size) {
        return TXU_ERR_FORMAT;                                // bytes behind the last part
    }
    const TxuPart *hp = ci->host(), *ap = ci->app();
    if (hp && (ci->host_key == 0 || ci->iface_provided == 0)) {
        return TXU_ERR_FORMAT;
    }
    if (!hp && (ci->host_key != 0 || ci->iface_provided != 0)) {
        return TXU_ERR_FORMAT;
    }
    if ((ap != 0) != (ci->iface_needed != 0)) {
        return TXU_ERR_FORMAT;
    }
    if (ci->part[0].off > hdr_len) {                          // T239.4.2 D9: bytes between the header and the first part are the member
        return member_probe(src, hdr_len, ci->part[0].off, ci);
    }
    return TXU_OK;
}

void txu_check(const TxuInfo &ci, const TxuRunning &run, TxuCheck *o)
{
    memset(o, 0, sizeof(*o));
    o->has_host = ci.host() != 0;
    o->has_app = ci.app() != 0;
    uint32_t provided = o->has_host ? ci.iface_provided : run.iface_provided;
    uint32_t needed = o->has_app ? ci.iface_needed : run.iface_needed;
    if (provided != needed) {
        if (o->has_host && o->has_app) {
            snprintf(o->why, sizeof(o->why), "The app in this package needs host interface %u; the host in it provides %u.", (unsigned)needed, (unsigned)provided);
        } else if (o->has_app) {
            snprintf(o->why, sizeof(o->why), "The app in this package needs host interface %u; the running host provides %u.", (unsigned)needed, (unsigned)provided);
        } else {
            snprintf(o->why, sizeof(o->why), "The host in this package provides host interface %u; the app that stays needs %u.", (unsigned)provided,
                     (unsigned)needed);
        }
        return;
    }
    o->ok = true;
}

namespace {
struct MemSrc : CorSource {
    const uint8_t *p;
    uint32_t n;
    MemSrc(const uint8_t *p_, uint32_t n_) : p(p_), n(n_) { }
    uint32_t size() { return n; }
    bool read(uint32_t off, void *buf, uint32_t len)
    {
        if (off > n || n - off < len) {
            return false;
        }
        memcpy(buf, p + off, len);
        return true;
    }
};
}

// tools/trx_pkg.py bit_length_from_header: the length a Xilinx .bit file states in its header; 0 when it is not one. *data_off: where the
// configuration data starts behind the header.
static uint32_t bit_length_from_header(const uint8_t *b, uint32_t len, uint32_t *data_off)
{
    static const uint8_t magic[13] = { 0x00, 0x09, 0x0F, 0xF0, 0x0F, 0xF0, 0x0F, 0xF0, 0x0F, 0xF0, 0x00, 0x00, 0x01 };
    if (len < 13 || memcmp(b, magic, 13)) {
        return 0;
    }
    uint32_t p = 13;
    static const char keys[4] = { 'a', 'b', 'c', 'd' };
    for (int i = 0; i < 4; i++) {
        if (p + 3 > len || b[p] != (uint8_t)keys[i]) {
            return 0;
        }
        p += 3 + (((uint32_t)b[p + 1] << 8) | b[p + 2]);
    }
    if (p + 5 > len || b[p] != 'e') {
        return 0;
    }
    *data_off = p + 5;
    return p + 5 + (((uint32_t)b[p + 1] << 24) | ((uint32_t)b[p + 2] << 16) | ((uint32_t)b[p + 3] << 8) | b[p + 4]);
}

static bool sha_equal(const char *hex, const uint8_t want[32])
{
    char w[65];
    sha256_hex(want, w);
    return !strcmp(hex, w);
}

static bool fail(TxuStaged *o, const char *why)
{
    o->ok = false;
    o->why = why;
    return false;
}

bool txu_stage(CorSource &src, const TxuInfo &ci, uint8_t *bit_dst, uint8_t *app_dst, FwStageProgress cb, void *ctx, bool (*abort)(void *), TxuStaged *o,
               FwImage *img)
{
    memset(o, 0, sizeof(*o));
    memset(img, 0, sizeof(*img));
    const TxuPart *hp = ci.host(), *ap = ci.app();
    if (!hp && !ap) {
        return fail(o, "the package holds no part");
    }
    uint32_t total = (hp ? hp->size : 0) + (ap ? ap->size : 0) + (ci.has_member ? ci.member.size : 0), done = 0;
    o->host_len = hp ? hp->size : 0;
    o->app_len = ap ? ap->size : 0;
    if (hp) {
        FwHash h;
        fw_hash_begin(&h, 0);
        if (!fw_read_part(src, hp->off, bit_dst, hp->size, hp->size, h, cb, ctx, &done, total, abort)) {
            return fail(o, abort && abort(ctx) ? "cancelled" : "the file cannot be read");
        }
        fw_hash_sha_hex(&h, o->host_sha);
        if (!sha_equal(o->host_sha, hp->sha)) {
            return fail(o, "the host part does not match its SHA-256");
        }
    }
    if (ap) {
        FwHash h;
        fw_hash_begin(&h, 0);
        if (!fw_read_part(src, ap->off, app_dst, ap->size, ap->size, h, cb, ctx, &done, total, abort)) {
            return fail(o, abort && abort(ctx) ? "cancelled" : "the file cannot be read");
        }
        fw_hash_sha_hex(&h, o->app_sha);
        if (!sha_equal(o->app_sha, ap->sha)) {
            return fail(o, "the app part does not match its SHA-256");
        }
    }
    if (ci.has_member) {                                      // T239.4.2 D9: read through, not kept: the write takes the bytes from the file again
        FwHash h;
        fw_hash_begin(&h, 0);
        for (uint32_t got = 0; got < ci.member.size;) {
            if (abort && abort(ctx)) {
                return fail(o, "cancelled");
            }
            uint32_t c = ci.member.size - got > TXU_CHUNK ? TXU_CHUNK : ci.member.size - got;
            if (!src.read(ci.member.off + got, tx_buf, c)) {
                return fail(o, "the file cannot be read");
            }
            fw_hash_feed(&h, tx_buf, c);
            got += c;
            done += c;
            if (cb) {
                cb(ctx, done, total);
            }
        }
        char hex[65];
        fw_hash_sha_hex(&h, hex);
        if (!sha_equal(hex, ci.member.sha)) {
            return fail(o, "the file the package carries for the flash drive does not match its SHA-256");
        }
    }
    uint32_t ax = 0;
    if (hp) {
        uint32_t data_off = 0;
        if (bit_length_from_header(bit_dst, hp->size, &data_off) != hp->size) {
            return fail(o, "the host part is not a bitstream file whose header length matches");
        }
        MemSrc ms(bit_dst, hp->size);
        uint32_t id = 0;
        uint32_t host_id = cfw_host_idcode();
        if (!(host_id & CFW_IDCODE_MASK)) {
            return fail(o, "this board's FPGA is not a supported part");
        }
        if (!cfw_bit_idcode(ms, data_off, hp->size - data_off, &id) || ((id ^ host_id) & CFW_IDCODE_MASK)) {
            return fail(o, "the host part is not a bitstream for this FPGA");
        }
        if (!fw_axss(bit_dst, hp->size, &ax) || ax != ci.host_key) {
            return fail(o, "the host part does not carry the host key its header names");
        }
        o->host_axss = ax;
    }
    const char *why = "";
    if (!fw_image_seal_parts(img, true, hp ? bit_dst : 0, hp ? hp->size : 0, ap ? app_dst : 0, ap ? ap->size : 0, ax, &why)) {
        return fail(o, why);
    }
    o->ok = true;
    o->why = "";
    return true;
}

// ---- T239.4.2 D9: the member onto the flash drive -----------------------------------------------------------------------------------------------------------------
#define TXU_MEMBER_SLACK 65536u         // the directory and the FAT beside the data (guard.cc COPY_SLACK)

// The size and SHA-256 of the file at `path` as the medium keeps it; false: it is not there or cannot be read.
static bool file_sha(FoFs &fs, const char *path, uint32_t *size, uint8_t sha[32])
{
    void *h = fs.open_read(path);
    if (!h) {
        return false;
    }
    sha256_t c;
    sha256_init(&c);
    uint32_t total = 0;
    int got = 0;
    while ((got = fs.read(h, tx_buf, TXU_CHUNK)) > 0) {
        sha256_update(&c, tx_buf, (uint32_t)got);
        total += (uint32_t)got;
    }
    fs.close(h);
    sha256_final(&c, sha);
    *size = total;
    return got == 0;
}

int txu_member_write(FoFs &fs, CorSource &src, const TxuMember &m, const char *dir, const char **why)
{
    char path[96], tmp[96], stem[TXU_MEMBER_NAME + 1];
    snprintf(path, sizeof(path), "%s/%s", dir, m.name);
    snprintf(stem, sizeof(stem), "%s", m.name);
    if (char *dot = strrchr(stem, '.')) {
        *dot = 0;
    }
    snprintf(tmp, sizeof(tmp), "%s/%s.new", dir, stem);           // registry.u2a -> registry.new
    uint8_t sha[32];
    uint32_t size = 0;
    if (file_sha(fs, path, &size, sha) && size == m.size && !memcmp(sha, m.sha, 32)) {
        return TXU_MEMBER_SAME;
    }
    fs.make_dir(dir);
    fs.remove(tmp);                                           // what a cut left
    FoStat st;
    bool old = fs.stat(path, &st) && !st.dir;
    uint64_t have = 0;
    if (!fs.free_bytes(dir, &have)) {
        *why = "the flash drive cannot be read";
        return TXU_MEMBER_FAILED;
    }
    if (have < (uint64_t)m.size + TXU_MEMBER_SLACK) {
        if (!old || !fs.remove(path) || !fs.free_bytes(dir, &have) || have < (uint64_t)m.size + TXU_MEMBER_SLACK) {
            *why = "the flash drive has no room for it";
            return TXU_MEMBER_FAILED;
        }
        old = false;
    }
    void *h = fs.open_write(tmp);
    if (!h) {
        *why = fs.busy_why() ? fs.busy_why() : "it cannot be created";
        return TXU_MEMBER_FAILED;
    }
    bool ok = true;
    for (uint32_t off = 0; ok && off < m.size; off += TXU_CHUNK) {
        uint32_t c = m.size - off > TXU_CHUNK ? TXU_CHUNK : m.size - off;
        ok = src.read(m.off + off, tx_buf, c) && fs.write(h, tx_buf, c);
    }
    ok = fs.close(h) && ok;
    if (!ok) {
        fs.remove(tmp);
        *why = "it could not be written";
        return TXU_MEMBER_FAILED;
    }
    if (!file_sha(fs, tmp, &size, sha) || size != m.size || memcmp(sha, m.sha, 32)) {   // what the medium keeps, against the package's SHA-256
        fs.remove(tmp);
        *why = "it does not read back as the package's SHA-256 says";
        return TXU_MEMBER_FAILED;
    }
    if (old && !fs.remove(path)) {
        fs.remove(tmp);
        *why = "the old file cannot be replaced";
        return TXU_MEMBER_FAILED;
    }
    if (!fs.rename(tmp, path)) {
        fs.remove(tmp);
        *why = "it cannot get its name";
        return TXU_MEMBER_FAILED;
    }
    return TXU_MEMBER_WRITTEN;
}

int txu_member_apply(FoFs *fs, CorSource &src, const TxuInfo &ci, char *line, int n, void (*log)(void *ctx, const char *line), void *ctx)
{
    char l[200];
    line[0] = 0;
    if (!ci.has_member) {
        return 0;
    }
    if (strcmp(ci.member.name, TXU_MEMBER_REGISTRY)) {
        snprintf(l, sizeof(l), "[host] update: the package carries %s, which this host does not take", ci.member.name);
    } else if (!fs) {
        snprintf(l, sizeof(l), "[host] update: no file layer, %s not written", ci.member.name);
    } else {
        const char *why = "";
        int r = txu_member_write(*fs, src, ci.member, TXU_MEMBER_DIR, &why);
        if (r == TXU_MEMBER_SAME) {
            snprintf(l, sizeof(l), "[host] update: " TXU_MEMBER_DIR "/%s holds the package's already", ci.member.name);
        } else if (r == TXU_MEMBER_WRITTEN) {
            snprintf(l, sizeof(l), "[host] update: " TXU_MEMBER_DIR "/%s written, %u bytes, read back", ci.member.name, (unsigned)ci.member.size);
            snprintf(line, n, "The registry app is written to the flash drive and checked.");
        } else {
            snprintf(l, sizeof(l), "[host] update: " TXU_MEMBER_DIR "/%s NOT written: %s", ci.member.name, why);
            snprintf(line, n, "The registry app could not be written: %s. F5 tries it again.", why);
        }
        if (log) {
            log(ctx, l);
        }
        return r;
    }
    if (log) {
        log(ctx, l);
    }
    return 0;
}

void txu_survey_add(TxuSurvey *s, cor_result_t r)
{
    if (r == COR_ERR_LARGE) {
        s->large++;
        return;
    }
    if (r != COR_ERR_PARTIAL) {
        return;
    }
    s->partial++;                                             // T284: a partial core of 0.3.x: no host of 0.4.x starts it
}
