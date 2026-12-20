// The .txp app patch: the reader and the writer. See txp.h.
#include "txp.h"
#include "sha256.h"
#include "fileops.h"
#include <string.h>
#include <stdlib.h>
#include <stdio.h>

#define CHUNK (32 * 1024)

static char g_mf[TXP_MANIFEST_MAX + 1];   // the manifest of the reader and of the writer (never in use at the same time)
static uint8_t g_chunk[CHUNK];       // the one transfer buffer of the reader's hash and the writer's copy (never in use at the same time)

const char *txp_result_str(txp_result_t r)
{
    switch (r) {
    case TXP_OK: return "ok";
    case TXP_ERR_IO: return "cannot read the patch file";
    case TXP_ERR_MAGIC: return "not an app patch (.txp)";
    case TXP_ERR_LENGTH: return "the patch file is cut short or its length fields are wrong";
    case TXP_ERR_RECORDS: return "the patch file does not hold exactly its manifest and its application";
    case TXP_ERR_MANIFEST: return "the patch's manifest is damaged or lacks a field";
    case TXP_ERR_FORMAT: return "a patch format this host does not know";
    case TXP_ERR_NO_BITS: return "the patch names no bitstream";
    case TXP_ERR_LOAD: return "the patch's application is not linked for 0x30000";
    case TXP_ERR_SIZE: return "the patch's application size does not match its record";
    case TXP_ERR_ESP: return "the patch's ESP32 version is not <major>.<minor>";
    case TXP_ERR_HASH: return "SHA-256 mismatch: the patch file is damaged";
    }
    return "?";
}

static uint32_t le32(const uint8_t *p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24); }

// ---- the manifest: a JSON object read into flat "path = value" pairs ("base.version", "bits[1].sha256"). Any valid JSON, keys in any order; a key twice is refused. -----
namespace {
struct Pair {
    char path[24];
    char val[TXP_TEXT + 2];     // a string value is kept up to 65 characters (one over the limit, so a text of 64 is seen as too long), a number as its digits
    bool str;
};
const int MAXP = 40;

struct Jp {
    const char *p, *end;
    Pair pr[MAXP];
    int n;
    bool bad;
};

void ws(Jp &j) { while (j.p < j.end && (*j.p == ' ' || *j.p == '\t' || *j.p == '\n' || *j.p == '\r')) j.p++; }

bool jstr(Jp &j, char *out, int cap)
{
    if (j.p >= j.end || *j.p != '"') return false;
    j.p++;
    int n = 0;
    while (j.p < j.end && *j.p != '"') {
        unsigned char c = (unsigned char)*j.p++;
        if (c < 0x20) return false;
        if (c == '\\') {
            if (j.p >= j.end) return false;
            c = (unsigned char)*j.p++;
            if (c == 'u') {
                for (int k = 0; k < 4; k++) {
                    if (j.p >= j.end || !((*j.p >= '0' && *j.p <= '9') || (*j.p >= 'a' && *j.p <= 'f') || (*j.p >= 'A' && *j.p <= 'F'))) return false;
                    j.p++;
                }
                c = 1;                                          // a \u escape: not printable ASCII for the text check (the packer writes none)
            } else if (c == 'n' || c == 't' || c == 'r' || c == 'b' || c == 'f') {
                c = '\n';                                       // a control character: the text check refuses it
            } else if (c != '"' && c != '\\' && c != '/') {
                return false;
            }
        }
        if (n + 1 < cap) out[n] = (char)c;
        n++;
    }
    if (j.p >= j.end) return false;
    j.p++;
    out[n < cap - 1 ? n : cap - 1] = 0;
    return true;
}

bool jval(Jp &j, const char *path, int depth);

bool add(Jp &j, const char *path, const char *val, bool str)
{
    if (j.n >= MAXP || strlen(path) >= sizeof(j.pr[0].path)) return false;
    for (int i = 0; i < j.n; i++) if (!strcmp(j.pr[i].path, path)) return false;      // a key twice
    Pair &q = j.pr[j.n++];
    snprintf(q.path, sizeof(q.path), "%s", path);
    snprintf(q.val, sizeof(q.val), "%s", val);
    q.str = str;
    return true;
}

bool jobj(Jp &j, const char *path, int depth)
{
    j.p++;                                                       // {
    ws(j);
    if (j.p < j.end && *j.p == '}') { j.p++; return true; }
    for (;;) {
        ws(j);
        char key[20];
        char tmp[TXP_TEXT + 2];
        if (!jstr(j, tmp, sizeof(tmp)) || strlen(tmp) >= sizeof(key)) return false;
        strcpy(key, tmp);
        ws(j);
        if (j.p >= j.end || *j.p++ != ':') return false;
        char sub[24];
        if (snprintf(sub, sizeof(sub), "%s%s%s", path, path[0] ? "." : "", key) >= (int)sizeof(sub)) return false;
        if (!jval(j, sub, depth + 1)) return false;
        ws(j);
        if (j.p < j.end && *j.p == ',') { j.p++; continue; }
        if (j.p < j.end && *j.p == '}') { j.p++; return true; }
        return false;
    }
}

bool jarr(Jp &j, const char *path, int depth)
{
    j.p++;                                                       // [
    ws(j);
    if (j.p < j.end && *j.p == ']') { j.p++; return true; }
    for (int i = 0;; i++) {
        char sub[24];
        if (snprintf(sub, sizeof(sub), "%s[%d]", path, i) >= (int)sizeof(sub)) return false;
        if (!jval(j, sub, depth + 1)) return false;
        ws(j);
        if (j.p < j.end && *j.p == ',') { j.p++; continue; }
        if (j.p < j.end && *j.p == ']') { j.p++; return true; }
        return false;
    }
}

bool jval(Jp &j, const char *path, int depth)
{
    if (depth > 4) return false;
    ws(j);
    if (j.p >= j.end) return false;
    char c = *j.p;
    if (c == '{') return jobj(j, path, depth);
    if (c == '[') return jarr(j, path, depth);
    if (c == '"') {
        char v[TXP_TEXT + 2];
        return jstr(j, v, sizeof(v)) && add(j, path, v, true);
    }
    char v[24];
    int n = 0;
    while (j.p < j.end && *j.p != ',' && *j.p != '}' && *j.p != ']' && *j.p != ' ' && *j.p != '\n' && *j.p != '\r' && *j.p != '\t') {
        if (n + 1 >= (int)sizeof(v)) return false;
        v[n++] = *j.p++;
    }
    v[n] = 0;
    if (!n) return false;
    if (!strcmp(v, "true") || !strcmp(v, "false") || !strcmp(v, "null")) return add(j, path, v, false);
    for (int i = 0; i < n; i++) {                                // a number: kept as its digits; one that is not plain decimal is refused
        if (!((v[i] >= '0' && v[i] <= '9') || (i == 0 && v[i] == '-'))) {
            if (!(v[i] == '.' || v[i] == 'e' || v[i] == 'E' || v[i] == '+' || v[i] == '-')) return false;
        }
    }
    return add(j, path, v, false);
}

const Pair *find(const Jp &j, const char *path)
{
    for (int i = 0; i < j.n; i++) if (!strcmp(j.pr[i].path, path)) return &j.pr[i];
    return 0;
}

bool text_ok(const char *s)
{
    size_t l = strlen(s);
    if (l < 1 || l >= TXP_TEXT) return false;
    for (size_t i = 0; i < l; i++) if ((unsigned char)s[i] < 32 || (unsigned char)s[i] > 126) return false;
    return true;
}

bool get_text(const Jp &j, const char *path, char *out, bool opt)
{
    const Pair *q = find(j, path);
    out[0] = 0;
    if (!q) return opt;
    if (!q->str || !text_ok(q->val)) return false;
    strcpy(out, q->val);
    return true;
}

bool get_hex(const Jp &j, const char *path, int digits, char *out)
{
    const Pair *q = find(j, path);
    if (!q || !q->str || (int)strlen(q->val) != digits) return false;
    for (int i = 0; i < digits; i++) {
        char c = q->val[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'))) return false;   // a file another tool wrote may use capitals
        out[i] = (c >= 'A' && c <= 'F') ? (char)(c + 32) : c;                                               // kept in lower case: the hashes are compared as text
    }
    out[digits] = 0;
    return true;
}

void hex_lower(char *out, uint32_t v)
{
    static const char dig[] = "0123456789abcdef";
    for (int i = 0; i < 8; i++) out[i] = dig[(v >> (28 - 4 * i)) & 15];
    out[8] = 0;
}

bool get_u32(const Jp &j, const char *path, uint32_t *v)
{
    const Pair *q = find(j, path);
    if (!q || q->str || !q->val[0]) return false;
    uint64_t x = 0;
    for (const char *s = q->val; *s; s++) {
        if (*s < '0' || *s > '9') return false;
        x = x * 10 + (uint64_t)(*s - '0');
        if (x > 0xFFFFFFFFull) return false;
    }
    *v = (uint32_t)x;
    return true;
}
}  // namespace

txp_result_t txp_probe(CorSource &src, TxpInfo &ti)
{
    memset(&ti, 0, sizeof(ti));
    const uint32_t fsz = src.size();
    ti.file_size = fsz;
    uint8_t h[20];
    if (fsz < 12) return TXP_ERR_MAGIC;
    if (!src.read(0, h, 12)) return TXP_ERR_IO;
    if (memcmp(h, "TRXTXP01", 8)) return TXP_ERR_MAGIC;
    if (le32(h + 8) != fsz - 12 || fsz < 12 + 8 + 8) return TXP_ERR_LENGTH;
    if (!src.read(12, h, 8)) return TXP_ERR_IO;
    const uint32_t t1 = le32(h), mlen = le32(h + 4);
    if (t1 != 1) return TXP_ERR_RECORDS;
    if (mlen == 0 || mlen > TXP_MANIFEST_MAX || (uint64_t)12 + 8 + mlen + 8 > fsz) return TXP_ERR_LENGTH;
    char *const mf = g_mf;
    if (!src.read(20, mf, mlen)) return TXP_ERR_IO;
    mf[mlen] = 0;
    if (!src.read(20 + mlen, h, 8)) return TXP_ERR_IO;
    const uint32_t t2 = le32(h), alen = le32(h + 4);
    if (t2 != 3) return TXP_ERR_RECORDS;
    if ((uint64_t)20 + mlen + 8 + alen != fsz) return TXP_ERR_LENGTH;               // nothing before, between or behind the two records
    static Jp j;
    memset(&j, 0, sizeof(j));
    j.p = mf;
    j.end = mf + mlen;
    ws(j);
    if (j.p >= j.end || *j.p != '{' || !jobj(j, "", 0)) return TXP_ERR_MANIFEST;
    ws(j);
    if (j.p != j.end) return TXP_ERR_MANIFEST;
    uint32_t fmt = 0;
    if (!get_u32(j, "format", &fmt)) return TXP_ERR_MANIFEST;
    if (fmt != TXP_FORMAT) return TXP_ERR_FORMAT;
    if (!get_text(j, "name", ti.name, false) || !get_text(j, "version", ti.version, false) || !get_text(j, "author", ti.author, true) ||
        !get_text(j, "base.product", ti.base_product, false) || !get_text(j, "base.version", ti.base_version, false) ||
        !get_text(j, "esp_version", ti.esp_version, false) || !get_text(j, "esp_tested", ti.esp_tested, true) || !get_text(j, "app_commit", ti.app_commit, true)) {
        return TXP_ERR_MANIFEST;
    }
    uint16_t a, b;
    if (!txp_ver_parse(ti.esp_version, &a, &b)) return TXP_ERR_ESP;
    for (int i = 0; i < TXP_BITS_MAX + 1; i++) {
        char pi[24], ps[24];
        snprintf(pi, sizeof(pi), "bits[%d].idcode", i);
        snprintf(ps, sizeof(ps), "bits[%d].sha256", i);
        if (!find(j, pi) && !find(j, ps)) break;
        char id[9];
        if (i >= TXP_BITS_MAX || !get_hex(j, pi, 8, id) || !get_hex(j, ps, 64, ti.bits[i].sha)) return TXP_ERR_MANIFEST;
        ti.bits[i].idcode = (uint32_t)strtoul(id, 0, 16);
        ti.nbits = i + 1;
    }
    if (ti.nbits == 0) return TXP_ERR_NO_BITS;
    uint32_t load = 0, entry = 0, size = 0;
    if (!get_u32(j, "app_load", &load) || !get_u32(j, "app_entry", &entry) || !get_u32(j, "app_size", &size) || !get_hex(j, "app_sha256", 64, ti.app_sha)) {
        return TXP_ERR_MANIFEST;
    }
    if (load != TXP_APP_ADDR || entry != TXP_APP_ADDR) return TXP_ERR_LOAD;
    if (size != alen || alen == 0 || alen > TXP_APP_MAX) return TXP_ERR_SIZE;
    ti.app_off = 20 + mlen + 8;
    ti.app_size = alen;
    return TXP_OK;
}

bool txp_sha_range(CorSource &src, uint32_t off, uint32_t len, char out[65], txp_progress_t progress, void *ctx)
{
    uint8_t *buf = g_chunk;
    sha256_t c;
    sha256_init(&c);
    for (uint32_t done = 0; done < len;) {
        uint32_t n = len - done > CHUNK ? CHUNK : len - done;
        if (!src.read(off + done, buf, n)) return false;
        sha256_update(&c, buf, n);
        done += n;
        if (progress && progress(done, len, ctx)) return false;
    }
    uint8_t d[32];
    sha256_final(&c, d);
    sha256_hex(d, out);
    return true;
}

txp_result_t txp_verify_app(CorSource &src, const TxpInfo &ti, txp_progress_t progress, void *ctx)
{
    char hx[65];
    if (!txp_sha_range(src, ti.app_off, ti.app_size, hx, progress, ctx)) return TXP_ERR_IO;
    return strcmp(hx, ti.app_sha) ? TXP_ERR_HASH : TXP_OK;
}

bool txp_fits(const TxpInfo &ti, const char *bit_sha)
{
    if (!bit_sha || strlen(bit_sha) != 64) return false;
    for (int i = 0; i < ti.nbits; i++) if (!strcmp(ti.bits[i].sha, bit_sha)) return true;
    return false;
}

bool txp_ver_parse(const char *s, uint16_t *major, uint16_t *minor)
{
    if (!s) return false;
    if (*s == 'V' || *s == 'v') s++;
    unsigned long a = 0, b = 0;
    int da = 0, db = 0;
    for (; *s >= '0' && *s <= '9'; s++, da++) { a = a * 10 + (unsigned long)(*s - '0'); if (a > 65535) return false; }
    if (!da || *s++ != '.') return false;
    for (; *s >= '0' && *s <= '9'; s++, db++) { b = b * 10 + (unsigned long)(*s - '0'); if (b > 65535) return false; }
    if (!db || *s) return false;
    *major = (uint16_t)a;
    *minor = (uint16_t)b;
    return true;
}

TxpEsp txp_esp_check(const TxpInfo &ti, bool known, uint16_t major, uint16_t minor)
{
    if (!known) return TXP_ESP_UNKNOWN;
    uint16_t a = 0, b = 0;
    if (!txp_ver_parse(ti.esp_version, &a, &b)) return TXP_ESP_UNKNOWN;
    return major > a || (major == a && minor >= b) ? TXP_ESP_OK : TXP_ESP_OLDER;
}

// ---- the writer (T292 P2): a .txp made from the application of a firmware file that carries no bitstream ----------------------------------------------------------
namespace {
struct Out {
    FoFs *fs;
    void *h;
    sha256_t sha;
    bool ok;
    void put(const void *p, uint32_t n)
    {
        if (ok && n) {
            ok = fs->write(h, p, n);
            sha256_update(&sha, p, n);
        }
    }
    void le(uint32_t v) { uint8_t b[4] = { (uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16), (uint8_t)(v >> 24) }; put(b, 4); }
};

// The manifest as tools/txp_pack.py writes it: compact JSON, keys sorted. Strings are 1..63 printable ASCII, only '"' and '\\' need an escape.
struct Json {
    char *p;
    int cap, n;
    bool bad;
    void raw(const char *s) { for (; *s; s++) ch(*s); }
    void ch(char c)
    {
        if (n + 1 >= cap) { bad = true; return; }
        p[n++] = c;
    }
    void str(const char *s)
    {
        ch('"');
        for (; *s; s++) {
            if (*s == '"' || *s == '\\') ch('\\');
            ch(*s);
        }
        ch('"');
    }
    void kv(const char *k, const char *v) { str(k); ch(':'); str(v); }
    void kn(const char *k, uint32_t v) { char t[12]; snprintf(t, sizeof(t), "%u", (unsigned)v); str(k); ch(':'); raw(t); }
};
struct Stop {
    txp_progress_t cb;
    void *ctx;
    bool stopped;
};
int stop_cb(uint32_t done, uint32_t total, void *p)
{
    Stop *s = (Stop *)p;
    s->stopped = s->cb(done, total, s->ctx) != 0;
    return s->stopped;
}
}  // namespace

bool txp_text_ok(const char *s)
{
    return s && text_ok(s);
}

txp_write_t txp_write(FoFs &fs, CorSource &src, uint32_t app_off, uint32_t app_len, const TxpInfo &ti, const char *dst, txp_progress_t progress, void *ctx)
{
    uint16_t a, b;
    if (!text_ok(ti.name) || !text_ok(ti.version) || !text_ok(ti.author) || !text_ok(ti.base_product) || !text_ok(ti.base_version) || !text_ok(ti.esp_version) ||
        !txp_ver_parse(ti.esp_version, &a, &b) || (ti.esp_tested[0] && !text_ok(ti.esp_tested)) || (ti.app_commit[0] && !text_ok(ti.app_commit)) ||
        ti.nbits < 1 || ti.nbits > TXP_BITS_MAX || app_len == 0 || app_len > TXP_APP_MAX) {
        return TXW_ERR_FIELD;
    }
    char hx[65];
    Stop sp = { progress, ctx, false };
    if (!txp_sha_range(src, app_off, app_len, hx, progress ? stop_cb : 0, &sp)) {
        return sp.stopped ? TXW_ERR_CANCEL : TXW_ERR_READ;
    }
    char *const mf = g_mf;
    Json j = { mf, TXP_MANIFEST_MAX, 0, false };
    j.ch('{');
    if (ti.app_commit[0]) { j.kv("app_commit", ti.app_commit); j.ch(','); }
    j.kn("app_entry", TXP_APP_ADDR); j.ch(',');
    j.kn("app_load", TXP_APP_ADDR); j.ch(',');
    j.kv("app_sha256", hx); j.ch(',');
    j.kn("app_size", app_len); j.ch(',');
    j.kv("author", ti.author); j.ch(',');
    j.str("base"); j.ch(':'); j.ch('{'); j.kv("product", ti.base_product); j.ch(','); j.kv("version", ti.base_version); j.ch('}'); j.ch(',');
    j.str("bits"); j.ch(':'); j.ch('[');
    for (int i = 0; i < ti.nbits; i++) {
        char id[12];
        hex_lower(id, (uint32_t)ti.bits[i].idcode);                     // the board's printf writes %x in capitals; tools/txp_pack.py wants lower case
        if (i) j.ch(',');
        j.ch('{'); j.kv("idcode", id); j.ch(','); j.kv("sha256", ti.bits[i].sha); j.ch('}');
    }
    j.ch(']'); j.ch(',');
    j.kv("esp_tested", ti.esp_tested[0] ? ti.esp_tested : ti.esp_version); j.ch(',');
    j.kv("esp_version", ti.esp_version); j.ch(',');
    j.kn("format", TXP_FORMAT); j.ch(',');
    j.kv("name", ti.name); j.ch(',');
    j.kv("version", ti.version);
    j.ch('}');
    if (j.bad) {
        return TXW_ERR_FIELD;
    }
    const uint32_t mlen = (uint32_t)j.n;
    uint64_t need = 12 + 8 + (uint64_t)mlen + 8 + app_len;
    uint64_t freeb = 0;
    if (fs.free_bytes(dst, &freeb) && freeb < need) {
        return TXW_ERR_ROOM;
    }
    char tmp[FO_PATH_MAX];
    if (snprintf(tmp, sizeof(tmp), "%s.part", dst) >= (int)sizeof(tmp)) {
        return TXW_ERR_FIELD;
    }
    Out o;
    o.fs = &fs;
    o.h = fs.open_write(tmp);
    if (!o.h) {
        return TXW_ERR_WRITE;
    }
    o.ok = true;
    sha256_init(&o.sha);
    o.put("TRXTXP01", 8);
    o.le((uint32_t)(need - 12));
    o.le(1);
    o.le(mlen);
    o.put(mf, mlen);
    o.le(3);
    o.le(app_len);
    txp_write_t res = TXW_OK;
    sha256_t as;                                                        // the application as it is copied: it must be the one the manifest names
    sha256_init(&as);
    for (uint32_t done = 0; done < app_len && o.ok;) {
        uint32_t n = app_len - done > CHUNK ? CHUNK : app_len - done;
        if (!src.read(app_off + done, g_chunk, n)) {
            res = TXW_ERR_READ;
            break;
        }
        o.put(g_chunk, n);
        sha256_update(&as, g_chunk, n);
        done += n;
        if (progress && progress(done, app_len, ctx)) {
            res = TXW_ERR_CANCEL;
            break;
        }
    }
    bool closed = fs.close(o.h);
    if (res == TXW_OK && (!o.ok || !closed)) {
        res = TXW_ERR_WRITE;
    }
    if (res == TXW_OK) {
        uint8_t ah[32];
        char ax[65];
        sha256_final(&as, ah);
        sha256_hex(ah, ax);
        if (strcmp(ax, hx)) {                                           // the source read differently the second time: the file would not match its manifest
            res = TXW_ERR_VERIFY;
        }
    }
    uint8_t want[32];
    sha256_final(&o.sha, want);
    if (res == TXW_OK) {                                                // read back: the file on the medium hashes as the bytes that were handed to it
        void *r = fs.open_read(tmp);
        sha256_t c;
        sha256_init(&c);
        uint64_t total = 0;
        int k = -1;
        if (r) {
            while ((k = fs.read(r, g_chunk, CHUNK)) > 0) {
                sha256_update(&c, g_chunk, (uint32_t)k);
                total += (uint32_t)k;
            }
            fs.close(r);
        }
        uint8_t got[32];
        sha256_final(&c, got);
        if (!r || k < 0 || total != need || memcmp(got, want, 32)) {
            res = TXW_ERR_VERIFY;
        }
    }
    if (res != TXW_OK) {
        fs.remove(tmp);
        return res;
    }
    FoStat st;
    char old[FO_PATH_MAX];
    const bool had = fs.stat(dst, &st);
    if (had) {                                                          // the new file is complete and checked: the old one steps aside, and comes back if the new one cannot take its place
        if (snprintf(old, sizeof(old), "%s.old", dst) >= (int)sizeof(old) || (fs.stat(old, &st) && !fs.remove(old)) || !fs.rename(dst, old)) {
            fs.remove(tmp);
            return TXW_ERR_WRITE;
        }
    }
    if (!fs.rename(tmp, dst)) {
        fs.remove(tmp);
        if (had) {
            fs.rename(old, dst);
        }
        return TXW_ERR_WRITE;
    }
    if (had) {
        fs.remove(old);
    }
    return TXW_OK;
}

const char *txp_write_str(txp_write_t r)
{
    switch (r) {
    case TXW_OK: return "ok";
    case TXW_ERR_FIELD: return "a field of the patch is empty, too long or not plain ASCII";
    case TXW_ERR_READ: return "the application could not be read from the firmware file";
    case TXW_ERR_WRITE: return "the patch could not be written";
    case TXW_ERR_ROOM: return "there is no room for the patch on the card";
    case TXW_ERR_VERIFY: return "what was written does not read back as written";
    case TXW_ERR_CANCEL: return "cancelled";
    }
    return "?";
}
