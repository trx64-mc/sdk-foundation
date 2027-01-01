#include "picture.h"
#include "menubuild.h"
#include "video.h"
#include "videomode.h"
#include "board_info.h"
#include "cfgfile.h"
#include "fsif.h"
#include "bootcfg.h"
#include "setloc_corefs.h"
#include <stdio.h>
#include <string.h>
#include <strings.h>

// The state of the one picture this application owns (one core runs at a time). picture_extend sets it, picture_start / picture_apply /
// picture_service move it.
static uint16_t g_mask = EDID_ROW_MASK;              // the rows the screen takes
static uint16_t g_native = 0;                        // the rows it flags as native
static uint32_t g_edid_id = 0;                       // T288 D5: the fingerprint of the screen's EDID bytes (picture_edid_id), 0: no EDID read
static bool g_auto = false;                          // T288 D5: the settings of a start are being applied (picture_auto), not a person's change
static bool g_no_edid = false;                       // T235 §5: the screen named none of the listed rows (no EDID, a corrupt one, or none of the machine's family)
static int g_msys = VID_SYS_PAL50;                   // the machine's 50 / 60 Hz family (Q6)
static int g_sysmode = VID_SYS_PAL50;                // the System Mode as it is (PAL 50, NTSC 60, PAL-60, NTSC-50), for the page's text; g_msys is only its family
static bool g_gw = false;                            // the gateware takes the mode (status register answered)
static int g_list[PIC_ROWS_MAX], g_nlist = 0;        // the table rows (family * 6 + hdmi) the Picture item lists: value n + PIC_DEFAULT_ROWS is g_list[n]
static int g_hd_hdmi = -1;            // the host's default: the mode the host handed over (D11c)
static int g_host_hdmi = -1;          // T164 D10c: the resolution the host's own Picture is set to (host.cfg [Video] Mode); -1: "From the screen", no file, unreadable
static int g_last_value = 0;                         // the Picture value in force
static uint32_t g_sig = 0;                           // the signature of the screen last read
static bool g_have_sig = false;
static uint32_t g_next_poll = 0;
static bool g_poll_armed = false;
static bool g_vic_scale = false;                     // T222: the core's picture is the VIC through the gateware's scaler, which has a scale register
static bool g_avcol = false;                         // T259 D32: the gateware has the A/V colour system: the A/V colour item exists
static bool g_av = false;                            // T259 P5: the gateware has the A/V port register: the Analog item exists
static int g_host_av = -1;                           // the host's A/V mode (boot.cfg video=, its F8 row Analogue out), read at picture_start; -1: not read yet
static bool g_list_dirty = false;                    // the Picture list was rebuilt outside picture_service (the C128's System Mode): the next picture_service says so
static uint16_t g_table = 0;                         // T316 D2: the rows of the gateware's mode table the core opted into (CoreDesc::picture_rows); 0: the list is the screen's (T259 D12)
static bool g_rate_names = false;                    // T316: a row of the core's own has the values "50 Hz" and "60 Hz" alone (the CPC's System Mode, the PET's Refresh rate): the page names the rate alone
static void set_machine_sys(CoreCtx *c, int sys);

static bool fam60(int sys) { return sys == VID_SYS_NTSC60 || sys == VID_SYS_PAL60; }

// T316 D2: the row of the opted-in table that resolution `hdmi` runs in for the System Mode `sys`: the System Mode's family where the table has that row, else the
// other family's (a PC mode the table has at 60 Hz only). False: the table has the resolution in neither family.
static bool table_row(int hdmi, int sys, int *row)
{
    const int f = fam60(sys) ? 1 : 0;
    for (int k = 0; k < 2; k++) {
        const int r = (k == 0 ? f : 1 - f) * 6 + hdmi;
        if ((g_table >> r) & 1u) {
            *row = r;
            return true;
        }
    }
    return false;
}

// T316: a choice row of the core's own whose values are the two rates a System Mode has, "50 Hz" and "60 Hz", and nothing else: the System Mode of a machine that had no
// colour standard. A row of other rates ("44100 Hz" / "48000 Hz" of a sample rate) is not one.
static bool rate_values(const Setting &s)
{
    if (s.kind != 0 || s.pick || !s.values || s.nvalues < 2) {
        return false;
    }
    unsigned seen = 0;
    for (int i = 0; i < s.nvalues; i++) {
        const char *v = s.values[i];
        if (v && !strcmp(v, "50 Hz")) {
            seen |= 1u;
        } else if (v && !strcmp(v, "60 Hz")) {
            seen |= 2u;
        } else {
            return false;
        }
    }
    return seen == 3u;
}

// T222: the VIC path's gateware (mode_req.v) replaces the family of every request by the System Mode's (60 Hz: NTSC and PAL-60, else 50 Hz), so the
// application's family is that one: the list, the Hz shown and the mode kept in video_current are the row that really runs.
static int vic_family(int sys)
{
    if (!g_vic_scale || sys < 0) {
        return sys;
    }
    return (sys == VID_SYS_NTSC60 || sys == VID_SYS_PAL60) ? VID_SYS_NTSC60 : VID_SYS_PAL50;
}

// T259 D12: "Default from Host", "Default from EDID", then the resolutions the screen names (T235 D4: no Hz in the choice; the rate is the machine's, its System Mode);
// T316 D2: a core that opted into its table (CoreDesc::picture_rows) gets every resolution of the table instead, the screen's names only mark rows.
// The first two values are fixed texts; the mode each one asks for now is on the Picture page (picture_modes), not in the label, so the .cfg keeps a stable text.
static const char *const k_default_values[PIC_DEFAULT_ROWS] = { "Default from Host", "Default from EDID" };
static const char *g_values[PIC_DEFAULT_ROWS + PIC_ROWS_MAX];
static char g_label[PIC_ROWS_MAX][32];                  // the value texts of the resolutions ("1280 x 720")
// A snapshot of the value texts before the list is rebuilt: the texts of the resolutions live in g_label, which the rebuild overwrites.
struct OldValues {
    char text[PIC_DEFAULT_ROWS + PIC_ROWS_MAX][40];
    const char *p[PIC_DEFAULT_ROWS + PIC_ROWS_MAX];
    int n;
};
static void snapshot_values(OldValues *o)
{
    o->n = PIC_DEFAULT_ROWS + g_nlist;
    for (int i = 0; i < PIC_DEFAULT_ROWS + PIC_ROWS_MAX; i++) {
        o->p[i] = 0;
        o->text[i][0] = 0;
        if (i < o->n && g_values[i]) {
            snprintf(o->text[i], sizeof(o->text[i]), "%s", g_values[i]);
            o->p[i] = o->text[i];
        }
    }
}

static void drop_unlocked(void);

static void fill_values(void)
{
    int hl[VID_HDMI_COUNT];
    int nh = video_modes_hdmi_list(g_mask, g_msys, hl);
    if (nh == 0) {                                     // a mask that names nothing: the television rows (Q9), none of them named by the screen
        g_mask = EDID_LIST_NONE;
        g_no_edid = true;
        nh = video_modes_hdmi_list(g_mask, g_msys, hl);
    }
    g_nlist = 0;
    if (g_table) {                                     // T316 D2: every resolution of the core's table, whatever the screen names; the screen's names mark rows (picture_modes)
        for (int h = 0; h < VID_HDMI_COUNT; h++) {
            int row;
            if (table_row(h, g_msys, &row)) {
                snprintf(g_label[g_nlist], sizeof(g_label[0]), "%s", video_hdmi_name(h));
                g_list[g_nlist++] = row;
            }
        }
    }
    for (int i = 0; !g_table && i < nh; i++) {
        int row;
        if (video_modes_resolve(g_mask, g_msys, hl[i], &row)) {
            snprintf(g_label[g_nlist], sizeof(g_label[0]), "%s", video_hdmi_name(hl[i]));
            g_list[g_nlist++] = row;
        }
    }
    drop_unlocked();
    for (int i = 0; i < PIC_DEFAULT_ROWS; i++) {
        g_values[i] = k_default_values[i];
    }
    for (int i = 0; i < g_nlist; i++) {
        g_values[PIC_DEFAULT_ROWS + i] = g_label[i];
    }
}

// T222: the gateware's VIC path locks 576p / 480p, 720p, 1080p and 800 x 600 only (U16 D2): 1024 x 768 and 1280 x 1024 are not offered.
// T228 R21: 800 x 600 is real only in the 60 Hz family (NTSC, PAL-60); the 50 Hz family has no PC row and runs 576p for it (FW trx_hdmi.h:14-23,
// mode_req.v:64-77), so there it is not listed (the same code that asks the gateware, video_gw_row_for, folds it to 576p).
static void drop_unlocked(void)
{
    if (!g_vic_scale) {
        return;
    }
    int n = 0;
    for (int i = 0; i < g_nlist; i++) {
        int h = video_row_hdmi(g_list[i]);
        if (h < VID_HDMI_800x600 || (h == VID_HDMI_800x600 && g_msys == VID_SYS_NTSC60)) {
            snprintf(g_label[n], sizeof(g_label[0]), "%s", g_label[i]);
            g_list[n++] = g_list[i];
        }
    }
    g_nlist = n;
}

static int current_sys(void)
{
    int sys = -1, hdmi = -1;
    if (!video_unpack(video_current, &sys, &hdmi) || sys < 0) {
        return VID_SYS_PAL50;
    }
    return sys;
}

const char *picture_extend(const CoreDesc *d, CoreDesc *out, Setting *store, const PictureEnv *env)
{
    g_mask = (env ? (env->mask & EDID_ROW_MASK) : EDID_ROW_MASK) & board_picture_rows();
    g_native = env ? env->native : 0;
    g_no_edid = env ? env->no_edid : false;
    g_edid_id = env ? env->edid_id : 0;
    g_gw = env ? env->gateware : false;
    g_msys = (env && env->sys >= 0) ? env->sys : current_sys();
    bool scaled = g_gw && d->video.w != 0 && d->nsettings + 3 <= SETTINGS_MAX;             // the frame buffer goes through the scaler (G14); a core with its own picture has no layer to scale
    bool vic_scaled = g_gw && env && env->vic_scale && d->video.w == 0 && d->nsettings + 2 <= SETTINGS_MAX;   // T222: the VIC path's scale (0x4F01)
    bool vic_smooth = vic_scaled && env->vic_smooth && d->nsettings + 3 <= SETTINGS_MAX;                    // T227: and its smoothing (0x4F0B)
    g_vic_scale = vic_scaled;
    g_sysmode = g_msys;
    g_msys = vic_family(g_msys);
    g_table = g_gw && !vic_scaled && d->video.w != 0 ? (uint16_t)(d->picture_rows & 0x0FFFu & board_picture_rows()) : 0;   // T316 D2: a frame-buffer core on the gateware (the rows are its gateware's)
    g_rate_names = false;
    for (int i = 0; i < d->nsettings; i++) {
        g_rate_names = g_rate_names || rate_values(d->settings[i]);
    }
    int extra = (scaled || vic_smooth) ? 3 : vic_scaled ? 2 : 1;       // Picture; Scale and Smoothing for a frame-buffer core on the gateware and for the VIC path with the smoothing register; Picture and Scale for an older VIC path
    if (d->nsettings + extra > SETTINGS_MAX) {
        return "settings: no room for the Picture item the application adds";
    }
    for (int i = 0; i < d->nsettings; i++) {
        if (!strcasecmp(d->settings[i].key, PICTURE_KEY) || !strcasecmp(d->settings[i].key, SCALE_KEY) || !strcasecmp(d->settings[i].key, SMOOTH_KEY) ||
            !strcasecmp(d->settings[i].key, FOLLOW_KEY) || !strcasecmp(d->settings[i].key, ANALOG_KEY) || !strcasecmp(d->settings[i].key, AVCOL_KEY)) {
            return "settings: the keys Picture, Analog, A/V colour, Scale, Smoothing and Frame follow belong to the application";
        }
        store[i] = d->settings[i];
    }
    fill_values();
    const BaseRow *prow = menu_base_row(PICTURE_OP, PICTURE_KEY), *srow = menu_base_row(SCALE_OP, SCALE_KEY), *mrow = menu_base_row(SMOOTH_OP, SMOOTH_KEY), *frow = menu_base_row(FOLLOW_OP, FOLLOW_KEY);
    const BaseRow *arow = menu_base_row(ANALOG_OP, ANALOG_KEY), *crow = menu_base_row(AVCOL_OP, AVCOL_KEY);
    if (!prow || !srow || !mrow || !frow || !arow || !crow || !prow->pick || strcmp(prow->pick, "video.modes") || srow->nvalues != VID_SCALE_COUNT) {
        return "settings: the base UI TOML has no Picture, Analog, Scale, Smoothing and Frame follow rows that fit the picture service";    // the rows (label, kind, values, default) are the base UI TOML's; below is what a row cannot say
    }
    Setting &p = store[d->nsettings];
    menu_base_setting(p, *prow);                   // every field, `bind` too: the store may be stack memory
    p.values = g_values;                           // the pick "video.modes": Default from Host, Default from EDID and the resolutions the screen takes
    p.nvalues = PIC_DEFAULT_ROWS + g_nlist;
    if (vic_scaled) {
        Setting &q = store[d->nsettings + 1];
        menu_base_setting(q, *srow);
        q.def = VID_SCALE_FIT;                         // the gateware powers up at Fit (U16 D3); the row's default, Integer, is the frame-buffer cores'
    }
    if (vic_smooth) {
        menu_base_setting(store[d->nsettings + 2], *mrow);     // the gateware powers up with the smoothing off (T227)
    }
    if (scaled) {
        menu_base_setting(store[d->nsettings + 1], *srow);
        if (!(board_picture_rows() & (1u << VID_HDMI_1080P))) {
            store[d->nsettings + 1].def = VID_SCALE_FIT;       // a board with 576p / 480p only: whole steps would leave the picture at its own size in the middle
        }
        menu_base_setting(store[d->nsettings + 2], *mrow);
    }
    if (g_gw && env && env->follow && d->video.w != 0 && d->nsettings + extra + 1 <= SETTINGS_MAX) {      // T234: the Amiga cores' Frame follow, with the other picture rows (F5 Video)
        menu_base_setting(store[d->nsettings + extra], *frow);       // the gateware powers up Off (T234 D1)
        extra++;
    }
    g_av = g_gw && env && env->av && d->nsettings + extra + 1 <= SETTINGS_MAX;      // T259 P5 D12: every core whose gateware has the A/V port register gets Analog (default from Host, D13)
    if (g_av) {
        menu_base_setting(store[d->nsettings + extra], *arow);
        extra++;
    }
    g_avcol = g_av && env->av_col && d->nsettings + extra + 1 <= SETTINGS_MAX;      // T259 D32: and the colour system where the gateware has the setting (the status flag, no core name): Auto, NTSC, PAL
    if (g_avcol) {
        menu_base_setting(store[d->nsettings + extra], *crow);
        extra++;
    }
    *out = *d;
    out->settings = store;
    out->nsettings = d->nsettings + extra;
    return 0;
}

void picture_env_read(PictureEnv *env, int sys)
{
    static uint8_t edid[256];
    int len = 0;
    if (!video_read_edid(edid, sizeof(edid), &len)) {
        len = 0;
    }
    env->mask = video_modes_offered(edid, len) & board_picture_rows();
    EdidInfo info;
    bool ok = len > 0 && edid_parse(edid, len, &info);
    env->no_edid = !ok;                            // T235 §5: apart from the mask, which a valid EDID naming the six television rows also makes EDID_LIST_NONE
    env->native = ok ? (uint16_t)(info.native & env->mask) : 0;
    env->edid_id = len > 0 ? picture_edid_id(edid, len) : 0;
    env->gateware = video_gateware_present();
    env->vic_scale = video_gateware_vic_scale();
    env->vic_smooth = video_gateware_vic_smooth();
    env->follow = video_gateware_follow();
    env->av = video_gateware_av();
    env->av_col = env->av && video_gateware_av_colour();
    env->sys = sys;
}

int picture_index(const CoreDesc *d)
{
    for (int i = 0; i < d->nsettings; i++) {
        if (d->settings[i].apply && !strcmp(d->settings[i].apply, PICTURE_OP) && !strcasecmp(d->settings[i].key, PICTURE_KEY)) {
            return i;
        }
    }
    return -1;
}

// op and canonical key: the application's row is the one that counts. desc_check refuses a core setting that uses either the key or the op of Picture, Scale, Smoothing or Frame follow; it runs in the tests only, so on the board this op+key match is the guard
static int index_of_op(const CoreDesc *d, const char *op, const char *key)
{
    for (int i = 0; i < d->nsettings; i++) {
        if (d->settings[i].apply && !strcmp(d->settings[i].apply, op) && !strcasecmp(d->settings[i].key, key)) {
            return i;
        }
    }
    return -1;
}

int scale_index(const CoreDesc *d)  { return index_of_op(d, SCALE_OP, SCALE_KEY); }
int smooth_index(const CoreDesc *d) { return index_of_op(d, SMOOTH_OP, SMOOTH_KEY); }
int follow_index(const CoreDesc *d) { return index_of_op(d, FOLLOW_OP, FOLLOW_KEY); }
int analog_index(const CoreDesc *d) { return index_of_op(d, ANALOG_OP, ANALOG_KEY); }
int avcol_index(const CoreDesc *d)  { return index_of_op(d, AVCOL_OP, AVCOL_KEY); }

// A mode of the machine's family and the resolution the person means. With the gateware the row decides the family (Q6: the other one only
// when the screen has nothing in the machine's); the firmware path of an old host has one family, the machine's.
struct Pick { int sys, hdmi; };

static bool resolve_pick(int hdmi, Pick *p)
{
    int row;
    if (!video_modes_resolve(g_mask, g_msys, hdmi, &row)) {
        return false;
    }
    p->sys = g_gw && !g_vic_scale ? video_row_sys(row) : g_msys;      // the VIC path runs the System Mode's family only
    p->hdmi = video_row_hdmi(row);
    return true;
}

static Pick best_pick(void)
{
    int row = video_modes_best(g_mask, g_msys);
    Pick p;
    if (row < 0) {
        p.sys = g_msys;
        p.hdmi = VID_HDMI_480_576;
    } else {
        p.sys = g_gw && !g_vic_scale ? video_row_sys(row) : g_msys;
        p.hdmi = video_row_hdmi(row);
    }
    return p;
}

static int current_hdmi(CoreCtx *c)
{
    if (c->video->mode() >= 0) {
        return c->video->mode();
    }
    int sys = -1, hdmi = -1;
    return video_unpack(video_current, &sys, &hdmi) ? hdmi : -1;
}

// "Default from EDID" (T259 D12): the screen's preferred mode: the resolution it flags as native when the list holds it, else the best row of the list. The rate is the machine's (resolve_pick).
static Pick edid_pick(void)
{
    int nat = video_modes_best((uint16_t)(g_native & g_mask), g_msys);
    Pick p;
    if (nat >= 0 && g_native != 0 && resolve_pick(video_row_hdmi(nat), &p)) {
        return p;
    }
    return best_pick();
}

// The mode a value asks for (D11c, D10c; T259 D12). A resolution of the list (value >= PIC_DEFAULT_ROWS): that resolution at the machine's rate (the 8-second confirm is the safety).
// Value 1, "Default from EDID": edid_pick. Value 0, "Default from Host": the host's own Picture choice (host.cfg) when it names a resolution the screen takes, else the mode the host handed
// over when the screen takes that; else the best the screen offers. Without the gateware it is still what the picture fits in (ADR-0057: the frame is fixed
// at 1080p there and the mode is the only lever). On the gateware path it is the same for a core that draws its own picture (T228 R20: the screen's EDID decides, best_pick);
// without the gateware a core that draws its own picture (Video::own_picture) has no wish, and the host default then leaves the screen in the mode it is in (`now`, -1 when nobody knows).
static Pick target(CoreCtx *c, int value, int now)
{
    Pick p;
    if (g_nlist == 0) {                            // a caller that never built the items (the list is the defaults')
        fill_values();
    }
    if (value >= PIC_DEFAULT_ROWS && value - PIC_DEFAULT_ROWS < g_nlist) {
        if (g_table) {                             // T316 D2: the table's row (the System Mode's rate where the table has it), whatever the screen names: the 8-second confirm is the safety
            const int row = g_list[value - PIC_DEFAULT_ROWS];
            p.sys = video_row_sys(row);
            p.hdmi = video_row_hdmi(row);
            return p;
        }
        if (resolve_pick(video_row_hdmi(g_list[value - PIC_DEFAULT_ROWS]), &p)) {      // the row of the machine's family; a PC mode has its 60 Hz row only, and the other family when the screen names nothing in the machine's (Q6)
            return p;
        }
        p.sys = g_msys;
        p.hdmi = video_row_hdmi(g_list[value - PIC_DEFAULT_ROWS]);
        return p;
    }
    if (value == 1) {
        return edid_pick();
    }
    if (g_gw) {
        if (g_host_hdmi >= 0 && resolve_pick(g_host_hdmi, &p)) {         // D10c: the host's own choice ...
            return p;
        }
        if (g_hd_hdmi >= 0 && resolve_pick(g_hd_hdmi, &p)) {             // ... else the mode the host had up
            return p;
        }
        return best_pick();
    }
    if (g_host_hdmi >= 0 && !c->video->own_picture() && resolve_pick(g_host_hdmi, &p)) {      // D10c, without the gateware too
        return p;
    }
    int w = c->video->wanted_hdmi();
    if (w < 0) {
        p.sys = g_msys;
        p.hdmi = now;
        return p;
    }
    if (resolve_pick(w, &p)) {
        return p;
    }
    return best_pick();
}

// T259 D12: the page names the resolution the machine's rate gives: the one row "576p / 480p" is "576p" in the 50 Hz family and "480p" in the 60 Hz one (the rate follows the System Mode, D8)
static const char *page_name(int hdmi)
{
    if (hdmi == VID_HDMI_480_576) {
        return g_msys == VID_SYS_NTSC60 || g_msys == VID_SYS_PAL60 ? "480p" : "576p";
    }
    return video_hdmi_name(hdmi);
}

void picture_modes(CoreCtx *c, PictureModes *out)
{
    memset(out, 0, sizeof(*out));
    if (g_nlist == 0) {
        fill_values();
    }
    int now = c->video ? current_hdmi(c) : -1;                  // a rig with no video (a bench) lists the names only
    int pi = picture_index(c->desc);
    out->cur = pi >= 0 && c->settings ? c->settings->value(pi) : g_last_value;
    out->no_edid = g_no_edid;
    out->vic = g_vic_scale;                                     // T288: on the VIC path every row shows the rate the gateware runs (the System Mode's family), not the row the screen's names would fall back to
    out->n = PIC_DEFAULT_ROWS + g_nlist;
    out->ndefault = PIC_DEFAULT_ROWS;
    out->msys_name = g_rate_names ? (fam60(g_sysmode) ? "60 Hz" : "50 Hz") : video_sys_name(g_sysmode);   // T316: a System Mode whose values are rates is named by its rate
    out->table = g_table != 0;
    int grow = g_gw && c->video ? video_gateware_row() : -1;    // T235 D4: the rate shown is the row the gateware runs (0x4F07), not the table's row for the screen's names
    bool cur_default = out->cur < PIC_DEFAULT_ROWS;
    for (int i = 0; i < out->n; i++) {
        char name[48];
        int hdmi;
        if (i < PIC_DEFAULT_ROWS) {                             // the two defaults name the mode they ask for now
            Pick a = { 0, -1 };
            if (c->video) {
                a = target(c, i, now);
            }
            hdmi = a.hdmi;
            if (hdmi >= 0) {
                snprintf(name, sizeof(name), "%s (%s)", g_values[i], page_name(hdmi));
            } else {
                snprintf(name, sizeof(name), "%s", g_values[i]);
            }
            bool fb = out->fallback;
            picmodes_set_row(out, i, name, hdmi, EDID_ROW_MASK, g_native, g_msys, now, i == 0 ? out->cur == 0 : true);
            out->fallback = fb;                                 // a default is no listed row: it names no fallback
            out->row[i].now = out->cur == i;
        } else if (g_table) {                                    // T316 D2: the table's row; the mark when the screen's EDID names that row
            const int row = g_list[i - PIC_DEFAULT_ROWS];
            hdmi = video_row_hdmi(row);
            picmodes_set_row_at(out, i, page_name(hdmi), row, g_no_edid ? 0 : g_mask, g_native, g_msys, now, cur_default);
        } else {
            hdmi = video_row_hdmi(g_list[i - PIC_DEFAULT_ROWS]);
            picmodes_set_row(out, i, page_name(hdmi), hdmi, g_mask, g_native, g_msys, now, cur_default);
        }
        if (grow >= 0 && hdmi >= 0 && hdmi == video_row_hdmi(grow)) {
            out->row[i].refresh_dhz = picmodes_row_dhz(grow);
        }
    }
}

static bool apply_mode(int sys, int hdmi)
{
    if (g_gw) {
        return video_apply_gateware(sys, hdmi);
    }
    video_apply(sys, hdmi);
    return true;
}

// ---- Q7: confirm or revert --------------------------------------------------------------------------------------------------------
static struct {
    bool active, fresh, end;
    uint32_t t0, ms;                               // when the question began and how long it waits (T395 D5: frozen then)
    int prev_sys, prev_hdmi, prev_value;
    bool restore;                                  // T294 review SF1: the value before was the fallback start's override (picture_safe): the timeout puts `prior` back
    Settings::Prior prior;                         // what the Picture item held before the person's set() (Settings::take_prior)
    int new_sys, new_hdmi;
    Settings *st;                                  // T288 D5: the core's settings, where a kept hint question stores the screen
    int hint_hz;                                   // T288 D2: 50 or 60 when the screen's EDID names no row of the family the new mode runs, else 0; fixed when the question opens
} g_cf;
static char g_result[80];                          // T187 D4/D5: what the chip says once the question ended ("Picture 1280 x 720", "Picture: back to ...")

static void mode_text(int sys, int hdmi, char *out, int n)
{
    if (g_table && hdmi >= 0 && hdmi < VID_HDMI_COUNT) {       // T316 D2: a row of the core's table (1280 x 1024 at 50 Hz) is named with its own rate
        const int row = video_row_of(hdmi, fam60(sys) ? VID_SYS_NTSC60 : VID_SYS_PAL50);
        const uint32_t dhz = (g_table >> row) & 1u ? picmodes_row_dhz(row) : 0;
        if (dhz) {
            snprintf(out, n, "%s, %u.%u Hz", video_hdmi_name(hdmi), (unsigned)(dhz / 10), (unsigned)(dhz % 10));
            return;
        }
    }
    picmodes_mode_text(g_gw ? EDID_ROW_MASK : g_mask, g_gw ? ((sys == VID_SYS_NTSC60 || sys == VID_SYS_PAL60) ? VID_SYS_NTSC60 : VID_SYS_PAL50) : sys, hdmi, out, n);       // on the gateware a row the screen does not name has its own rate too
}

// T288 D2: the family (50 or 60 Hz) the mode asked about runs, when the EDID names no row of it. A screen that named nothing (no EDID, a corrupt one) gets the old text.
static int hint_hz_for(int sys)
{
    if (g_no_edid) {
        return 0;
    }
    bool f60 = sys == VID_SYS_NTSC60 || sys == VID_SYS_PAL60;
    uint16_t fam = f60 ? 0x0FC0u : 0x0007u;                // the rows of the family: 6 .. 11 at 60 Hz, 0 .. 2 at 50 Hz
    return (g_mask & fam) ? 0 : (f60 ? 60 : 50);
}

// T288 D5: "this screen showed this family once": the core's settings hold the fingerprints of the EDID with the family, "xxxxxxxx/50 xxxxxxxx/60 ...", the oldest dropped when full.
// A fingerprint only names a screen (the EDID bytes), nothing reads it back as a mode.
#define SEEN_KEY "Seen EDID"
uint32_t picture_edid_id(const uint8_t *edid, int len)
{
    uint32_t h = 2166136261u;                      // FNV-1a over the EDID bytes
    for (int i = 0; i < len; i++) {
        h = (h ^ edid[i]) * 16777619u;
    }
    return h ? h : 1;
}

static void seen_token(uint32_t id, int hz, char *out, int n)
{
    snprintf(out, n, "%08x/%d", (unsigned)id, hz);
}

bool picture_screen_confirmed(Settings *st, int hz)
{
    char v[80], t[16];
    if (!st || !g_edid_id || !st->extra_get(SEEN_KEY, v, sizeof(v))) {
        return false;
    }
    seen_token(g_edid_id, hz, t, sizeof(t));
    return strstr(v, t) != 0;
}

static void seen_store(Settings *st, int hz)
{
    char v[80], t[16], nv[80];
    if (!st || !st->has_path() || !g_edid_id || picture_screen_confirmed(st, hz)) {     // no settings file: nothing to keep, and extra_set would raise a notice
        return;
    }
    if (!st->extra_get(SEEN_KEY, v, sizeof(v))) {
        v[0] = 0;
    }
    seen_token(g_edid_id, hz, t, sizeof(t));
    while (strlen(v) + strlen(t) + 2 > sizeof(nv)) {          // full: the oldest token goes
        const char *sp = strchr(v, ' ');
        memmove(v, sp ? sp + 1 : v + strlen(v), strlen(sp ? sp + 1 : "") + 1);
    }
    snprintf(nv, sizeof(nv), "%s%s%s", v, v[0] ? " " : "", t);
    st->extra_set(SEEN_KEY, nv);
}

void picture_auto(bool on) { g_auto = on; }

bool picture_confirm_keeps_family()   // T288 D6: the VIC path runs the System Mode's family whatever the timeout asks for
{
    return g_vic_scale;
}

int picture_confirm_hint_hz(void)
{
    return g_cf.active ? g_cf.hint_hz : 0;
}

void picture_confirm_names(char *now, int nn, char *prev, int pn)
{
    mode_text(g_cf.new_sys, g_cf.new_hdmi, now, nn);
    mode_text(g_cf.prev_sys, g_cf.prev_hdmi, prev, pn);
}

const char *picture_take_result(void)
{
    static char r[80];
    snprintf(r, sizeof(r), "%s", g_result);
    g_result[0] = 0;
    return r[0] ? r : 0;
}

static uint32_t g_cf_now;                          // the time of the last picture_service
static uint32_t g_confirm_ms = VID_CONFIRM_TIME[VID_CONFIRM_DEFAULT].ms;    // T395 D5: the host's Confirm time (read_host_choice)

uint32_t picture_confirm_ms() { return g_cf.active ? g_cf.ms : g_confirm_ms; }

bool picture_confirm_pending() { return g_cf.active; }

int picture_confirm_left_s()
{
    if (!g_cf.active) {
        return 0;
    }
    uint32_t used = g_cf_now - g_cf.t0;
    return used >= g_cf.ms ? 0 : (int)((g_cf.ms - used + 999) / 1000);
}

void picture_confirm_key()
{
    if (g_cf.active) {
        g_cf.active = false;
        g_cf.end = true;
        char t[48];
        mode_text(g_cf.new_sys, g_cf.new_hdmi, t, sizeof(t));
        picmodes_kept_text(t, g_result, sizeof(g_result));
        if (g_cf.hint_hz) {
            seen_store(g_cf.st, g_cf.hint_hz);       // T288 D5: the person saw the picture at this rate on this screen: later starts do not ask
        }
    }
}

void picture_confirm_revert()
{
    if (g_cf.active) {
        g_cf.t0 = g_cf_now - g_cf.ms;              // the time is up: the next picture_service puts the previous mode back
    }
}

void scale_apply(CoreCtx *c, int value)
{
    if (g_vic_scale) {                             // T222: the VIC's picture is scaled by the gateware, at 0x4F01
        if (!video_set_scale_gateware(value)) {
            printf("[core] scale: the gateware did not take %s\n", video_scale_name(value));
        } else if (c->video) {
            c->video->set_vic_scale(value);          // T256: the still of this core is laid out as the scaler shows the picture
        }
        return;
    }
    if (c->video) {
        c->video->set_scale_mode(value);
    }
}

void smooth_apply(CoreCtx *c, int value)
{
    if (g_vic_scale) {                             // T227: the VIC's picture is smoothed by the gateware, at 0x4F0B
        if (!video_set_smooth_gateware(value == 1 ? 1 : 0)) {
            printf("[core] smoothing: the gateware did not take %s\n", value == 1 ? "On" : "Off");
        }
        return;
    }
    if (c->video) {
        c->video->set_smoothing(value == 1);
    }
}

// The host's A/V mode: the third field of the `video=` line of its boot.cfg, the value of its F8 row Analogue out (T265 P4, T259 P5). boot.cfg is at most BOOT_TEXT_MAX bytes (the host's own buffer, bootcfg.h);
// FsIf::load returns -1 for a file that does not fit its buffer, so the buffer is that size and the whole file is read. No file, or no line: RGB, the host's power-on value.
static int read_host_av(CoreCtx *c)
{
    static char text[BOOT_TEXT_MAX + 1];
    if (!c->fs) {
        return VID_AV_RGB;
    }
    SetIoCoreFs io(c->fs);
    int n = setloc_load(io, SETF_BOOT_CFG, text, (int)sizeof(text) - 1);
    if (n <= 0) {
        return VID_AV_RGB;
    }
    text[n] = 0;
    return bootcfg_text_av(text);
}

void analog_layer(bool shown)
{
    video_set_av_layer(shown);
}

void analog_apply(CoreCtx *c, int value)
{
    if (!g_av) {
        return;
    }
    int mode;
    if (value <= 0) {                              // from Host: the host's own value, read again here so a change of the host's row since the start counts
        g_host_av = read_host_av(c);
        mode = g_host_av;
    } else {
        mode = value - 1;                          // 1 Off, 2 RGB, 3 S-Video are the register's 0, 1, 2
    }
    if (!video_set_av_gateware(mode)) {
        printf("[core] analog: the gateware did not take mode %d\n", mode);
    }
}

void avcol_apply(CoreCtx *, int value)
{
    if (!g_avcol) {
        return;
    }
    if (!video_set_av_colour_gateware(value)) {
        printf("[core] A/V colour: the gateware did not take %d\n", value);
    }
}

void follow_apply(CoreCtx *, int value)
{
    if (!video_set_follow_gateware(value == 1 ? 1 : 0)) {
        printf("[core] frame follow: the gateware did not take %s\n", value == 1 ? "On" : "Off");
    }
}

void picture_apply(CoreCtx *c, int value)
{
    if (!c->video) {
        return;
    }
    int now = current_hdmi(c), nsys = current_sys();
    Pick p = target(c, value, now);
    bool changed = false;
    // T294 review SF1: set() cleared an override before this apply, so g_last_value alone cannot say the value before was the start's override; what the item
    // held is taken here, at every apply, so a later apply without a set() never finds an old one
    const int pidx = picture_index(c->desc);
    Settings::Prior prior = { -1, -1, false };
    const bool had = pidx >= 0 && c->settings && c->settings->take_prior(pidx, &prior);
    if (p.hdmi >= 0 && (p.hdmi != now || (g_gw && p.sys != nsys))) {
        printf("[core] picture: %s (%s)\n", video_hdmi_name(p.hdmi), value < PIC_DEFAULT_ROWS ? "default" : "chosen");
        if (!apply_mode(p.sys, p.hdmi)) {
            printf("[core] picture: the mode did not come up, the previous one stays\n");
            p.sys = nsys;
            p.hdmi = now;
        } else {
            video_current = video_pack(p.sys, p.hdmi);
            changed = true;
        }
    }
    c->video->set_machine_sys(g_msys);
    c->video->set_mode(p.hdmi, p.sys);
    if (changed && g_auto) {                       // T288 D5: the settings of a start are no person's change: a screen with no EDID asks as before; a screen with an EDID asks only when it names no row of the family now running and did not keep it before
        if (!g_no_edid && g_edid_id) {             // no EDID from the screen: it asks as before (no hint, nothing stored)
            int hz = hint_hz_for(p.sys);
            if (!hz || picture_screen_confirmed(c->settings, hz)) {
                changed = false;
            }
        }
    }
    if (changed) {                                 // Q7 (every change - menu, REST, web - asks; run.cc shows the question with the menu closed too): any key keeps it, else the previous mode and the previous item come back
        g_cf.active = true;
        g_cf.fresh = true;
        g_cf.t0 = c->io->now_ms();                 // after apply_mode: the sync pause is over, the picture is up (T395 S5)
        g_cf.ms = g_confirm_ms;
        if (g_gw && video_sync_pause() > 0) {
            c->io->keys_drop();                    // T395 D2: a key pressed while the screen was dark answers no question
        }
        g_cf.prev_sys = nsys;
        g_cf.prev_hdmi = now;
        g_cf.prev_value = g_last_value;
        g_cf.restore = had && prior.ovr >= 0;
        g_cf.prior = prior;
        g_cf.new_sys = p.sys;
        g_cf.new_hdmi = p.hdmi;
        g_cf.hint_hz = hint_hz_for(p.sys);
        g_cf.st = c->settings;
    }
    g_last_value = value;
}

// T316 (2): the rows the Picture item can run, which picture_set_system may move to: the opted-in table's when the choice in force is a resolution of its list (a person picked
// it and kept it), else the rows the screen's list resolves to (EDID_ROW_MASK: a default and a core without a table never run a 50 Hz PC row)
static uint16_t offered_rows(CoreCtx *c)
{
    if (g_table) {
        const int pi = picture_index(c->desc);
        const int v = pi >= 0 && c->settings ? c->settings->value(pi) : g_last_value;
        if (v >= PIC_DEFAULT_ROWS) {
            return g_table;
        }
    }
    return EDID_ROW_MASK & board_picture_rows();
}

void picture_set_system(CoreCtx *c, int sys)
{
    if (!c->video || sys < 0) {
        return;
    }
    if (sys != g_sysmode) {
        g_list_dirty = true;                       // the page names the System Mode: the menu says so at its next service
    }
    g_sysmode = sys;
    sys = vic_family(sys);
    c->video->set_machine_sys(sys);                // the capture's family is the machine's, before the early returns below
    if (sys != g_msys) {
        g_list_dirty = true;                       // the list is built again for the family: the menu says so at its next service
    }
    set_machine_sys(c, sys);                       // T170 F3: so is the Picture list's, ALSO when the mode in force is this family already (the hand-over's family stood in g_msys, and the stored Picture then asked to change it at every start and reset)
    int hdmi = current_hdmi(c);
    if (hdmi < 0) {
        hdmi = VID_HDMI_1080P;
    }
    int now_sys = -1, now_hdmi = -1;
    bool known = video_unpack(video_current, &now_sys, &now_hdmi);
    if (known && now_sys == sys && now_hdmi == hdmi) {
        return;
    }
    // T316 (2): the HDMI moves only to a row the Picture list offers; otherwise the row in force stays (PAL with 1280 x 1024 of the screen's list keeps the 60 Hz row 11
    // the Picture item picked, never the gateware's row 5). The VIC path's gateware runs the System Mode's family by itself (mode_req.v): there the request goes as before.
    if (!g_vic_scale && !((offered_rows(c) >> video_row_of(hdmi, fam60(sys) ? VID_SYS_NTSC60 : VID_SYS_PAL50)) & 1u)) {
        printf("[core] system mode: %s, the picture stays on %s (no row of the Picture list)\n", video_sys_name(sys), video_hdmi_name(hdmi));
        return;
    }
    printf("[core] system mode: %s\n", video_sys_name(sys));
    if (!apply_mode(sys, hdmi)) {
        printf("[core] system mode: the mode did not come up, the previous one stays\n");
        return;
    }
    video_current = video_pack(sys, hdmi);
    g_list_dirty = true;
    c->video->set_mode(hdmi, sys);
}

static int op_picture(CoreCtx *c, const OpArgs &a, OpOut &)
{
    picture_apply(c, a.i(0));
    return OPE_OK;
}
static int op_scale(CoreCtx *c, const OpArgs &a, OpOut &)
{
    scale_apply(c, a.i(0));
    return OPE_OK;
}
static int op_smooth(CoreCtx *c, const OpArgs &a, OpOut &)
{
    smooth_apply(c, a.i(0));
    return OPE_OK;
}
static int op_follow(CoreCtx *c, const OpArgs &a, OpOut &)
{
    follow_apply(c, a.i(0));
    return OPE_OK;
}
static int op_analog(CoreCtx *c, const OpArgs &a, OpOut &)
{
    analog_apply(c, a.i(0));
    return OPE_OK;
}
static int op_avcol(CoreCtx *c, const OpArgs &a, OpOut &)
{
    avcol_apply(c, a.i(0));
    return OPE_OK;
}
static const ArgSpec avcol_args[] = { ARG_INT("value", 0, VID_AVCOL_COUNT - 1) };
static const ArgSpec follow_args[] = { ARG_INT("value", 0, 1) };
static const ArgSpec analog_args[] = { ARG_INT("value", 0, 3) };
static const ArgSpec scale_args[] = { ARG_INT("value", 0, VID_SCALE_COUNT - 1) };
static const ArgSpec smooth_args[] = { ARG_INT("value", 0, 1) };
static const ArgSpec picture_args[] = { ARG_INT("value", 0, PIC_DEFAULT_ROWS + PIC_ROWS_MAX - 1) };

// The picture for the Home panel (menuflows.h MenuFacts): the size the layer shows, the view the core set (Video::set_view: the VC-20's NTSC 200 x 244, T316), and the
// scale it is at now (Video::set_mode lays it out); without a Video the descriptor's.
static const char *st_video_line(CoreCtx *c)
{
    static char t[64];
    const VideoDesc &v = c->desc->video;
    if (!v.w) {
        return "";                                       // T228 DC11: no size reported, no line (the Home panel draws none)
    }
    const unsigned w = c->video ? (unsigned)c->video->view_w() : (unsigned)v.w, h = c->video ? (unsigned)c->video->view_h() : (unsigned)v.h;
    unsigned scale = c->video ? c->video->scale() : v.scale;
    snprintf(t, sizeof(t), "%u x %u, scale %u", w, h, scale);
    return t;
}

void picture_register(OpRegistry &r)
{
    r.add_state("video.line", st_video_line);
    r.add_op(PICTURE_OP, picture_args, 1, op_picture);
    r.add_op(SCALE_OP, scale_args, 1, op_scale);
    r.add_op(SMOOTH_OP, smooth_args, 1, op_smooth);
    r.add_op(FOLLOW_OP, follow_args, 1, op_follow);
    r.add_op(ANALOG_OP, analog_args, 1, op_analog);
    r.add_op(AVCOL_OP, avcol_args, 1, op_avcol);
}

static void note_screen(void)
{
    uint32_t sig = 0;
    g_have_sig = video_edid_sig(&sig);
    g_sig = sig;
    g_poll_armed = false;
}

// The machine's family changed (the hand-over, or a core whose clock follows its System Mode): the Picture list is built again for it and the
// stored choice keeps its resolution.
static void set_machine_sys(CoreCtx *c, int sys)
{
    if (sys == g_msys) {
        return;
    }
    OldValues old;
    snapshot_values(&old);
    g_msys = sys;
    fill_values();
    int pidx = picture_index(c->desc);
    if (pidx >= 0) {
        Setting &s = const_cast<Setting &>(c->desc->settings[pidx]);
        s.nvalues = PIC_DEFAULT_ROWS + g_nlist;
        if (c->settings) {
            c->settings->remap(pidx, old.p, old.n);
        }
    }
}

// T164 D10c: the host's own Picture choice, read from the file the host writes it to (the same [section] text as the core's .cfg, cfgfile.h). The flash disk
// is readable here (only writes are refused, fsif.h). "From the screen" matches no resolution, so it stays -1, as do a missing file and a failed read.
// T395 D3, D5: the same read takes the host's Sync pause and Confirm time; a missing or unknown entry is the default.
#define HOST_CFG_MAX  8192                         // the host's HOSTCFG_MAX: the whole file
struct HostChoice { int hdmi, pause, confirm; };
static void host_video_item(void *user, const char *store, const char *key, const char *value)
{
    HostChoice *hc = (HostChoice *)user;
    if (!cfgfile_label_equal(store, "Video")) {
        return;
    }
    if (cfgfile_label_equal(key, "Mode")) {
        for (int h = 0; h < VID_HDMI_COUNT; h++) {
            if (cfgfile_label_equal(value, video_hdmi_name(h))) {
                hc->hdmi = h;
            }
        }
    } else if (cfgfile_label_equal(key, "Sync pause")) {
        const int i = video_time_find(VID_SYNC_PAUSE, VID_SYNC_PAUSE_COUNT, value);
        hc->pause = i >= 0 ? i : hc->pause;
    } else if (cfgfile_label_equal(key, "Confirm time")) {
        const int i = video_time_find(VID_CONFIRM_TIME, VID_CONFIRM_COUNT, value);
        hc->confirm = i >= 0 ? i : hc->confirm;
    }
}

static int read_host_choice(CoreCtx *c)
{
    static char text[HOST_CFG_MAX + 1];
    HostChoice hc = { -1, VID_SYNC_PAUSE_DEFAULT, VID_CONFIRM_DEFAULT };
    if (c->fs) {
        SetIoCoreFs io(c->fs);
        int n = setloc_load(io, SETF_HOST_CFG, text, HOST_CFG_MAX);
        if (n > 0) {
            cfgfile_parse(text, n, host_video_item, &hc);
        }
    }
    video_set_sync_pause(VID_SYNC_PAUSE[hc.pause].ms);
    g_confirm_ms = VID_CONFIRM_TIME[hc.confirm].ms;
    return hc.hdmi;
}

int picture_safe(CoreCtx *c)
{
    if (!c->settings) {
        return 0;
    }
    int n = 0;
    const int idx[3] = { picture_index(c->desc), scale_index(c->desc), smooth_index(c->desc) };
    const int safe[3] = { 0 /* Default from Host */, VID_SCALE_INTEGER, 0 /* Off */ };
    for (int k = 0; k < 3; k++) {
        if (idx[k] >= 0) {
            c->settings->override_value(idx[k], safe[k]);
            n++;
        }
    }
    return n;
}

int picture_start(CoreCtx *c, int sys, int hdmi_now)
{
    if (sys < 0) {
        sys = VID_SYS_PAL50;
    }
    int pidx = picture_index(c->desc);
    if (sys >= 0) {
        g_sysmode = sys;
    }
    if (g_vic_scale && g_gw) {                     // T222: the family the gateware runs (its row, from the System Mode), not the hand-over's
        int grow = video_gateware_row();
        if (grow >= 0) {
            sys = video_row_sys(grow);
        }
    }
    set_machine_sys(c, vic_family(sys));           // the list is the machine's family's: built again when the hand-over says another
    g_hd_hdmi = hdmi_now;
    g_host_hdmi = read_host_choice(c);
    int run_sys = sys;
    if (g_gw) {
        // The gateware says what it runs (a large core's own copy starts in 1080p50, a DFX core's follows the host): no guess from the hand-over.
        int row = video_gateware_row();
        if (row >= 0) {
            run_sys = video_row_sys(row);
            hdmi_now = video_row_hdmi(row);
            video_current = video_pack(run_sys, hdmi_now);
        } else if (hdmi_now >= 0) {
            video_current = video_pack(sys, hdmi_now);
        }
    } else if (hdmi_now >= 0) {
        video_current = video_pack(sys, hdmi_now);
    }
    c->video->set_gateware(g_gw);
    int idx = pidx;
    int value = (idx >= 0 && c->settings) ? c->settings->value(idx) : 0;
    g_last_value = value;
    Pick p = target(c, value, hdmi_now);
    int sidx = scale_index(c->desc);
    if (sidx >= 0 && c->settings) {
        scale_apply(c, c->settings->value(sidx));                    // before set_mode: the layout is made once (a VIC path: the gateware's register)
    }
    int midx = smooth_index(c->desc);
    if (midx >= 0 && c->settings) {
        smooth_apply(c, c->settings->value(midx));
    }
    int aidx = analog_index(c->desc);
    if (aidx >= 0 && c->settings) {
        analog_apply(c, c->settings->value(aidx));                   // the A/V port: the host's value, or the core's own choice
    }
    int cidx = avcol_index(c->desc);
    if (cidx >= 0 && c->settings) {
        avcol_apply(c, c->settings->value(cidx));                    // T259 D32: the colour system of the A/V picture, kept per core
    }
    int fidx = follow_index(c->desc);
    if (fidx >= 0 && c->settings) {
        follow_apply(c, c->settings->value(fidx));                   // before the mode: the gateware re-tunes for the row set once (T234)
    }
    if (p.hdmi >= 0 && (p.hdmi != hdmi_now || (g_gw && p.sys != run_sys))) {
        printf("[core] picture %s: %s instead of %s\n", value < PIC_DEFAULT_ROWS ? "default" : "chosen", video_hdmi_name(p.hdmi),
               hdmi_now < 0 ? "what the screen said" : video_hdmi_name(hdmi_now));
        if (apply_mode(p.sys, p.hdmi)) {
            video_current = video_pack(p.sys, p.hdmi);
        } else {
            printf("[core] picture: the mode did not come up\n");
            p.sys = run_sys;
            p.hdmi = hdmi_now;
        }
    }
    memset(&g_cf, 0, sizeof(g_cf));
    note_screen();
    return c->video->set_mode(p.hdmi, p.sys);
}

// ---- G12: follow the screen ---------------------------------------------------------------------------------------------------------
int picture_service(CoreCtx *c)
{
    int ev = 0;
    if (!c->video) {
        return 0;
    }
    uint32_t now = c->io->now_ms();
    g_cf_now = now;
    if (g_list_dirty) {
        g_list_dirty = false;
        ev |= PS_LIST_CHANGED;
    }
    if (g_cf.fresh) {
        g_cf.fresh = false;
        ev |= PS_CONFIRM_ASK;
    }
    if (g_cf.end) {
        g_cf.end = false;
        ev |= PS_CONFIRM_END;
    }
    if (g_cf.active && (uint32_t)(now - g_cf.t0) >= g_cf.ms) {
        g_cf.active = false;
        printf("[core] picture: nobody confirmed, back to %s\n", video_hdmi_name(g_cf.prev_hdmi));
        if (g_cf.prev_hdmi >= 0 && apply_mode(g_cf.prev_sys, g_cf.prev_hdmi)) {
            video_current = video_pack(g_cf.prev_sys, g_cf.prev_hdmi);
            c->video->set_mode(g_cf.prev_hdmi, g_cf.prev_sys);
        }
        int pidx = picture_index(c->desc);
        if (pidx >= 0 && c->settings && g_cf.restore) {
            c->settings->restore(pidx, g_cf.prior);    // T294 review SF1: the value before was the fallback start's override: it is in force again and the .cfg gets its saved line back, never the override (D8)
        } else if (pidx >= 0 && c->settings && c->settings->value(pidx) != g_cf.prev_value) {
            c->settings->set(pidx, g_cf.prev_value);  // the person's choice goes back; a question of the start (T288 D5) changed no value, so nothing is written (T294 D8)
        }
        g_last_value = g_cf.prev_value;
        char t[48];
        mode_text(g_cf.prev_sys, g_cf.prev_hdmi, t, sizeof(t));
        picmodes_back_text(t, g_result, sizeof(g_result));
        ev |= PS_CONFIRM_END | PS_LIST_CHANGED;
    }
    if (g_poll_armed && (int32_t)(now - g_next_poll) < 0) {
        return ev;
    }
    g_poll_armed = true;
    g_next_poll = now + PICTURE_POLL_MS;
    uint32_t sig = 0;
    if (!video_edid_sig(&sig)) {                   // nothing attached: the mode stays; the next screen is compared with the last one seen
        return ev;
    }
    if (g_have_sig && sig == g_sig) {
        return ev;                                 // the same screen: nothing is applied twice
    }
    uint8_t edid[256];
    int len = 0;
    if (!video_read_edid(edid, sizeof(edid), &len) || len <= 0) {
        return ev;                                 // attached but silent: asked again at the next poll
    }
    g_sig = sig;
    g_have_sig = true;
    uint16_t mask = video_modes_offered(edid, len) & board_picture_rows();
    EdidInfo ei;
    bool ok = edid_parse(edid, len, &ei);
    g_native = ok ? (uint16_t)(ei.native & mask) : 0;      // the new screen's native flags, not the last one's
    g_edid_id = len > 0 ? picture_edid_id(edid, len) : 0;
    g_no_edid = !ok;                                       // T235 §5: a corrupt EDID names nothing; a valid one may name exactly the television rows
    OldValues old;
    snapshot_values(&old);
    g_mask = mask;
    fill_values();
    int pidx = picture_index(c->desc);
    if (pidx >= 0) {
        Setting &s = const_cast<Setting &>(c->desc->settings[pidx]);
        s.nvalues = PIC_DEFAULT_ROWS + g_nlist;
        if (c->settings) {
            c->settings->remap(pidx, old.p, old.n);
        }
    }
    ev |= PS_LIST_CHANGED;
    int hdmi = current_hdmi(c), sys = current_sys();
    if (hdmi >= 0 && !(mask & (1u << video_mode_index(hdmi, sys)))) {
        Pick p = best_pick();
        printf("[core] screen changed: %s %s is not on its list, applying %s\n", video_sys_name(sys), video_hdmi_name(hdmi), video_hdmi_name(p.hdmi));
        if (g_cf.active) {                         // a question about a mode that is gone has no answer
            g_cf.active = false;
            ev |= PS_CONFIRM_END;
        }
        if (apply_mode(p.sys, p.hdmi)) {
            video_current = video_pack(p.sys, p.hdmi);
            c->video->set_mode(p.hdmi, p.sys);
        }
    }
    return ev;
}
