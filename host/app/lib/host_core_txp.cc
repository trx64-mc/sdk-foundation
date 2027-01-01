#include "host_core_txp.h"
#include "host_core.h"
#include "cfw.h"
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <stdlib.h>

namespace {
CmFs *g_cm;
FoFs *g_fo;
HcTxp g_reg[HC_TXP_MAX];
int g_nreg;
bool g_loaded;
uint32_t g_seen;                    // T392 D1: the .txp names both folders listed when the registry was read
CmEntry g_ents[64];
HcTxpIo g_io;
bool g_have_io;

bool is_txp(const char *name)
{
    size_t l = strlen(name);
    return l > 4 && !strcasecmp(name + l - 4, ".txp");
}

// A checksum of the .txp names of one folder, in any order; 0 without the folder. Leaves the listing in g_ents and its count in *n.
uint32_t txp_names(const char *dir, bool old, int *n)
{
    FoStat fst;
    *n = 0;
    if (!g_fo || !g_fo->stat(dir, &fst) || !fst.dir) {
        return 0;
    }
    *n = g_cm->list(dir, g_ents, (int)(sizeof(g_ents) / sizeof(g_ents[0])));
    uint32_t sum = 0;
    for (int i = 0; i < *n; i++) {
        if (!g_ents[i].dir && is_txp(g_ents[i].name)) {
            uint32_t h = old ? 0x050c5d1fu : 0x811c9dc5u;                // FNV-1a, its start by folder
            for (const char *c = g_ents[i].name; *c; c++) {
                h = (h ^ (uint8_t)*c) * 0x01000193u;
            }
            sum += h;
        }
    }
    return sum;
}

// The patches of one folder into the registry; a name that is there already (the MultiCore folder is read first) counts once.
void load_dir(const char *dir, bool old)
{
    int n;
    g_seen += txp_names(dir, old, &n);                             // no medium or no folder: nothing is registered, nothing is listed
    static TxpInfo ti;
    for (int i = 0; i < n && g_nreg < HC_TXP_MAX; i++) {
        char as[HC_TXP_FILE_MAX + 4];                              // the patch is an entry's default config "@<file>": a name the config rule refuses cannot be offered
        if (g_ents[i].dir || !is_txp(g_ents[i].name) || strlen(g_ents[i].name) > HC_TXP_FILE_MAX) {
            continue;
        }
        snprintf(as, sizeof(as), "@%s", g_ents[i].name);
        bool dup = !config_name_ok(as);
        for (int k = 0; k < g_nreg; k++) {
            dup = dup || !strcasecmp(g_reg[k].file, g_ents[i].name);
        }
        if (dup) {
            continue;
        }
        char path[SETLOC_PATH_MAX + CONFIG_NAME_MAX + 2];
        if (snprintf(path, sizeof(path), "%s/%s", dir, g_ents[i].name) >= (int)sizeof(path)) {
            continue;
        }
        CorSource *s = hc_fs()->open(path);
        if (!s) {
            continue;
        }
        txp_result_t r = txp_probe(*s, ti);
        delete s;
        if (r != TXP_OK) {
            continue;                                              // a file that does not parse is not offered (it cannot say what it fits)
        }
        HcTxp &p = g_reg[g_nreg];
        snprintf(p.file, sizeof(p.file), "%s", g_ents[i].name);
        p.old = old;
        p.ti = ti;
        int at = g_nreg++;
        while (at > 0 && strcasecmp(g_reg[at - 1].file, g_reg[at].file) > 0) {     // insertion sort by file name
            HcTxp t = g_reg[at - 1];
            g_reg[at - 1] = g_reg[at];
            g_reg[at] = t;
            at--;
        }
    }
}

void load(void)
{
    if (g_loaded) {
        return;
    }
    g_loaded = true;
    g_nreg = 0;
    g_seen = 0;
    if (!g_cm || !hc_fs()) {
        return;
    }
    char now[SETLOC_PATH_MAX], before[SETLOC_PATH_MAX];
    snprintf(now, sizeof(now), "%s", HC_TXP_DIR);
    snprintf(before, sizeof(before), "%s", HC_TXP_DIR_OLD);
    load_dir(now, false);
    if (strcasecmp(now, before)) {
        load_dir(before, true);
    }
}
}  // namespace

void hc_txp_io(CmFs *cm, FoFs *fo)
{
    g_cm = cm;
    g_fo = fo;
    g_loaded = false;
}

void hc_txp_forget(void) { g_loaded = false; }

// T392 D1: the folders are listed again and compared with what was listed when the registry was read; no file is opened
bool hc_txp_changed(void)
{
    if (!g_loaded || !g_cm) {
        return false;
    }
    char now[SETLOC_PATH_MAX], before[SETLOC_PATH_MAX];
    snprintf(now, sizeof(now), "%s", HC_TXP_DIR);
    snprintf(before, sizeof(before), "%s", HC_TXP_DIR_OLD);
    int n;
    uint32_t sum = txp_names(now, false, &n);
    if (strcasecmp(now, before)) {
        sum += txp_names(before, true, &n);
    }
    return sum != g_seen;
}

bool hc_txp_place(void)
{
    FoStat st;
    char h[SETLOC_PATH_MAX];
    if (setloc_home(h, sizeof(h))) {
        return true;
    }
    return g_fo && g_fo->stat(setloc_sd(), &st) && st.dir;
}

bool hc_txp_media_there(bool sd_waited)
{
    FoStat st;
    char now[SETLOC_PATH_MAX], root[SETLOC_PATH_MAX];
    snprintf(now, sizeof(now), "%s", HC_TXP_DIR);
    return g_fo && setloc_volume_root(now, root, sizeof(root)) && g_fo->stat(root, &st) && st.dir && (sd_waited || (g_fo->stat(setloc_sd(), &st) && st.dir));
}

int hc_txp_n(void)
{
    load();
    return g_nreg;
}

const HcTxp &hc_txp(int i)
{
    load();
    return g_reg[i < 0 || i >= g_nreg ? 0 : i];
}

int hc_txp_find(const char *file)
{
    load();
    for (int i = 0; i < g_nreg; i++) {
        if (!strcasecmp(g_reg[i].file, file)) {
            return i;
        }
    }
    return -1;
}

bool hc_txp_path(const char *file, char *out, int cap)
{
    const int i = hc_txp_find(file);
    return snprintf(out, (size_t)cap, "%s/%s", i >= 0 && hc_txp(i).old ? HC_TXP_DIR_OLD : HC_TXP_DIR, file) < cap;
}
void hc_txp_gone(const char *file)
{
    char want[CONFIG_NAME_MAX + 1];
    snprintf(want, sizeof(want), "@%s", file);
    for (int k = 0; k < hc_cfg().n; k++) {                      // the way the delete of a config clears its default
        if (!strcasecmp(hc_cfg().e[k].defcfg, want)) {
            hc_entry_defcfg(k, "");
        }
    }
}

bool hc_txp_name(const char *name) { return is_txp(name); }
bool hc_txp_defcfg(const char *defcfg) { return config_name_patch(defcfg); }
const char *hc_txp_defcfg_file(const char *defcfg) { return hc_txp_defcfg(defcfg) ? defcfg + 1 : ""; }

// ---- which entry offers which patch ----------------------------------------------------------------------------------------------------------------
int hc_entry_patches(int i, HcPatchRow *rows, int max)
{
    load();
    int n = 0;
    if (i < 0 || i >= hc_cfg().n || !hc_efull(i) || g_nreg == 0) {
        return 0;
    }
    const char *bs = hc_ebitsha(i);
    const char *def = hc_cfg().e[i].defcfg;
    const int dreg = hc_txp_defcfg(def) ? hc_txp_find(hc_txp_defcfg_file(def)) : -1;
    for (int r = 0; r < g_nreg && n < max && n < HC_TXP_ROWS; r++) {
        const bool fit = bs[0] && txp_fits(g_reg[r].ti, bs);
        if (!fit && r != dreg) {
            continue;
        }
        if (rows) {
            HcPatchRow &p = rows[n];
            p.reg = r;
            p.grey = !fit;
            if (fit) {
                p.why[0] = 0;
            } else if (!bs[0]) {
                snprintf(p.why, sizeof(p.why), "changed: press R");
            } else {
                snprintf(p.why, sizeof(p.why), "needs %s %s", g_reg[r].ti.base_product, g_reg[r].ti.base_version);
            }
        }
        n++;
    }
    return n;
}

int hc_entry_patch_count(int i) { return hc_entry_patches(i, 0, HC_TXP_ROWS); }

// The config `def` as far as the entry's known patch rows tell (no file read, no hash): a plain config as it is, a patch when a fitting row has it.
// True when that settles it; false for a patch the rows do not know (the start then decides from the files, hc_entry_config_resolve).
static bool config_from_rows(int i, const char *def, char *out, int cap)
{
    out[0] = 0;
    if (i < 0 || i >= hc_cfg().n || !def) {
        return true;
    }
    if (!hc_txp_defcfg(def)) {
        snprintf(out, (size_t)cap, "%s", def);
        return true;
    }
    HcPatchRow rows[HC_TXP_ROWS];
    int n = hc_entry_patches(i, rows, HC_TXP_ROWS);
    for (int k = 0; k < n; k++) {
        if (!rows[k].grey && !strcasecmp(g_reg[rows[k].reg].file, hc_txp_defcfg_file(def))) {
            snprintf(out, (size_t)cap, "%s", def);
            return true;
        }
    }
    return false;
}

// T290 D10: what the boot menu's status line names, cheap enough for every cursor move: the rows only (a patch they do not know is named nothing)
void hc_entry_start_config_known(int i, char *out, int cap)
{
    if (!config_from_rows(i, i >= 0 && i < hc_cfg().n ? hc_cfg().e[i].defcfg : "", out, cap)) {
        out[0] = 0;
    }
}

void hc_entry_config_resolve(int i, const char *def, char *out, int cap)
{
    if (config_from_rows(i, def, out, cap)) {
        return;
    }
    // S4: the power-on start can come before the entry's lazy check or the registry has been through (the card or the medium shows up late, a big firmware is still being read):
    // the rows above then know nothing and the start would go plain. Decide from the files as they are now, as the start itself does (hc_patch_prepare).
    const char *file = hc_txp_defcfg_file(def);
    int r = hc_txp_find(file);
    if (r < 0) {
        hc_txp_forget();
        r = hc_txp_find(file);
    }
    if (r < 0 || !hc_is_full(hc_cfg().e[i].path)) {
        return;
    }
    char sha[65];
    if (hc_bitsha_now(hc_cfg().e[i].path, sha) && txp_fits(g_reg[r].ti, sha)) {
        snprintf(out, (size_t)cap, "%s", def);
    }
}

// ---- the base of a new patch (T292 P2) ----------------------------------------------------------------------------------------------------------------
int hc_patch_cores(int *entries, int max)
{
    int n = 0;
    CorInfo *pi = new CorInfo;
    for (int i = 0; i < hc_cfg().n && n < max; i++) {
        const EState st = hc_est(i);
        if (!(st == ES_OK || st == ES_CHANGED || st == ES_UNKNOWN)) {
            continue;
        }
        const char *path = hc_cfg().e[i].path;                      // from the files, not from the lazy check: after a reset the entries are unknown until they are looked at
        if (cfw_is_name(path)) {
            entries[n++] = i;
            continue;
        }
        const size_t l = strlen(path);
        if (l < 4 || strcasecmp(path + l - 4, ".cor") || !hc_fs()) {
            continue;
        }
        CorSource *s = hc_fs()->open(path);
        const bool ok = s && cor_probe(*s, *pi) == COR_ERR_LARGE && (pi->origin == COR_ORIGIN_FOREIGN || pi->origin == COR_ORIGIN_BACKUP);
        delete s;
        if (ok) {
            entries[n++] = i;
        }
    }
    delete pi;
    return n;
}

static bool patch_base(CfwInfo &ci, int entry, TxpBit *bit, char *product, int pcap, char *version, int vcap, const char **why)
{
    static char w[96];
    *why = w;
    product[0] = version[0] = 0;
    if (entry < 0 || entry >= hc_cfg().n || !hc_fs()) {
        snprintf(w, sizeof(w), "that entry is not in the boot menu any more");
        return false;
    }
    const char *path = hc_cfg().e[entry].path;
    CorSource *s = hc_fs()->open(path);
    if (!s || cfw_probe(*s, cfw_host_idcode(), ci) != CFW_OK) {
        delete s;
        snprintf(w, sizeof(w), "the firmware %s cannot be read", hc_cfg().e[entry].name);
        return false;
    }
    if (cfw_is_name(path) || !ci.from_cor) {
        cfw_read_self(*s, ci);
    }
    delete s;
    char sha[65];
    if (!hc_bitsha_now(path, sha)) {
        snprintf(w, sizeof(w), "the bitstream of %s could not be read", hc_cfg().e[entry].name);
        return false;
    }
    memset(bit, 0, sizeof(*bit));
    bit->idcode = ci.idcode;
    memcpy(bit->sha, sha, 65);
    const char *nm = ci.self_name[0] ? ci.self_name : (ci.from_cor ? ci.name : "");
    snprintf(product, (size_t)pcap, "%s", nm);
    snprintf(version, (size_t)vcap, "%s", ci.self_ver);
    const size_t vl = strlen(version), pl = strlen(product);
    if (vl && pl > vl + 1 && !strcmp(product + pl - vl, version) && product[pl - vl - 1] == ' ') {
        product[pl - vl - 1] = 0;                                    // "Commodore 1.2.1" names its version twice
    }
    return true;
}

bool hc_patch_base(int entry, TxpBit *bit, char *product, int pcap, char *version, int vcap, const char **why)
{
    CfwInfo *ci = new CfwInfo;                                       // on the heap: no static for the 300 bytes
    const bool r = patch_base(*ci, entry, bit, product, pcap, version, vcap, why);
    delete ci;
    return r;
}

void hc_patch_file_name(const char *source_path, char *out, int cap)
{
    const char *b = strrchr(source_path, '/');
    b = b ? b + 1 : source_path;
    int n = 0;
    const int max = HC_TXP_FILE_MAX - 4;
    const char *end = strrchr(b, '.');
    if (!end || end == b) {
        end = b + strlen(b);
    }
    for (const char *p = b; p < end && n < max && n + 1 < cap - 4; p++) {
        const char c = *p;
        const bool ok = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '-' || c == '_' || (c == '.' && n > 0);
        out[n++] = ok ? c : '_';
    }
    if (n == 0) {
        out[n++] = 'p';
    }
    snprintf(out + n, (size_t)(cap - n), ".txp");
}

void hc_patch_name_version(const char *source_path, char *name, int ncap, char *version, int vcap)
{
    const char *b = strrchr(source_path, '/');
    b = b ? b + 1 : source_path;
    char stem[96];
    snprintf(stem, sizeof(stem), "%s", b);
    char *dot = strrchr(stem, '.');
    if (dot) {
        *dot = 0;
    }
    name[0] = version[0] = 0;
    for (char *p = stem; *p; p++) {
        if ((*p == '-' || *p == '_') && p[1] >= '0' && p[1] <= '9') {
            *p = 0;
            snprintf(version, (size_t)vcap, "%s", p + 1);
            break;
        }
    }
    snprintf(name, (size_t)ncap, "%s", stem);
}

void hc_entry_start_config(int i, char *out, int cap)
{
    hc_entry_config_resolve(i, i >= 0 && i < hc_cfg().n ? hc_cfg().e[i].defcfg : "", out, cap);
}

int hc_boot_target(char *cfgout, int cap)
{
    const BootCfg &c = hc_cfg();
    cfgout[0] = 0;
    if (c.boot == BOOT_MENU) {
        return -1;
    }
    if (c.boot == BOOT_LAST) {
        int i = bootcfg_last_index(&c);
        hc_entry_config_resolve(i, c.last_cfg, cfgout, cap);        // the config it started with, as recorded ("" = none: no auto config either)
        return i;
    }
    if (c.def >= 0 && c.def < c.n) {
        hc_entry_start_config(c.def, cfgout, cap);
        return c.def;
    }
    return -1;
}

const char *hc_boot_wanted_config(void)
{
    const BootCfg &c = hc_cfg();
    if (c.boot == BOOT_LAST) {
        return c.last_cfg;
    }
    return c.def >= 0 && c.def < c.n ? c.e[c.def].defcfg : "";
}

// ---- the start --------------------------------------------------------------------------------------------------------------------------------------
bool hc_patch_prepare(const char *entry_path, const char *file, TxpInfo *ti, char *path, int pcap, const char **why)
{
    static char w[96];
    *why = w;
    if (!hc_txp_path(file, path, pcap)) {
        snprintf(w, sizeof(w), "the patch's file name is too long");
        return false;
    }
    CorSource *s = hc_fs() ? hc_fs()->open(path) : 0;
    if (!s) {
        snprintf(w, sizeof(w), "the patch %s is not in the patches folder any more", file);
        return false;
    }
    txp_result_t r = txp_probe(*s, *ti);
    delete s;
    if (r != TXP_OK) {
        snprintf(w, sizeof(w), "%s: %s", file, txp_result_str(r));
        return false;
    }
    if (!hc_is_full(entry_path)) {
        snprintf(w, sizeof(w), "a patch starts a full firmware only");
        return false;
    }
    // T297 D14: the application was hashed once, when the patch was registered (host_core_flow_fileops.cc); a start does not read or hash it again
    char sha[65];
    if (!hc_bitsha_now(entry_path, sha)) {
        snprintf(w, sizeof(w), "the firmware's bitstream could not be read to compare it with the patch");
        return false;
    }
    if (!txp_fits(*ti, sha)) {
        snprintf(w, sizeof(w), "%s %s needs %s %s: this firmware is another one", ti->name, ti->version, ti->base_product, ti->base_version);
        return false;
    }
    *why = 0;
    return true;
}

// ---- the ESP32 ------------------------------------------------------------------------------------------------------------------------------------
namespace {
struct Ack {
    char sha[65];
    uint16_t major, minor;
    bool anyver;                                  // D21: the Y was given while the module's version could not be read ("ack|<sha>|*")
};
Ack g_ack[HC_TXP_MAX];
int g_nack;
bool g_ack_loaded, g_ack_bad;                      // bad: the file is there and could not be read: it is tried again, and not written over

void ack_load(void)
{
    if (g_ack_loaded) {
        return;
    }
    g_ack_loaded = true;
    g_nack = 0;
    static char buf[HC_TXP_MAX * 96 + 64];
    int n = g_have_io && g_io.load ? g_io.load(buf, (int)sizeof(buf) - 1) : -1;
    g_ack_bad = n < -1;
    g_ack_loaded = !g_ack_bad;
    if (n <= 0) {
        return;
    }
    buf[n] = 0;
    for (char *l = strtok(buf, "\n"); l && g_nack < HC_TXP_MAX; l = strtok(0, "\n")) {
        char *a = strchr(l, '|');
        char *b = a ? strchr(a + 1, '|') : 0;
        if (strncmp(l, "ack", 3) || !a || !b || b - a - 1 != 64) {
            continue;
        }
        Ack &k = g_ack[g_nack];
        memcpy(k.sha, a + 1, 64);
        k.sha[64] = 0;
        k.anyver = false;
        if (!strcmp(b + 1, "*")) {                // D21; the older lines "ack|<sha>|<major>.<minor>" load as they did
            k.major = k.minor = 0;
            k.anyver = true;
            g_nack++;
        } else if (txp_ver_parse(b + 1, &k.major, &k.minor)) {
            g_nack++;
        }
    }
}

bool ack_has(const char *sha, uint16_t major, uint16_t minor)
{
    ack_load();
    for (int i = 0; i < g_nack; i++) {
        if (!strcmp(g_ack[i].sha, sha) && !g_ack[i].anyver && g_ack[i].major == major && g_ack[i].minor == minor) {
            return true;
        }
    }
    return false;
}

// D21: any Y for this patch (a version or "*"); used when the module's version cannot be read at this moment
bool ack_has_any(const char *sha)
{
    ack_load();
    for (int i = 0; i < g_nack; i++) {
        if (!strcmp(g_ack[i].sha, sha)) {
            return true;
        }
    }
    return false;
}

bool ack_has_unread(const char *sha)
{
    ack_load();
    for (int i = 0; i < g_nack; i++) {
        if (!strcmp(g_ack[i].sha, sha) && g_ack[i].anyver) {
            return true;
        }
    }
    return false;
}

bool ack_save(void)
{
    static char buf[HC_TXP_MAX * 96 + 64];
    if (g_ack_bad) {
        return false;
    }
    int n = 0;
    for (int i = 0; i < g_nack; i++) {
        if (g_ack[i].anyver) {
            n += snprintf(buf + n, sizeof(buf) - (size_t)n, "ack|%s|*\n", g_ack[i].sha);
        } else {
            n += snprintf(buf + n, sizeof(buf) - (size_t)n, "ack|%s|%u.%u\n", g_ack[i].sha, (unsigned)g_ack[i].major, (unsigned)g_ack[i].minor);
        }
    }
    return g_have_io && g_io.save && g_io.save(buf, n);
}
}  // namespace

void hc_txp_install(const HcTxpIo *io)
{
    g_have_io = io != 0;
    if (io) {
        g_io = *io;
    }
    g_ack_loaded = false;
}

void hc_patch_esp(const char *file, HcEspAsk *out)
{
    memset(out, 0, sizeof(*out));
    int r = hc_txp_find(file);
    if (r < 0) {
        return;
    }
    const TxpInfo &ti = g_reg[r].ti;
    uint16_t a = 0, b = 0;
    out->known = g_have_io && g_io.esp_version && g_io.esp_version(&a, &b);
    out->major = a;
    out->minor = b;
    snprintf(out->needs, sizeof(out->needs), "%s", ti.esp_version);
    snprintf(out->tested, sizeof(out->tested), "%s", ti.esp_tested);
    snprintf(out->name, sizeof(out->name), "%s %s", ti.name, ti.version);
    if (txp_esp_check(ti, out->known, a, b) == TXP_ESP_OK) {
        return;
    }
    // D16: a known version asks unless this pair was answered Y; D21: a version that cannot be read now asks only for a patch that never had a Y
    out->ask = out->known ? !ack_has(ti.app_sha, a, b) : !ack_has_any(ti.app_sha);
}

int hc_patch_esp_answer(const char *file, bool yes)
{
    int r = hc_txp_find(file);
    if (!yes || r < 0) {
        return HCR_OK;                                              // no: nothing is remembered, the next start asks again
    }
    HcEspAsk q;
    hc_patch_esp(file, &q);
    if (q.known ? ack_has(g_reg[r].ti.app_sha, q.major, q.minor) : ack_has_unread(g_reg[r].ti.app_sha)) {
        return HCR_OK;                                              // known already: nothing to write
    }
    if (g_ack_bad) {
        return HCR_SAVE_FAILED;
    }
    if (g_nack >= HC_TXP_MAX) {
        memmove(&g_ack[0], &g_ack[1], sizeof(Ack) * (HC_TXP_MAX - 1));          // the oldest pair goes
        g_nack = HC_TXP_MAX - 1;
    }
    Ack &k = g_ack[g_nack++];
    snprintf(k.sha, sizeof(k.sha), "%s", g_reg[r].ti.app_sha);
    k.major = q.known ? q.major : 0;
    k.minor = q.known ? q.minor : 0;
    k.anyver = !q.known;                                            // D21: a Y while the version could not be read is remembered for the patch
    return ack_save() ? HCR_OK : HCR_SAVE_FAILED;
}

bool hc_entry_default_asks(int i)
{
    char cfg[CONFIG_NAME_MAX + 1];
    hc_entry_start_config(i, cfg, sizeof(cfg));
    return hc_config_asks(cfg);
}

bool hc_config_asks(const char *cfg)
{
    if (!hc_txp_defcfg(cfg)) {
        return false;
    }
    HcEspAsk q;
    hc_patch_esp(hc_txp_defcfg_file(cfg), &q);
    return q.ask;
}
