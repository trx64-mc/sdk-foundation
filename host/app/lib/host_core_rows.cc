// The rows of every page, as data (host_core_rows.h). The code of hostui.cc's fill_row, update_menu / edit / browse / net / settings, the manifest panel, the chips and the
// WiFi page's value lines, moved with its texts unchanged; what stayed in hostui.cc is the drawing.
#include <ctype.h>
#include <stdlib.h>
#include "host_core_rows.h"
#include "fsif.h"
#include "setloc.h"
#include "host_core_cfgov.h"
#include "host_core_brread.h"
#include "host_core_nav_rw.h"
#include "host_core_flow_fileops.h"
#include "host_core_flow_move.h"
#include "host_core_flow_wifi.h"
#include "host_core_nd.h"
#include "hostdecl.h"
#include "hostvideo.h"
#include "flashlock.h"
#include "ftpstate.h"
#include "ntpstate.h"
#include "mediaui.h"
#include "mediaglue.h"
#include "discover.h"
#include "cfw.h"
#include "txu.h"
#include "host_core_flow.h"
#include "cor.h"
#include "libfmt.h"
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <stdarg.h>
#include "host_core_cm.h"
#include "hostsetup.h"
#include "ledshare.h"
#include "host_core_dl.h"
#include "host_core_fh.h"
#include "boardinfo.h"
#include "uic.h"
// T223: while the menu is full the browser does not offer "A adds it"
#define ADD_HINT(rest) (hc_cfg().n >= BOOT_MAX ? "Menu full: remove one in F7 first.\n" rest : "A adds it to the boot menu\n" rest)

#ifndef HOSTAPP_FLASH_LOCK
#define HOSTAPP_FLASH_LOCK 0
#endif

static void br_ops_init(void);

namespace {

HcStatus g_st;
HcRowsPlatform g_pl;
bool g_compact;
char g_rep_last[48];                              // T162: the file the last "Bug report" wrote, shown on the row

void cell(HcCell *c, const char *text, int tone = HCT_NONE)
{
    c->set = true;
    c->tone = (uint8_t)tone;
    snprintf(c->text, sizeof(c->text), "%s", text);
}

const char *join(char *out, int n, const char *dir, const char *name)
{
    snprintf(out, n, "%s%s%s", dir, strcmp(dir, "/") ? "/" : "", name);
    return out;
}

CorSource *open_src(const char *path)
{
    StartFs *fs = hc_fs();
    return fs ? fs->open(path) : 0;
}

}  // namespace

HcStatus &hc_status(void) { return g_st; }
void (*hc_file_labels)(const char *path, char *out, int n);
int (*hc_apps_state)(void);
uint32_t (*hc_apps_rev)(void);
const HcAppsList *hc_apps_list;

// T324 D11: the labels of the applications' actions for the file in the cursor.
static bool app_labels(char *out, int n)
{
    char path[FS_PATH_MAX];
    out[0] = 0;
    if (hc_file_labels && hc_browse_sel_file(path, sizeof(path))) {
        hc_file_labels(path, out, n);
    }
    return out[0] != 0;
}
static bool has_app_actions(void)
{
    char labels[120];
    return app_labels(labels, sizeof(labels));
}
// The kind of the application file in the cursor (U2A3_KIND_*), 0: none. Its header is read once per file and listing.
static int u2a_kind(const HcNav &v)
{
    static char last[FS_PATH_MAX];
    static uint32_t gen;
    static int kind;
    const char *name = v.bl[v.bsel].name;
    if (!hc_app_add || !hc_app_add->kind || !hc_u2a_name(name)) {
        return 0;
    }
    char path[FS_PATH_MAX];
    join(path, sizeof(path), v.bpath, name);
    if (v.gen != gen || strcmp(path, last)) {
        gen = v.gen;
        snprintf(last, sizeof(last), "%s", path);
        kind = hc_app_add->kind(path);
    }
    return kind > 0 ? kind : 0;
}
void hc_rows_init(const HcRowsPlatform *p)
{
    memset(&g_pl, 0, sizeof(g_pl));
    if (p) {
        g_pl = *p;
    }
    br_ops_init();
}
void hc_rows_set_compact(bool compact) { g_compact = compact; }

const char *hc_item_title(const char *page, const char *id)
{
    const HostDecl &d = host_decl();
    for (int i = 0; i < d.nitems; i++) {
        if (!strcmp(d.items[i].page, page) && !strcmp(d.items[i].id, id)) {
            return d.items[i].title;
        }
    }
    return "";
}

const char *hc_page_title(const char *id)
{
    const HPage *pg = hd_page(host_decl(), id);
    return pg ? pg->title : "";
}

const char *hc_nav_title(int i)
{
    static const char *names[5];
    if (i < 0 || i >= 5) {
        return "";
    }
    if (!names[i]) {
        const HPage *pg = hd_page_of_view(host_decl(), i);
        names[i] = pg ? pg->title : "";
    }
    return names[i];
}

// ---- the entries ---------------------------------------------------------------------------------------------------------------------------------
// The words of the badges (T101 D7; the mock says "hash ok"). "hash ok" is the full check done when the entry was added, with the file unchanged since
// (size, mtime, header: T101 S10). "ready" is a large core's (and a firmware's) state; a partial core of 0.3.x says so (T284 S3).
static void badge_text(EState st, bool full, int origin, char *t, int n, uint8_t *tone)
{
    *tone = HCT_WARN;
    switch (st) {
    case ES_OK:
        if (full && origin == COR_ORIGIN_FOREIGN) {                      // T137 D1: not one of ours: the badge says so
            snprintf(t, n, "foreign");
        } else if (full && origin == COR_ORIGIN_BACKUP) {
            snprintf(t, n, "backup");
        } else {
            snprintf(t, n, full ? "ready" : "hash ok");
        }
        *tone = full && origin == COR_ORIGIN_FOREIGN ? HCT_WARN : HCT_OK;
        break;
    case ES_FWBAD: snprintf(t, n, "unusable"); break;
    case ES_CHANGED: snprintf(t, n, "changed"); break;
    case ES_MISSING: snprintf(t, n, "missing"); break;
    case ES_PARTIAL: snprintf(t, n, "partial core (0.3.x)"); *tone = HCT_WARN; break;
    case ES_BAD: snprintf(t, n, "damaged"); *tone = HCT_BAD; break;
    default: snprintf(t, n, "?"); *tone = HCT_MUTED; break;
    }
}

// T209 D16 (Alex 2026-11-13): the version shows without its leading "v" (one v/V is stripped from the displayed string only); the editor row carries it in
// its right group too, so the path line is the path alone. Cheap (no directory read): the list's version column width (D20) is taken from it for every entry.
void hc_entry_ver(int i, char *out, size_t n)
{
    out[0] = 0;
    const BootCfg &cfg = hc_cfg();
    if (i < 0 || i >= cfg.n) {
        return;
    }
    EState st = hc_est(i);
    bool ok = st == ES_OK || st == ES_CHANGED;
    const char *ver = ok ? hc_einfo(i).version : "";
    // T221 D13: a large core shows its version like every core; "full firmware" stays for a full image that names none (a .cfw)
    if (ver[0] && hc_efull(i) && !strncmp(ver, "bit ", 4)) {
        // T254 D8: a firmware packaged without its version (before T254, or from an application without the version line) has its
        // bitstream's date as version (fwconvert.cc, fwcv_names): the row says what the entry is, as "full firmware" does for a .cfw (D5)
        snprintf(out, n, "%s", "packaged firmware");
    } else if (ver[0]) {
        snprintf(out, n, "%s", ver[0] == 'v' || ver[0] == 'V' ? ver + 1 : ver);
        // T223 D7: the table shows x.y.z only; "-dev+<sha8>" or any other pre-release/build part is for the header chips and the entry's info view.
        // A string that is no SemVer (a hash) stays as it is; the "bit <date>" of a packaged firmware is handled above (T254 D8).
        const char *q = out;
        for (int part = 0; part < 3; part++) {
            if (!isdigit((unsigned char)*q)) {
                return;
            }
            while (isdigit((unsigned char)*q)) {
                q++;
            }
            if (part < 2 && *q++ != '.') {
                return;
            }
        }
        if (*q == '-' || *q == '+') {
            out[q - out] = 0;
        }
    } else if (hc_efull(i)) {
        snprintf(out, n, "%s", ok ? "full firmware" : "");
    }
}

bool hc_row_entry(int i, bool menu_style, HcEntryRow *r)
{
    const BootCfg &cfg = hc_cfg();
    if (i < 0 || i >= cfg.n) {
        return false;
    }
    EState st = hc_est(i);
    bool ok = st == ES_OK || st == ES_CHANGED;
    bool full = hc_efull(i);
    snprintf(r->name, sizeof(r->name), "%s", cfg.e[i].name);
    {   // T209 D15: the tile says the core's own short name (manifest "short"); without one the first four letters/digits of the entry name,
        // punctuation and blanks left out ("VIC-20" reads "VIC2", not "VIC-"). The board's printf ignores a precision: cut by hand.
        const char *tn = full ? "FW" : (ok && hc_einfo(i).shortn[0] ? hc_einfo(i).shortn : cfg.e[i].name);
        const bool own = full || (ok && hc_einfo(i).shortn[0]);
        size_t k = 0;
        for (; *tn && k + 1 < sizeof(r->tile) && (own || k < 4); tn++) {
            if (own || isalnum((unsigned char)*tn)) {
                r->tile[k++] = *tn;
            }
        }
        if (!k) {                                                    // a name of nothing but punctuation: its first characters, as they are
            for (tn = cfg.e[i].name; *tn && k < 4; tn++) {
                r->tile[k++] = *tn;
            }
        }
        r->tile[k] = 0;
    }
    hc_entry_ver(i, r->ver, sizeof(r->ver));
    (void)menu_style;
    snprintf(r->sub, sizeof(r->sub), "%s", cfg.e[i].path);
    badge_text(st, full, hc_einfo(i).origin, r->badge, sizeof(r->badge), &r->badge_tone);
    r->pic = st == ES_OK ? HCP_OK : (st == ES_CHANGED || st == ES_UNKNOWN) ? HCP_CHECK : HCP_BAD;      // T209 D10: hash ok, ready, backup, foreign / changed, not read yet / the rest
    r->def = i == cfg.def;
    r->full = full;
    r->ok_state = ok;
    r->configs = hc_ecfg_ok(i) && st != ES_UNKNOWN ? hc_cfgov_count(cfg.e[i].path) : 0;      // one directory read per generation and core (S15); none before the entry has been read (T101 S10: the first frame lists no folder)
    int nbadge = r->configs;                                                       // what the badge and the marker count
    if (cfw_is_name(cfg.e[i].path)) {
        hc_cfgov_badge_fw(nbadge, r->cfgbadge, sizeof(r->cfgbadge));          // T271: a foreign firmware counts its patches
    } else {
        nbadge = nbadge > 0 ? hc_cfgov_nconfigs(i, cfg.e[i].path) : 0;           // T271: a large .cor's "N configs" counts its configs; the patches are in the overlay only
        hc_cfgov_badge(nbadge, r->cfgbadge, sizeof(r->cfgbadge));
    }
#ifdef HC_CFG_MARKER_LONG
    snprintf(r->cfgmark, sizeof(r->cfgmark), "%s", nbadge > 0 ? "config" : "");
#else
    snprintf(r->cfgmark, sizeof(r->cfgmark), "%s", nbadge > 0 ? "C" : "");
#endif
    return true;
}

void hc_pos_text(char *b, int n, int first, int total, int rows)
{
    if (total <= rows) {
        b[0] = 0;
        return;
    }
    int last = first + rows < total ? first + rows : total;
    snprintf(b, n, "%d-%d of %d", first + 1, last, total);
}

void hc_menu_texts(int first, int total, HcMenuTexts *t)
{
    snprintf(t->sub, sizeof(t->sub), "%s", total ? "Pick a core." : "");      // UX review 0.3.5: with no entry there is nothing to pick
    t->hint_on = total == 0;
    // T358 D13, S8: the boot menu is on a card or stick that is not there (or two media answer to its serial number): that is what the empty page says, not "No cores yet"
    const char *gone = setloc_menu_text('\n');
    snprintf(t->hint, sizeof(t->hint), "%s", gone[0] ? gone : HC_NO_CORES_HINT);
    hc_pos_text(t->pos, sizeof(t->pos), first, total, hc_nav_menu_rows());
}

// T290 D10: the status line of the boot menu names what RETURN starts the selected entry with: the config hc_entry_start_config() gives (the one the start
// arms), a patch by its name and version. "" for a plain start. Cut by hand: the RISC-V image's printf ignores a precision.
void hc_entry_auto_text(int i, char *out, size_t n)
{
    out[0] = 0;
    char dc[CONFIG_NAME_MAX + 1];
    if (i < 0 || i >= hc_cfg().n || !hc_startable(i)) {
        return;
    }
    hc_entry_start_config_known(i, dc, (int)sizeof(dc));                 // per cursor move: no file read, no hash (the start resolves fully)
    if (!dc[0]) {
        return;
    }
    char nm[48];
    const int pr = hc_txp_defcfg(dc) ? hc_txp_find(hc_txp_defcfg_file(dc)) : -1;
    if (hc_txp_defcfg(dc)) {
        if (pr < 0) {
            return;
        }
        snprintf(nm, sizeof(nm), "patch %s %s", hc_txp(pr).ti.name, hc_txp(pr).ti.version);
    } else {
        snprintf(nm, sizeof(nm), "%s", dc);
    }
    if (strlen(nm) > 28) {
        int k = 25;
        while (k > 0 && ((unsigned char)nm[k] & 0xC0) == 0x80) {        // not inside a UTF-8 character
            k--;
        }
        strcpy(nm + k, "...");
    }
    snprintf(out, n, "RETURN starts with: %s", nm);
}

void hc_edit_texts(int first, HcEditTexts *t)
{
    const BootCfg &cfg = hc_cfg();
    if (cfg.def >= 0 && cfg.def < cfg.n) {                                  // T209 D19: the auto core and, in brackets, its auto config
        const BootEntry &e = cfg.e[cfg.def];
        const int pr = hc_txp_defcfg(e.defcfg) ? hc_txp_find(hc_txp_defcfg_file(e.defcfg)) : -1;
        if (pr >= 0) {                                                       // T271: a patch is shown by its name and version
            snprintf(t->autol, sizeof(t->autol), "Auto: %s (patch %s %s)", e.name, hc_txp(pr).ti.name, hc_txp(pr).ti.version);
        } else if (e.defcfg[0]) {
            snprintf(t->autol, sizeof(t->autol), "Auto: %s (%s)", e.name, e.defcfg);
        } else {
            snprintf(t->autol, sizeof(t->autol), "Auto: %s", e.name);
        }
    } else {
        snprintf(t->autol, sizeof(t->autol), "Auto: (none)");
    }
    setloc_menu_where(t->menu, (int)sizeof(t->menu));
    hc_pos_text(t->pos, sizeof(t->pos), first, cfg.n, hc_nav_edit_rows());
}

// ---- the File Browser ----------------------------------------------------------------------------------------------------------------------------
bool hc_browse_sel_file(char *path, int n)
{
    const HcNav &v = hc_nav();
    if (v.bsel < 0 || v.bsel >= v.bn || v.bl[v.bsel].dir) {
        return false;
    }
    join(path, n, v.bpath, v.bl[v.bsel].name);
    return true;
}

// T111 Q1: the File Browser lists every file; only the types the boot menu takes (.cor, .cfw, a large .cor) can be added or started.
bool hc_u2a_name(const char *name)
{
    const size_t n = strlen(name);
    return n > 4 && !strcasecmp(name + n - 4, ".u2a");
}

bool hc_browse_sel_bundle(char *path, int n)
{
    return hc_browse_sel_file(path, n) && discover_is_bundle(hc_nav().bl[hc_nav().bsel].name);
}

// T137: a large .cor that is a backup of this board's firmware (R offers it)
bool hc_is_backup_cor(const char *path)
{
    size_t l = strlen(path);
    if (l < 4 || strcasecmp(path + l - 4, ".cor")) {
        return false;
    }
    static CorInfo ci;
    CorSource *s = open_src(path);
    if (!s) {
        return false;
    }
    bool r = cor_probe(*s, ci) == COR_ERR_LARGE && ci.origin == COR_ORIGIN_BACKUP;
    delete s;
    return r;
}

// T152 D8: the files the inspection takes
bool hc_esp_pickable(const char *name)
{
    size_t l = strlen(name);
    return l >= 4 && (!strcasecmp(name + l - 4, ".cfw") || !strcasecmp(name + l - 4, ".ue2"));
}

void hc_browse_title(char *out, int n)
{
    const HcNav &v = hc_nav();
    if (v.br_mode == HCB_PICK) {
        snprintf(out, n, "%s: %s", hc_fo_pick_roms() ? "ROM folder" : hc_fo_pick_mc() ? "Move MultiCore to" : hc_fo_pick_move() ? "Move to" : "Copy to", v.bpath);
    } else {
        snprintf(out, n, "%s", v.bpath);
    }
}

void hc_browse_empty_text(char *out, int n)
{
    const HcNav &v = hc_nav();
    snprintf(out, n, "%s", v.bn ? "" : (v.bup ? "(empty)" : "No media found"));
}

bool hc_browse_row(int k, HcBrowseRow *r)
{
    const HcNav &v = hc_nav();
    if (k == v.bn && v.bmore > 0) {                      // the folder did not fit the memory: say so, never just stop
        r->mark[0] = ' ';
        r->mark[1] = 0;
        hc_browse_more_text(r->name, sizeof(r->name));
        r->size[0] = 0;
        r->marked = false;
        return true;
    }
    if (k < 0 || k >= v.bn) {
        return false;
    }
    r->marked = !v.bl[k].cut && hc_marked(v.bl[k].name);
    r->mark[0] = r->marked ? '*' : v.bl[k].dir ? '>' : ' ';             // the icon column: a mark stands there alone
    r->mark[1] = 0;
    snprintf(r->name, sizeof(r->name), "%s", v.bl[k].name);
    r->size[0] = 0;
    if (!v.bl[k].dir) {
        ui_size_text(r->size, sizeof(r->size), v.bl[k].size64);
    }
    return true;
}

const char *hc_edit_foot(void)
{
    const HcNav &v = hc_nav();
    const bool has = v.sel >= 0 && v.sel < hc_cfg().n && hc_ecfg_ok(v.sel);      // #534: as in the boot menu
    const char *base = hc_foot(has ? HCF_EDIT : HCF_EDIT_PLAIN);
    return base;                                              // T296 D3: no paging keys in the editor's foot (Page Down / Page Up work, the manual names them; its + and - move an entry)
}

// The footer of the boot menu: "RIGHT configs" on every row but a foreign firmware (T198 D9 gave it to rows with configs; T224 D1 changed it).
const char *hc_menu_foot(void)
{
    const HcNav &v = hc_nav();
    if (hc_cfg().n == 0) {
        return hc_foot(HCF_MENU_EMPTY);                       // UX review 0.3.5: only the keys that act: F5 downloads, F3 adds
    }
    const bool has = v.sel >= 0 && v.sel < hc_cfg().n && hc_ecfg_ok(v.sel);      // T224 D1, T223 D4: RIGHT opens the overlay on every row but a foreign firmware (the rescue row)
    const char *base = hc_foot(has ? HCF_MENU : HCF_MENU_PLAIN);
    if (hc_cfg().n <= hc_nav_menu_rows()) {
        return base;
    }
    static char buf[320];                                     // T209 D7: a menu longer than its window names its paging keys
    return hc_foot_page(buf, sizeof(buf), base, HCX_MENU);
}

// A footer whose key O clears a folder that is set; the key is named only while there is one (T403, UX review; T414 D12)
static const char *clear_foot(int foot, int ctx, bool set)
{
    static char buf[240];
    char seg[48];
    const char *base = hc_foot(foot);
    const char *at = !set && hc_seg_text(ctx, HCA_BROWSE_HOME, seg, sizeof(seg)) ? strstr(base, seg) : 0;
    if (!at) {
        return base;
    }
    const char *next = at + strlen(seg);
    while (*next == ' ') {
        next++;
    }
    snprintf(buf, sizeof(buf), "%s", base);
    snprintf(buf + (at - base), sizeof(buf) - (size_t)(at - base), "%s", next);
    return buf;
}

static bool media_is_medium(void);
static const char *browse_foot_base(void)
{
    const HcNav &v = hc_nav();
    char path[200];
    if (hc_fo_replace_pending()) {
        return hc_foot(hc_fo_replace_is_reg() ? HCF_BR_ASK_REG : HCF_BR_ASK);
    }
    if (v.br_mode == HCB_INSPECT) {
        return hc_foot(HCF_BR_INSPECT);
    }
    if (v.br_mode == HCB_PICK) {
        return hc_fo_pick_roms() || hc_fo_pick_mc() ? clear_foot(HCF_BR_PICK_ROMS, HCX_BROWSE_PICK, hc_fo_pick_roms() && hs_romdir()[0]) : hc_fo_pick_move() ? hc_foot(HCF_BR_PICK_MOVE) : hc_foot(HCF_BR_PICK_COPY);
    }
    if (hc_browse_at_media()) {
        return clear_foot(media_is_medium() ? HCF_BR_MEDIA : HCF_BR_NOMED, HCX_BROWSE, hs_home()[0] != 0);       // T352: F formats a medium; a network drive is none
    }
    if (hc_marks().count()) {
        return hc_foot(HCF_BR_MARKS);                      // T393 D2: the keys that act on the marks
    }
    if (hc_browse_sel_bundle(path, sizeof(path))) {
        // T348 D2: the foot knows what has been read (hc_brread_*); until the keys have rested it is the plain one, and no file is opened to choose it
        if (cfw_is_name(path)) {
            const HcBrManifest *m = hc_brread_manifest(path, v.gen);
            return hc_foot(m && m->apponly ? HCF_BR_PATCH : HCF_BR_CFW);
        }
        int nc = 0;
        if (hc_brread_backup(path, v.gen) == 1) {
            return hc_foot(HCF_BR_BACKUP);
        }
        return hc_foot(hc_brread_configs(path, &nc) && nc > 0 ? HCF_BROWSE : HCF_BROWSE_PLAIN);
    }
    if (v.bsel >= 0 && v.bsel < v.bn && v.bl[v.bsel].dir) {
        return strcmp(v.bl[v.bsel].name, "..") ? hc_foot(HCF_BR_DIR) : hc_foot(HCF_BR_PLAIN);
    }
    if (v.bsel >= 0 && v.bsel < v.bn && !v.bl[v.bsel].dir && hc_txp_name(v.bl[v.bsel].name)) {
        return hc_foot(HCF_BR_TXP);                                                        // T271 D12: P registers a .txp
    }
    if (hc_app_add && v.bsel >= 0 && v.bsel < v.bn && !v.bl[v.bsel].dir && hc_u2a_name(v.bl[v.bsel].name)) {
        return hc_foot(HCF_BR_U2A);                                                        // T324 D16: A adds it to the apps
    }
    return v.bsel >= 0 && v.bsel < v.bn ? (txu_is_name(v.bl[v.bsel].name) ? hc_foot(HCF_BR_TXU) : (has_app_actions() ? hc_foot(HCF_BR_APP) : hc_foot(HCF_BR_FILE))) : hc_foot(HCF_BR_PLAIN);
}

// T209 D4: a list longer than its window names its paging keys, as the foot's last words ("+/- page", lowercase like every other word of a host foot).
const char *hc_browse_foot(void)
{
    static char buf[320];
    const char *base = browse_foot_base();
    const HcNav &v = hc_nav();
    if (g_compact && !strncmp(base, "UP/DOWN select    ", 18)) {          // 480p: the cursor keys are not named, two lines hold the rest
        base += 18;
    }
    if (hc_browse_nrows() <= hc_nav_browse_rows() || hc_fo_replace_pending()) {
        return base;
    }
    return hc_foot_page(buf, sizeof(buf), base, HCX_BROWSE);
}

// ---- what the browser reads about the selected file (T348 D2: host_core_brread.h keeps it per file and says when it is read) --------------------------------------
namespace {
MediaInfo g_mi;
int g_mi_for = -2;
uint32_t g_mi_gen;

bool mi_valid(void) { return g_mi_for == hc_nav().bsel && g_mi_gen == hc_nav().gen; }
}                                                                    // namespace (media_is_medium is file-local, declared above the foot)

static bool media_is_medium(void)
{
    const HcNav &v = hc_nav();
    if (v.bsel < 0 || v.bsel >= v.bn) {
        return true;
    }
    if (!mi_valid()) {
        media_info(v.bl[v.bsel].name, &g_mi);
        g_mi_for = v.bsel;
        g_mi_gen = v.gen;
    }
    return g_mi.found;
}

namespace {

HcBrManifest g_empty_m;                                          // what an accessor says before any probe: nothing read
const HcBrManifest *g_last_m = &g_empty_m;                       // the manifest hc_browse_probe handed out last (an action's own read)
}  // namespace

const CorInfo &hc_browse_ci(void) { return g_last_m->ci; }
int hc_browse_ci_res(void) { return g_last_m->ci_res; }
const CfwInfo &hc_browse_cw(void) { return g_last_m->cw; }
int hc_browse_cw_res(void) { return g_last_m->cw_res; }

// T115: the manifest of a .cfw: what the parser found
static bool probe_full(const char *path, HcBrManifest *m)
{
    CorSource *s = open_src(path);
    m->ci_res = COR_ERR_IO;                                            // this file is no .cor
    m->cw_res = s ? cfw_probe(*s, cfw_host_idcode(), m->cw) : CFW_ERR_IO;
    m->apponly = m->cw_res == CFW_ERR_NO_BIT && cfw_probe_app_only(*s, m->cw) == CFW_OK;       // T292 P2: an application only: P makes a patch of it
    m->origin = COR_ORIGIN_TRX;
    m->mver[0] = 0;
    if (s && m->cw_res == CFW_OK && m->cw.from_cor) {                 // T137 D1: who made this .cor
        static CorInfo oc;
        if (cor_probe(*s, oc) == COR_ERR_LARGE) {
            m->origin = oc.origin;
            snprintf(m->mver, sizeof(m->mver), "%s", oc.version);
        }
    }
    // T254: a foreign firmware names itself: a .cfw/.ue2, and a packaged one whose manifest still says its bitstream's date ("bit <date>",
    // packaged before T254). One packaged since carries the name and version in its manifest.
    if (s && m->cw_res == CFW_OK && (cfw_is_name(path) || (m->origin == COR_ORIGIN_FOREIGN && !strncmp(m->mver, "bit ", 4)))) {
        cfw_read_self(*s, m->cw);
    }
    delete s;
    return m->cw_res != CFW_ERR_IO;                                    // no file, or an I/O error: not a result
}

static bool probe_cor(const char *path, HcBrManifest *m)
{
    CorSource *s = open_src(path);
    m->cw_res = CFW_ERR_IO;
    m->apponly = false;
    m->ci_res = s ? cor_probe(*s, m->ci) : COR_ERR_IO;
    delete s;
    return m->ci_res != COR_ERR_IO;
}

// T152: a .txu's panel text after its size line: the header read (a few bytes), no part is read. Lower-case hex by hand (the firmware's printf prints the padded forms in capitals).
static bool txu_text(const char *path, char *out, int n)
{
    CorSource *fs = open_src(path);
    static TxuInfo ti;
    txu_result_t r = fs ? txu_probe(*fs, &ti) : TXU_ERR_IO;
    delete fs;
    if (r != TXU_OK) {
        snprintf(out, n, "Not a usable update: %s.", txu_result_str(r));
        return r != TXU_ERR_IO;                                       // an I/O error is no result (the text stays for an action's own read)
    }
    const char *what = ti.host() && ti.app() ? "host and host app" : (ti.host() ? "host" : "host app");
    snprintf(out, n, "MultiCore update %s: %s.\nPress U to install it.", ti.version, what);
    return true;
}

// The reads of host_core_brread.h, on the board's file layer.
static bool br_stat(const char *path, uint32_t *size, uint32_t *mtime)
{
    StartFs *fs = hc_fs();
    FileStat st;
    if (!fs || !fs->stat(path, &st)) {
        return false;
    }
    *size = st.size;
    *mtime = st.mtime;
    return true;
}

static bool br_probe(const char *path, HcBrManifest *m)
{
    if (txu_is_name(path)) {
        return txu_text(path, m->text, sizeof(m->text));
    }
    m->full = hc_is_full(path);
    return m->full ? probe_full(path, m) : probe_cor(path, m);
}

// 1 a backup of this board, 0 not, -1 the file could not be read.
static int br_backup(const char *path)
{
    size_t l = strlen(path);
    if (l < 4 || strcasecmp(path + l - 4, ".cor")) {
        return 0;
    }
    static CorInfo ci;
    CorSource *s = open_src(path);
    if (!s) {
        return -1;
    }
    const cor_result_t r = cor_probe(*s, ci);
    delete s;
    return r == COR_ERR_IO ? -1 : (r == COR_ERR_LARGE && ci.origin == COR_ORIGIN_BACKUP ? 1 : 0);
}

static void br_ops_init(void)
{
    static const HcBrReadOps ops = { br_stat, br_probe, br_backup, hc_cfgov_count, hc_cfgov_peek };
    hc_brread_init(&ops);
}

// The reads of the selected file that are due when the keys have rested, one step per call (T348 D2). True: something was read, the panel and the foot are drawn again.
bool hc_browse_settle(void)
{
    const HcNav &v = hc_nav();
    char path[200];
    if (v.view != HCV_BROWSE || v.br_mode == HCB_INSPECT || hc_browse_at_media() || hc_fo_replace_pending() || v.bsel < 0 || v.bsel >= v.bn || v.bl[v.bsel].dir) {
        return false;
    }
    join(path, sizeof(path), v.bpath, v.bl[v.bsel].name);
    int want = 0;
    if (txu_is_name(v.bl[v.bsel].name)) {
        want = HCBR_MANIFEST;
    } else if (discover_is_bundle(v.bl[v.bsel].name)) {
        want = cfw_is_name(path) ? HCBR_MANIFEST : (HCBR_MANIFEST | HCBR_BACKUP | HCBR_CONFIGS);
    } else {
        return false;
    }
    return hc_brread_step(path, v.gen, want);
}

// An action's own read of the selection: the panel's probe now, when it has not been read.
void hc_browse_probe(HcBrowseProbe *p)
{
    char path[200];
    memset(p, 0, sizeof(*p));
    if (!hc_browse_sel_bundle(path, sizeof(path))) {
        return;
    }
    const HcBrManifest *m = hc_brread_need(path, hc_nav().gen);
    g_last_m = m;
    p->full = m->full;
    p->res = m->full ? m->cw_res : m->ci_res;
    p->ci = &m->ci;
    p->cw = &m->cw;
    p->probed = true;
}

const char *hc_panel_key(int mode, int i)
{
    static const char *const manifest[7] = { "Version", "FPGA", "Core", "Application", "SHA-256", "Status", "" };
    static const char *const media[7] = { "Size", "Contents", "Boot menu", "Access", "Format", "", "" };
    static const char *const full[7] = { "Version", "FPGA", "Core", "Application", "Map", "Status", "" };     // a full firmware has no SHA-256 row: what it shows there is the address map
    return mode == 2 ? full[i] : (mode ? media[i] : manifest[i]);
}

// T111: boot menu rows whose file lives on the medium `name` (a path starts with /<name>/).
int hc_boot_rows_on(const char *name)
{
    const BootCfg &cfg = hc_cfg();
    int n = 0, l = (int)strlen(name);
    for (int i = 0; i < cfg.n; i++) {
        const char *p = cfg.e[i].path;
        if (p[0] == '/' && !strncasecmp(p + 1, name, l) && p[1 + l] == '/') {
            n++;
        }
    }
    return n;
}

// The media level (T111 Q1): what the medium under the selection is, and what the format would do to it.
static void panel_media(HcPanel *p)
{
    const HcNav &v = hc_nav();
    p->keys_mode = 1;
    for (int i = 0; i < 7; i++) {
        p->kv_vis[i] = !(i > 4 || v.bn == 0);
    }
    p->msg_vis = v.bn != 0;
    p->err_vis = v.bn == 0;
    if (!v.bn) {
        cell(&p->title, "");
        cell(&p->err, "No media found.", HCT_MUTED);
        return;
    }
    if (hc_browse_is_home_row(v.bsel)) {                            // T403 D4: the home folder, not a medium
        for (int i = 0; i < 7; i++) {
            p->kv_vis[i] = false;
        }
        p->msg_vis = false;
        p->err_vis = true;
        cell(&p->title, "Home folder", HCT_INK);
        cell(&p->err, hs_home(), HCT_MUTED);
        return;
    }
    if (!mi_valid()) {
        media_info(v.bl[v.bsel].name, &g_mi);
        g_mi_for = v.bsel;
        g_mi_gen = v.gen;
    }
    const MediaInfo &m = g_mi;
    char t[96];
    cell(&p->title, v.bl[v.bsel].name, HCT_INK);
    if (!m.found) {                                                  // T352: a network drive says what it is
        for (int i = 0; i < hc_nd_count(); i++) {
            const HcNdRow *r = hc_nd_row(i);
            if (r && !strcmp(r->name, v.bl[v.bsel].name)) {
                cell(&p->val[0], "network drive");
                snprintf(t, sizeof(t), "%s  %s", r->type == HCND_SMB ? "SMB" : "NFS", r->server);
                cell(&p->val[1], t);
                cell(&p->val[2], "none");
                cell(&p->val[3], r->read_only ? "read only" : "read-write");
                cell(&p->val[4], "never");
                cell(&p->msg, "RETURN opens it", HCT_MUTED);
                return;
            }
        }
    }
    if (!m.found || !m.ready) {
        cell(&p->val[0], "");
        cell(&p->val[1], !m.found ? "not a medium" : "no medium");
        cell(&p->val[2], "");
        cell(&p->val[3], "");
        cell(&p->val[4], m.found && !m.formattable ? "never (internal drive)" : "no medium");
        cell(&p->msg, "RETURN opens it", HCT_MUTED);
        return;
    }
    ui_size_text(t, sizeof(t), (uint64_t)m.sectors * m.sector_size);
    cell(&p->val[0], t);
    ui_fs_text(t, sizeof(t), &m.sn);
    cell(&p->val[1], t);
    ui_rows_text(t, sizeof(t), hc_boot_rows_on(v.bl[v.bsel].name));
    cell(&p->val[2], t);
    cell(&p->val[3], "readable and writable");
    if (!m.formattable) {
        cell(&p->val[4], "never (internal drive)");
        cell(&p->msg, "RETURN opens it", HCT_MUTED);
    } else if (m.refuse) {
        cell(&p->val[4], m.refuse);
        cell(&p->msg, "RETURN opens it", HCT_MUTED);
    } else {
        cell(&p->val[4], "one exFAT partition");
        cell(&p->msg, "F formats this medium as exFAT\nRETURN opens it", HCT_OK);
    }
}

static void panel_full(HcPanel *p, const char *path, const HcBrManifest &bm)
{
    char t[96];
    const CfwInfo &cw = bm.cw;
    if (bm.apponly) {
        for (int i = 0; i < 7; i++) {
            p->kv_vis[i] = false;
        }
        p->msg_vis = false;
        p->err_vis = true;
        cell(&p->title, "An application only, no bitstream", HCT_INK);
        char az[24];
        ui_size_text(az, sizeof(az), cw.app_len);
        snprintf(t, sizeof(t), "A patch for a vendor firmware\n(%s application)\nP writes a .txp for a core of the menu", az);
        cell(&p->err, t, HCT_OK);
        return;
    }
    bool usable = bm.cw_res == CFW_OK;
    for (int i = 0; i < 7; i++) {
        p->kv_vis[i] = usable && i < 6;                          // T284: six rows (there is no contract row any more)
    }
    p->msg_vis = usable;
    p->err_vis = !usable;
    if (!usable) {
        cell(&p->title, "Not a usable firmware image", HCT_BAD);
        cell(&p->err, cfw_result_str((cfw_result_t)bm.cw_res), HCT_MUTED);
        return;
    }
    cell(&p->title, cfw_title(cw), HCT_INK);
    // The Version row holds a version: what a foreign firmware gives itself (T254), else the manifest version of a .cor (a large core of ours: the one the boot menu shows,
    // host_core.cc large_version), unless that is its bitstream's date (packaged before T254) or "unknown". A .cfw/.ue2 that names none says so; a packaged or backup
    // origin is added after it.
    p->keys_mode = 2;
    const bool mver_ok = bm.mver[0] && strncmp(bm.mver, "bit ", 4) && strcmp(bm.mver, "unknown");
    const char *ver = cw.self_ver[0] ? cw.self_ver : (mver_ok ? bm.mver : "");
    const char *kind = bm.origin == COR_ORIGIN_FOREIGN ? "packaged firmware" : (bm.origin == COR_ORIGIN_BACKUP ? "backup of this board" : "");
    if (ver[0] && kind[0]) {
        snprintf(t, sizeof(t), "%s, %s", ver, kind);
        cell(&p->val[0], t);
    } else if (ver[0]) {
        cell(&p->val[0], ver);
    } else if (kind[0]) {
        snprintf(t, sizeof(t), "not stated, %s", kind);
        cell(&p->val[0], t);
    } else {
        cell(&p->val[0], "not stated");
    }
    cell(&p->val[1], cw.part);
    snprintf(t, sizeof(t), "%u B bitstream", (unsigned)cw.bit_len);
    cell(&p->val[2], t);
    snprintf(t, sizeof(t), "%u B at 0x%X", (unsigned)cw.app_len, (unsigned)cw.app_load);
    cell(&p->val[3], t);
    cell(&p->val[4], cw.map == CFW_MAP_IDENTITY ? "identity" : "gideon_bl4");
    int m = hc_in_menu(path);
    cell(&p->val[5], m >= 0 ? "in the boot menu" : "not in the menu");
    if (cfw_is_name(path)) {                                      // T137: a .cfw/.ue2 can be made into a .cor
        cell(&p->msg, m >= 0 ? "A refreshes the entry\nS starts once    back: power cycle\nP packages it as a .cor in the cores folder" : ADD_HINT("S starts once    back: power cycle\nP packages it as a .cor in the cores folder"), HCT_OK);
    } else {
        cell(&p->msg, m >= 0 ? "A refreshes the entry\nS starts once    back: power cycle" : ADD_HINT("S starts once    back: power cycle"), HCT_OK);
    }
}

// In a pick (a folder, or a firmware file to look into) the browser's own keys do nothing (HCX_BROWSE_PICK, HCX_BROWSE_INSPECT): the panel names none of them, it says what RETURN does.
static void panel_pick(HcPanel *p)
{
    const HcNav &v = hc_nav();
    const bool some = v.bsel >= 0 && v.bsel < v.bn, folder = some && v.bl[v.bsel].dir && strcmp(v.bl[v.bsel].name, "..");
    char t[320], sz[24] = "";
    p->err_vis = true;
    if (some && !v.bl[v.bsel].dir) {
        ui_size_text(sz, sizeof(sz), v.bl[v.bsel].size64);
        strncat(sz, "\n", sizeof(sz) - strlen(sz) - 1);
    }
    if (folder) {
        snprintf(t, sizeof(t), "RETURN opens this folder.");
    } else if (v.br_mode == HCB_INSPECT) {
        snprintf(t, sizeof(t), some && !v.bl[v.bsel].dir ? "%sNot a .cfw or .ue2 file." : "%sRETURN goes up a folder.", sz);
    } else {
        snprintf(t, sizeof(t), "%sRETURN uses the folder %s", sz, v.bpath);
    }
    cell(&p->title, some ? v.bl[v.bsel].name : "", HCT_INK);
    cell(&p->err, t, HCT_MUTED);
}

void hc_browse_panel(HcPanel *p)
{
    memset(p, 0, sizeof(*p));
    const HcNav &v = hc_nav();
    char path[200];
    if (hc_browse_at_media()) {
        panel_media(p);
        if (v.br_mode != HCB_NORMAL && p->msg_vis) {   // a pick formats nothing
            p->kv_vis[4] = false;
            cell(&p->msg, "RETURN opens it", HCT_MUTED);
        }
        return;
    }
    p->keys_mode = 0;
    if (v.br_mode == HCB_INSPECT && v.bsel >= 0 && v.bsel < v.bn && !v.bl[v.bsel].dir && hc_esp_pickable(v.bl[v.bsel].name)) {      // T152 D8: the pick says what RETURN does
        char sz[24], t[200];
        p->msg_vis = false;
        p->err_vis = true;
        ui_size_text(sz, sizeof(sz), v.bl[v.bsel].size64);
        snprintf(t, sizeof(t), "%s\nRETURN looks into this file for an ESP32 image set and its version. The file is only read, nothing is written.", sz);
        cell(&p->title, v.bl[v.bsel].name, HCT_INK);
        cell(&p->err, t, HCT_MUTED);
        return;
    }
    if (v.br_mode != HCB_NORMAL) {
        panel_pick(p);
        return;
    }
    bool sel_cor = hc_browse_sel_bundle(path, sizeof(path));
    if (!sel_cor) {                                   // a folder, a file the boot menu does not take, or nothing
        p->msg_vis = false;
        p->err_vis = true;
        if (v.bsel >= 0 && v.bsel < v.bn && !v.bl[v.bsel].dir) {
            char sz[24], t[200], labels[120];
            ui_size_text(sz, sizeof(sz), v.bl[v.bsel].size64);
            if (txu_is_name(v.bl[v.bsel].name)) {                   // T152: a MultiCore update says what it is and how it is installed (read when the keys have rested, T348 D2: the size till then)
                char tp[200];
                join(tp, sizeof(tp), v.bpath, v.bl[v.bsel].name);
                const HcBrManifest *m = hc_brread_manifest(tp, v.gen);
                if (m) {
                    snprintf(t, sizeof(t), "%s\n%s", sz, m->text);
                } else {
                    snprintf(t, sizeof(t), "%s", sz);
                }
            } else if (const int kind = u2a_kind(v)) {                   // T324 D16: an application file says what it is and what the keys do
                snprintf(t, sizeof(t), "%s\n%s", sz, kind == U2A3_KIND_APP ? "Application. RETURN starts it, A adds it to the apps." : "A library, not an application.");
            } else if (hc_txp_name(v.bl[v.bsel].name)) {                 // T271 D12
                snprintf(t, sizeof(t), "%s\nApp patch. P registers it: every core it fits then offers it in its Config menu.", sz);
            } else if (app_labels(labels, sizeof(labels))) {                // T324 D11
                snprintf(t, sizeof(t), "%s\nRETURN: %s", sz, labels);
            } else if (hc_is_zip_name(v.bl[v.bsel].name)) {
                snprintf(t, sizeof(t), "%s\nZip archive.", sz);
            } else {
                snprintf(t, sizeof(t), "%s\nNot a boot menu file: the boot menu takes .cor bundles and .cfw firmware.", sz);
            }
            cell(&p->title, v.bl[v.bsel].name, HCT_INK);
            cell(&p->err, t, HCT_MUTED);
        } else {
            cell(&p->title, "", HCT_INK);
            cell(&p->err, v.bn ? "Select a .cor bundle or a .cfw firmware to see its manifest." : "", HCT_MUTED);
        }
        return;
    }
    const HcBrManifest *bm = hc_brread_manifest(path, v.gen);
    if (!bm) {                                          // T348 D2: not read yet (a move reads nothing): the name and the size from the folder
        char sz[24];
        p->msg_vis = false;
        p->err_vis = true;
        ui_size_text(sz, sizeof(sz), v.bl[v.bsel].size64);
        cell(&p->title, v.bl[v.bsel].name, HCT_INK);
        cell(&p->err, sz, HCT_MUTED);
        return;
    }
    if (bm->full) {
        panel_full(p, path, *bm);
        return;
    }
    // T284 S3: a partial core of 0.3.x names itself and says why it is refused; adding and starting refuse it
    for (int i = 0; i < 7; i++) {
        p->kv_vis[i] = false;
    }
    p->msg_vis = false;
    p->err_vis = true;
    if (bm->ci_res == COR_ERR_PARTIAL) {
        cell(&p->title, bm->ci.name, HCT_INK);
        cell(&p->err, cor_result_str(COR_ERR_PARTIAL), HCT_WARN);
        return;
    }
    cell(&p->title, "Not a usable bundle", HCT_BAD);
    cell(&p->err, cor_result_str((cor_result_t)bm->ci_res), HCT_MUTED);
}

// ---- the network page and the WiFi page ------------------------------------------------------------------------------------------------------------
static int wifi_state_tone(const WifiNetStatus &w)
{
    switch (w.state) {
    case WN_LINK_UP: return HCT_OK;
    case WN_LINK_DOWN: return HCT_WARN;
    case WN_NO_MODULE: return HCT_BAD;
    default: return HCT_MUTED;
    }
}

// The action that was under way has ended: its result is the page's note. Both pages that show the WiFi (F7, the WiFi page of F8) call this.
void hc_wifi_op_poll(void)
{
    char v[160];
    static int last_wstate = -1;
    if ((int)g_st.wifi.state != last_wstate) {                       // a note about the module is stale once its state changed
        last_wstate = (int)g_st.wifi.state;
        hc_nnote_clear();
    }
    if (hc_wifi_op_run() && !g_st.wifi.busy) {
        hc_wifi_op_done();
        if (g_st.wifi.last == 0) {
            snprintf(v, sizeof(v), "%s: done", hc_wifi_op_text());
        } else {
            snprintf(v, sizeof(v), "%s: failed (%d)%s%s", hc_wifi_op_text(), g_st.wifi.last, g_st.wifi.why[0] ? ". " : "", g_st.wifi.why);
        }
        if (g_pl.net_note) {
            g_pl.net_note(v, g_st.wifi.last == 0 ? HCT_OK : HCT_BAD);
        } else {
            hc_nnote_set(v, g_st.wifi.last == 0 ? HCT_OK : HCT_BAD);
        }
    }
}

// State, network and IP address of the WiFi, on three labels (F7 and the WiFi page of F8 show the same).
void hc_wifi_texts3(char (&st)[160], const char *&net, const char *&ip)
{
    const WifiNetStatus &w = g_st.wifi;
    if (w.busy) {
        snprintf(st, sizeof(st), "%s ...", hc_wifi_op_run() ? hc_wifi_op_text() : "Busy");
    } else {
        snprintf(st, sizeof(st), "%s", wifi_state_word(w));                // the words of the radio row on the WiFi page (R6)
    }
    net = w.ssid[0] ? w.ssid : "(none)";
    ip = w.ip[0] ? w.ip : (w.state == WN_LINK_UP ? "waiting for an address" : "(none)");
}

static void fill3(HcCell *st, HcCell *net, HcCell *ipl)
{
    char v[160];
    const char *n, *ip;
    hc_wifi_texts3(v, n, ip);
    const WifiNetStatus &w = g_st.wifi;
    cell(st, v, w.busy ? HCT_WARN : wifi_state_tone(w));
    cell(net, n, w.ssid[0] ? HCT_INK : HCT_MUTED);
    cell(ipl, ip, w.ip[0] ? HCT_INK : HCT_MUTED);
}

void hc_net_texts(HcNetTexts *t)
{
    char v[160];
    memset(t, 0, sizeof(*t));
    snprintf(v, sizeof(v), g_st.enet ? "link up, %s" : "no link or no address yet%s", g_st.enet ? g_st.eip : "");
    cell(&t->eth, v, g_st.enet ? HCT_OK : HCT_WARN);
    char fv[64];
    ftp_state_text(ftp_state_now(), g_st.net, fv, sizeof(fv));
    cell(&t->ftp, fv);
    char rv[96] = "";
    if (g_pl.rest_text) {
        g_pl.rest_text(g_st.net, rv, sizeof(rv));
    }
    cell(&t->rest, rv);
    hc_wifi_op_poll();
    fill3(&t->wst, &t->wnet, &t->wip);
    bool mod = g_st.wifi.state != WN_NO_MODULE && g_st.wifi.mac[0];
    snprintf(v, sizeof(v), "%s%s%s", mod ? g_st.wifi.mac : "(none)", mod && g_st.wifi.module[0] ? "    " : "", mod ? g_st.wifi.module : "");
    cell(&t->wmac, v);
    const HcNav &nav = hc_nav();
    cell(&t->note, nav.nnote[0] ? nav.nnote : "Ethernet and WiFi are set in the rows below.", nav.nnote[0] ? nav.nnote_tone : HCT_MUTED);
}

void hc_board_texts(HcBoardTexts *t)
{
    BoardRaw r;
    BoardText x;
    memset(t, 0, sizeof(*t));
    boardinfo_read(&r);
    boardinfo_text(r, &x);
    cell(&t->fpga, x.fpga, strncmp(x.fpga, "unknown", 7) ? HCT_INK : HCT_BAD);
    cell(&t->fpga_id, x.fpga_id, x.fpga_id_ok ? HCT_INK : HCT_MUTED);
    cell(&t->flash, x.flash, r.jedec_ok ? HCT_INK : HCT_MUTED);
    cell(&t->flash_id, x.flash_id, x.flash_id_ok ? HCT_INK : HCT_MUTED);
}

const char *hc_wifi_net_set_name(int i)
{
    static const char *const id[NS_N] = { "radio", "dhcp", "ip", "mask", "gw", "dns" };
    return hc_item_title("settings/wifi", id[i]);
}

// T328 D13: the Ethernet page, as the WiFi page: three state lines, then the five rows; the four addresses are greyed while DHCP is on (Gideon's dhcp_change)
const char *hc_eth_set_name(int i)
{
    static const char *const id[EN_N] = { "dhcp", "ip", "mask", "gw", "dns" };
    return hc_item_title("settings/eth", id[i]);
}

const char *hc_eth_field_name(int row)
{
    static const char *const names[EN_N] = { "eth.dhcp", "eth.ip", "eth.mask", "eth.gw", "eth.dns" };
    return row >= 0 && row < EN_N ? names[row] : "";
}

int hc_eth_row_of(const char *key)
{
    for (int i = 0; i < EN_N; i++) {
        if (!strcmp(key, hc_eth_field_name(i))) {
            return i;
        }
    }
    return -1;
}

void hc_eth_texts(HcEthTexts *t)
{
    memset(t, 0, sizeof(*t));
    cell(&t->a, !g_st.ehave ? "No Ethernet interface" : g_st.elink ? "Link up" : "Link down", !g_st.ehave ? HCT_MUTED : g_st.elink ? HCT_OK : HCT_WARN);
    cell(&t->b, g_st.enet ? g_st.eip : "(none)", g_st.enet ? HCT_INK : HCT_MUTED);
    cell(&t->c, g_st.emac[0] ? g_st.emac : "(none)", g_st.emac[0] ? HCT_INK : HCT_MUTED);
    for (int i = 0; i < EN_N; i++) {
        const char *s = "";
        bool dim = false;
        if (!g_st.ecfg_ok) {
            s = "(no Ethernet store)";
            dim = true;
        } else if (i == EN_DHCP) {
            s = g_st.ecfg.dhcp ? "Enabled" : "Disabled";
        } else {
            s = i == EN_IP ? g_st.ecfg.ip : i == EN_MASK ? g_st.ecfg.netmask : i == EN_GW ? g_st.ecfg.gateway : g_st.ecfg.dns;
            dim = g_st.ecfg.dhcp;                                       // used with DHCP off only (Gideon greys them)
        }
        cell(&t->val[i], s, dim ? HCT_MUTED : HCT_INK);
        t->name_dim[i] = dim && i != EN_DHCP;
    }
    cell(&t->note, hc_nav().nnote, hc_nav().nnote_tone);
}

void hc_wifi_texts(HcWifiTexts *t)
{
    memset(t, 0, sizeof(*t));
    hc_wifi_op_poll();
    fill3(&t->a, &t->b, &t->c);
    hc_nav_clamp_nsel(NS_N);
    const WifiNetStatus &w = g_st.wifi;
    for (int i = 0; i < NS_N; i++) {
        const char *s = "";
        bool dim = false;
        if (i == NS_RADIO) {                                          // live from the driver, not from the store
            s = hc_wifi_radio_text(w);
            dim = w.state == WN_NO_MODULE;
        } else if (!g_st.wcfg_ok) {
            s = "(no WiFi store)";
            dim = true;
        } else if (i == NS_DHCP) {
            s = g_st.wcfg.dhcp ? "Enabled" : "Disabled";
        } else {
            s = i == NS_IP ? g_st.wcfg.ip : i == NS_MASK ? g_st.wcfg.netmask : i == NS_GW ? g_st.wcfg.gateway : g_st.wcfg.dns;
            dim = g_st.wcfg.dhcp;                                     // used with DHCP off only (Gideon greys them)
        }
        cell(&t->val[i], s, dim ? HCT_MUTED : HCT_INK);
        t->name_dim[i] = dim && i != NS_DHCP && i != NS_RADIO;
    }
    cell(&t->note, hc_nav().nnote, hc_nav().nnote_tone);
}

// ---- the settings page ----------------------------------------------------------------------------------------------------------------------------
bool hc_key_text(char *key) { return g_pl.key_text && g_pl.key_text(key); }
bool hc_key_unread(void) { return g_pl.key_unread && g_pl.key_unread(); }
bool hc_pin_text(char *pin) { return g_pl.pin_text && g_pl.pin_text(pin); }

// the declared id of a row (hostdecl.cc ITEMS: "settings.<id>")
const char *hc_set_id(int kind)
{
    static const char *const id[] = { "boot", "hdmi", "protect", "wifi", "ftp", "esp", "cores", "report", "av", "avcol", "setup", "coreapp", "power_cycle", "power_off", "joymenu", "format", "eth",
                                      "appslot", "fhbackup", "freelost", "compact", "delcopy", "showtest", "regadd", "ntp", "webkey", "mcfolder", "webpin", "corecheck", "led1", "led2", "led3", "syncpause", "confirmtime", "source", "source", "source", "source", "source", "source", "source", "source",
                                      "ndadd", "drive", "drive", "drive", "drive", "drive", "drive", "drive", "drive" };
    static_assert(sizeof(id) / sizeof(id[0]) == SK_COUNT && SK_SRCEND - SK_SRC0 == HC_REG_SRC_MAX && SK_COUNT - SK_ND0 == HC_ND_MAX, "one id per kind; a row per source and per drive");
    return kind >= 0 && kind < SK_COUNT ? id[kind] : "";
}

const char *hc_set_name(int kind) { return kind >= 0 && kind < SK_COUNT ? hc_item_title("settings", hc_set_id(kind)) : ""; }

// T328 D4: F8's tabs. A row is on one tab (D2, D10, D11); the divider separates the options above it from the actions below it (D5, D11).
static const char *const SET_TAB_TITLE[HC_SET_TABS] = { "Host menu", "Network", "Flash", "Registries", "Network drives" };

int hc_set_kinds_of_tab(int tab, int *k)
{
    int n = 0;
    switch (tab) {
    case 0:
        k[n++] = SK_BOOT;
        k[n++] = SK_COREAPP;                     // T297 D16: how a large core starts, beside how the board starts
        k[n++] = SK_HDMI;
        k[n++] = SK_SYNCPAUSE;                   // T395 D3, D5: the two times of a change of the picture, under the picture
        k[n++] = SK_CONFIRM;
        k[n++] = SK_AV;
        k[n++] = SK_AVCOL;
        k[n++] = SK_JOYMENU;                     // T287 D1: whether a joystick moves the menus
        k[n++] = SK_LED1;                        // T385 D1: what each case LED shows, for the host and every core
        k[n++] = SK_LED2;
        k[n++] = SK_LED3;
        k[n++] = SK_SETUP;                       // T294 D6
        k[n++] = SK_CORES;
        k[n++] = SK_REPORT;                      // D5: the three actions end the tab, after the divider
        k[n++] = SK_POWER_CYCLE;                 // T305 D1
        k[n++] = SK_POWER_OFF;
        break;
    case 1:
        k[n++] = SK_ETH;                         // D13
        k[n++] = SK_WIFI;
        k[n++] = SK_FTP;
        k[n++] = SK_NTP;                         // T331 P5 (#436)
        k[n++] = SK_ESP;
        k[n++] = SK_WEBPIN;                      // T360 D21: the PIN of the web page
        k[n++] = SK_WEBKEY;                      // T360 D17: the access key of the board; RETURN makes a new one, after a question
        break;
    case 2:                                      // T327 D4: "Flash Health & Maintenance": the options, then the actions after the divider (T328 D11)
        k[n++] = SK_APPSLOT;                     // T327 D6
        if (HOSTAPP_FLASH_LOCK) {
            k[n++] = SK_PROTECT;                 // T152 D9: only in a build with HOSTAPP_FLASH_LOCK
        }
        k[n++] = SK_CORECHECK;                   // T297 D17: the copy of the last large core, checked at every start
        k[n++] = SK_FHBACKUP;                    // T327 D7
        k[n++] = SK_MCFOLDER;                    // T358 D9 (#423): what lies in the flash and what in the MultiCore folder
        k[n++] = SK_FREELOST;
        k[n++] = SK_COMPACT;
        if (hc_nav().stab != 2 || hc_fh_has_copy()) {   // T327 Q10: only with a core copy on the drive (the shown tab reads it; another tab is not drawn)
            k[n++] = SK_DELCOPY;
        }
        k[n++] = SK_FORMAT;                      // T327 D10
        break;
    case 3:                                      // T328 D14: Show test entries, then the registries (the official one first), then the row that adds one
        k[n++] = SK_SHOWTEST;
        for (int i = 0; i < hc_reg_count() && i < HC_REG_SRC_MAX; i++) {
            k[n++] = SK_SRC0 + i;
        }
        k[n++] = SK_REGADD;
        break;
    case 4:                                      // T352: the network drives, one row each, then the row that adds one
        for (int i = 0; i < hc_nd_count() && i < HC_ND_MAX; i++) {
            k[n++] = SK_ND0 + i;
        }
        k[n++] = SK_NDADD;
        break;
    }
    return n;
}

int hc_set_kinds(int *k) { return hc_set_kinds_of_tab(hc_nav().stab, k); }

int hc_set_tab_of(int kind)
{
    for (int t = 0; t < HC_SET_TABS; t++) {
        int k[HC_SET_KINDS_CAP], n = hc_set_kinds_of_tab(t, k);
        for (int i = 0; i < n; i++) {
            if (k[i] == kind) {
                return t;
            }
        }
    }
    return -1;
}

int hc_set_divider(int tab)
{
    int k[HC_SET_KINDS_CAP], n = hc_set_kinds_of_tab(tab, k);
    for (int i = 0; i < n; i++) {
        if ((k[i] == SK_REPORT || k[i] == SK_FREELOST || k[i] == SK_FORMAT || k[i] == SK_SRC0 || k[i] == SK_REGADD) && i > 0) {   // D11: the first action; tab 4: the first registry
            return i;
        }
    }
    return -1;
}

bool hc_set_is_action(int kind) { return kind == SK_FREELOST || kind == SK_COMPACT || kind == SK_DELCOPY || kind == SK_FORMAT; }

int hc_set_foot(void)
{
    if (hc_nav().pw_ask) {
        return HCF_SET_ASK;                                    // T305: the question's keys while it stands
    }
    if (hc_nav().stab == 0) {
        return HCF_SET;
    }
    if (hc_nav().stab == 3) {
        return HCF_SET_REG;                                    // T328 D14: tab 4 names A and DEL
    }
    if (hc_nav().stab == 4) {
        return HCF_SET_ND;                                     // T352: tab 5 names A, DEL and T
    }
    if (hc_nav().stab == 2) {                                  // T327 S7 (UX review 2026-12-18): an action row says RETURN run, a running job only <- stops
        if (hc_fh_busy()) {
            return hc_fh_stoppable() ? HCF_SET_JOB : HCF_SET_WRITE;
        }
        int k[HC_SET_KINDS_CAP];
        const int n = hc_set_kinds(k), i = hc_nav().ssel;
        if (i >= 0 && i < n && hc_set_is_action(k[i])) {
            return HCF_SET_ACT;
        }
    }
    return HCF_SET_TAB;
}

char hc_set_letter(int kind) { return kind == SK_REPORT ? 'B' : kind == SK_POWER_CYCLE ? 'P' : kind == SK_POWER_OFF ? 'O' : kind == SK_REGADD || kind == SK_NDADD ? 'A' : 0; }   // T328 D14: A adds a registry; T352: or a network drive
// T352: the fifth tab does not fit the strip of the compact canvas (480p, 576p: 720 wide) with its whole name; there it is "Drives" (the tabs also take less room round them, trx_tabstrip_build)
const char *hc_set_tab_title(int tab) { return tab >= 0 && tab < HC_SET_TABS ? (tab == 4 && g_compact ? "Drives" : SET_TAB_TITLE[tab]) : ""; }
bool hc_set_tab_has_data(int tab) { return tab == 0 || tab == 1 || tab == 2; }

void hc_set_report_name(const char *name) { snprintf(g_rep_last, sizeof(g_rep_last), "%s", name); }

void hc_set_row_text(int kind, const char *&name, char (&v)[64], const char *&help, bool with_help)
{
    const BootCfg &cfg = hc_cfg();
    name = "";
    help = "";
    v[0] = 0;
    switch (kind) {
    case SK_BOOT:
        name = hc_set_name(SK_BOOT);
        snprintf(v, sizeof(v), "%s", bootcfg_boot_name(cfg.boot));
        help = cfg.boot == BOOT_AUTO ? "Auto: the auto core starts at power-on, with its auto config. C= or fire on port 1 at power-on shows the menu."
             : cfg.boot == BOOT_LAST ? "Last: the core that was started last starts at power-on, with the config it had. C= or fire on port 1 at power-on shows the menu."
                                     : "Menu: the boot menu comes up at power-on. Nothing starts until you choose.";
        break;
    case SK_COREAPP:
        name = hc_set_name(SK_COREAPP);
        snprintf(v, sizeof(v), "%s", hs_app_flash() ? "Flash" : "Core medium");
        help = hs_app_flash() ? "Flash: the program is copied to the flash too, so the first start of a core takes longer. Every later start, also Last at power-on, is a fast start from the flash. Stock firmware always does this."
                              : "Core medium: a large core's program is read from where the core lies at each start; only the bitstream is in flash. No fast start, also not for Last at power-on. Stock firmware uses the flash.";
        break;
    case SK_HDMI: {
        name = hc_set_name(SK_HDMI);
        const HvState *hs = hv_state();
        int up = hc_picture_hdmi();
        if (hs->def_hdmi < 0) {
            snprintf(v, sizeof(v), "%s: %s", g_compact ? "screen" : "from the screen", up < 0 ? "?" : video_hdmi_name(up));   // the compact value column is the rest of a narrow row
        } else if (hv_offered(hs->mask, hs->def_sys, hs->def_hdmi)) {
            snprintf(v, sizeof(v), "%s", video_hdmi_name(hs->def_hdmi));
        } else {
            snprintf(v, sizeof(v), "%s (not offered, %s up)", video_hdmi_name(hs->def_hdmi), up < 0 ? "?" : video_hdmi_name(up));
        }
        static char h[160];
        snprintf(h, sizeof(h), "Only the modes the screen names are offered. A change asks for a key within %s, else it goes back. RETURN or V opens the modes.",
                 VID_CONFIRM_TIME[hv_confirm_time()].name);
        help = h;
        break;
    }
    case SK_SYNCPAUSE:
        name = hc_set_name(SK_SYNCPAUSE);
        snprintf(v, sizeof(v), "%s", VID_SYNC_PAUSE[hv_sync_pause()].name);
        help = "How long HDMI stays off when the picture mode changes. Longer helps a screen or capture device that stays black until the cable is replugged. Cores too.";
        break;
    case SK_CONFIRM:
        name = hc_set_name(SK_CONFIRM);
        snprintf(v, sizeof(v), "%s", VID_CONFIRM_TIME[hv_confirm_time()].name);
        help = "How long 'Keep this picture?' waits for a key before the previous mode comes back. A core takes it at its next start.";
        break;
    case SK_AV:
        name = hc_set_name(SK_AV);
        snprintf(v, sizeof(v), "%s", cfg.vid_av == 2 ? "S-Video" : cfg.vid_av ? "RGB" : "Off");
        help = "A/V port: RGB for SCART, S-Video for a monitor or TV, Off for no output. A core's Analog 'from Host' takes this. Saved at once.";
        break;
    case SK_AVCOL:
        name = hc_set_name(SK_AVCOL);
        snprintf(v, sizeof(v), "%s", cfg.vid_avcol == 2 ? "PAL" : cfg.vid_avcol == 1 ? "NTSC" : "Auto");
        help = "Colour system of the analogue picture: Auto is PAL at 50 Hz and NTSC at 60 Hz. A TV that shows PAL in black and white needs NTSC. Saved at once.";
        break;
    case SK_JOYMENU:
        name = hc_set_name(SK_JOYMENU);
        snprintf(v, sizeof(v), "%s", hs_joystick_menu() ? "On" : "Off");
        help = hs_joystick_menu() ? "On: a joystick in a control port moves the menus too, as an Amiga mouse in a port does. The host follows at once, a core at its next start."
                                  : "Off: only the keyboard moves the menus; a joystick or mouse in a port does not. The host follows at once, a core at its next start.";
        break;
    case SK_LED1:
    case SK_LED2:
    case SK_LED3:
        name = hc_set_name(kind);
        snprintf(v, sizeof(v), "%s", ledshare_labels()[hs_led(kind - SK_LED1)]);
        help = kind == SK_LED3 ? "What the third LED line at P6 shows; Auto: off. The host follows at once, a core at its next start."
                               : "What this LED at P6 shows; Auto: as before, the core sets it. The host follows at once, a core at its next start.";
        break;
    case SK_PROTECT:
        name = hc_set_name(SK_PROTECT);
        snprintf(v, sizeof(v), "%s", flashprot_enabled() ? "on" : "off");
        help = flashprot_enabled() ? "On: a large core's start locks the host and its app (flash 0x000000-0x3FFFFF) until power-off. LEFT/RIGHT: off."
                                   : "Off: a large core can write the whole flash, the host included. LEFT/RIGHT: on, locks it until power-off.";   // UX review 2026-12-18: what it does and the key; the status registers are in the log at the handover
        break;
    case SK_WIFI:
        name = hc_set_name(SK_WIFI);
        snprintf(v, sizeof(v), "open");
        help = "Use DHCP or static addresses, the access point list, enter an access point, connect to the last one, disconnect, forget. The cores show the WiFi and switch it on and off.";
        break;
    case SK_FTP: {
        name = hc_set_name(SK_FTP);
        ftp_state_text(ftp_state_now(), g_st.net, v, sizeof(v));          // the words of the Network page's FTP row
        help = "Switches the FTP file service. Stored in host.cfg; the listener follows at once, a connection that is already open ends with its session.";
        break;
    }
    case SK_NTP:                                                         // T331 P5 (#436): the same words as the FTP service's on / off
        name = hc_set_name(SK_NTP);
        snprintf(v, sizeof(v), "%s", ntp_state_now() ? "on" : "off");
        help = ntp_state_now() ? "On: the clock is set from the time servers when a network is up. LEFT/RIGHT: off. Stored in host.cfg."
                               : "Off: no time servers; the clock is set once when a download needs it. LEFT/RIGHT: on. Stored in host.cfg.";
        break;
    case SK_WEBPIN: {                                                    // T360 D21
        name = hc_set_name(SK_WEBPIN);
        char pin[UIC_PIN_LEN + 1], key[UIC_TOKEN_LEN + 1];
        const bool have = hc_pin_text(pin), unread = !have && !hc_key_text(key) && hc_key_unread();
        snprintf(v, sizeof(v), "%s", have ? pin : unread ? "cannot be read now" : "not set");
        help = have ? "The web page asks for these four digits once in each browser. RETURN changes them; browsers that are in stay in until a new access key is made."
                    : unread ? "The file with the PIN cannot be read now: is the card or stick with the settings in?"
                             : "The first visit of the web page sets the four digits, or RETURN does it here.";
        break;
    }
    case SK_WEBKEY: {                                                    // T360 D17: the key in full, as it stands in the file
        static char key_help[240];
        name = hc_set_name(SK_WEBKEY);
        char key[UIC_TOKEN_LEN + 1];
        const bool have = hc_key_text(key), unread = !have && hc_key_unread();
        snprintf(v, sizeof(v), "%s", have ? key : unread ? "cannot be read now" : "none");
        if (with_help) {
            const SetPath p(SETF_API_TOKEN);
            const bool there = strncmp(p.path, SETLOC_NOWHERE, 2) != 0;
            snprintf(key_help, sizeof(key_help), "%s%s%s", have ? "Your scripts need this key; the web page asks for the PIN. RETURN makes a new one; the old one ends at once."
                                                             : unread ? "The key's file cannot be read now, so no new key is made: is the card or stick with the settings in?"
                                                                      : "Scripts need a key. RETURN makes one; it stays until you make a new one here.",
                     unread ? "" : " FTP: ", unread ? "" : there ? p.path : "the card or stick with the settings is not there");
            help = key_help;
        }
        break;
    }
    case SK_ETH:
        name = hc_set_name(SK_ETH);
        snprintf(v, sizeof(v), "open");
        help = "Use DHCP or static addresses for the Ethernet port, and the state of the link and the address in use. Saved at once and applied to the running interface.";
        break;
    case SK_ESP:
        name = hc_set_name(SK_ESP);
        snprintf(v, sizeof(v), "open");
        help = "Looks into a firmware file for its ESP32 image set and version. RETURN opens the File Browser; pick the file there. Reads the file only, writes nothing.";
        break;
    case SK_CORES:
        name = hc_set_name(SK_CORES);
        snprintf(v, sizeof(v), "open");
        help = "Each core's folder, its ROM files and saves. The page sets the ROM folder (R), imports from it (I) and deletes the files of no core (DEL).";
        break;
    case SK_MCFOLDER:
        name = hc_set_name(SK_MCFOLDER);
        hc_move_row(v, sizeof(v));
        help = "RETURN puts everything of MultiCore into its folder, or moves all to another medium or folder (\"+ settings\": they are in the folder). It asks first; the board restarts at the end.";
        break;
    case SK_SETUP:
        name = hc_set_name(SK_SETUP);
        snprintf(v, sizeof(v), "open");
        help = "The setup wizard of the first start: System Mode, the core folders, the ROMs of each core, the boot menu and the configs. RETURN opens it; <- ends it on any page.";
        break;
    case SK_REPORT:
        name = hc_set_name(SK_REPORT);
        snprintf(v, sizeof(v), "%s", g_rep_last[0] ? g_rep_last : "write a file");
        help = "RETURN writes report/<date-time>.txt to the MultiCore folder, a card or a stick: versions, settings, cores, last log lines. No passwords or keys. Also at /v1/report.";   // T385: three lines at 480p (tab 1 has fourteen rows)
        break;
    case SK_POWER_CYCLE:
        name = hc_set_name(SK_POWER_CYCLE);
        help = "RETURN asks first, then the ESP32 control module switches the board off and on, as the power button does. What is running ends.";
        break;
    case SK_POWER_OFF:
        name = hc_set_name(SK_POWER_OFF);
        help = "RETURN asks first, then the ESP32 control module switches the board off. What is running ends; the power button starts it again.";
        break;
    case SK_FORMAT:
        name = hc_set_name(SK_FORMAT);
        help = "RETURN asks first, then the flash drive /Flash is formatted: every file on it is erased (boot menu, settings, ROMs). Copy them back by FTP afterwards.";
        break;
    case SK_APPSLOT:
        name = hc_set_name(SK_APPSLOT);
        snprintf(v, sizeof(v), "%u clusters (%u KiB)", (unsigned)hc_fh_app_slot(), (unsigned)hc_fh_app_slot() * 4);
        help = "The room of the application slot in " SETLOC_FLASH_TRX ": a large core's program must fit. LEFT/RIGHT change it by 64 clusters (256 KiB); stored at once, the slot follows at the next start.";
        break;
    case SK_CORECHECK:
        name = hc_set_name(SK_CORECHECK);
        snprintf(v, sizeof(v), "%s", hs_core_check() ? "On" : "Off");
        help = "On: every core start checks the core again and compares the copy in the flash: slower. For cores that freeze at the start.";
        break;
    case SK_FHBACKUP:
        name = hc_set_name(SK_FHBACKUP);
        snprintf(v, sizeof(v), "%s", hc_fh_backup_text());
        help = "LEFT/RIGHT: DDR2 (fast) or a card or stick (survives a power cut).";
        break;
    case SK_FREELOST: {
        name = hc_set_name(SK_FREELOST);
        const char *why = hc_nav().stab == 2 ? hc_fh_free_why(0) : 0;     // Q8: while there is nothing to free (or the drive cannot be), the help says it
        help = why ? why : "RETURN gives the clusters back that the FAT marks used and no file holds. No file changes.";
        break;
    }
    case SK_COMPACT: {
        name = hc_set_name(SK_COMPACT);
        const char *why = hc_nav().stab == 2 ? hc_fh_compact_why(0) : 0;
        if (why) {
            help = why;
            break;
        }
        help = "RETURN asks first, then every file of /Flash is copied to the backup place and written back in one run each: the free space becomes one run. <- stops it before it deletes.";
        break;
    }
    case SK_DELCOPY:
        name = hc_set_name(SK_DELCOPY);
        help = "RETURN asks first, then the copy of the last large core in /Flash/legacy is deleted. It is a cache: the next start of a large core writes it again.";
        break;
    case SK_SHOWTEST:
        name = hc_set_name(SK_SHOWTEST);
        snprintf(v, sizeof(v), "%s", hc_reg_show_test() ? "On" : "Off");
        help = hc_reg_show_test() ? "On: F5 Download lists the registries' test entries too, marked test. They are not releases."
                                  : "Off: F5 Download lists the stable entries only. On lists the test entries too, marked test.";
        break;
    case SK_REGADD:
        name = hc_set_name(SK_REGADD);
        help = "RETURN or A opens the entry field: type the URL of a registry repository on GitHub. F5 Download lists its cores beside the official ones.";
        break;
    case SK_NDADD:
        name = hc_set_name(SK_NDADD);
        help = "RETURN or A adds a network drive: an NFS export or an SMB share.";
        break;
    default:
        if (kind >= SK_ND0 && kind < SK_COUNT) {
            static char nd_help[256];
            const HcNdRow *r = hc_nd_row(kind - SK_ND0);
            if (r) {
                name = r->name;
                hc_nd_value(*r, v, sizeof(v));
                hc_nd_help(*r, nd_help, sizeof(nd_help));
                help = nd_help;
            }
            break;
        }
        if (kind >= SK_SRC0 && kind < SK_SRCEND) {
            static char src_help[320];
            const int i = kind - SK_SRC0;
            name = hc_reg_name(i);
            snprintf(v, sizeof(v), "%s", hc_reg_official(i) ? "default" : "");
            snprintf(src_help, sizeof(src_help), hc_reg_official(i) ? "%s - the official registry, read first. It stays: it has no DEL."
                                                                    : "%s - added by URL. DEL removes it after a question; its cores stay installed and show as no source in F5.",
                     hc_reg_url(i));
            help = src_help;
        }
        break;
    }
}

bool hc_set_toggle_state(int kind)
{
    switch (kind) {
    case SK_PROTECT: return flashprot_enabled();
    case SK_FTP: return ftp_state_now().on;
    case SK_NTP: return ntp_state_now();
    case SK_SHOWTEST: return hc_reg_show_test();             // the page draws a toggle from this
    }
    return false;
}

const char *hc_set_key_name(int kind)
{
    static const char *const n[] = { "settings.boot", "settings.hdmi", "settings.protect", "settings.wifi", "settings.ftp",
                                     "settings.esp", "settings.cores", "settings.report", "settings.av", "settings.avcol", "settings.setup", "settings.coreapp", "settings.power_cycle", "settings.power_off", "settings.joymenu", "settings.format", "settings.eth",
                                     "settings.appslot", "settings.fhbackup", "settings.freelost", "settings.compact", "settings.delcopy", "settings.showtest", "settings.regadd", "settings.ntp", "settings.webkey", "settings.mcfolder", "settings.webpin", "settings.corecheck", "settings.led1", "settings.led2", "settings.led3", "settings.syncpause", "settings.confirmtime",
                                     "settings.source", "settings.source", "settings.source", "settings.source", "settings.source", "settings.source", "settings.source", "settings.source",
                                     "settings.ndadd", "settings.drive", "settings.drive", "settings.drive", "settings.drive", "settings.drive", "settings.drive", "settings.drive", "settings.drive" };
    return kind >= 0 && kind < SK_COUNT ? n[kind] : "";
}

// A row of a field that stands for several is named with its place: "settings.source#2" is the registry row 2, "settings.drive#0" the first network drive.
const char *hc_set_key_at(int kind, char *buf, int n)
{
    if (kind >= SK_SRC0 && kind < SK_SRCEND) {
        snprintf(buf, (size_t)n, "%s#%d", hc_set_key_name(kind), kind - SK_SRC0);
    } else if (kind >= SK_ND0 && kind < SK_COUNT) {
        snprintf(buf, (size_t)n, "%s#%d", hc_set_key_name(kind), kind - SK_ND0);
    } else {
        snprintf(buf, (size_t)n, "%s", hc_set_key_name(kind));
    }
    return buf;
}

int hc_set_kind_of(const char *key)
{
    const char *hash = strchr(key, '#');
    if (hash) {                                                           // a row with its place (hc_set_key_at)
        char base[32];
        const int len = (int)(hash - key);
        if (len <= 0 || len >= (int)sizeof(base)) {
            return -1;
        }
        memcpy(base, key, (size_t)len);
        base[len] = 0;
        const int first = hc_set_kind_of(base), at = atoi(hash + 1);
        if (at < 0 || first < 0) {
            return -1;
        }
        if (first == SK_SRC0) {
            return at < SK_SRCEND - SK_SRC0 ? SK_SRC0 + at : -1;
        }
        if (first == SK_ND0) {
            return at < SK_COUNT - SK_ND0 ? SK_ND0 + at : -1;
        }
        return -1;
    }
    for (int k = 0; k < SK_COUNT; k++) {
        if (!strcmp(key, hc_set_key_name(k))) {
            return k;
        }
    }
    return -1;
}

const char *hc_wifi_field_name(int row)
{
    static const char *const names[NS_N] = { "wifi.radio", "wifi.dhcp", "wifi.ip", "wifi.mask", "wifi.gw", "wifi.dns" };
    return row >= 0 && row < NS_N ? names[row] : "";
}

int hc_wifi_row_of(const char *key)
{
    for (int i = 0; i < NS_N; i++) {
        if (!strcmp(key, hc_wifi_field_name(i))) {
            return i;
        }
    }
    return -1;
}

// ---- the header chips ---------------------------------------------------------------------------------------------------------------------------
const char *hc_chip_net_text(void) { return g_st.chip_txt; }

void hc_chips_sig(char *out, int n)
{
    snprintf(out, n, "%d%d%d%d%s", g_st.usb, g_st.sd, g_st.net, g_st.lan, g_st.ip);
}

int hc_chips(HcChip *out, int cap)
{
    int n = 0;
    net_chip_text(g_st.chip_txt, sizeof(g_st.chip_txt), g_st.net && g_st.lan ? g_st.ip : "", g_st.net && !g_st.lan ? g_st.ip : "", NET_NONE_TEXT);        // D5: "LAN x" / "WiFi x"; the cable first
    if (n < cap) {
        snprintf(out[n].text, sizeof(out[n].text), "%s", g_st.chip_txt);
        out[n++].ok = g_st.net;
    }
    if (n < cap) {
        snprintf(out[n].text, sizeof(out[n].text), "USB");
        out[n++].ok = g_st.usb;
    }
    if (g_st.sd && n < cap) {                                    // T415: no card, no chip
        snprintf(out[n].text, sizeof(out[n].text), "SD");
        out[n++].ok = g_st.sd;
    }
    // T221 D12/D14: the host gateware's SemVer (T284: no contract and no host key any more)
    if (n < cap) {
        const char *hv = g_pl.host_version ? g_pl.host_version : "";
        snprintf(out[n].text, sizeof(out[n].text), "host %s", hv);
        out[n++].ok = false;
    }
    if (n < cap) {
        snprintf(out[n].text, sizeof(out[n].text), "app %s", g_pl.app_version ? g_pl.app_version : "");
        out[n++].ok = false;
    }
    return n;
}

// ---- the dump ------------------------------------------------------------------------------------------------------------------------------------------
// Every page of the table prints what it shows now, one line per row, from the producers above. A bench reads the table against the declaration's page list and the
// render bench against what the screen drew.
namespace {

struct Out {
    char *p;
    int cap, n;
    void add(const char *fmt, ...) __attribute__((format(printf, 2, 3)))
    {
        if (n >= cap - 1) {
            return;
        }
        va_list ap;
        va_start(ap, fmt);
        int k = vsnprintf(p + n, cap - n, fmt, ap);
        va_end(ap);
        n += k < cap - n ? k : cap - n - 1;
    }
};

const char *tone_name(int t)
{
    static const char *const n[] = { "-", "ink", "muted", "ok", "warn", "bad", "host" };
    return t >= 0 && t < 7 ? n[t] : "?";
}

void cellrow(Out &o, const char *id, const HcCell &c)
{
    o.add("  %s|%s|%s%s\n", id, c.text, tone_name(c.tone), c.set ? "" : "|(not written)");
}

int dump_menu(char *out, int cap)
{
    Out o = { out, cap, 0 };
    const BootCfg &cfg = hc_cfg();
    HcMenuTexts t;
    hc_menu_texts(hc_nav().mfirst, cfg.n, &t);
    o.add("page menu|%s|%s\n", hc_page_title("menu"), hc_foot(HCF_MENU));
    o.add("  sub|%s\n  hint|%s|%s\n  pos|%s\n", t.sub, t.hint, t.hint_on ? "shown" : "hidden", t.pos);
    for (int i = 0; i < cfg.n; i++) {
        HcEntryRow r;
        if (hc_row_entry(i, true, &r)) {
            o.add("  row %d|%s|%s|%s|%s|%s|%s|%s|%s%s%s\n", i, r.name, r.sub, r.ver, r.badge, tone_name(r.badge_tone), r.def ? "auto" : "", r.tile, i == hc_nav().sel ? "SEL" : "", r.cfgbadge[0] ? "|cfg " : "", r.cfgbadge);
        }
    }
    return o.n;
}

int dump_edit(char *out, int cap)
{
    Out o = { out, cap, 0 };
    const BootCfg &cfg = hc_cfg();
    HcEditTexts t;
    hc_edit_texts(hc_nav().efirst, &t);
    o.add("page edit|%s|%s\n", hc_page_title("edit"), hc_edit_foot());
    o.add("  auto|%s\n  menu|%s\n  pos|%s\n", t.autol, t.menu, t.pos);
    for (int i = 0; i < cfg.n; i++) {
        HcEntryRow r;
        if (hc_row_entry(i, false, &r)) {
            o.add("  row %d|%s|%s|%s|%s|%s|%s|%s%s%s\n", i, r.name, r.sub, r.ver, r.badge, tone_name(r.badge_tone), r.def ? "auto" : "", i == hc_nav().sel ? "SEL" : "", r.cfgbadge[0] ? "|cfg " : "", r.cfgbadge);
        }
    }
    return o.n;
}

int dump_browse(char *out, int cap)
{
    Out o = { out, cap, 0 };
    const HcNav &v = hc_nav();
    char t[200];
    hc_browse_title(t, sizeof(t));
    o.add("page browse|%s|%s\n", hc_page_title("browse"), hc_browse_foot());
    o.add("  path|%s\n", t);
    hc_browse_empty_text(t, sizeof(t));
    o.add("  empty|%s\n", t);
    for (int k = 0; k < v.bn; k++) {
        HcBrowseRow r;
        if (hc_browse_row(k, &r)) {
            o.add("  row %d|%s|%s|%s|%s\n", k, r.mark, r.name, r.size, k == v.bsel ? "SEL" : "");
        }
    }
    static HcPanel p;
    hc_browse_panel(&p);
    o.add("  panel|keys %d\n", p.keys_mode);
    cellrow(o, "title", p.title);
    for (int i = 0; i < 7; i++) {
        if (p.kv_vis[i]) {
            o.add("  kv %d|%s|%s|%s\n", i, hc_panel_key(p.keys_mode, i), p.val[i].text, p.val[i].set ? "" : "(not written)");
        }
    }
    if (p.msg_vis) {
        cellrow(o, "msg", p.msg);
    }
    if (p.err_vis) {
        cellrow(o, "err", p.err);
    }
    return o.n;
}

int dump_net(char *out, int cap)
{
    Out o = { out, cap, 0 };
    static HcNetTexts t;
    hc_net_texts(&t);
    o.add("page net|%s|%s\n", hc_page_title("net"), hc_foot(HCF_SET_TAB));
    cellrow(o, hc_item_title("net", "ethernet"), t.eth);
    cellrow(o, hc_item_title("net", "ftp"), t.ftp);
    cellrow(o, "REST", t.rest);
    cellrow(o, hc_item_title("net", "wifi_state"), t.wst);
    cellrow(o, hc_item_title("net", "wifi_net"), t.wnet);
    cellrow(o, hc_item_title("net", "wifi_addr"), t.wip);
    cellrow(o, hc_item_title("net", "wifi_mac"), t.wmac);
    cellrow(o, "note", t.note);
    return o.n;
}

int dump_download(char *out, int cap)
{
    Out o = { out, cap, 0 };
    static HcDlView v;
    hc_dl_view(&v);
    o.add("page download|%s|%s\n", hc_page_title("download"), hc_dl_foot(&v));
    if (v.state == HDL_CLOSED) {                                // F5 is not open: no registry was read
        return o.n;
    }
    o.add("  sub|%s\n", v.sub);
    if (v.state == HDL_GATE || v.state == HDL_NOCLIENT || v.state == HDL_NOINDEX) {
        for (int i = 0; v.state == HDL_GATE && i < 4; i++) {
            o.add("  gate|%s|%s|%s\n", v.gate_lab[i], v.gate_val[i], tone_name(v.gate_tone[i]));
        }
        o.add("  why|%s\n", v.why);
        return o.n;
    }
    for (int k = 0; k < v.rows && v.first + k < v.n; k++) {
        const HcDlRow &r = v.row[k];
        o.add("  row|%s|%s|%s|%s|%s|%s%s\n", r.name, r.ver, r.reg, r.mark, tone_name(r.mark_tone), r.host ? "HOST " : "", v.first + k == v.sel ? "SEL" : "");
    }
    if (v.pos[0]) {
        o.add("  pos|%s\n", v.pos);
    }
    if (v.empty[0]) {
        o.add("  empty|%s\n", v.empty);
    }
    if (v.busy) {
        o.add("  bar|%s|%s|%s|%s|%s\n", v.ptitle, v.pwhat, v.pbytes, v.ppct, v.pstep);
    }
    o.add("  help|%s\n", v.help);
    o.add("  note|%s|%s\n", v.note, tone_name(v.note_tone));
    return o.n;
}


int dump_settings(char *out, int cap)
{
    Out o = { out, cap, 0 };
    o.add("page settings|%s|%s\n", hc_page_title("settings"), hc_foot(hc_set_foot()));
    for (int t = 0; t < HC_SET_TABS; t++) {                    // every tab's rows (D4); the selection mark only on the tab that is shown
        o.add("  tab %d|%s|%s\n", t + 1, hc_set_tab_title(t), t == hc_nav().stab ? "SHOWN" : "");
        if (t == 2 && t == hc_nav().stab) {                    // T327 D4: the drive's data, on the tab that is shown (the check reads the drive)
            static HcFhView fv;
            hc_fh_view(&fv, 80);
            char map[2 * 80 + 2];
            int m = 0;
            for (int c = 0; c < fv.ncell && m < (int)sizeof(map) - 1; c++) {
                map[m++] = ".SFL"[fv.cell[c] & 3];
            }
            map[m] = 0;
            o.add("    map|%u per cell|%s\n", (unsigned)fv.per_cell, map);
            for (int i = 0; i < HC_FH_LINES; i++) {
                o.add("    data|%s|%s|%s\n", fv.lab[i], fv.val[i], tone_name(fv.tone[i]));
            }
        }
        int k[HC_SET_KINDS_CAP], n = hc_set_kinds_of_tab(t, k);
        for (int i = 0; i < n; i++) {
            char v[64];
            const char *name, *help;
            hc_set_row_text(k[i], name, v, help, true);
            o.add("    %s|%s|%s|%s|%s%s\n", hc_set_key_name(k[i]), name, v, help, hc_set_divider(t) == i ? "DIV " : "", t == hc_nav().stab && i == hc_nav().ssel ? "SEL" : "");
        }
    }
    return o.n;
}

int dump_wifi(char *out, int cap)
{
    Out o = { out, cap, 0 };
    static HcWifiTexts t;
    hc_wifi_texts(&t);
    o.add("page settings/wifi|%s|%s\n", hc_page_title("settings/wifi"), hc_foot(HCF_WM));
    cellrow(o, hc_item_title("settings/wifi", "state"), t.a);
    cellrow(o, hc_item_title("settings/wifi", "net"), t.b);
    cellrow(o, hc_item_title("settings/wifi", "addr"), t.c);
    for (int i = 0; i < NS_N; i++) {
        o.add("  %s|%s|%s|%s|%s%s\n", hc_wifi_field_name(i), hc_wifi_net_set_name(i), t.val[i].text, tone_name(t.val[i].tone), t.name_dim[i] ? "dim " : "", i == hc_nav().nsel ? "SEL" : "");
    }
    cellrow(o, "note", t.note);
    return o.n;
}

int dump_eth(char *out, int cap)
{
    Out o = { out, cap, 0 };
    static HcEthTexts t;
    hc_eth_texts(&t);
    o.add("page settings/eth|%s|%s\n", hc_page_title("settings/eth"), hc_foot(HCF_ET));
    cellrow(o, hc_item_title("settings/eth", "state"), t.a);
    cellrow(o, hc_item_title("settings/eth", "addr"), t.b);
    cellrow(o, hc_item_title("settings/eth", "mac"), t.c);
    for (int i = 0; i < EN_N; i++) {
        o.add("  %s|%s|%s|%s|%s%s\n", hc_eth_field_name(i), hc_eth_set_name(i), t.val[i].text, tone_name(t.val[i].tone), t.name_dim[i] ? "dim " : "", i == hc_nav().nsel ? "SEL" : "");
    }
    cellrow(o, "note", t.note);
    return o.n;
}

int dump_cores(char *out, int cap)
{
    Out o = { out, cap, 0 };
    char h[HC_CM_LINE];
    int ht;
    hc_cm_head(h, sizeof(h), &ht);
    o.add("page settings/cores|%s|%s\n", hc_page_title("settings/cores"), hc_cm_foot());
    o.add("  head|%s|%s\n", h, tone_name(ht));
    for (int i = 0; i < hc_cm_lines(); i++) {
        int tone;
        char fl[HC_CM_LINE + 8];
        const char *l = hc_cm_flat(i, &tone, fl, sizeof(fl));
        o.add("  line %d|%s|%s\n", i, l, tone_name(tone));
    }
    int mt;
    const char *m = hc_cm_msg(&mt);
    o.add("  msg|%s|%s\n", m, tone_name(mt));
    return o.n;
}

int dump_colors(char *out, int cap)
{
    Out o = { out, cap, 0 };
    o.add("page colors|%s|\n", hc_page_title("colors"));
    o.add("  text|%s\n  pattern|%c\n", HC_COLORS_TEXT, hc_nav().cpat ? hc_nav().cpat : '-');
    return o.n;
}

int dump_apps(char *out, int cap)
{
    Out o = { out, cap, 0 };
    o.add("page apps|%s|%s\n", hc_page_title("apps"), hc_foot(HCF_APPS));
    for (int i = 0; hc_apps_list && i < hc_apps_list->count(); i++) {
        char name[64], ver[24];
        if (hc_apps_list->row(i, name, sizeof(name), ver, sizeof(ver))) {
            o.add("  row|%s|%s|%s\n", name, ver, i == hc_apps_list->sel() ? "SEL" : "");
        }
    }
    return o.n;
}

}  // namespace

const HcPageDef HC_PAGES[] = {
    { "menu", dump_menu },
    { "browse", dump_browse },
    { "download", dump_download },
    { "edit", dump_edit },
    { "net", dump_net },
    { "settings", dump_settings },
    { "settings/wifi", dump_wifi },
    { "settings/eth", dump_eth },
    { "settings/cores", dump_cores },
    { "colors", dump_colors },
    { "apps", dump_apps },
};
const int HC_NPAGES = (int)(sizeof(HC_PAGES) / sizeof(HC_PAGES[0]));

int hc_rows_dump(char *out, int cap)
{
    int n = 0;
    out[0] = 0;
    for (int i = 0; i < HC_NPAGES && n < cap - 1; i++) {
        n += HC_PAGES[i].dump(out + n, cap - n);
    }
    return n;
}

// ---- T383 D9: the settings for the logs -----------------------------------------------------------------------------------------
static void st_line(char *out, int cap, int &o, const char *name, const char *v)
{
    char l[160];
    int n = snprintf(l, sizeof(l), "%s: %s\n", name, v);
    if (n > 0 && n < (int)sizeof(l) && o + n < cap) {
        memcpy(out + o, l, (size_t)n + 1);
        o += n;
    }
}

int hc_settings_text(char *out, int cap)
{
    int o = 0, drives = 0;
    out[0] = 0;
    for (int t = 0; t < HC_SET_TABS; t++) {
        int k[HC_SET_KINDS_CAP], n = hc_set_kinds_of_tab(t, k);
        for (int i = 0; i < n; i++) {
            const int s = k[i];
            if (s >= SK_ND0) {
                drives++;
                continue;
            }
            if (hc_set_is_action(s) || s == SK_CORES || s == SK_SETUP || s == SK_REPORT || s == SK_POWER_CYCLE || s == SK_POWER_OFF || s == SK_ETH || s == SK_WIFI || s == SK_ESP
                || s == SK_REGADD || s == SK_NDADD) {
                continue;                                   // a row that opens a page or does something holds no setting
            }
            const char *name, *help;
            char v[64];
            hc_set_row_text(s, name, v, help, false);
            if (s == SK_WEBPIN || s == SK_WEBKEY) {         // never the digits or the key
                char pin[UIC_PIN_LEN + 1], key[UIC_TOKEN_LEN + 1];
                snprintf(v, sizeof(v), "%s", (s == SK_WEBPIN ? hc_pin_text(pin) : hc_key_text(key)) ? "set" : "not set");
                memset(pin, 0, sizeof(pin));
                memset(key, 0, sizeof(key));
                name = s == SK_WEBPIN ? name : "Script access";     // the report withholds the value of a name that ends in "key"
            }
            if (s >= SK_SRC0 && s < SK_SRCEND) {
                char src[64];
                snprintf(src, sizeof(src), "%s", name);
                st_line(out, cap, o, "Registry", src);
            } else if (name[0]) {
                st_line(out, cap, o, name, v[0] ? v : "-");
            }
        }
    }
    char d[8];
    snprintf(d, sizeof(d), "%d", drives);
    st_line(out, cap, o, "Network drives", d);
    st_line(out, cap, o, "WiFi", wifi_state_word(g_st.wifi));
    st_line(out, cap, o, "ESP32 module", g_st.wifi.module[0] ? g_st.wifi.module : "not read yet");
    return o;
}
