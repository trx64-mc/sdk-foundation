// The page "Cores and ROMs" (host_core_cm.h): the code of hostui.cc's cm_* functions, moved with its texts unchanged.
#include "host_core_cm.h"
#include "cachefile.h"
#include "host_core_nav_rw.h"
#include "host_core_flow_fileops.h"
#include "mediaui.h"
#include "keyboard.h"
#include "hostkeys.h"
#include "hostsetup.h"
#include "romimport.h"
#include <stdio.h>
#include <string.h>

#define CM_LINES 200     // the page holds at most 198 lines: 64 cores, the orphans (CM_ORPHANS), the duplicates and the notes

namespace {

struct CmLine {
    char t[HC_CM_LINE];
    uint8_t tone;
    uint8_t entry;                      // a core, a file or a duplicate (the position counts these, not the headings)
};
CmReport g_rep;
CmLine g_lines[CM_LINES];
int g_nlines;
char g_msg[160];
uint8_t g_msg_tone;

void cm_add(int tone, const char *fmt, const char *a = "", const char *b = "", const char *c = "")
{
    if (g_nlines >= CM_LINES) {
        g_rep.truncated = true;
        return;
    }
    snprintf(g_lines[g_nlines].t, HC_CM_LINE, fmt, a, b, c);
    g_lines[g_nlines].entry = 0;
    g_lines[g_nlines++].tone = (uint8_t)tone;
}

void cm_entry(int tone, const char *t)
{
    int before = g_nlines;
    cm_add(tone, "%s", t);
    if (g_nlines > before) {
        g_lines[before].entry = 1;
    }
}

// The file name as a column holds it: at most 17 characters, a longer one cut with "..." (a column is the same width on every row).
void cm_file(char *out, int cap, const char *file)
{
    if (strlen(file) > 17 && cap > 17) {
        memcpy(out, file, 14);                           // by hand: the RISC-V image's printf ignores a precision
        memcpy(out + 14, "...", 4);
    } else {
        snprintf(out, cap, "%s", file);
    }
}

void lines_build(void)
{
    g_nlines = 0;
    char sz[24], t[HC_CM_LINE];
    if (hc_nav().cm_mode >= HCM_ASK1) {
        ui_size_text(sz, sizeof(sz), g_rep.delete_bytes);
        snprintf(t, sizeof(t), "These %d entries go (%s). Nothing else is touched.", g_rep.ndelete, sz);
        cm_add(HCT_WARN, "%s", t);
        for (int i = 0; i < g_rep.norph; i++) {
            if (g_rep.orph[i].deletable) {
                ui_size_text(sz, sizeof(sz), g_rep.orph[i].size);
                snprintf(t, sizeof(t), "%s%s   %s", g_rep.orph[i].path, g_rep.orph[i].dir ? "/" : "", g_rep.orph[i].dir ? "folder" : sz);
                cm_entry(HCT_INK, t);
            }
        }
        return;
    }
    if (g_rep.cores_found > g_rep.ncores) {
        snprintf(t, sizeof(t), "%d of %d cores read - delete is off", g_rep.ncores, g_rep.cores_found);
        cm_add(HCT_BAD, "%s", t);
    } else if (g_rep.incomplete) {
        cm_add(HCT_BAD, "A folder was too large to read: delete is off.");
    }
    cm_add(HCT_HOST, "Cores (%s)", g_rep.ncores ? "folder beside the .cor, its ROM files, its saves" : "none found in the cores folder of any medium");
    for (int i = 0; i < g_rep.ncores; i++) {
        const CmCore &c = g_rep.core[i];
        char rom[100], f[24];
        cm_file(f, sizeof(f), c.file);
        if (!c.folder) {
            snprintf(t, sizeof(t), "%s %s\tno folder yet", c.medium, f);
            cm_entry(HCT_MUTED, t);
            continue;
        }
        if (!c.known) {
            snprintf(rom, sizeof(rom), "ROMs ?\tsaves %d\tunknown core, can't check ROMs", c.saves);   // T318
            snprintf(t, sizeof(t), "%s %s\t%s", c.medium, f, rom);
            cm_entry(HCT_WARN, t);
            continue;
        }
        if (c.need == 0) {
            snprintf(rom, sizeof(rom), "no ROMs\tsaves %d", c.saves);
        } else if (c.have == c.need) {
            snprintf(rom, sizeof(rom), "ROMs %d/%d\tsaves %d", c.have, c.need, c.saves);
        } else {
            snprintf(rom, sizeof(rom), "ROMs %d/%d\tsaves %d\tmissing %s", c.have, c.need, c.saves, c.missing);
        }
        snprintf(t, sizeof(t), "%s %s\t%s", c.medium, f, rom);
        cm_entry(c.have == c.need ? HCT_OK : HCT_WARN, t);
    }
    int kept = 0;
    for (int i = 0; i < g_rep.norph; i++) {
        kept += !g_rep.orph[i].deletable;
    }
    ui_size_text(sz, sizeof(sz), g_rep.delete_bytes);
    if (g_rep.norph) {
        snprintf(t, sizeof(t), "Belong to no core (%d entries go with DEL, %s; %d are kept)", g_rep.ndelete, sz, kept);
        cm_add(HCT_HOST, "%s", t);
        for (int i = 0; i < g_rep.norph; i++) {
            const CmOrphan &o = g_rep.orph[i];
            char s2[24] = "";
            if (!o.dir) {
                ui_size_text(s2, sizeof(s2), o.size);
            }
            snprintf(t, sizeof(t), "%s %s%s  %s  (%s)", o.deletable ? "goes" : "kept", o.path, o.dir ? "/" : "", s2, o.why);
            cm_entry(o.deletable ? HCT_INK : HCT_MUTED, t);
        }
    } else {
        cm_add(HCT_HOST, "Belong to no core: nothing");
    }
    if (g_rep.ndups) {
        cm_add(HCT_HOST, "There twice or more (the same bytes)");
        for (int i = 0; i < g_rep.ndups; i++) {
            const CmDup &d = g_rep.dup[i];
            ui_size_text(sz, sizeof(sz), d.size);
            snprintf(t, sizeof(t), "%s  %s  in %d places: %s", d.name, sz, d.n, d.where[0]);
            cm_entry(HCT_INK, t);
            for (int k = 1; k < 3 && k < d.n; k++) {
                snprintf(t, sizeof(t), "    and %s%s", d.where[k], k == 2 && d.n > 3 ? " ..." : "");
                cm_add(HCT_MUTED, "%s", t);
            }
        }
    }
    if (g_rep.truncated) {
        cm_add(HCT_WARN, "More than this page holds: the lists are cut.");
    }
}

}  // namespace

int hc_cm_lines(void) { return g_nlines; }
const char *hc_cm_line(int i, int *tone)
{
    if (i < 0 || i >= g_nlines) {
        if (tone) {
            *tone = HCT_INK;
        }
        return "";
    }
    if (tone) {
        *tone = g_lines[i].tone;
    }
    return g_lines[i].t;
}
void hc_cm_pos(char *out, int cap, int top, int rows)
{
    int total = 0, first = 0, last = 0;
    for (int i = 0; i < g_nlines; i++) {
        if (!g_lines[i].entry) {
            continue;
        }
        total++;
        if (i >= top && i < top + rows) {
            if (!first) {
                first = total;
            }
            last = total;
        }
    }
    if (!total || !first || (first == 1 && last == total)) {      // T299 item 7: the position only where the list does not fit its window ("1-1 of 1" says nothing)
        snprintf(out, cap, "%s", "");
    } else {
        snprintf(out, cap, "%d-%d of %d", first, last, total);
    }
}

const char *hc_cm_cell(const char *line, int col, char *out, int cap)
{
    const char *s = line;
    for (int i = 0; i < col; i++) {
        s = strchr(s, '\t');
        if (!s) {
            return 0;
        }
        s++;
    }
    const char *e = col >= 3 ? 0 : strchr(s, '\t');          // the fourth cell takes the rest
    int n = e ? (int)(e - s) : (int)strlen(s);
    if (n >= cap) {
        n = cap - 1;
    }
    memcpy(out, s, n);
    out[n] = 0;
    for (int i = 0; i < n; i++) {
        if (out[i] == '\t') {
            out[i] = ' ';
        }
    }
    return out;
}

const char *hc_cm_flat(int i, int *tone, char *out, int cap)
{
    const char *l = hc_cm_line(i, tone);
    int n = 0;
    for (; *l && n + 2 < cap; l++) {
        if (*l == '\t') {
            out[n++] = ' ';
            out[n++] = ' ';
        } else {
            out[n++] = *l;
        }
    }
    out[n] = 0;
    return out;
}

int hc_cm_ndelete(void) { return g_rep.ndelete; }
const char *hc_cm_msg(int *tone)
{
    if (tone) {
        *tone = g_msg_tone;
    }
    return g_msg;
}

void hc_cm_say(int tone, const char *msg)
{
    g_msg_tone = (uint8_t)tone;
    snprintf(g_msg, sizeof(g_msg), "%s", msg);
}

void hc_cm_clamp_top(void)
{
    int maxtop = g_nlines > hc_nav_cores_rows() ? g_nlines - hc_nav_cores_rows() : 0;
    if (hc_nav().cm_top > maxtop) {
        hc_nav_rw().cm_top = maxtop;
    }
}

const char *hc_cm_foot(void)
{
    switch (hc_nav().cm_mode) {
    case HCM_ASK1: return hc_foot(HCF_CM_ASK1);
    case HCM_ASK2: return hc_foot(HCF_CM_ASK2);
    default: {
        const char *base = g_rep.ndelete ? hc_foot(HCF_CM_LIST) : hc_foot(HCF_CM_EMPTY);
        static char buf[320];                                                      // T296: a page of lines longer than its window names its paging keys
        return g_nlines > hc_nav_cores_rows() ? hc_foot_page(buf, sizeof(buf), base, HCX_CORES) : base;
    }
    }
}

void hc_cm_head(char *h, int cap, int *tone)
{
    *tone = HCT_MUTED;
    if (hc_nav().cm_mode == HCM_ASK1) {
        snprintf(h, cap, "Delete these %d entries? Press Y. RETURN or any other key is No.", g_rep.ndelete);
        *tone = HCT_WARN;
    } else if (hc_nav().cm_mode == HCM_ASK2) {
        snprintf(h, cap, "Really delete %d entries? No undo. Y again; other key is No.", g_rep.ndelete);
        *tone = HCT_BAD;
    } else if (hs_romdir()[0]) {                          // T414 D8: the head says the ROM folder
        char p[72];
        ri_short(hs_romdir(), p, sizeof(p), 60);
        snprintf(h, cap, "ROM folder: %s", p);
    } else {
        snprintf(h, cap, "%s", "No ROM folder set: R picks one.");
    }
}

namespace {
// CmFs::progress of the scan the page opens with: the environment's hook (hostui.cc shows it and looks for ESC); the scan of the cleanup (after a delete) shows nothing.
struct ProgressFs : CmFs {
    CmFs &in;
    const HcCmEnv &env;
    ProgressFs(CmFs &i, const HcCmEnv &e) : in(i), env(e) { }
    bool dir_exists(const char *d) { return in.dir_exists(d); }
    int list(const char *dir, CmEntry *out, int max) { return in.list(dir, out, max); }
    bool list_cut() { return in.list_cut(); }
    bool core_name(const char *p, char *name, int n) { return in.core_name(p, name, n); }
    bool core_roms(const char *p, CmRows *out) { return in.core_roms(p, out); }
    int core_sums(const char *p, RomSum *out, int max) { return in.core_sums(p, out, max); }
    bool core_setting(const char *p, const char *k, const char *v, char *s, int sc, char *d, int dc) { return in.core_setting(p, k, v, s, sc, d, dc); }
    bool core_read(const char *p, CmCoreRead *out) { return in.core_read(p, out); }
    bool core_known(const char *p, const char *k = 0, const char *v = 0) { return in.core_known(p, k, v); }   // T319: a core the table holds is no "Reading cores" step
    bool progress(const char *what, int done, int total, const char *file) { return env.progress && env.progress(env.ctx, what, done, total, file); }
};
}  // namespace

namespace {
bool g_have_rep;                // g_rep is a whole report
// Every scan of the page: T419 D8 the log line, D5 the hook
bool scan(const HcCmEnv &e, CmFs &list)
{
    const CacheStat was = cache_stat();
    const uint32_t t0 = cache_now();
    g_have_rep = cm_scan(list, *e.fo, &g_rep);
    char counts[128];
    cache_line(counts, sizeof(counts), was, t0);
    printf("[host] roms scan: %s\n", counts);
    if (e.done) {
        e.done(e.ctx);
    }
    return g_have_rep;
}
void show_report(void);
}  // namespace

bool hc_cm_open(const HcCmEnv &e)
{
    ProgressFs pfs(*e.cm, e);
    if (!scan(e, pfs)) {
        hc_note_clear();
        return false;
    }
    show_report();
    return true;
}

void hc_cm_show(const HcCmEnv &e)
{
    if (g_have_rep) {
        show_report();
    } else {
        hc_cm_open(e);
    }
}

namespace {
void show_report(void)
{
    hc_nav_rw().cm_mode = HCM_LIST;
    hc_nav_rw().cm_top = 0;
    g_msg[0] = 0;
    lines_build();
    hc_note_clear();
}
}  // namespace

void hc_cm_close(void)
{
    hc_nav_rw().cm_mode = HCM_OFF;
    hc_note_clear();
}

// The question the page asks (T192: the service shows it and answers it with the page's own keys): its text as the page draws it.
void hc_cm_ask_sync(const HcCmEnv &e)
{
    char h[HC_CM_LINE];
    if (!e.ask) {
        return;
    }
    if (hc_nav().cm_mode == HCM_ASK1) {
        snprintf(h, sizeof(h), "Delete these %d entries? Press Y. RETURN or any other key is No.", g_rep.ndelete);
        e.ask(e.ctx, h, 'y', KEY_ESCAPE);
    } else if (hc_nav().cm_mode == HCM_ASK2) {
        snprintf(h, sizeof(h), "Really delete %d entries? No undo. Y again; other key is No.", g_rep.ndelete);
        e.ask(e.ctx, h, 'y', KEY_ESCAPE);
    } else {
        e.ask(e.ctx, "", 0, 0);
    }
}

int hc_cm_clean_scan(const HcCmEnv &e, char *msg, int n)
{
    if (!scan(e, *e.cm) || g_rep.incomplete) {
        snprintf(msg, (size_t)n, "The scan was incomplete: nothing is offered for deletion.");
        return -1;
    }
    return g_rep.ndelete;
}

bool hc_cm_clean_run(const HcCmEnv &e, char *msg, int n)
{
    CmDelete dl;
    int tone;
    hc_fo_cores_delete(*e.flow, g_rep, &dl, msg, n, &tone);
    scan(e, *e.cm);
    return tone == HCT_OK;
}

static void key_inner(int act)
{
    HcNav &n = hc_nav_rw();
    int maxtop = g_nlines > hc_nav_cores_rows() ? g_nlines - hc_nav_cores_rows() : 0;
    if (act == HCA_CURSOR_UP) {
        n.cm_top = n.cm_top > 0 ? n.cm_top - 1 : 0;
        return;
    }
    if (act == HCA_CURSOR_DOWN) {
        n.cm_top = n.cm_top < maxtop ? n.cm_top + 1 : maxtop;
        return;
    }
    if (hc_page_dir(act)) {                                                  // T296: a page of the lines (the page has a window and no cursor: the window moves by the rows it shows); T348: a jump is HC_JUMP_PAGES of them
        const int rows = (hc_nav_cores_rows() > 0 ? hc_nav_cores_rows() : 1) * hc_page_n(act);
        n.cm_top = hc_page_dir(act) > 0 ? (n.cm_top + rows < maxtop ? n.cm_top + rows : maxtop) : (n.cm_top > rows ? n.cm_top - rows : 0);
        return;
    }
    if (n.cm_mode == HCM_LIST) {
        if (act == HCA_BACK) {
            hc_cm_close();
        } else if (act == HCA_CORES_DELETE && g_rep.ndelete > 0) {
            n.cm_mode = HCM_ASK1;
            n.cm_top = 0;
            lines_build();
        } else if (act == HCA_CORES_DELETE) {
            g_msg_tone = HCT_MUTED;
            snprintf(g_msg, sizeof(g_msg), g_rep.incomplete ? "The scan was incomplete: nothing is offered for deletion." : "Nothing belongs to no core: nothing to delete.");
        }
        return;
    }
    bool yes = act == HCA_CORES_YES;
    if (!yes) {                                          // RETURN and everything else: No
        n.cm_mode = HCM_LIST;
        n.cm_top = 0;
        lines_build();
        g_msg_tone = HCT_MUTED;
        snprintf(g_msg, sizeof(g_msg), "Cancelled. Nothing was deleted.");
        return;
    }
    if (n.cm_mode == HCM_ASK1) {
        n.cm_mode = HCM_ASK2;
        return;
    }
    char dmsg[HC_CM_LINE];
    const int dtone = hostops_board("roms.clean", dmsg, sizeof(dmsg)) == OPE_OK ? HCT_OK : HCT_WARN;
    n.cm_mode = HCM_LIST;
    n.cm_top = 0;
    lines_build();
    g_msg_tone = (uint8_t)dtone;
    snprintf(g_msg, sizeof(g_msg), "%s", dmsg);
}

void hc_cm_key(const HcCmEnv &e, int act)
{
    key_inner(act);
    hc_cm_ask_sync(e);
}
