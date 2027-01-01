// The setup wizard as the core holds it (host_core_wiz.h, T294).
#include "host_core_wiz.h"
#include "host_core.h"
#include "host_core_flow.h"
#include "hostvideo.h"
#include "corefolder.h"
#include "listwin.h"
#include "hostshare.h"
#include "host_core_ui.h"
#include "host_core_rows.h"
#include "host_core_fh.h"
#include <stdarg.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

namespace {

// The first `n` characters of `s` into out (cap bytes, terminated). No "%.*s" in a format: the board's printf (vendor/gideon/software/system/small_printf.cc)
// takes the precision for its floating point and prints what lies at the length's address - the garbage rows of page 5 in the T294 board test.
void copy_n(char *out, int cap, const char *s, int n)
{
    int l = 0;
    while (l < n && l < cap - 1 && s[l]) {
        out[l] = s[l];
        l++;
    }
    out[l] = 0;
}

HcWizEnv g_env;
bool g_open;
uint32_t g_rev = 1;
int g_show[WZ_STEPS], g_nshow, g_pos;          // the steps this machine shows (the picture step only for a screen without 50 Hz) and the one in view
char g_note[160];
uint8_t g_note_tone;
int g_ncores, g_cores_found;
int g_npic;
bool g_pic_read;
int g_pic_sel;                                 // 0 yes, 1 no
int g_nfold;
int g_fold_sel;                                // 0 make the missing folders, 1 leave them
int g_move_sel;                                // T358 D19: 0 move the settings, 1 leave them in the flash
bool g_roms_stopped;
bool g_roms_read;                              // the ROM list was read once in this run (a coach step with $rom reads it when it was not)
int g_rom_sel, g_rom_first, g_rom_rows = 8;
// T299: the step's page and its tour (D4: a step's tour plays after its page, under the same number; a tour step is its tour), the pick list (D8), one tour by
// itself (P12), a key that does nothing in a coach step (S16)
int g_sub;                                     // -1 the step's page, 0.. the step of its tour in view
int g_tour_of = -1;                            // the flow step whose tour g_m->tour holds
char g_tour_why[120];                          // why that tour could not be read ("" it could)
bool g_single, g_pick, g_hint;
int g_pick_sel, g_npick, g_pick_step[WZ_STEPS];
int g_occ;
char g_core_dir[CM_PATH], g_core_stem[56], g_cores_dir[CM_PATH];   // $core: the first core with its three folders; $cores: the first cores/ that has a core
char g_core_file[CM_PATH];                     // $corefile: the first .cor that is not in the boot menu (D11: the one the person may take in), else the first

// the picture step: the cores whose record has the setting, their store and the value in force for them
struct PicCore {
    uint8_t core;                              // index into the cores
    bool own;                                  // the value is the core's own (its .cfg): the host's setting does not reach it (D7)
    char name[48];                             // the manifest's name, "" when the .cor does not say (the row then shows the file)
    char store[48];
    char now[24];
};

// What a step did in this run (D13): the last page lists it, one row per step that can change something.
struct WzRes {
    char what[72];                             // "PAL-60 set (2 cores take it)", "made for 2 cores", "nothing changed"
    uint8_t tone;                              // HcTone; HCT_NONE: the step was not passed yet
    bool acted;                                // a change was made: a later "leave" on the same step does not take it back
};

// Everything big the wizard holds, one block of the heap while it is open (RAM, coordinator brief 2026-12-12).
struct WizMem {
    WzFlow flow;
    WzCore cores[WZ_CORES];                    // every medium's cores (wz_cores), read at the open
    PicCore pic[WZ_CORES];
    bool fold_missing[WZ_CORES];               // the folder step: the cores without their folders
    CmRomList roms;                            // the ROM step
    WzRes res[WZ_STEPS];                       // per step of the flow
    WzFlow tour;                               // T299 D13: the tour of the step in view (one file per tour)
    struct Did {                               // D5: what the person's own keys did in a do step (the Done page lists it)
        char title[24];
        char what[72];
    } did[6];
    int ndid;
    HcMoveOffer offer;                         // T358 D19
    char move_text[720], move_yes[72];
};
WizMem *g_m;

void changed(void) { g_rev++; }

void log_line(const char *s)
{
    if (g_env.log) {
        g_env.log(s);
    }
}

const WzStep &step(void) { return g_m->flow.step[g_show[g_pos]]; }
bool has_page(const WzStep &s) { return s.type != WZT_TOUR; }
int tour_n(void) { return g_tour_of == g_show[g_pos] ? g_m->tour.n : 0; }
const WzStep &tstep(void) { return g_m->tour.step[g_sub]; }
bool coach_up(void) { return g_m && g_sub >= 0 && g_sub < tour_n(); }
WzRes &result(void) { return g_m->res[g_show[g_pos]]; }
// T299 D17/6: the run's name in a page title: the update flow's pages say "Update 1/3", the others "Setup 1/6"
const char *run_name(void) { return g_occ == TO_UPDATE ? "Update" : "Setup"; }

// D13: what the step in view did; `acted` a change. A step that changed something keeps that line when it is passed again without a change.
void record(bool acted, uint8_t tone, const char *fmt, ...) __attribute__((format(printf, 3, 4)));
void record(bool acted, uint8_t tone, const char *fmt, ...)
{
    WzRes &r = result();
    if (!acted && r.acted) {
        return;
    }
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(r.what, sizeof(r.what), fmt, ap);
    va_end(ap);
    r.tone = tone;
    r.acted = r.acted || acted;
}

// The progress of a scan step through the environment (the screen draws the note); true: ESC.
struct ProgressCm : CmFs {
    CmFs &in;
    explicit ProgressCm(CmFs &i) : in(i) { }
    bool dir_exists(const char *d) { return in.dir_exists(d); }
    int list(const char *dir, CmEntry *out, int max) { return in.list(dir, out, max); }
    bool list_cut() { return in.list_cut(); }
    bool core_name(const char *p, char *name, int n) { return in.core_name(p, name, n); }
    bool core_roms(const char *p, CmRows *out) { return in.core_roms(p, out); }
    int core_sums(const char *p, RomSum *out, int max) { return in.core_sums(p, out, max); }
    bool core_setting(const char *p, const char *k, const char *v, char *s, int sc, char *d, int dc) { return in.core_setting(p, k, v, s, sc, d, dc); }
    bool core_read(const char *p, CmCoreRead *out) { return in.core_read(p, out); }
    bool core_known(const char *p, const char *k = 0, const char *v = 0) { return in.core_known(p, k, v); }
    bool progress(const char *what, int done, int total, const char *file) { return g_env.progress && g_env.progress(g_env.ctx, what, done, total, file); }
};

bool screen_without_50hz(void)
{
    const HvState *hs = hv_state();
    return hs && hs->have_edid && !(hs->mask & 0x0007);       // rows 0-2: 576p, 720p and 1080p at 50 Hz (edid.h: row = family * 6 + hdmi)
}

// The host's value of the step's setting as the cores' label (D7, hostshare.h); false when the host shares no such setting or holds no value of it.
bool host_value(const WzStep &st, char *out, int cap)
{
    const HostShare *h = hostshare_find(st.setting);
    char lab[48];
    const char *c = h && g_env.host_get && g_env.host_get(h->section, h->item, lab, sizeof(lab)) ? hostshare_core(h, lab) : 0;
    if (c) {
        snprintf(out, cap, "%s", c);
    }
    return c != 0;
}

void read_picture(void)
{
    const WzStep &s = step();
    g_npic = 0;
    g_pic_read = true;
    char hv[24] = "";
    const bool have_host = host_value(s, hv, sizeof(hv));
    // T319: a core is a step unless the table (g_env.cm) answers this step's questions without a read: the setting with the step's value and with the host's
    // (a setting the host does not share is read from the .cor at every ask)
    auto known = [&](const char *path) {
        return g_env.cm->core_known(path, s.setting, s.value) && (!have_host || g_env.cm->core_known(path, s.setting, hv));
    };
    int todo = 0, done = 0;
    for (int i = 0; i < g_ncores; i++) {
        char path[CM_PATH];
        wz_core_path(g_m->cores[i], path, sizeof(path));
        todo += !known(path);
    }
    for (int i = 0; i < g_ncores; i++) {
        char path[CM_PATH], def[24], st2[48], d2[24];
        wz_core_path(g_m->cores[i], path, sizeof(path));
        if (!known(path) && g_env.progress && g_env.progress(g_env.ctx, "Reading cores", ++done, todo, g_m->cores[i].file)) {
            snprintf(g_note, sizeof(g_note), "Stopped with <-: the list of cores is not complete.");
            g_note_tone = HCT_WARN;
            break;
        }
        PicCore &p = g_m->pic[g_npic];
        if (!g_env.cm->core_setting(path, s.setting, s.value, p.store, sizeof(p.store), def, sizeof(def))) {
            continue;
        }
        p.core = (uint8_t)i;
        if (!g_env.cm->core_name(path, p.name, sizeof(p.name))) {
            p.name[0] = 0;
        }
        p.own = wz_cfg_read(*g_env.fo, path, p.store, s.setting, p.now, sizeof(p.now));
        if (!p.own) {
            // the core application's order (settings.cc): its .cfg, else the host's value when the core has it among its values (D7), else the record's default
            bool host = have_host && g_env.cm->core_setting(path, s.setting, hv, st2, sizeof(st2), d2, sizeof(d2));
            snprintf(p.now, sizeof(p.now), "%s", host ? hv : def);
        }
        g_npic++;
    }
    g_pic_sel = 0;
}

void read_folders(void)
{
    g_nfold = 0;
    g_fold_sel = 0;                            // the cursor starts on the change
    for (int i = 0; i < g_ncores; i++) {
        char path[CM_PATH];
        wz_core_path(g_m->cores[i], path, sizeof(path));
        g_m->fold_missing[i] = wz_folder_missing(*g_env.fo, path);
        g_nfold += g_m->fold_missing[i];
    }
}

// D15: read at every entry, so a file copied in meanwhile (FTP) shows; the cursor stays on its row. T319: the cores come from the table g_env.cm, which opens
// only a .cor it does not hold or whose size or date changed; the ROM folders are listed every time
void read_roms(void)
{
    ProgressCm pc(*g_env.cm);
    g_roms_stopped = !cm_rom_list(pc, &g_m->roms);
    g_roms_read = true;
    if (g_rom_sel >= g_m->roms.n) {
        g_rom_sel = g_m->roms.n > 0 ? g_m->roms.n - 1 : 0;
    }
    listwin_fix(g_rom_sel, g_m->roms.n, g_rom_rows, &g_rom_first);
    if (g_roms_stopped) {                       // review nit: a list cut by ESC says so
        snprintf(g_note, sizeof(g_note), "Stopped with <-: %d of %d cores are listed.", g_m->roms.n, g_m->roms.found);
        g_note_tone = HCT_WARN;
    }
}

// A core's label in a list: its name, else its file without ".cor"
void core_label(const char *name, const char *file, char *out, int cap)
{
    if (name[0]) {
        snprintf(out, cap, "%s", name);
        return;
    }
    snprintf(out, cap, "%s", file);
    size_t l = strlen(out);
    if (l > 4 && !strcasecmp(out + l - 4, ".cor")) {
        out[l - 4] = 0;
    }
}

// T299 $core, $cores in a goto or an anchor (the folder step's example core, T294; the first cores/ that has a core)
void expand(const char *in, char *out, int cap)
{
    int o = 0;
    for (const char *p = in; *p && o < cap - 1;) {
        const char *with = 0;
        int skip = 0;
        if (!strncmp(p, "browse:$corefile", 16)) {
            with = g_core_file, skip = 16;
        } else if (!strncmp(p, "browse:$cores", 13)) {
            with = g_cores_dir, skip = 13;
        } else if (!strncmp(p, "browse:$core", 12)) {
            with = g_core_dir, skip = 12;
        } else if (!strncmp(p, "$core", 5) && strncmp(p, "$cores", 6)) {
            with = g_core_stem, skip = 5;
        }
        if (with) {
            o += snprintf(out + o, cap - o, "%s%s", skip > 5 ? "browse:" : "", with);      // D20: nothing there (no core, no core with its folders): empty, never a made-up /SD/cores
            p += skip;
            if (o >= cap) {
                o = cap - 1;
            }
            continue;
        }
        out[o++] = *p++;
    }
    out[o] = 0;
}

void find_example_core(void)
{
    g_core_dir[0] = g_core_stem[0] = g_cores_dir[0] = g_core_file[0] = 0;
    for (int i = 0; i < g_ncores; i++) {
        char path[CM_PATH];
        wz_core_path(g_m->cores[i], path, sizeof(path));
        if (!g_core_file[0] && hc_in_menu(path) < 0) {
            snprintf(g_core_file, sizeof(g_core_file), "%s", path);
        }
    }
    if (!g_core_file[0] && g_ncores) {
        wz_core_path(g_m->cores[0], g_core_file, sizeof(g_core_file));
    }
    // D20: the first medium that holds a core: the SD card, then the others in the listing's order; $cores is its cores/, $core the first core on it with its three folders
    for (int pass = 0; pass < 2; pass++) {
        for (int i = 0; i < g_ncores; i++) {
            if ((pass == 0) != !strcasecmp(g_m->cores[i].medium, "SD")) {
                continue;
            }
            char path[CM_PATH];
            wz_core_path(g_m->cores[i], path, sizeof(path));
            if (!g_cores_dir[0]) {
                cm_cores_path(g_m->cores[i].medium, g_m->cores[i].pre, g_cores_dir, sizeof(g_cores_dir));
            }
            if (!wz_folder_missing(*g_env.fo, path) && corefolder_dir(path, g_core_dir, sizeof(g_core_dir))) {
                cm_cores_path(g_m->cores[i].medium, g_m->cores[i].pre, g_cores_dir, sizeof(g_cores_dir));
                snprintf(g_core_stem, sizeof(g_core_stem), "%s", g_m->cores[i].file);
                g_core_stem[strlen(g_core_stem) - 4] = 0;
                return;
            }
        }
    }
    g_core_dir[0] = 0;
}

// The tour of the step in view (D13: tours/<name>.toml, else the built-in one), read once while the step is in view
void load_tour(void)
{
    const WzStep &s = step();
    if (g_tour_of == g_show[g_pos] || !s.tour[0]) {
        if (!s.tour[0]) {
            g_tour_of = -1;
        }
        return;
    }
    g_tour_of = g_show[g_pos];
    g_tour_why[0] = 0;
    if (!wz_tour_load(g_env.load, g_env.ctx, s.tour, &g_m->tour, g_tour_why, sizeof(g_tour_why))) {
        g_m->tour.n = 0;
    }
    char l[200];
    if (g_tour_why[0]) {
        snprintf(l, sizeof(l), "[host] setup: %s; the tour does not play", g_tour_why);
        log_line(l);
    }
    for (int i = 0; i < g_m->tour.nwarn; i++) {                 // S13: what the tour's steps run without
        snprintf(l, sizeof(l), "[host] tours/%s.toml line %d: %s; the step runs without it", s.tour, g_m->tour.warn[i].line, g_m->tour.warn[i].why);
        log_line(l);
    }
}

// The data of the step in view, when it is entered.
void enter(void)
{
    g_hint = false;
    if (g_sub >= 0) {                                           // a coach step: its view comes up (again, after LEFT)
        if (coach_up() && strstr(tstep().text, "$rom") && !g_roms_read) {
            read_roms();                                        // S24: the step names facts of the live ROM list (a tour played by itself has not read it yet)
        }
        if (coach_up() && !g_core_dir[0] && strstr(tstep().go, "$core")) {
            find_example_core();                                // the folders may have been made since the run began
        }
        if (coach_up() && tstep().go[0] && g_env.go) {
            char nm[CM_PATH + 16];
            expand(tstep().go, nm, sizeof(nm));
            if (!strcmp(nm, "browse:")) {
                log_line("[host] setup: no core folder to show; the step runs over the view that is up");   // D20, S14: the text only
            } else if (!g_env.go(g_env.ctx, nm)) {
                char l[200];
                snprintf(l, sizeof(l), "[host] setup: %s cannot be brought up; the step runs over the view that is up", nm);
                log_line(l);
            }
        }
        changed();
        return;
    }
    switch (step().type) {
    case WZT_PICTURE:
        if (!g_pic_read) {
            read_picture();
        }
        break;
    case WZT_FOLDERS:
        read_folders();
        break;
    case WZT_ROMS:
        read_roms();
        break;
    }
    changed();
}

// RETURN on the picture step (D7): the host's setting, which every core without its own value takes as its default (the core application's host layer,
// settings.h HostCfgLayer). A core with its own saved value keeps it; the boot menu's safe start runs it with the host's (D8).
void apply_picture(void)
{
    const WzStep &s = step();
    if (!g_npic || g_pic_sel != 0) {
        record(false, HCT_MUTED, "nothing changed");
        return;
    }
    const HostShare *h = hostshare_find(s.setting);
    const char *lab = hostshare_host(h, s.value);
    if (!lab || !g_env.host_set) {
        record(false, HCT_BAD, "not written: this host keeps no %s %s for the cores", s.setting, s.value);
        return;
    }
    if (!g_env.host_set(h->section, h->item, lab)) {
        char b[160];                                                  // fix check B2-a: while the boot check holds the flash drive the reason is that, not a missing setting
        record(false, HCT_BAD, "%s", hc_save_failed_text(b, sizeof(b), "not written: host.cfg could not be written"));
        return;
    }
    int take = 0, keep = 0;
    for (int i = 0; i < g_npic; i++) {
        PicCore &p = g_m->pic[i];
        if (!p.own) {
            take++;
            snprintf(p.now, sizeof(p.now), "%s", s.value);
        } else if (strcasecmp(p.now, s.value)) {
            keep++;
        }
    }
    char l[160];
    snprintf(l, sizeof(l), "[host] setup: host.cfg [%s] %s = %s (%s %s for %d cores, %d keep their own)", h->section, h->item, lab, s.setting, s.value, take, keep);
    log_line(l);
    if (keep) {
        record(true, HCT_OK, "%s set (%d core%s take%s it, %d keep%s %s own)", s.value, take, take == 1 ? "" : "s", take == 1 ? "s" : "", keep, keep == 1 ? "s" : "",
               keep == 1 ? "its" : "their");
    } else {
        record(true, HCT_OK, "%s set (%d core%s take%s it)", s.value, take, take == 1 ? "" : "s", take == 1 ? "s" : "");
    }
}

// RETURN on the folder step (D11): the missing folders are made when the cursor is on that choice.
void apply_folders(void)
{
    if (!g_nfold || g_fold_sel != 0) {
        record(false, HCT_MUTED, "nothing changed");
        return;
    }
    int made = 0, bad = 0;
    char failed[CM_PATH + 64] = "", first_bad[CM_PATH + 64] = "";
    for (int i = 0; i < g_ncores; i++) {
        if (!g_m->fold_missing[i]) {
            continue;
        }
        char path[CM_PATH];
        wz_core_path(g_m->cores[i], path, sizeof(path));
        if (wz_folder_make(*g_env.fo, path, failed, sizeof(failed))) {
            made++;
            char l[200];
            snprintf(l, sizeof(l), "[host] setup: the folders of %s are there", path);
            log_line(l);
        } else if (!bad++) {
            snprintf(first_bad, sizeof(first_bad), "%s", failed);
        }
    }
    if (made) {
        find_example_core();                                    // the example core's folders may exist now
    }
    if (bad) {
        record(made > 0, HCT_BAD, "made for %d of %d cores; cannot make %s", made, made + bad, first_bad);
    } else {
        record(true, HCT_OK, "made for %d core%s", made, made == 1 ? "" : "s");
    }
}

// D13: a page's note is its own: it is cleared when the page is left. T299: `last` enters the step at its end (its tour's last step: LEFT from the next step).
void go(int pos, bool last = false)
{
    g_pos = pos;
    g_note[0] = 0;
    g_note_tone = HCT_NONE;
    load_tour();
    const int n = tour_n();
    g_sub = last && n ? n - 1 : (has_page(step()) ? -1 : (n ? 0 : -1));
    if (!has_page(step()) && !n && g_tour_why[0]) {
        snprintf(g_note, sizeof(g_note), "%s.", g_tour_why);     // a tour step whose tour is not there: its page says why
        g_note_tone = HCT_WARN;
    }
    enter();
}

void sub_go(int sub)
{
    g_sub = sub;
    g_note[0] = 0;
    g_note_tone = HCT_NONE;
    enter();
}

// RETURN: the step's page did what its choice says; then its tour, else the next step (the last one ends)
void next(void)
{
    const int n = tour_n();
    if (g_sub + 1 < n) {
        sub_go(g_sub + 1);
    } else if (g_pos + 1 >= g_nshow) {
        hc_wiz_close();
    } else {
        go(g_pos + 1);
    }
}

void back(void)
{
    if (g_sub > 0 || (g_sub == 0 && has_page(step()))) {
        sub_go(g_sub - 1);
    } else if (g_pos > 0) {
        go(g_pos - 1, true);
    }
}

// D5: what a do step's real key did, for the Done page (one row per kind; a later one replaces it)
void did(const char *title, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
void did(const char *title, const char *fmt, ...)
{
    int i = 0;
    while (i < g_m->ndid && strcmp(g_m->did[i].title, title)) {
        i++;
    }
    if (i >= (int)(sizeof(g_m->did) / sizeof(g_m->did[0]))) {
        return;
    }
    if (i == g_m->ndid) {
        g_m->ndid++;
    }
    snprintf(g_m->did[i].title, sizeof(g_m->did[i].title), "%s", title);
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(g_m->did[i].what, sizeof(g_m->did[i].what), fmt, ap);
    va_end(ap);
}

}  // namespace

void hc_wiz_env(const HcWizEnv *e) { g_env = *e; }
bool hc_wiz_is_open(void) { return g_open; }
uint32_t hc_wiz_rev(void) { return g_rev; }

// The state every open starts from; false: no memory (logged)
static bool open_mem(bool cores = true)
{
    g_note[0] = 0;
    g_note_tone = HCT_NONE;
    if (!g_m) {
        g_m = (WizMem *)malloc(sizeof(WizMem));
    }
    if (!g_m) {
        log_line("[host] setup: no memory for the wizard");
        g_open = false;
        changed();
        return false;
    }
    memset(g_m, 0, sizeof(*g_m));
    g_tour_of = -1;
    g_tour_why[0] = 0;
    g_single = g_pick = g_hint = false;
    g_pic_read = false;
    g_npic = g_nfold = 0;
    g_rom_sel = g_rom_first = 0;
    g_roms_read = false;
    g_ncores = g_env.cm && cores ? wz_cores(*g_env.cm, g_m->cores, WZ_CORES, &g_cores_found) : 0;
    find_example_core();
    return true;
}

// T358 D19: the question whether the settings leave the flash, as a step in front of the last one (or the only one). False: not due, or the move would not be accepted now.
static bool add_move(void)
{
    WzFlow &f = g_m->flow;
    HcMoveOffer &o = g_m->offer;
    if (!g_env.move_offer || f.n >= WZ_STEPS || !g_env.move_offer(g_env.ctx, &o)) {
        return false;
    }
    const char *const med = o.several ? "card or stick" : o.card ? "card" : "stick";
    char to[80];
    if (o.several) {
        snprintf(to, sizeof(to), "a card or stick you choose");
    } else {
        snprintf(to, sizeof(to), "the %s", o.where);
    }
    snprintf(g_m->move_text, sizeof(g_m->move_text),
             "The boot menu, the settings and the saved passwords are in the flash of the board. They can move to the MultiCore folder on %s, with the patches, reports and updates.\n\n"
             "This spares the flash, and a power cut while saving cannot damage the boot menu any more.\n"
             "The %s must then stay in the board. Without it the board starts with defaults and says so.\n\n"
             "F8, MultiCore folder can do this later. After a move the board restarts.", to, med);
    if (o.several) {
        snprintf(g_m->move_yes, sizeof(g_m->move_yes), "Move them");
    } else {
        snprintf(g_m->move_yes, sizeof(g_m->move_yes), "Move them to the %s", o.card ? "SD card" : "USB stick");
    }
    WzStep &st = f.step[f.n];
    memset(&st, 0, sizeof(st));
    st.type = WZT_SETMOVE;
    st.title = "Your settings";
    st.text = g_m->move_text;
    st.yes = g_m->move_yes;
    st.no = "Leave them in the flash";
    st.rows = st.setting = st.value = st.tour = st.anchor = st.go = st.hint = st.about = "";
    g_move_sel = 1;                                             // who only presses RETURN through the pages changes nothing
    const int at = g_nshow > 0 ? g_nshow - 1 : 0;
    for (int i = g_nshow; i > at; i--) {
        g_show[i] = g_show[i - 1];
    }
    g_show[at] = f.n++;
    g_nshow++;
    return true;
}

static void open_end(void)
{
    g_open = g_nshow > 0 && g_env.cm && g_env.fo;
    if (!g_open) {
        free(g_m);
        g_m = 0;
    }
    changed();
}

void hc_wiz_open(int occasion)
{
    if (!open_mem()) {
        return;
    }
    g_occ = occasion;
    if (occasion == HCW_PICK) {
        // D8: F8 > Setup: the whole run, then one row per tour of the hand flow (its steps that name a tour, by their titles)
        const char *from;
        char why[120];
        wz_flow_pick(g_env.load, g_env.ctx, TO_HAND, &g_m->flow, &from, why, sizeof(why));
        g_npick = 1;
        for (int i = 0; i < g_m->flow.n && g_npick < WZ_STEPS; i++) {
            if (g_m->flow.step[i].tour[0]) {
                g_pick_step[g_npick++] = i;
            }
        }
        g_pick = true;
        g_pick_sel = 0;
        g_nshow = 1;
        g_pos = 0;
        g_sub = -1;
        open_end();
        return;
    }
    char why[120];
    const char *from = "";
    int fr = wz_flow_pick(g_env.load, g_env.ctx, occasion, &g_m->flow, &from, why, sizeof(why));
    char l[200];
    if (fr == WZF_FILE) {
        snprintf(l, sizeof(l), "[host] setup: the steps of %s", from);
        log_line(l);
    } else if (fr != WZF_NONE) {
        snprintf(l, sizeof(l), "[host] %s; the built-in steps run", why);
        log_line(l);
    }
    for (int i = 0; i < g_m->flow.nwarn; i++) {                 // S13
        snprintf(l, sizeof(l), "[host] %s line %d: %s; the step runs without it", from[0] ? strrchr(from, '/') + 1 : "wizardFlow.toml", g_m->flow.warn[i].line,
                 g_m->flow.warn[i].why);
        log_line(l);
    }
    bool pic = screen_without_50hz();
    g_nshow = 0;
    for (int i = 0; i < g_m->flow.n; i++) {
        if (g_m->flow.step[i].type != WZT_PICTURE || pic) {
            g_show[g_nshow++] = i;
        }
    }
    if (occasion == TO_UPDATE) {
        add_move();
    }
    open_end();
    if (g_open) {
        go(0);
        if (fr != WZF_FILE && fr != WZF_NONE) {                // page 1's note (after go: the note of a page is cleared when it is entered)
            snprintf(g_note, sizeof(g_note), "%s. The built-in steps run.", why);
            g_note_tone = HCT_WARN;
        }
    }
}

void hc_wiz_open_tour(const char *name)
{
    if (!open_mem()) {
        return;
    }
    // P12: a flow of one tour step; it ends at the tour's last step and has no Done page (S27)
    WzFlow &f = g_m->flow;
    f.n = 1;
    f.occ = TO_HAND;
    f.title = "";
    WzStep &st = f.step[0];
    memset(&st, 0, sizeof(st));
    st.type = WZT_TOUR;
    snprintf(f.pool, sizeof(f.pool), "%s", name);
    st.tour = f.pool;
    st.title = st.text = st.rows = st.setting = st.value = st.yes = st.no = st.anchor = st.go = st.hint = st.about = "";
    g_single = true;
    g_show[0] = 0;
    g_nshow = 1;
    open_end();
    if (g_open) {
        go(0);
        char l[120];
        snprintf(l, sizeof(l), "[host] setup: the tour %s by itself", name);
        log_line(l);
    }
}

bool hc_wiz_open_move(void)
{
    if (g_open || !g_env.move_offer || !open_mem(false)) {
        return false;
    }
    g_occ = TO_UPDATE;
    g_nshow = 0;
    if (!add_move()) {
        g_nshow = 0;
    }
    open_end();
    if (g_open) {
        go(0);
    }
    return g_open;
}

bool hc_wiz_asks_move(void)
{
    for (int i = 0; g_open && !g_pick && i < g_nshow; i++) {
        if (g_m->flow.step[g_show[i]].type == WZT_SETMOVE) {
            return true;
        }
    }
    return false;
}

void hc_wiz_close(void)
{
    if (g_open) {
        log_line("[host] setup: ended");
    }
    g_open = false;
    g_pick = g_single = false;
    g_sub = -1;
    g_tour_of = -1;
    free(g_m);
    g_m = 0;
    changed();
}

bool hc_wiz_coach(void) { return g_open && coach_up(); }

int hc_wiz_coach_key(int wact, int vact)
{
    if (!hc_wiz_coach()) {
        return TC_NONE;
    }
    const int wiz = wact == HCA_WIZ_NEXT ? TC_NEXT : wact == HCA_WIZ_BACK ? TC_BACK : wact == HCA_BACK ? TC_END : TC_NONE;
    const int c = tour_coach_key(tstep(), wiz, hc_act_name(vact));
    switch (c) {
    case TC_NEXT:
        next();
        break;
    case TC_BACK:
        back();
        break;
    case TC_END:
        hc_wiz_close();
        break;
    case TC_HINT:
        if (!g_hint) {
            g_hint = true;                                      // S16: the panel says which key works
            changed();
        }
        break;
    default:
        break;
    }
    return c;
}

void hc_wiz_coach_ran(int vact, bool done)
{
    if (!hc_wiz_coach()) {
        return;
    }
    const char *nm = hc_act_name(vact);
    changed();                                                  // the view under the panel changed (the mark follows, S12)
    if (!tour_waited(tstep(), nm, done)) {
        return;
    }
    // D5: the person's own key acted; the Done page lists it
    const BootCfg &c = hc_cfg();
    if (vact == HCA_ENTRY_DEFAULT && c.def >= 0 && c.def < c.n) {
        did("Auto core", "%s", c.e[c.def].name);
    } else if (vact == HCA_BROWSE_ADD && c.n > 0) {
        did("Boot menu", "%s taken in", c.e[c.n - 1].name);
    } else if ((vact == HCA_SET_INC || vact == HCA_SET_DEC || vact == HCA_SET_ACTIVATE) && hc_nav().view == HCV_SET) {
        int kinds[HC_SET_KINDS_CAP];
        int n = hc_set_kinds(kinds);
        if (hc_nav().ssel >= 0 && hc_nav().ssel < n && kinds[hc_nav().ssel] == SK_BOOT) {
            did("Boot behaviour", "%s", c.boot == BOOT_AUTO ? "Auto" : c.boot == BOOT_LAST ? "Last" : "Menu");
        }
    }
    char l[160];
    snprintf(l, sizeof(l), "[host] setup: %s ran, the step goes on", nm);
    log_line(l);
    next();
}

void hc_wiz_relayout(void) { changed(); }

void hc_wiz_key(int act)
{
    if (!g_open) {
        return;
    }
    if (g_pick) {                                               // D8: the pick list
        switch (act) {
        case HCA_BACK:
            hc_wiz_close();
            return;
        case HCA_CURSOR_UP:
        case HCA_CURSOR_DOWN:
            g_pick_sel = act == HCA_CURSOR_UP ? (g_pick_sel > 0 ? g_pick_sel - 1 : 0) : (g_pick_sel + 1 < g_npick ? g_pick_sel + 1 : g_pick_sel);
            changed();
            return;
        case HCA_WIZ_NEXT: {
            char name[TOUR_NAME_MAX];
            const int sel = g_pick_sel;
            if (sel > 0) {
                snprintf(name, sizeof(name), "%s", g_m->flow.step[g_pick_step[sel]].tour);
            }
            if (sel == 0) {
                hc_wiz_open(TO_HAND);
            } else {
                hc_wiz_open_tour(name);
            }
            return;
        }
        }
        return;
    }
    if (coach_up()) {
        hc_wiz_coach_key(act, HCA_NONE);                        // an intent of the service in a coach step: the wizard's own keys only
        return;
    }
    const WzStep &s = step();
    switch (act) {
    case HCA_BACK:
        if (s.type == WZT_SETMOVE) {
            g_env.move_answer(g_env.ctx, false);                // the question was read and left: that is a no
        }
        hc_wiz_close();
        return;
    case HCA_WIZ_BACK:
        back();
        return;
    case HCA_WIZ_NEXT:
        if (s.type == WZT_PICTURE) {
            apply_picture();
        } else if (s.type == WZT_FOLDERS) {
            apply_folders();
        } else if (s.type == WZT_SETMOVE) {
            const char *why = g_env.move_answer(g_env.ctx, g_move_sel == 0);
            if (g_move_sel == 0) {
                if (!why) {
                    hc_wiz_close();                             // the move runs and ends in a restart
                    return;
                }
                snprintf(g_note, sizeof(g_note), "%s", why);
                g_note_tone = HCT_WARN;
                changed();
                return;
            }
        }
        next();
        return;
    case HCA_CURSOR_UP:
    case HCA_CURSOR_DOWN:
        if (s.type == WZT_PICTURE && g_npic) {
            g_pic_sel = act == HCA_CURSOR_UP ? 0 : 1;
        } else if (s.type == WZT_FOLDERS && g_nfold) {
            g_fold_sel = act == HCA_CURSOR_UP ? 0 : 1;
        } else if (s.type == WZT_SETMOVE) {
            g_move_sel = act == HCA_CURSOR_UP ? 0 : 1;
        } else if (s.type == WZT_ROMS && g_m->roms.n) {
            g_rom_sel = act == HCA_CURSOR_UP ? (g_rom_sel > 0 ? g_rom_sel - 1 : 0) : (g_rom_sel + 1 < g_m->roms.n ? g_rom_sel + 1 : g_rom_sel);
            listwin_fix(g_rom_sel, g_m->roms.n, g_rom_rows, &g_rom_first);
        }
        changed();
        return;
    case HCA_LIST_PAGE_DOWN:
    case HCA_LIST_PAGE_UP:
    case HCA_LIST_JUMP_DOWN:                                 // T348 D1: SHIFT with + / -
    case HCA_LIST_JUMP_UP:
        if (s.type == WZT_ROMS && g_m->roms.n) {
            hc_list_pages(&g_rom_sel, &g_rom_first, g_m->roms.n, g_rom_rows, act);
            changed();
        }
        return;
    }
}

// The two choices of a step (picture, folders) as the last rows of the page: the change (yes) and leaving it (no); `sel` 0 or 1.
static void choices(HcWizView *v, int *n, const WzStep &s, int sel)
{
    HcWizRow &y = v->row[(*n)++];
    snprintf(y.a, sizeof(y.a), "%s", s.yes);
    y.sel = sel == 0;
    y.tone = HCT_INK;
    HcWizRow &no = v->row[(*n)++];
    snprintf(no.a, sizeof(no.a), "%s", s.no);
    no.sel = sel == 1;
    no.tone = HCT_INK;
    v->cursor = true;
}

// An info step's rows ("left | right", D17) and, on the last page, what the run changed (D13): one row per step that can change something.
static void info_rows(HcWizView *v, int rows, const WzStep &s, bool last)
{
    int n = 0;
    for (const char *p = s.rows; *p && n < rows;) {
        const char *e = strchr(p, '\n');
        const int len = e ? (int)(e - p) : (int)strlen(p);
        const char *bar = (const char *)memchr(p, '|', (size_t)len);
        HcWizRow &r = v->row[n++];
        int la = bar ? (int)(bar - p) : len;
        while (la > 0 && p[la - 1] == ' ') {
            la--;
        }
        copy_n(r.a, (int)sizeof(r.a), p, la);
        if (bar) {
            const char *b = bar + 1;
            while (*b == ' ') {
                b++;
            }
            copy_n(r.b, (int)sizeof(r.b), b, (int)(p + len - b));
        }
        r.tone = HCT_INK;                                       // UX second review: violet is the focus colour; a row without focus is white
        p = e ? e + 1 : p + len;
    }
    if (last) {
        const int n0 = n;                                       // the rows the flow names itself (the update's: what this update changed, D18)
        bool headed = n0 == 0;
        auto head = [&]() {                                     // D18: the person's own changes follow the flow's, under a line of their own
            if (!headed && n < rows) {
                snprintf(v->row[n].a, sizeof(v->row[n].a), "Changed in this run");
                v->row[n++].tone = HCT_MUTED;
                headed = true;
            }
        };
        for (int i = 0; i < g_nshow && n < rows; i++) {
            const WzStep &st = g_m->flow.step[g_show[i]];
            if (st.type != WZT_PICTURE && st.type != WZT_FOLDERS) {
                continue;
            }
            head();
            if (n >= rows) {
                break;
            }
            const WzRes &res = g_m->res[g_show[i]];
            HcWizRow &r = v->row[n++];
            snprintf(r.a, sizeof(r.a), "%s", st.title);
            snprintf(r.b, sizeof(r.b), "%s", res.tone != HCT_NONE ? res.what : "nothing changed");
            r.tone = HCT_INK;
            r.tone_b = res.tone != HCT_NONE ? res.tone : HCT_MUTED;
        }
        for (int i = 0; i < g_m->ndid && n < rows; i++) {          // T299 D5: what the person's own keys did in the tours
            head();
            if (n >= rows) {
                break;
            }
            HcWizRow &r = v->row[n++];
            snprintf(r.a, sizeof(r.a), "%s", g_m->did[i].title);
            snprintf(r.b, sizeof(r.b), "%s", g_m->did[i].what);
            r.tone = HCT_INK;
            r.tone_b = HCT_OK;
        }
        if (n == 0 && n < rows) {                               // D15: a flow with nothing that can change and no key that did: one line, never an empty list (D18: not after rows that name what changed)
            snprintf(v->row[n].a, sizeof(v->row[n].a), "Nothing changed.");
            v->row[n++].tone = HCT_MUTED;
        }
    }
    v->nrows = n;
    v->total = n;
}

// D8: F8 > Setup's pick list: the whole run, then one row per tour
static void pick_view(HcWizView *v, int rows)
{
    snprintf(v->title, sizeof(v->title), "Setup");
    v->text = "Pick what to show: the whole setup, page by page, or one tour of a part of the real menu.";
    v->pick = true;
    v->cursor = true;
    int n = 0;
    for (int i = 0; i < g_npick && n < rows; i++) {
        HcWizRow &r = v->row[n++];
        if (i == 0) {
            snprintf(r.a, sizeof(r.a), "Whole setup");             // not the list's title ("Setup"): the run as a new installation plays it
            snprintf(r.b, sizeof(r.b), "every page and tour, one after the other");
        } else {
            const WzStep &st = g_m->flow.step[g_pick_step[i]];
            snprintf(r.a, sizeof(r.a), "%s", st.title);
            snprintf(r.b, sizeof(r.b), "%s", st.about[0] ? st.about : "a tour of this part of the real menu");   // the flow names what the tour shows (`about`)
        }
        r.sel = i == g_pick_sel;
        r.tone = HCT_INK;
        r.tone_b = HCT_MUTED;
    }
    v->nrows = v->total = n;
    char k_up[16], k_dn[16], k_next[16], k_end[16];
    hc_key_name(HCX_WIZARD, HCA_CURSOR_UP, k_up, sizeof(k_up));
    hc_key_name(HCX_WIZARD, HCA_CURSOR_DOWN, k_dn, sizeof(k_dn));
    hc_key_name(HCX_WIZARD, HCA_WIZ_NEXT, k_next, sizeof(k_next));
    hc_key_name(HCX_WIZARD, HCA_BACK, k_end, sizeof(k_end));
    snprintf(v->keys, sizeof(v->keys), "%s/%s choose    %s start    %s ends", k_up, k_dn, k_next, k_end);
}

// R6: a waited key with its verb: "F3 open" for a view of the rail, the view's own segment when it names this key alone ("A auto", "A add"), else the key and
// what the intent does ("RIGHT change": the view's "LEFT/RIGHT change" names LEFT, which is back in a coach step)
static void coach_key_words(int vctx, int a, const char *key, char *out, int n)
{
    const char *nm = hc_act_name(a);
    char seg[64];
    const size_t kl = strlen(key);
    if (!strncmp(nm, "nav.", 4)) {
        snprintf(out, n, "%s open", key);
    } else if (hc_seg_text(vctx, a, seg, sizeof(seg)) && !strncmp(seg, key, kl) && seg[kl] == ' ') {
        snprintf(out, n, "%s", seg);
    } else {
        const char *dot = strchr(nm, '.');
        snprintf(out, n, "%s %s", key, !strncmp(nm, "set.", 4) ? "change" : dot ? dot + 1 : nm);
    }
}

// P6, P7, S19: a coach step: the panel's title, text and position, the anchor (expanded), the key bar of the keys that work in it (R10): the passed keys in
// the view's own words, the waited key with its verb (coach_key_words), RETURN next (skip on a do step), LEFT back, ESC ends
static void coach_view(HcWizView *v)
{
    const WzStep &t = tstep();
    v->coach = true;
    if (g_single) {
        snprintf(v->title, sizeof(v->title), "%s", t.title);
    } else {
        snprintf(v->title, sizeof(v->title), "%s %d/%d - %s", run_name(), g_pos + 1, g_nshow, t.title);
    }
    static char text[TOUR_LINES * (TOUR_LINE + 1) + CM_MISS + CM_PATH];
    wz_rom_text(t.text, g_m->roms, text, sizeof(text));         // S24: $romcore, $rommissing, $romdir from cm_rom_list, not from the TOML
    v->text = text;
    if (g_single) {                                             // D20: the tour's own counter only for a tour by itself; inside a run the one counter is the run's, in the title
        snprintf(v->tpos, sizeof(v->tpos), "%d/%d", g_sub + 1, tour_n());
    }
    expand(t.anchor, v->anchor, sizeof(v->anchor));
    const int vctx = hc_ui_view_ctx();
    char seg[64], k_next[16], k_back[16], k_end[16];
    hc_key_name(HCX_WIZARD, HCA_WIZ_NEXT, k_next, sizeof(k_next));
    hc_key_name(HCX_WIZARD, HCA_WIZ_BACK, k_back, sizeof(k_back));
    hc_key_name(HCX_WIZARD, HCA_BACK, k_end, sizeof(k_end));
    int o = 0;
    bool cursor = false;
    for (int i = 0; i < t.nallow; i++) {                        // the passed keys: the view's own words ("UP/DOWN select" once for the two cursor intents)
        const int a = hc_act_by_name(t.allow[i]);
        if (a == HCA_CURSOR_UP || a == HCA_CURSOR_DOWN) {
            if (cursor) {
                continue;
            }
            cursor = true;
        }
        if (hc_seg_text(vctx, a, seg, sizeof(seg))) {
            o += snprintf(v->keys + o, sizeof(v->keys) - o, "%s    ", seg);
        }
    }
    char wk[16] = "";
    for (int i = 0; i < t.nwait && o < (int)sizeof(v->keys); i++) {   // R6, R10: the waited key and its verb, from the key alone; never a key the coach takes (RETURN, LEFT, ESC)
        const int a = hc_act_by_name(t.wait[i]);
        char kn[16], w[48];
        hc_key_name(vctx, a, kn, sizeof(kn));
        if (!kn[0] || !strcmp(kn, k_next) || !strcmp(kn, k_back) || !strcmp(kn, k_end)) {
            continue;                                           // set.activate is RETURN, set.dec LEFT: here they are next and back
        }
        coach_key_words(vctx, a, kn, w, sizeof(w));
        o += snprintf(v->keys + o, sizeof(v->keys) - o, "%s    ", w);
        if (!wk[0]) {
            snprintf(wk, sizeof(wk), "%s", kn);
        }
    }
    if (o < (int)sizeof(v->keys)) {
        snprintf(v->keys + o, sizeof(v->keys) - o, "%s %s    %s back    %s ends", k_next, t.type == WZT_DO ? "skip" : "next", k_back, k_end);
    }
    v->hint = g_hint;
    if (t.hint[0]) {
        snprintf(v->hint_text, sizeof(v->hint_text), "%s", t.hint);
    } else if (t.type == WZT_DO && wk[0]) {
        snprintf(v->hint_text, sizeof(v->hint_text), "Press %s to go on, or %s to skip this step.", wk, k_next);
    } else {
        snprintf(v->hint_text, sizeof(v->hint_text), "%s goes on, %s goes back, %s ends the setup.", k_next, k_back, k_end);
    }
}

void hc_wiz_view(HcWizView *v, int rows, int foot_chars)
{
    memset(v, 0, sizeof(*v));
    v->text = "";
    if (!g_open) {
        return;
    }
    rows = rows < 1 ? 1 : rows > HC_WIZ_ROWS ? HC_WIZ_ROWS : rows;
    const WzStep &s = step();
    snprintf(v->title, sizeof(v->title), "%s %d/%d - %s", run_name(), g_pos + 1, g_nshow, s.title);
    v->text = s.text;
    if (s.type == WZT_ROMS) {                                   // D14: $romcount and the others from the live ROM list, as the ROM tour's text has them (wz_rom_text)
        static char page_text[TOUR_LINES * (TOUR_LINE + 1) + CM_MISS + CM_PATH];
        wz_rom_text(s.text, g_m->roms, page_text, sizeof(page_text));
        v->text = page_text;
    }
    snprintf(v->note, sizeof(v->note), "%s", g_note);
    v->note_tone = g_note_tone;
    char k_up[16], k_dn[16], k_next[16], k_back[16], k_end[16], k_pd[16], k_pu[16];
    if (g_pick) {
        pick_view(v, rows);
        return;
    }
    if (coach_up()) {
        coach_view(v);
        return;
    }
    hc_key_name(HCX_WIZARD, HCA_CURSOR_UP, k_up, sizeof(k_up));
    hc_key_name(HCX_WIZARD, HCA_CURSOR_DOWN, k_dn, sizeof(k_dn));
    hc_key_name(HCX_WIZARD, HCA_WIZ_NEXT, k_next, sizeof(k_next));
    hc_key_name(HCX_WIZARD, HCA_WIZ_BACK, k_back, sizeof(k_back));
    hc_key_name(HCX_WIZARD, HCA_BACK, k_end, sizeof(k_end));
    hc_key_name(HCX_WIZARD, HCA_LIST_PAGE_DOWN, k_pd, sizeof(k_pd));
    hc_key_name(HCX_WIZARD, HCA_LIST_PAGE_UP, k_pu, sizeof(k_pu));
    const bool last = g_pos + 1 >= g_nshow && !tour_n();
    bool acts = false;                                          // D12: RETURN makes the change of the selected choice
    char sel[48] = "", page[48] = "";
    switch (s.type) {
    case WZT_INFO:
        info_rows(v, rows, s, last);
        break;
    case WZT_PICTURE: {
        int n = 0;
        if (!g_npic) {
            snprintf(v->foot1, sizeof(v->foot1), "No core here has the setting %s with %s.", s.setting, s.value);
            v->foot1_tone = HCT_MUTED;
        }
        const int room = rows - 3 > 0 ? rows - 3 : 0;               // the cores, a blank row, the two choices
        const int shown = g_npic <= room ? g_npic : (room > 1 ? room - 1 : 0);   // review nit: one row says how many more there are
        const bool more = shown < g_npic && room > 0;               // second review nit 4: only when it has a row (a page of three rows holds the choices only)
        for (int i = 0; i < shown; i++) {
            HcWizRow &r = v->row[n++];
            const WzCore &c = g_m->cores[g_m->pic[i].core];
            core_label(g_m->pic[i].name, c.file, r.a, sizeof(r.a));
            snprintf(r.b, sizeof(r.b), "%s: %s%s", s.setting, g_m->pic[i].now, g_m->pic[i].own ? " (its own)" : "");
            r.tone = HCT_INK;
        }
        if (more) {
            HcWizRow &r = v->row[n++];
            snprintf(r.a, sizeof(r.a), "and %d more core%s with %s", g_npic - shown, g_npic - shown == 1 ? "" : "s", s.setting);
            r.tone = HCT_MUTED;
        }
        if (g_npic) {
            n += n + 3 <= rows ? 1 : 0;                            // a blank row between the cores and the choices, when the page has it
            choices(v, &n, s, g_pic_sel);
            acts = g_pic_sel == 0;
            snprintf(sel, sizeof(sel), "%s/%s choose    ", k_up, k_dn);
        }
        v->nrows = n;
        v->total = n;
        break;
    }
    case WZT_FOLDERS: {
        char ex[CM_PATH], stem[56] = "<core>", sdcores[CM_PATH];
        cm_cores_path("SD", "", sdcores, sizeof(sdcores));                  // the placeholder of a medium with no core: the root layout's folder
        snprintf(ex, sizeof(ex), "%s/<core>.cor", sdcores);
        if (g_ncores) {
            wz_core_path(g_m->cores[0], ex, sizeof(ex));
            snprintf(stem, sizeof(stem), "%s", g_m->cores[0].file);
            stem[strlen(stem) - 4] = 0;
        }
        char dir[CM_PATH + 8];
        if (!corefolder_dir(ex, dir, sizeof(dir))) {
            snprintf(dir, sizeof(dir), "%s/%s", sdcores, stem);
        }
        const int cut = g_ncores ? 0 : 4;                                   // T415: the placeholder names no medium (without "/SD/")
        // D11: the two choices only when a core misses its folders, and directly above them the line that names those cores (UX second review); they keep their
        // rows, the layout gives way (a blank row first, then its last rows)
        const int need = g_nfold ? 3 : 0;
        const int blank = g_nfold && rows >= 6 + 1 + need ? 1 : 0;
        const int layout = rows - need - blank < 6 ? (rows - need - blank > 0 ? rows - need - blank : 0) : 6;
        static const char *const lab[6] = { "the core", "its folder", "its settings", "its ROM files", "its saves", "its configs" };
        int n = 0;
        for (int i = 0; i < layout; i++) {
            HcWizRow &r = v->row[n++];
            switch (i) {
            case 0: snprintf(r.a, sizeof(r.a), "%s", ex + cut); break;
            case 1: snprintf(r.a, sizeof(r.a), "%s/", dir + cut); break;
            case 2: snprintf(r.a, sizeof(r.a), "    %s.cfg", stem); break;
            case 3: snprintf(r.a, sizeof(r.a), "    roms/"); break;
            case 4: snprintf(r.a, sizeof(r.a), "    saves/"); break;
            default: snprintf(r.a, sizeof(r.a), "    configs/"); break;
            }
            snprintf(r.b, sizeof(r.b), "%s", lab[i]);
            r.tone = i < 2 ? HCT_MUTED : HCT_INK;                     // UX second review: the two paths in the secondary colour, not the focus colour
        }
        if (g_nfold) {
            n += blank;
            // review S4: the cores without folders while they fit the row, then how many more (a row holds about half of the two foot lines)
            HcWizRow &w = v->row[n++];
            const int row_chars = foot_chars > 0 ? foot_chars / 2 : (int)sizeof(w.a) - 1;
            const int budget = row_chars < (int)sizeof(w.a) - 1 ? row_chars : (int)sizeof(w.a) - 1;
            int o = snprintf(w.a, sizeof(w.a), "No folders yet: ");
            int listed = 0;
            for (int i = 0; i < g_ncores; i++) {
                if (!g_m->fold_missing[i]) {
                    continue;
                }
                char more[32] = "";                                     // room kept for the words that end a cut list
                const int left = g_nfold - listed - 1;                  // the cores after this one
                if (left) {
                    snprintf(more, sizeof(more), " and %d more", left);
                }
                const int need_c = (listed ? 2 : 0) + (int)strlen(g_m->cores[i].file);
                if (listed && o + need_c + (int)strlen(more) > budget) {
                    snprintf(w.a + o, sizeof(w.a) - o, " and %d more", g_nfold - listed);
                    break;
                }
                o += snprintf(w.a + o, sizeof(w.a) - o, "%s%s", listed++ ? ", " : "", g_m->cores[i].file);
                if (o >= (int)sizeof(w.a) - 1) {
                    break;
                }
            }
            w.tone = HCT_WARN;
            choices(v, &n, s, g_fold_sel);
            acts = g_fold_sel == 0;
            snprintf(sel, sizeof(sel), "%s/%s choose    ", k_up, k_dn);
        }
        v->nrows = n;
        v->total = n;
        if (!g_ncores) {
            snprintf(v->foot1, sizeof(v->foot1), "No .cor found in the cores folder of a medium.");
            v->foot1_tone = HCT_MUTED;
        } else if (!g_nfold) {
            snprintf(v->foot1, sizeof(v->foot1), "Every core (%d) has its folders.", g_ncores);
            v->foot1_tone = HCT_OK;
        }
        break;
    }
    case WZT_ROMS: {
        g_rom_rows = rows;
        listwin_fix(g_rom_sel, g_m->roms.n, rows, &g_rom_first);
        v->first = g_rom_first;
        v->total = g_m->roms.n;
        v->counted = true;
        v->cursor = g_m->roms.n > 0;
        for (int i = 0; i < rows && g_rom_first + i < g_m->roms.n; i++) {
            const CmRomCore &c = g_m->roms.core[g_rom_first + i];
            HcWizRow &r = v->row[i];
            core_label(c.name, c.file, r.a, sizeof(r.a));                  // review nit: the core's name first, its file second
            r.sel = g_rom_first + i == g_rom_sel;
            r.tone = c.folder ? HCT_INK : HCT_MUTED;
            // D15: the file; its medium only when it is not the SD card (the foot has the whole path)
            const bool sd = !strcasecmp(c.medium, "SD");
            snprintf(r.b, sizeof(r.b), "%s%s%s%s", sd ? "" : c.medium, sd ? "" : " ", c.file, c.folder ? "" : ", no folder");
            r.pic = !c.known ? HCW_PIC_UNKNOWN : c.folder ? (c.have < c.need ? HCW_PIC_BAD : HCW_PIC_OK) : (c.need ? HCW_PIC_BAD : HCW_PIC_OK);   // T318: a core that states no ROM needs and is not in the table is not "OK"
            if (r.pic == HCW_PIC_BAD) {
                snprintf(r.cnt, sizeof(r.cnt), "%d", c.need - c.have);
            }
            v->nrows = i + 1;
        }
        if (g_m->roms.n > rows) {                                      // D15, R5: the position of the window
            snprintf(v->pos, sizeof(v->pos), "%d-%d of %d", g_rom_first + 1, g_rom_first + v->nrows, g_m->roms.n);
        }
        if (g_m->roms.n) {
            const CmRomCore &c = g_m->roms.core[g_rom_sel];
            char base[56];
            snprintf(base, sizeof(base), "%s", c.file);
            base[strlen(base) - 4] = 0;
            if (!c.known) {
                snprintf(v->foot1, sizeof(v->foot1), "Unknown core, can't check ROMs.");        // T318
                v->foot1_tone = HCT_WARN;
            } else if (c.have < c.need) {
                // review S4: every missing role with its first name; its other names while the text fits the two foot lines
                static const char head[] = "Missing: ";
                const int room = (int)sizeof(v->foot1) - (int)sizeof(head);
                const int budget = foot_chars > 0 ? foot_chars - (int)sizeof(head) + 1 : room;
                memcpy(v->foot1, head, sizeof(head));
                cm_miss_text(c.missing, v->foot1 + sizeof(head) - 1, room + 1, budget > 0 && budget < room ? budget : room);
                v->foot1_tone = HCT_BAD;
            } else {
                snprintf(v->foot1, sizeof(v->foot1), "%s", c.need ? "Every ROM it needs is there." : "This core needs no ROM file.");
                v->foot1_tone = HCT_OK;
            }
            char cdir[CM_PATH];
            cm_cores_path(c.medium, c.pre, cdir, sizeof(cdir));
            snprintf(v->foot2, sizeof(v->foot2), "Folder: %s/%s/roms/", cdir, base);
            snprintf(sel, sizeof(sel), "%s/%s select    ", k_up, k_dn);
            if (g_m->roms.n > rows) {
                snprintf(page, sizeof(page), "%s/%s page    ", k_pd, k_pu);
            }
        } else {
            snprintf(v->foot1, sizeof(v->foot1), "%s", g_roms_stopped ? "The scan was stopped with <-." : "No .cor found in the cores folder of a medium.");
            v->foot1_tone = HCT_MUTED;
        }
        if (g_m->roms.found > g_m->roms.n && !g_roms_stopped) {   // stopped: the note says it, with the same counts
            snprintf(v->foot2, sizeof(v->foot2), "%d of %d cores are listed.", g_m->roms.n, g_m->roms.found);
        }
        break;
    }
    case WZT_SETMOVE: {
        int n = 0;
        choices(v, &n, s, g_move_sel);
        v->nrows = v->total = n;
        if (g_m->offer.over) {
            snprintf(v->foot1, sizeof(v->foot1), "The move replaces settings that are in that folder already.");
            v->foot1_tone = HCT_WARN;
        }
        snprintf(sel, sizeof(sel), "%s/%s choose    ", k_up, k_dn);
        break;
    }
    default:
        break;
    }
    // D12: RETURN names what it does with the selected choice; D16: the way back in only on page 1 and the last page; on the last page RETURN ends, so no ESC entry
    const char *ret = last ? (acts ? "apply and end" : "ends") : (acts ? "apply and next" : "next");
    if (s.type == WZT_SETMOVE) {
        ret = g_move_sel == 0 ? "moves and restarts" : last ? "ends" : "next";
    }
    char back[32] = "";
    if (g_pos > 0) {
        snprintf(back, sizeof(back), last ? "    %s back" : "%s back    ", k_back);
    }
    if (s.type == WZT_SETMOVE && last) {                        // the question by itself: no setup that could be started again
        snprintf(v->title, sizeof(v->title), "%s", s.title);
        snprintf(v->keys, sizeof(v->keys), g_move_sel == 0 ? "%s%s %s    %s ends" : "%s%s %s", sel, k_next, ret, k_end);
    } else if (last) {
        snprintf(v->keys, sizeof(v->keys), "%s%s%s %s - F8 > Setup starts it again%s", sel, page, k_next, ret, back);
    } else {
        snprintf(v->keys, sizeof(v->keys), "%s%s%s %s    %s%s ends%s", sel, page, k_next, ret, back, k_end, g_pos == 0 ? " - F8 > Setup starts it again" : "");
    }
}
