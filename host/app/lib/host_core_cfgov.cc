#include "host_core_cfgov.h"
#include "host_core.h"
#include "host_core_webcfg.h"
#include "hostkeys.h"
#include "host_core_flow_wifi.h"
#include "host_core_flow.h"
#include "listwin.h"
#include "cfw.h"
#include "setloc.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

namespace {
CmFs *g_cm;
FoFs *g_fo;
HcCfgOv g_ov;
CmEntry g_ents[CONFIG_DIR_ENTRIES];                // T307 D5: a listing of configs/ holds CONFIGS_MAX configs and what lies beside them, as the core app's

struct Cached {
    char path[200];
    int n;
    uint32_t gen;
    bool seeded;                   // T229 Q3: the count came out of the row cache and was not listed in this generation: the background pass counts it again
};
// T347 D6: BOOT_MAX + 4 records of 200 bytes and more: from the heap at the first use; a failed allocation leaves a small table that recounts more often
Cached g_cache_fb[8];
Cached *g_cache_p;
int g_cache_n;
Cached *cache_tab()
{
    if (!g_cache_p) {
        g_cache_p = (Cached *)calloc(BOOT_MAX + 4, sizeof(Cached));
        g_cache_n = g_cache_p ? BOOT_MAX + 4 : 0;
        if (!g_cache_p) {
            g_cache_p = g_cache_fb;
            g_cache_n = (int)(sizeof(g_cache_fb) / sizeof(g_cache_fb[0]));
        }
    }
    return g_cache_p;
}
#define g_cache (cache_tab())
int g_ncache;
uint32_t g_gen = 1;

// One listing of both folders of a core into `l` (S2, S10: the same configlist.cc the core app uses).
bool read_list(const char *cor_path, char *dir, int dcap, ConfigList *l)
{
    configlist_clear(l);
    if (!g_cm || !config_core_dir(cor_path, dir, dcap)) {
        return false;
    }
    for (int pass = 0; pass < 2; pass++) {
        char d[220];
        if (!config_dir_path(dir, pass == 1, d, sizeof(d))) {
            continue;
        }
        int n = g_cm->list(d, g_ents, (int)(sizeof(g_ents) / sizeof(g_ents[0])));
        if (pass == 0 && n > 0 && g_fo) {
            // an interrupted save of the core application (X.bak without X.cfg, leftover X.tmp) is put right before the list is made
            struct G { static const char *get(void *, int i, bool *dd) { *dd = g_ents[i].dir; return g_ents[i].name; } };
            static ConfigFix fix;
            configlist_fix_plan(&fix, n, G::get, 0);
            bool changed = false;
            for (int i = 0; i < fix.n; i++) {
                char from[300], to[300];
                snprintf(from, sizeof(from), "%s/%s", d, fix.act[i].file);
                snprintf(to, sizeof(to), "%s/%s", d, fix.act[i].to);
                changed |= fix.act[i].recover ? g_fo->rename(from, to) : g_fo->remove(from);
            }
            if (changed) {
                n = g_cm->list(d, g_ents, (int)(sizeof(g_ents) / sizeof(g_ents[0])));
            }
        }
        for (int i = 0; i < n; i++) {
            configlist_add(l, g_ents[i].name, g_ents[i].dir, pass == 1);
        }
    }
    configlist_sort(l);
    return true;
}

void setmsg(const char *m, int tone)
{
    snprintf(g_ov.msg, sizeof(g_ov.msg), "%s", m);
    g_ov.msgtone = tone;
}

// T304 (coordinator, R6): the first row of a firmware file (.cfw, .ue2): it has no configs; the row starts it with the settings the seesaw keeps for it
#define FW_ROW0 "Start with its settings"
#define FW_ROW0_NOTE "The settings it had when it last ran (the first time: those in the flash)."   // the note line holds about 80 characters

int rows_total(void) { return g_ov.l.n + g_ov.np + (g_ov.fw ? 1 : 2) + (g_ov.gideon ? 2 : 0); }   // No config, configs, patches, the safe row (not for a foreign firmware), the take-over row (T382) and the defaults row (T304)
int safe_row(void) { return g_ov.fw ? -1 : g_ov.l.n + g_ov.np + 1; }                                 // T224 D1: after the patches (a firmware file has none)
int defaults_row(void) { return g_ov.gideon ? rows_total() - 1 : -1; }                                // T304 D3: the last row of a stock firmware
int take_row(void) { return g_ov.gideon ? rows_total() - 2 : -1; }                                    // T382 D3: above it
#define TAKE_ROW "Take over settings from ..."
#define TAKE_NONE "No other stock firmware in the boot menu has settings yet."

const HcTakeIo *g_take;

// The version of an open firmware file and whether it is a stock firmware (cor: as stock_cor; ci: what it says of itself)
bool read_fw(CorSource &s, const char *path, HcTakeFw *f)
{
    static CorInfo co;
    const bool cor = !cfw_is_name(path);
    if (cor && (cor_probe(s, co) != COR_ERR_LARGE || (co.origin != COR_ORIGIN_FOREIGN && co.origin != COR_ORIGIN_BACKUP))) {
        return false;
    }
    if (cfw_probe(s, cfw_host_idcode(), f->ci) != CFW_OK || !cfw_read_self(s, f->ci)) {
        f->ci.self_name[0] = f->ci.self_ver[0] = 0;
    }
    if (f->ci.self_ver[0]) {
        snprintf(f->ver, sizeof(f->ver), "%s", f->ci.self_ver);
    } else if (cor && strncmp(co.version, "bit ", 4) && strcmp(co.version, "unknown")) {      // the panel's rule (host_core_rows.cc): a bitstream's date is no version
        snprintf(f->ver, sizeof(f->ver), "%s", co.version);
    }
    return true;
}

// "<name> <version>" in cap characters, the name cut (with "...") and not the version; a name that says the version and fits does not say it twice
void name_ver(const HcTakeFw &f, char *out, int cap)
{
    int n = (int)strlen(f.name);
    const int v = f.ver[0] && (n > cap - 1 || !strstr(f.name, f.ver)) ? (int)strlen(f.ver) + 1 : 0;
    const bool cut = n > cap - 1 - v;
    if (cut) {
        n = cap - 1 - v - 3 > 0 ? cap - 1 - v - 3 : 0;      // a version that fills the place alone ("3.16-6-ga7c16e895" in 20 characters)
        while (n > 0 && f.name[n - 1] == ' ') {
            n--;
        }
    }
    memcpy(out, f.name, (size_t)n);                      // cut by hand: the RISC-V image's printf ignores a precision
    snprintf(out + n, (size_t)(cap - n), "%s%s%s", cut ? "..." : "", v ? " " : "", v ? f.ver : "");
}

// "<version>  /Usb0/...<end of the path> (<no>)" in cap characters (40 or more): the medium and the end of the path stay; a version that leaves the path less than 24 goes
void path_ver(const HcTakeFw &f, char *out, int cap)
{
    char no[8] = "";
    if (f.no) {
        snprintf(no, sizeof(no), " (%d)", f.no);
    }
    const int l = (int)strlen(f.path), all = cap - 1 - (int)strlen(no);
    int v = f.ver[0] ? (int)strlen(f.ver) + 2 : 0, m = 1 + setloc_volume_len(f.path + 1);
    v = l > all - v && all - v < 24 ? 0 : v;
    m = m > 12 ? 12 : m;
    const int room = all - v;
    snprintf(out, (size_t)cap, "%s%s", v ? f.ver : "", v ? "  " : "");
    if (l <= room) {
        snprintf(out + v, (size_t)(cap - v), "%s%s", f.path, no);
    } else {
        memcpy(out + v, f.path, (size_t)m);
        snprintf(out + v + m, (size_t)(cap - v - m), "/...%s%s", f.path + l - (room - m - 4), no);
    }
}

// T304 D3: a stock firmware as a large .cor: its manifest says origin foreign or backup (with a .cfw/.ue2, D4: the files the legacy start treats as a stock firmware, cfw_vendor)
bool stock_cor(const char *path)
{
    StartFs *fs = hc_fs();
    CorSource *s = fs && !cfw_is_name(path) ? fs->open(path) : 0;
    if (!s) {
        return false;
    }
    static CorInfo ci;
    const bool r = cor_probe(*s, ci) == COR_ERR_LARGE && (ci.origin == COR_ORIGIN_FOREIGN || ci.origin == COR_ORIGIN_BACKUP);
    delete s;
    return r;
}

// The line under the overlay for the start rows: the safe row, the defaults row, and the first row of a firmware file (T304, R6)
void row_note(void)
{
    if (g_ov.open && g_ov.fw && g_ov.cur == 0) {
        setmsg(FW_ROW0_NOTE, HCT_MUTED);
    } else if (hc_cfgov_on_safe()) {
        setmsg("This start only: Auto picture, Integer scale, no smoothing.", HCT_MUTED);
    } else if (hc_cfgov_on_defaults()) {
        setmsg("The firmware starts with its own defaults; they become its settings.", HCT_MUTED);
    } else if (hc_cfgov_on_take()) {
        if (g_ov.src < 0) {
            HcTakeFw *f = new HcTakeFw;
            g_ov.src = hc_cfgov_take_paths(f, 1) > 0;
            delete f;
        }
        setmsg(g_ov.src ? "Copies the settings of another stock firmware into this one, once." : TAKE_NONE, HCT_MUTED);
    }
}

void window(void)
{
    listwin_fix(g_ov.cur, rows_total(), HC_CFGOV_ROWS, &g_ov.top);       // T209 D3: the same 2-row margin as the other lists
}

// "<name> <version>" of the patch (D14): two versions side by side stay apart
void patch_label(const HcTxp &p, char *out, int cap) { snprintf(out, (size_t)cap, "%s %s", p.ti.name, p.ti.version); }

// The boot.cfg entry a path belongs to (a patch row needs the entry's bitstream hash); -1 when the file is not in the boot menu.
int entry_of(const char *path, int entry) { return entry >= 0 ? entry : hc_in_menu(path); }

// Every boot.cfg entry of the core in `dir` whose default is `from` gets `to` ("" clears it).
void follow_default(const char *dir, const char *from, const char *to)
{
    const BootCfg &c = hc_cfg();
    for (int i = 0; i < c.n; i++) {
        char d[200];
        if (c.e[i].defcfg[0] && !strcmp(c.e[i].defcfg, from) && config_core_dir(c.e[i].path, d, sizeof(d)) && !strcmp(d, dir)) {
            hc_entry_defcfg(i, to);
        }
    }
    int li = bootcfg_last_index(&c);                     // T290 D8: Last starts the core with the config it was recorded with: that one follows too
    char d[200];
    if (li >= 0 && config_core_dir(c.e[li].path, d, sizeof(d)) && !strcmp(d, dir)) {
        hc_last_follow(from, to);
    }
}

// T389: the overlay's keys call the operations config.*, for its entry or for a file that is not in the boot menu
int ov_call(const char *op, const char *b, const char *c, char *msg, int n)
{
    return g_ov.entry >= 0 ? hostops_board_entry(op, g_ov.entry, msg, n, b, c) : hostops_board(op, msg, n, g_ov.path, b, c);
}

// A config was renamed, deleted or made: the auto config and the list as they are now
void ov_read(void)
{
    snprintf(g_ov.def, sizeof(g_ov.def), "%s", g_ov.entry >= 0 && g_ov.entry < hc_cfg().n ? hc_cfg().e[g_ov.entry].defcfg : "");
    read_list(g_ov.path, g_ov.dir, sizeof(g_ov.dir), &g_ov.l);
}
}

void hc_cfgov_io(CmFs *cm, FoFs *fo)
{
    g_cm = cm;
    g_fo = fo;
    hc_txp_io(cm, fo);
    g_ncache = 0;
    g_gen++;
    memset(&g_ov, 0, sizeof(g_ov));
}

void hc_cfgov_forget(void)
{
    g_gen++;
    hc_txp_forget();
}

int hc_cfgov_count(const char *cor_path)
{
    for (int i = 0; i < g_ncache; i++) {
        if (g_cache[i].gen == g_gen && !strcmp(g_cache[i].path, cor_path)) {
            return g_cache[i].n;
        }
    }
    static ConfigList l;
    char dir[200];
    int n = read_list(cor_path, dir, sizeof(dir), &l) ? l.n : 0;
    n += hc_entry_patch_count(hc_in_menu(cor_path));      // T271: the patches the entry offers count with its configs
    int at = -1;
    for (int i = 0; i < g_ncache; i++) {
        if (!strcmp(g_cache[i].path, cor_path)) {
            at = i;
        }
    }
    if (at < 0) {
        if (g_ncache >= (cache_tab(), g_cache_n)) {
            g_ncache = 0;
        }
        at = g_ncache++;
    }
    snprintf(g_cache[at].path, sizeof(g_cache[at].path), "%s", cor_path);
    g_cache[at].n = n;
    g_cache[at].gen = g_gen;
    g_cache[at].seeded = false;
    return n;
}

int hc_cfgov_nconfigs(int entry, const char *cor_path)
{
    const int n = hc_cfgov_count(cor_path) - hc_entry_patch_count(entry);      // the count holds the patches the entry offers (the overlay lists them), the badge counts configs
    return n < 0 ? 0 : n;
}

bool hc_cfgov_peek(const char *cor_path, int *n)
{
    for (int i = 0; i < g_ncache; i++) {
        if (g_cache[i].gen == g_gen && !strcmp(g_cache[i].path, cor_path)) {
            *n = g_cache[i].n;
            return true;
        }
    }
    return false;
}

void hc_cfgov_seed(const char *cor_path, int n)
{
    if (n < 0) {
        return;
    }
    int at = -1;
    for (int i = 0; i < g_ncache; i++) {
        if (!strcmp(g_cache[i].path, cor_path)) {
            at = i;
        }
    }
    if (at < 0) {
        if (g_ncache >= (cache_tab(), g_cache_n)) {
            return;
        }
        at = g_ncache++;
    }
    snprintf(g_cache[at].path, sizeof(g_cache[at].path), "%s", cor_path);
    g_cache[at].n = n;
    g_cache[at].gen = g_gen;
    g_cache[at].seeded = true;
}

// One seeded count is listed again (the folders may have changed since the file was made: the core application, FTP or a PC write there). One call = one core's two folders.
bool hc_cfgov_recount_step(int *idx, bool *changed)
{
    const BootCfg &c = hc_cfg();
    for (int k = 0; k < c.n; k++) {
        for (int i = 0; i < g_ncache; i++) {
            if (!g_cache[i].seeded || g_cache[i].gen != g_gen || strcmp(g_cache[i].path, c.e[k].path)) {
                continue;
            }
            static ConfigList l;
            char dir[200];
            const bool ok = read_list(g_cache[i].path, dir, sizeof(dir), &l);
            const int n = (ok ? l.n : 0) + hc_entry_patch_count(k);
            g_cache[i].seeded = false;
            *idx = k;
            *changed = n != g_cache[i].n;
            g_cache[i].n = n;
            return true;
        }
    }
    return false;
}

bool hc_cfgov_open(const char *cor_path, const char *title, int entry, bool browse)
{
    if (hc_txp_changed()) {
        hc_cfgov_forget();                                  // T392 D1: a patch file came or went unseen: the patches and the counts are read again
    }
    HcCfgOv o;
    memset(&o, 0, sizeof(o));
    const bool folder = read_list(cor_path, o.dir, sizeof(o.dir), &o.l);         // T224 D1: a core with no config (or no folder) opens too, the last row is the rescue start
    o.can_new = folder && !cfw_is_name(cor_path);
    o.open = true;
    o.entry = entry;
    o.fw = cfw_is_name(cor_path);
    o.gideon = o.fw || stock_cor(cor_path);                 // T304 D3, D4: every start that writes the config store has the defaults row
    {
        HcPatchRow pr[HC_TXP_ROWS];                          // T271 D12: the registered patches this entry's bitstream fits
        int np = hc_entry_patches(entry_of(cor_path, entry), pr, HC_TXP_ROWS);
        for (int k = 0; k < np; k++) {
            o.prow[o.np] = (uint8_t)pr[k].reg;
            o.pgrey[o.np] = pr[k].grey;
            snprintf(o.pwhy[o.np], sizeof(o.pwhy[0]), "%s", pr[k].why);
            o.np++;
        }
    }
    o.src = -1;
    o.browse = browse;
    snprintf(o.path, sizeof(o.path), "%s", cor_path);
    snprintf(o.title, sizeof(o.title), "%s", title);
    for (int n = (int)strlen(o.title); n > 0 && o.title[n - 1] == ' '; n--) {
        o.title[n - 1] = 0;                             // a padded entry name left a wide gap before " - start with" (UX review, ue2emu)
    }
    if (entry >= 0 && entry < hc_cfg().n) {
        snprintf(o.def, sizeof(o.def), "%s", hc_cfg().e[entry].defcfg);
    }
    int d = o.def[0] ? configlist_find(&o.l, o.def) : -1;
    for (int k = 0; d < 0 && hc_txp_defcfg(o.def) && k < o.np; k++) {
        if (!o.pgrey[k] && !strcasecmp(hc_txp(o.prow[k]).file, hc_txp_defcfg_file(o.def))) {
            d = o.l.n + k;
        }
    }
    o.cur = d >= 0 ? d + 1 : 0;                         // D14: the cursor opens on the default config (or patch), else on "No config"
    g_ov = o;
    row_note();                                         // T304 (R6): a firmware file opens on its first row, which has a note
    window();
    return true;
}

void hc_cfgov_close(void) { g_ov.open = false; g_ov.ask = 0; }
const HcCfgOv &hc_cfgov(void) { return g_ov; }
bool hc_cfgov_is_open(void) { return g_ov.open; }

void hc_cfgov_disarm(void)
{
    if (g_ov.ask) {
        g_ov.ask = 0;
        g_ov.msg[0] = 0;
    }
}

void hc_cfgov_move(int dir)
{
    hc_cfgov_disarm();
    g_ov.msg[0] = 0;
    int c = g_ov.cur + dir;
    if (c >= 0 && c <= rows_total() - 1) {
        g_ov.cur = c;
    }
    row_note();
    window();
}

bool hc_cfgov_paged(void) { return rows_total() > HC_CFGOV_ROWS; }

// T296: a page of the overlay's rows
// T348 D1: `pages` pages (negative: up) one after the other
void hc_cfgov_page(int pages)
{
    hc_cfgov_disarm();
    g_ov.msg[0] = 0;
    for (int i = 0; i < (pages < 0 ? -pages : pages); i++) {
        listwin_page(&g_ov.cur, &g_ov.top, rows_total(), HC_CFGOV_ROWS, pages < 0 ? -1 : 1);
    }
    row_note();
    window();
}

void hc_cfgov_say(const char *msg, int tone) { setmsg(msg, tone); }
bool hc_cfgov_on_patch(void) { return g_ov.open && g_ov.cur > g_ov.l.n && g_ov.cur <= g_ov.l.n + g_ov.np; }
bool hc_cfgov_patch_grey(void) { return hc_cfgov_on_patch() && g_ov.pgrey[g_ov.cur - 1 - g_ov.l.n]; }

const char *hc_cfgov_cur_name(void)
{
    static char pn[CONFIG_NAME_MAX + 1];
    if (hc_cfgov_on_patch()) {
        snprintf(pn, sizeof(pn), "@%s", hc_txp(g_ov.prow[g_ov.cur - 1 - g_ov.l.n]).file);
        return pn;
    }
    return g_ov.cur > 0 && g_ov.cur <= g_ov.l.n ? g_ov.l.name[g_ov.cur - 1] : "";
}
bool hc_cfgov_on_safe(void) { return g_ov.open && g_ov.cur == safe_row(); }
bool hc_cfgov_on_defaults(void) { return g_ov.open && g_ov.cur == defaults_row(); }
bool hc_cfgov_on_take(void) { return g_ov.open && g_ov.cur == take_row(); }

// ---- T382: the settings of another stock firmware -----------------------------------------------------------------------------------------------------------------------
void hc_cfgov_take_io(const HcTakeIo *io) { g_take = io; }

bool hc_cfgov_take_ready(void)
{
    if (g_ov.src < 1) {
        setmsg(TAKE_NONE, HCT_WARN);
    }
    return g_ov.src > 0;
}

int hc_cfgov_take_paths(HcTakeFw *out, int max, bool *more)
{
    const BootCfg &c = hc_cfg();
    char last[200] = "";
    int n = 0;
    if (more) {
        *more = false;
    }
    if (!g_take) {
        return 0;
    }
    g_take->last(last, sizeof(last));
    for (int pass = 0; pass < 2; pass++) {               // the firmware that ran last, then the others in the order of the boot menu
        for (int i = 0; i < c.n; i++) {
            const char *p = c.e[i].path;
            bool take = (last[0] && !strcasecmp(p, last)) == (pass == 0) && strcasecmp(p, g_ov.path);
            for (int k = 0; take && k < n; k++) {
                take = strcasecmp(p, out[k].path) != 0;  // two entries of one file have one set of settings
            }
            if (!take || !g_take->has(last, p)) {
                continue;
            }
            if (n == max) {
                *more = true;
                return n;
            }
            memset(&out[n], 0, sizeof(out[n]));
            snprintf(out[n].path, sizeof(out[n].path), "%s", p);
            snprintf(out[n].name, sizeof(out[n].name), "%s", c.e[i].name);
            if (++n == max && !more) {
                return n;
            }
        }
    }
    return n;
}

bool hc_cfgov_take_read(HcTakeFw *f)
{
    CorSource *s = hc_fs() ? hc_fs()->open(f->path) : 0;
    if (!s) {
        return true;                                     // its medium is out: it ran last, its settings are in the flash; no version is said
    }
    const bool r = read_fw(*s, f->path, f);
    delete s;
    return r;
}

void hc_cfgov_take_labels(HcTakeFw *f, int n)
{
    for (int i = 0; i < n; i++) {
        name_ver(f[i], f[i].label, sizeof(f[i].label));
        f[i].twice = false;
        f[i].no = 0;
    }
    for (int i = 0; i < n; i++) {
        for (int k = 0; k < i; k++) {
            if (!strcmp(f[k].label, f[i].label)) {
                f[k].twice = f[i].twice = true;
            }
        }
    }
    for (int i = 0; i < n; i++) {
        if (f[i].twice) {                                // two rows that read the same: the version, the medium and the end of the path tell them apart
            path_ver(f[i], f[i].label, sizeof(f[i].label));
        }
    }
    for (int i = 0; i < n; i++) {                        // ... or a number
        int same = 0, before = 0;
        for (int k = 0; k < n; k++) {
            const bool eq = k != i && !strcmp(f[k].label, f[i].label);
            same += eq;
            before += eq && k < i;
        }
        f[i].no = (uint8_t)(same ? before + 1 : 0);
    }
    for (int i = 0; i < n; i++) {
        if (f[i].no) {
            path_ver(f[i], f[i].label, sizeof(f[i].label));
        }
    }
}

void hc_cfgov_take_target(HcTakeFw *f)
{
    memset(f, 0, sizeof(*f));
    snprintf(f->path, sizeof(f->path), "%s", g_ov.path);
    snprintf(f->name, sizeof(f->name), "%s", g_ov.title);
    hc_cfgov_take_read(f);
}

void hc_cfgov_take_ask(const HcTakeFw &src, const HcTakeFw &dst, HcTakeAsk *a)
{
    char s[68], d[68];                                   // with "From: " in front two lines of the page (wrap_page), wherever the first one breaks: the page holds the warning, too
    name_ver(src, s, sizeof(s));
    name_ver(dst, d, sizeof(d));
    const bool same = !strcmp(s, d);
    if (same || src.twice) {                             // the names do not say which: the paths do
        path_ver(src, s, sizeof(s));
    }
    if (same) {
        path_ver(dst, d, sizeof(d));
    }
    if (!strcmp(s, d)) {                                 // the same medium and the same end: the paths differ in front
        snprintf(s, sizeof(s), "%s", src.path);
        snprintf(d, sizeof(d), "%s", dst.path);
    }
    a->n = 0;
    const auto add = [a](int tone, const char *before, const char *what, const char *after) {
        snprintf(a->line[a->n], sizeof(a->line[0]), "%s%s%s", before, what, after);
        a->tone[a->n++] = (uint8_t)tone;
    };
    add(HCT_INK, "From: ", s, "");
    add(HCT_INK, "To: ", d, "");
    add(HCT_INK, "Its own settings are replaced.", "", "");
    const char *fs = cfw_family(src.ci), *fd = cfw_family(dst.ci);
    if (fs[0] && fd[0] && strcmp(fs, fd)) {
        char t[40];
        snprintf(t, sizeof(t), "%s to %s", fs, fd);
        add(HCT_WARN, "", t, " firmware: some settings may not fit.");
    } else if (cfw_older(dst.ci, src.ci)) {
        add(HCT_WARN, "To an older version: some settings may not fit.", "", "");
    }
}

bool hc_cfgov_stock(const char *path) { return cfw_is_name(path) || stock_cor(path); }

bool hc_cfgov_take_has(const char *path)
{
    char last[200] = "";
    if (!g_take) {
        return false;
    }
    g_take->last(last, sizeof(last));
    return g_take->has(last, path);
}

bool hc_cfgov_take_paths_run(const char *src, const char *dst, const char **why) { return g_take && g_take->take(src, dst, why); }

bool hc_cfgov_take(const HcTakeFw &src)
{
    char s[21], m[240];                                  // the note short enough that it fits one line at 480p
    if (hostops_board("config.take", m, sizeof(m), g_ov.path, src.path) != OPE_OK) {
        setmsg(m, HCT_BAD);
        return false;
    }
    name_ver(src, s, sizeof(s));
    snprintf(m, sizeof(m), "Settings of %s taken over. In use from the next start.", s);
    setmsg(m, HCT_OK);
    return true;
}

bool hc_cfgov_default(void)
{
    hc_cfgov_disarm();
    if (g_ov.entry < 0) {
        setmsg("Add the core to the boot menu first (F3, A), then it can have an auto config.", HCT_WARN);
        return false;
    }
    if (hc_cfgov_patch_grey()) {                         // S5: a patch that does not fit cannot be the default
        char m[96];
        snprintf(m, sizeof(m), "This patch cannot be the auto config: %s.", g_ov.pwhy[g_ov.cur - 1 - g_ov.l.n]);
        setmsg(m, HCT_WARN);
        return false;
    }
    const char *nm = hc_cfgov_cur_name();
    bool same = nm[0] && !strcmp(g_ov.def, nm);
    const char *to = same ? "" : nm;
    char m[160];
    const int r = ov_call("config.default", to, "", m, sizeof(m));
    if (r != OPE_OK && r != OPE_IO) {
        setmsg(m, HCT_WARN);
        return false;
    }
    snprintf(g_ov.def, sizeof(g_ov.def), "%s", to);
    if (r == OPE_IO) {
        setmsg(m, HCT_BAD);
    } else if (!to[0]) {
        setmsg(nm[0] ? "No auto config any more." : "No auto config: the core starts without one.", HCT_OK);
    } else {
        setmsg("Auto config set. Auto, Last and RETURN on the row use it.", HCT_OK);
    }
    return true;
}

int hc_cfgov_delete(void)
{
    if (hc_cfgov_on_patch()) {                           // D12: a patch is removed by deleting its file in the File Browser (F3), nowhere else
        setmsg("A patch goes by deleting its file in the File Browser (F3).", HCT_MUTED);
        return 0;
    }
    if (g_ov.cur == 0 || hc_cfgov_on_safe() || hc_cfgov_on_defaults() || hc_cfgov_on_take()) {
        setmsg(g_ov.cur == 0 ? (g_ov.fw ? "\"" FW_ROW0 "\" is not a config." : "\"No config\" is not a config.")
                             : hc_cfgov_on_safe() ? "\"Boot safe graphics mode\" is not a config." : hc_cfgov_on_take() ? "\"" TAKE_ROW "\" is not a config." : "\"Start with default settings\" is not a config.", HCT_MUTED);
        return 0;
    }
    if (!g_ov.ask) {
        g_ov.ask = 1;                                    // S9: the second DEL deletes
        char m[96];
        snprintf(m, sizeof(m), "DEL again deletes \"%s\". Any other key keeps it.", hc_cfgov_cur_name());
        setmsg(m, HCT_WARN);
        return 1;
    }
    g_ov.ask = 0;
    char name[CONFIG_NAME_MAX + 1], m[160];
    snprintf(name, sizeof(name), "%s", g_ov.l.name[g_ov.cur - 1]);
    if (ov_call("config.delete", name, "", m, sizeof(m)) != OPE_OK) {
        setmsg(m, HCT_BAD);
        return 0;
    }
    ov_read();
    if (g_ov.cur > g_ov.l.n) {
        g_ov.cur = g_ov.l.n;
    }
    window();
    snprintf(m, sizeof(m), "Deleted \"%s\".", name);
    setmsg(m, HCT_OK);
    return 2;
}

bool hc_cfgov_rename(const char *to)
{
    hc_cfgov_disarm();
    if (g_ov.cur == 0 || hc_cfgov_on_safe() || hc_cfgov_on_defaults() || hc_cfgov_on_take() || hc_cfgov_on_patch()) {
        return false;
    }
    char old[CONFIG_NAME_MAX + 1], m[160];
    snprintf(old, sizeof(old), "%s", g_ov.l.name[g_ov.cur - 1]);
    if (!strcmp(old, to)) {
        return true;
    }
    const int r = ov_call("config.rename", old, to, m, sizeof(m));
    if (r != OPE_OK) {
        setmsg(m, r == OPE_IO ? HCT_BAD : HCT_WARN);
        return false;
    }
    ov_read();
    int at = configlist_find(&g_ov.l, to);
    g_ov.cur = at >= 0 ? at + 1 : 0;
    window();
    snprintf(m, sizeof(m), "Renamed to \"%s\".", to);
    setmsg(m, HCT_OK);
    return true;
}

// A config was made on disk (the board's "New config", config.create): the list is read again and the cursor stands on it, as after a rename.
void hc_cfgov_created(const char *name)
{
    hc_cfgov_disarm();
    read_list(g_ov.path, g_ov.dir, sizeof(g_ov.dir), &g_ov.l);
    hc_cfgov_forget();
    const int at = configlist_find(&g_ov.l, name);
    g_ov.cur = at >= 0 ? at + 1 : g_ov.cur;
    window();
    char m[96];
    snprintf(m, sizeof(m), "Made config \"%s\".", name);
    setmsg(m, HCT_OK);
}

int hc_config_change(int op, const char *cor_path, int entry, const char *a, const char *b, const char **why)
{
    *why = "";
    if (op == HWC_AUTO) {
        if (entry < 0) {
            *why = "Add the core to the boot menu first; then it can have an auto config.";
            return 409;
        }
        if (a[0] && !hc_cfgov_exists(cor_path, a)) {
            *why = hc_txp_defcfg(a) ? "That patch does not fit this entry." : "That config is not there.";
            return 404;
        }
        const int r = hc_entry_defcfg(entry, a);
        *why = r == HCR_REFUSED ? "That name cannot be the auto config." : r == HCR_SAVE_FAILED ? "Could not write the boot menu." : "";
        return r == HCR_REFUSED ? 403 : r == HCR_SAVE_FAILED ? 500 : 0;
    }
    static ConfigList l;
    char dir[200], from[300], to[300], lf[300];
    if (!read_list(cor_path, dir, sizeof(dir), &l)) {
        *why = "This core file has no configs.";
        return 404;
    }
    const int k = configlist_find(&l, a);
    if (k < 0) {
        *why = "That config is not there.";
        return 404;
    }
    char old[CONFIG_NAME_MAX + 1];
    snprintf(old, sizeof(old), "%s", l.name[k]);
    config_file_path(dir, old, l.legacy[k], from, sizeof(from));
    if (op == HWC_RENAME) {
        const char *bad = config_name_patch(b) ? "A config name cannot be @<file>.txp (a patch)." : config_name_why(b);
        if (bad[0]) {
            *why = bad;
            return 400;
        }
        if (!strcmp(old, b)) {
            return 0;
        }
        if (configlist_find(&l, b) >= 0 && strcasecmp(old, b)) {
            *why = "A config of that name exists.";
            return 409;
        }
        config_file_path(dir, b, l.legacy[k], to, sizeof(to));
        if (!g_fo || !g_fo->rename(from, to)) {
            *why = "The file could not be renamed.";
            return 500;
        }
    } else if (!g_fo || !g_fo->remove(from)) {
        *why = "The file could not be deleted.";
        return 500;
    }
    if (!l.legacy[k] && config_file_path(dir, old, true, lf, sizeof(lf))) {
        g_fo->remove(lf);                                // a legacy media/<name>.mnt of the old name would show up as that config again; absent or not removable: the list shows what is left
    }
    follow_default(dir, old, op == HWC_RENAME ? b : "");
    hc_cfgov_forget();
    return 0;
}

bool hc_cfgov_names(const char *cor_path, ConfigList *l, char *dir, int dcap) { return read_list(cor_path, dir, dcap, l); }

bool hc_cfgov_exists(const char *cor_path, const char *name)
{
    static ConfigList l;
    char d[200];
    if (hc_txp_defcfg(name)) {                           // T271: "@<file>" is a patch the entry offers (it fits), not a config
        HcPatchRow pr[HC_TXP_ROWS];
        const int np = hc_entry_patches(hc_in_menu(cor_path), pr, HC_TXP_ROWS);
        for (int k = 0; k < np; k++) {
            if (!pr[k].grey && !strcasecmp(hc_txp(pr[k].reg).file, hc_txp_defcfg_file(name))) {
                return true;
            }
        }
        return false;
    }
    return read_list(cor_path, d, sizeof(d), &l) && configlist_find(&l, name) >= 0;
}

void hc_cfgov_badge_fw(int n, char *out, int cap)
{
    if (n <= 0) {
        out[0] = 0;
    } else {
        snprintf(out, (size_t)cap, n == 1 ? "%d patch" : "%d patches", n);
    }
}

void hc_cfgov_badge(int n, char *out, int cap)
{
    if (n <= 0) {
        out[0] = 0;
    } else {
        snprintf(out, (size_t)cap, n == 1 ? "%d config" : "%d configs", n);
    }
}

void hc_cfgov_pick(HcWifiPick *p)
{
    memset(p, 0, sizeof(*p));
    p->cfgov = true;
    snprintf(p->title, sizeof(p->title), "%s - start with", g_ov.title);
    int total = rows_total();
    const char *slash = strrchr(g_ov.path, '/');
    char who[64] = "";                                   // from the File Browser the sub text names the file that RETURN starts
    if (g_ov.browse) {
        const char *nm = slash ? slash + 1 : g_ov.path;      // cut by hand: the RISC-V image's printf ignores a precision
        size_t k = strlen(nm) < 40 ? strlen(nm) : 40;
        memcpy(who, nm, k);
        memcpy(who + k, " - ", 4);
    }
    if (total > HC_CFGOV_ROWS) {
        snprintf(p->sub, sizeof(p->sub), "%s%d-%d of %d", who, g_ov.top + 1,               // rows, "No config" and the safe start included (R5)
                 g_ov.top + HC_CFGOV_ROWS < total ? g_ov.top + HC_CFGOV_ROWS : total, total);
    } else if (g_ov.np > 0) {                                                       // T271: "2 configs   2 patches" / "2 patches"
        char cn[24] = "";
        if (g_ov.l.n > 0) {
            snprintf(cn, sizeof(cn), "%d %s   ", g_ov.l.n, g_ov.l.n == 1 ? "config" : "configs");
        }
        snprintf(p->sub, sizeof(p->sub), "%s%s%d %s", who, cn, g_ov.np, g_ov.np == 1 ? "patch" : "patches");
    } else if (g_ov.l.n == 0) {
        snprintf(p->sub, sizeof(p->sub), g_ov.fw ? "%sFirmware file" : "%sNo configs yet", who);   // T304 (R6): a firmware file has no configs, ever; the subtitle names what it is, not a lack
    } else {
        snprintf(p->sub, sizeof(p->sub), g_ov.l.n == 1 ? "%s%d config" : "%s%d configs", who, g_ov.l.n);
    }
    p->subtone = HCT_MUTED;
    int n = 0;
    for (int r = g_ov.top; r < total && n < HC_CFGOV_ROWS; r++, n++) {
        HcWifiItem &it = p->item[n];
        if (r == 0) {
            snprintf(it.a, sizeof(it.a), "%s", g_ov.fw ? FW_ROW0 : "No config");    // T304 (R6): a firmware file starts with the settings it had when it last ran
        } else if (r == defaults_row()) {
            snprintf(it.a, sizeof(it.a), "Start with default settings");          // T304 D3 (a stock firmware only)
        } else if (r == take_row()) {
            snprintf(it.a, sizeof(it.a), TAKE_ROW);                               // T382
        } else if (r == safe_row()) {
            snprintf(it.a, sizeof(it.a), "Boot safe graphics mode");
        } else if (r > g_ov.l.n) {                                                  // T271 D12, D14: a patch row, by its manifest's name and version
            const int k = r - 1 - g_ov.l.n;
            const HcTxp &t = hc_txp(g_ov.prow[k]);
            patch_label(t, it.a, sizeof(it.a));
            it.patch = g_ov.pgrey[k] ? 2 : 1;
            snprintf(it.b, sizeof(it.b), "%s", g_ov.pgrey[k] ? g_ov.pwhy[k] : "Patch");      // the badge: "Patch", or why it is greyed
            if (!g_ov.pgrey[k] && hc_txp_defcfg(g_ov.def) && !strcasecmp(hc_txp_defcfg_file(g_ov.def), t.file)) {
                snprintf(it.c, sizeof(it.c), "auto");
                it.ctone = HCT_HOST;
            }
        } else {
            snprintf(it.a, sizeof(it.a), "%s", g_ov.l.name[r - 1]);
            if (g_ov.def[0] && !strcmp(g_ov.def, g_ov.l.name[r - 1])) {
                snprintf(it.c, sizeof(it.c), "auto");
                it.ctone = HCT_HOST;
            }
        }
    }
    p->n = n;
    p->sel = g_ov.cur - g_ov.top;
    p->first = 0;
    snprintf(p->msg, sizeof(p->msg), "%s", g_ov.msg);
    p->msgtone = (uint8_t)g_ov.msgtone;
    p->keys = "";                                        // hc_ui_cfgov_draw sets the key bar from the foot table (HCF_CFG / HCF_CFG_PLAIN)
}
