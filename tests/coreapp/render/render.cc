// Renders the core application's menu natively (the real ui.cc, MenuCtl and LVGL, the board stubbed) to PNG,
// upscaled 2x like the pixel layer's scale 2. The same picture a core shows on the board, without one.
//   tests/coreapp/render/run.sh <outdir>
#include "bootcfg.h"
#include "overlay_probe.h"
#include "hostos.h"
#include "appdlg.h"
#include <atomic>
#include <thread>
#include <chrono>
#include "lvgl.h"
#include "src/display/lv_display_private.h"      // inv_areas: the area a key asked LVGL to redraw
#include "trx_lv_port.h"
#include "view_bounds.h"
#include "model_grid.h"
#include "trxcanvas.h"
#include "ui.h"
#include "menuctl.h"
#include "hotkeys.h"
#include "boot.h"
#include "settings.h"
#include "video.h"
#include "fakes.h"
#include "trxview.h"
#include "keyboard.h"
#include "record_menu.h"
#include "ops_glue.h"
#include <stdio.h>
#include <ctype.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include <vector>
#include <zlib.h>

// T239 D17: a core's render build (render/run.sh RENDER_CORE=<id>) takes its cases from its own folder: RENDER_CORE_FILE is cores/<id>/app/tests/render.h, included
// three times: RENDER_PART 1 here (its headers, its driver table first), 2 at the floors (its floors, the rows it adds to the shared walks), 3 before main() (its cases and
// the calls of main(): RENDER_CORE_FIRST, RENDER_CORE_CANVAS, RENDER_CORE_LATE)
#ifdef RENDER_CORE_FILE
#define RENDER_PART 1
#include RENDER_CORE_FILE
#undef RENDER_PART
#endif
#include "picture.h"
#include "volume.h"
#include "videomode.h"
#include "menubuild.h"
#include "screens.h"
#include "cores.h"
#include "table.cc"                                           // T187: the board's own core table (every core), not a short copy of it
#include "own_cores.h"                                        // T213.3 (T239.5 D13): the cores with an app of their own (tests/coreapp/srclist.sh), not in that table
// T239.5 D13, T239 D17: every core with an app of its own is a render build of its own (tests/coreapp/render/run.sh: RENDER_OWN_APP, RENDER_APP_<CORE>, its library and its
// driver table; own_cores.h names that core alone, its descriptor with it). The shared bench (no RENDER_OWN_APP) walks the made-up core of the shared units alone
// (tests/coreapp/test_core.h; T239.3 D61: the board's table is empty)
#ifndef RENDER_OWN_APP
#include "test_core.h"
#endif
#ifndef RENDER_APP_NAME
#define RENDER_APP_NAME "shared"
#endif
// every core of this build, as one list for the walks below: a core's own build walks that core alone (its image's table is CORE_ONLY), the shared bench the made-up core
static const CoreDesc *const *every_core()
{
    static const CoreDesc *t[64];
    if (!t[0]) {
        int n = 0;
#ifdef RENDER_OWN_APP
        for (const CoreDesc *const *pc = own_cores; *pc && n < 63; pc++) { t[n++] = *pc; }
#else
        t[n++] = &testcore::desc;
#endif
        t[n] = 0;
    }
    return t;
}
static int n_every(bool hotkeys_only)                         // how many cores the walks visit (hotkeys_only: those with a hotkey map)
{
    int n = 0;
    for (const CoreDesc *const *pc = every_core(); *pc; pc++) { n += !hotkeys_only || (*pc)->hotkeys; }
    return n;
}
// the floors of the walks are what each build's walk gives (measured on the Mac with tests/coreapp/render/run.sh: the S1, UX, chrome and hotkey learn lines of each build);
// a core's own build has its floors in its folder (render.h, RENDER_PART 2), the shared bench's are here
struct Floors { int s1lists, s1states, s1two, s1marked, s1legends, uxhot, uxcmp, uxvals, ucn_strip, ucn_leg, ucn_rail, ucn_pages, ucn_hk, ucn_pcnames, hkl_cores; };
#ifdef RENDER_CORE_FILE
#define RENDER_PART 2
#include RENDER_CORE_FILE
#undef RENDER_PART
#else
static const Floors FLOOR = { 15, 291, 0, 39, 39, 0, 5, 18, 18, 21, 105, 0, 0, 0, 0 };   // the shared bench: the made-up core (T239 D17, measured 2026-11-27)
#endif

#include "menu_rig.h"                                         // T236: the native layer, PNG, CHECK, Built and Rig, shared with tools/menusim
// T209 (UX review): no two texts of a page lie on each other (a title that wrapped into the line below, a value over a label). Returns the number of pairs.
struct TxtBox { int x1, y1, x2, y2; };
static void txt_collect(lv_obj_t *o, TxtBox *b, int *n, int cap)
{
    if (lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) {
        return;
    }
    if (lv_obj_check_type(o, &lv_label_class) && *n < cap) {
        const char *tx = lv_label_get_text(o);
        const lv_font_t *f = lv_obj_get_style_text_font(o, LV_PART_MAIN);
        lv_area_t a;
        lv_obj_get_coords(o, &a);
        if (tx && *tx) {
            lv_point_t sz;
            lv_text_get_size(&sz, tx, f, 0, 0, a.x2 - a.x1 + 1, LV_TEXT_FLAG_NONE);   // as wide as the label lets the text be: a wrapped text counts with its lines
            b[*n] = { a.x1, a.y1, a.x1 + (sz.x < a.x2 - a.x1 + 1 ? sz.x : a.x2 - a.x1 + 1), a.y1 + sz.y };
            (*n)++;
        }
    }
    for (uint32_t i = 0; i < lv_obj_get_child_count(o); i++) {
        txt_collect(lv_obj_get_child(o, (int32_t)i), b, n, cap);
    }
}
static lv_obj_t *find_label(lv_obj_t *o, const char *prefix)   // the first visible label whose text starts with prefix
{
    if (lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) { return 0; }
    if (lv_obj_check_type(o, &lv_label_class)) { const char *tx = lv_label_get_text(o); if (tx && !strncmp(tx, prefix, strlen(prefix))) { return o; } }
    for (uint32_t i = 0; i < lv_obj_get_child_count(o); i++) { lv_obj_t *r = find_label(lv_obj_get_child(o, (int32_t)i), prefix); if (r) { return r; } }
    return 0;
}
static int txt_overlaps(const char *what)
{
    static TxtBox b[2000];
    int n = 0, bad = 0;
    lv_obj_t *scr = lv_screen_active();
    lv_obj_update_layout(scr);
    txt_collect(scr, b, &n, 2000);
    for (int i = 0; i < n; i++) {
        for (int j = i + 1; j < n; j++) {
            int w = (b[i].x2 < b[j].x2 ? b[i].x2 : b[j].x2) - (b[i].x1 > b[j].x1 ? b[i].x1 : b[j].x1);
            int h = (b[i].y2 < b[j].y2 ? b[i].y2 : b[j].y2) - (b[i].y1 > b[j].y1 ? b[i].y1 : b[j].y1);
            if (w > 2 && h > 3) {
                bad++;
                printf("  %s: text boxes %d and %d lie on each other (%d x %d px)\n", what, i, j, w, h);
            }
        }
    }
    printf("OVERLAP %-30s %d texts, %d pairs\n", what, n, bad);
    return bad;
}
static int ovfails;                                              // T167: the failures of the overlay checks
#define OVCHECK(c) do { int f0_ = fails; CHECK(c); ovfails += fails - f0_; } while (0)

// The area LVGL was asked to redraw since the last handler pass: the number that says whether a key
// touched two rows or the whole pane (the host bench uses the same one).
static uint32_t inv_pixels(void)
{
    lv_display_t *d = lv_display_get_default();
    uint32_t n = 0;
    if (d) {
        for (int i = 0; i < d->inv_p; i++) {
            if (!d->inv_area_joined[i]) {
                n += (uint32_t)lv_area_get_width(&d->inv_areas[i]) * lv_area_get_height(&d->inv_areas[i]);
            }
        }
    }
    return n;
}



// T104 areas (Alex, 2026-10-22): every key of the core application redraws only what changes. LVGL draws about 2.2 ms per 1,000 px on the
// board (direct into DDR2, no data cache), so the invalidated pixels are the time. One line per case:
//   AREA <case> <px> <limit>     (tests/coreapp/render/run.sh prints them; the before/after table of T104 5.11 is made from them)
static int g_area_n;
static uint32_t inv_areas_n(void)
{
    lv_display_t *d = lv_display_get_default();
    return d ? (uint32_t)d->inv_p : 0;
}
static uint32_t g_last_areas;
static uint16_t kept_fb[960 * 540];
// After a case: what the layer shows must equal the same state built from scratch (the screen cleaned, every row and the frame built again)
static void same_as_scratch(const char *name, Rig &c)
{
    memcpy(kept_fb, fb, sizeof(kept_fb));
    ui_menu_visible(false);
    ui_menu_render(*c.m);
    lv_timer_handler();
    size_t diff = 0;
    int x0 = 960, y0 = 540, x1 = -1, y1 = -1;
    for (size_t k = 0; k < 960 * 540; k++) {
        if (kept_fb[k] != fb[k]) {
            diff++;
            int x = (int)(k % 960), y = (int)(k / 960);
            if (x < x0) x0 = x;
            if (x > x1) x1 = x;
            if (y < y0) y0 = y;
            if (y > y1) y1 = y;
        }
    }
    if (diff && getenv("RENDER_DIFF_DIR")) {
        char pp[300];
        static int dn; dn++;
        snprintf(pp, sizeof(pp), "%s/diff%d_scratch.png", getenv("RENDER_DIFF_DIR"), dn); png(pp, 1);
        memcpy(fb, kept_fb, sizeof(kept_fb));
        snprintf(pp, sizeof(pp), "%s/diff%d_kept.png", getenv("RENDER_DIFF_DIR"), dn); png(pp, 1);
    }
    if (diff) printf("AREA %s: the shown buffer differs from one built from scratch in %zu px, in x %d..%d y %d..%d\n", name, diff, x0, x1, y0, y1);
    CHECK(diff == 0);
}
// The Home page's "Session" panel has no picture area (Alex 2026-10-29: the picture-in-picture, T24.1, is not built): no large empty box with the screen's
// background and a hairline border anywhere in it. UI_HOME_PICTURE_BOX puts the box back (the bench's control).
static int big_empty_boxes(lv_obj_t *o)
{
    const TrxTheme &t = trx_theme();
    int n = 0;
    if (lv_obj_get_width(o) >= 300 && lv_obj_get_height(o) >= 100 && lv_obj_get_style_border_width(o, LV_PART_MAIN) == 1 &&
        lv_color_eq(lv_obj_get_style_bg_color(o, LV_PART_MAIN), lv_color_hex(t.bg)) && lv_obj_get_style_bg_opa(o, LV_PART_MAIN) > 0 && lv_obj_get_child_count(o) == 0) {
        n++;
    }
    for (uint32_t i = 0; i < lv_obj_get_child_count(o); i++) {
        n += big_empty_boxes(lv_obj_get_child(o, (int32_t)i));
    }
    return n;
}

static void area_case(const char *name, uint32_t px, uint32_t limit, Rig *c = 0)
{
    g_area_n++;
    printf("AREA %-34s %7u px  <= %7u  (~%.0f ms, %u areas)%s\n", name, px, limit, px * 2.2 / 1000.0, (unsigned)g_last_areas, px <= limit ? "" : "  FAIL");
    CHECK(px <= limit);
    if (c) same_as_scratch(name, *c);
}
// One key as run.cc handles it for the menu: the key, one render; the area LVGL holds before the draw is the cost.
static uint32_t g_key_frames, g_key_partials;         // frames built and frame parts redrawn by the last key_px()
static uint32_t key_px(Rig &c, int k)
{
    uint32_t f0 = trx_shell_frames(), p0 = trx_shell_partials();
    c.m->key(k);
    ui_menu_render(*c.m);
    g_key_frames = trx_shell_frames() - f0;
    g_key_partials = trx_shell_partials() - p0;
    uint32_t px = inv_pixels();
    g_last_areas = inv_areas_n();
    lv_timer_handler();
    return px;
}

// The row of the browser that is the folder `name` (a folder row may carry a slash or brackets), -1 when there is none.
static int find_dir_row(Rig &c, const char *name)
{
    size_t n = strlen(name);
    for (int i = 0; i < c.m->rows(); i++) {
        char l[120], r[120]; bool a;
        c.m->row(i, l, sizeof(l), r, sizeof(r), &a);
        const char *q = l[0] == '[' || l[0] == '>' ? l + 1 : l;
        if (!strncmp(q, name, n) && (q[n] == 0 || q[n] == '/' || q[n] == ']')) return i;
    }
    return -1;
}
static void select_row(Rig &c, int row)
{
    for (int guard = 0; guard < 200 && c.m->selected() != row; guard++) c.m->key(c.m->selected() > row ? KEY_UP : KEY_DOWN);
    ui_menu_render(*c.m); lv_timer_handler();
}

// The row of the browser that is the file `name`, -1 when there is none.
static int find_file_row(Rig &c, const char *name)
{
    for (int i = 0; i < c.m->rows(); i++) {
        char l[120], r[120]; bool a;
        c.m->row(i, l, sizeof(l), r, sizeof(r), &a);
        if (!strcmp(l, name)) return i;
    }
    return -1;
}

static RecordMenu *g_cut;                                           // the record core of main()


// T259 D12: the Picture value of a resolution on a screen that names every mode (the list is the two defaults, then the six resolutions in the order of VID_HDMI_*)
static int pic_value50(int hdmi) { return PIC_DEFAULT_ROWS + hdmi; }

#ifndef RENDER_OWN_APP
// The rows themselves, on the made-up core (T239 D17: the checks of a core's Settings case that need no core of their own; the case is that core's build's): the value on the middle of its
// label's line, the reset ring of a reset-time item (the core's tab of F5, as the board's chain builds it) and the ring as a child of the row
static void row_rules(void)
{
    static CoreDesc td;
    PictureEnv env = { EDID_ROW_MASK, 0, true, VID_SYS_PAL50 };
    td = *board_desc(&testcore::desc, &env);
    Rig r(&td, "/usb0/cores/test.cfg");
    r.c.started = true;
    r.c.program_loaded = true;
    ui_open(&td);
    r.m->open();
    r.m->key(KEY_F5);
    r.m->key('1');
    ui_menu_render(*r.m);
    lv_timer_handler();
    // the value sits on the middle of the label's line (T209: every row is one line)
    for (int two = 0; two < 1; two++) {
        TrxRow row;
        memset(&row, 0, sizeof(row));
        row.label = "Memory"; row.value = "2M";
        lv_obj_t *o = trx_row_at(lv_screen_active(), 0, 0, 700, row, 0);
        lv_obj_update_layout(o);
        lv_obj_t *lab = lv_obj_get_child(o, 4), *val = lv_obj_get_child(o, lv_obj_get_child_count(o) - 1);
        int dl = lv_obj_get_y(lab) + lv_obj_get_height(lab) / 2, dv = lv_obj_get_y(val) + lv_obj_get_height(val) / 2;
        printf("row two=%d: label middle %d, value middle %d\n", two, dl, dv);
        CHECK(dl - dv >= -1 && dl - dv <= 1);
        lv_obj_delete(o);
    }
    lv_timer_handler();                                          // the redraw of what the row left is not the next case's
    // T187 D9: a reset-time item is one line with the ring beside its label (no second line "at the next reset", no word in the label); the list explains the ring once
    char l[120], rt[120], sb[120];
    bool a;
    int found = 0;
    for (int i = 0; i < r.m->rows(); i++) {
        sb[0] = 0;
        r.m->row(i, l, sizeof(l), rt, sizeof(rt), &a, sb, sizeof(sb));
        CHECK(!strstr(sb, "next reset"));
        if (r.m->row_reset(i)) {
            found++;
            CHECK(!strstr(l, "reset") && !strstr(l, "reload") && sb[0] == 0);
        }
    }
    CHECK(found > 0);
    CHECK(strstr(r.m->foot_line(), "next reset") != 0);
    {   // the ring is one more child of the row: a row that has it is changed in place only to a row that has it, and its position follows the label's width
        TrxRow row;
        memset(&row, 0, sizeof(row));
        row.label = "Memory"; row.value = "2M"; row.mark = true;
        lv_obj_t *o = trx_row_at(lv_screen_active(), 0, 0, 700, row, 0);
        lv_obj_update_layout(o);
        CHECK(lv_obj_get_child_count(o) == 4 + 1 + 1 + 1);
        row.label = "Memory and a longer name";
        CHECK(trx_row_retext(o, row, 700));
        lv_obj_update_layout(o);
        lv_obj_t *lab = lv_obj_get_child(o, 4), *mk = lv_obj_get_child(o, 5);
        CHECK(lv_obj_get_x(mk) >= lv_obj_get_x(lab) + trx_text_w(row.label, trx_theme().body));
        row.mark = false;
        CHECK(!trx_row_retext(o, row, 700));                      // the structure differs: the caller builds the row again
        lv_obj_delete(o);
        lv_timer_handler();
    }
}
#endif

#ifdef RENDER_RTC_CORE
// T239 D17: a core with a real-time clock row names it in its own build (render.h RENDER_PART 2, RENDER_RTC_CORE); the made-up core has none, so the shared bench has no row
static const struct { const CoreDesc *src; const char *name, *cfg; } rtc_rows[] = {
    RENDER_RTC_CORE,
};
static const int n_rtc_rows = (int)(sizeof(rtc_rows) / sizeof(rtc_rows[0]));

// T191: the Settings page of a core with the row "Real-time clock (at next reset)" selected, 1080p; the picture goes to the output directory.
static void rtc_menu(const char *out)
{
    static CoreDesc d[2];
    for (int k = 0; k < n_rtc_rows; k++) {
        const CoreDesc *src = rtc_rows[k].src;
        const char *name = rtc_rows[k].name;
        PictureEnv env = { EDID_ROW_MASK, 0, true, VID_SYS_PAL50 };
        d[k] = *board_desc(src, &env);
        char cfg[64]; snprintf(cfg, sizeof(cfg), "/usb0/cores/%s.cfg", rtc_rows[k].cfg);
        Rig r(&d[k], cfg);
        r.c.started = true;
        r.c.program_loaded = true;
        ui_open(&d[k]);
        picture_start(&r.c, VID_SYS_PAL50, VID_HDMI_1080P);
        r.vid->init();
        r.m->open();
        r.m->key(KEY_F5);
        r.m->key('1');
        ui_menu_render(*r.m);
        lv_timer_handler();
        int row = -1;
        for (int i = 0; i < r.m->rows(); i++) {
            char l[120], rr[120], sb[160]; bool a;
            r.m->row(i, l, sizeof(l), rr, sizeof(rr), &a, sb, sizeof(sb));
            if (!strncmp(l, "Real-time clock", 15)) { row = i; break; }
        }
        CHECK(row >= 0);
        if (row >= 0) select_row(r, row);
        ui_menu_render(*r.m);
        lv_timer_handler();
        lv_obj_invalidate(lv_screen_active());                 // the whole page into the picture, not only what the last call changed
        lv_timer_handler();
        PxRec::Pl g = r.px.place.empty() ? PxRec::Pl{ 0, 0, 960, 540 } : r.px.place.back();
        CHECK(view_bounds(name, 960, 540) == 0);
        char p[512]; snprintf(p, sizeof(p), "%s/%s-settings-rtc.png", out, name);
        png_out(p, 1920, 1080, g.x, g.y, g.w, g.h);
    }
}

// T234: the Frame follow row of the same core on the F5 Video page (tab 2) next to Picture, Scale and Smoothing, selected, at the default Off
static void follow_menu(const char *out)
{
    static CoreDesc d[2];
    for (int k = 0; k < n_rtc_rows; k++) {
        const CoreDesc *src = rtc_rows[k].src;
        const char *name = rtc_rows[k].name;
        PictureEnv env = { EDID_ROW_MASK, 0, true, VID_SYS_PAL50, false, false, true };
        d[k] = *board_desc(src, &env);
        char cfg[64]; snprintf(cfg, sizeof(cfg), "/usb0/cores/%s.cfg", rtc_rows[k].cfg);
        Rig r(&d[k], cfg);
        r.c.started = true;
        r.c.program_loaded = true;
        ui_open(&d[k]);
        picture_start(&r.c, VID_SYS_PAL50, VID_HDMI_1080P);
        r.vid->init();
        r.m->open();
        r.m->key(KEY_F5);
        r.m->key('2');
        ui_menu_render(*r.m);
        lv_timer_handler();
        int row = -1, nvideo = 0;
        for (int i = 0; i < r.m->rows(); i++) {
            char l[120], rr[120], sb[160]; bool a;
            r.m->row(i, l, sizeof(l), rr, sizeof(rr), &a, sb, sizeof(sb));
            if (!strcmp(l, "Picture") || !strcmp(l, "Scale") || !strcmp(l, "Smoothing")) nvideo++;
            if (!strcmp(l, "Frame follow")) { row = i; CHECK(!strncmp(rr, "Off", 3)); }
        }
        CHECK(row >= 0);
        CHECK(nvideo == 3);                                                 // D5: the row stands with the other picture rows
        if (row >= 0) select_row(r, row);
        ui_menu_render(*r.m);
        lv_timer_handler();
        lv_obj_invalidate(lv_screen_active());
        lv_timer_handler();
        PxRec::Pl g = r.px.place.empty() ? PxRec::Pl{ 0, 0, 960, 540 } : r.px.place.back();
        CHECK(view_bounds(name, 960, 540) == 0);
        char p[512]; snprintf(p, sizeof(p), "%s/%s-settings-frame-follow.png", out, name);
        png_out(p, 1920, 1080, g.x, g.y, g.w, g.h);
    }
}
#endif

// T164 D10a: the menu in every mode the host offers. Each mode gets the canvas trx_canvas_for names (960 x 540 at a whole factor; the mode's own size
// below 960 wide: 576p PAL 720 x 540 (T259 D17), 480p NTSC 640 x 480, 800 x 600) and the compact layout; every page of the menu (areas F1-F8, tabs 1-5) is rendered
// and every visible object must lie inside the canvas and not be cut by its parent. The pictures go to the output directory, named by `name`. The Library holds two files of
// the core's type `ext`, one with a name too long for a narrow column. T239 D17: the shared bench runs it on the made-up core, a core's own build may run it on its core (render.h).
static void modes_menu(const char *out, const CoreDesc *src, const char *name, const char *ext)
{
    char p[512], cfg[128], f1[160], f2[200];
    static CoreDesc md_desc;
    PictureEnv env = { EDID_ROW_MASK, 0, true, VID_SYS_PAL50 };
    md_desc = *board_desc(src, &env);
    snprintf(cfg, sizeof(cfg), "/usb0/cores/%s.cfg", src->folder);
    snprintf(f1, sizeof(f1), "/usb0/games/arkanoid%s", ext);
    snprintf(f2, sizeof(f2), "/usb0/games/a very long name of a disk image that does not fit a narrow column of the library%s", ext);
    struct { const char *name; int sys, hdmi, fw, fh; } modes[] = {
        { "1080p", VID_SYS_PAL50, VID_HDMI_1080P, 1920, 1080 },
        { "720p", VID_SYS_PAL50, VID_HDMI_720P, 1280, 720 },
        { "800x600", VID_SYS_PAL50, VID_HDMI_800x600, 800, 600 },
        { "576p", VID_SYS_PAL50, VID_HDMI_480_576, 720, 576 },
        { "480p", VID_SYS_NTSC60, VID_HDMI_480_576, 640, 480 },
    };
    static const struct { int key; const char *name; } pics[] = { { KEY_F1, "home" }, { KEY_F3, "library" }, { KEY_F5, "settings" }, { KEY_F7, "actions" } };
    for (auto &md : modes) {
        Rig r(&md_desc, cfg);
        r.fs.put_text(f1, "x");
        r.fs.put_text(f2, "x");
        r.c.started = true;
        r.c.program_loaded = true;
        ui_open(&md_desc);
        picture_start(&r.c, md.sys, md.hdmi);
        r.vid->init();
        TrxCanvas want = trx_canvas_for(md.fw, md.fh);
        CHECK(trx_canvas_w() == want.w && trx_canvas_h() == want.h);
        r.m->open();
        int bad = 0, pages = 0;
        for (int area = 0; area < 8; area++) {
            int fk = KEY_F1 + area;
            for (int tab = 0; tab < 5; tab++) {
                r.m->key(fk);
                r.m->key('1' + tab);
                ui_menu_render(*r.m);
                lv_timer_handler();
                char what[64];
                snprintf(what, sizeof(what), "%s %s F%d tab %d", name, md.name, area + 1, tab + 1);
                bad += view_bounds(what, want.w, want.h) != 0;
                pages++;
                if (tab == 0 || (area == 4 && tab == 1)) {
                    for (auto &pc : pics) {
                        if (pc.key == fk && (tab == 0 || pc.key == KEY_F5)) {
                            PxRec::Pl g = r.px.place.back();
                            snprintf(p, sizeof(p), "%s/modes-%s-%s-%s%s.png", out, name, md.name, pc.name, tab ? "2" : "");
                            png_out(p, md.fw, md.fh, g.x, g.y, g.w, g.h);
                        }
                    }
                }
            }
        }
        // T164 Q7 (2026-11-04): the picture question: the key is the last line of the box, one blank line below the countdown
        ui_picture_question(8, "1280 x 720, 50.0 Hz", "1920 x 1080, 50.0 Hz");
        lv_timer_handler();
        {
            const char *mt = ui_message_text();
            const char *want_end = "RETURN keeps it      LEFT or <- goes back now";     // T187 D5: names the mode that came up and the one that comes back; the keys are the last line
            size_t ml = strlen(mt), wl = strlen(want_end);
            CHECK(ml > wl && !strcmp(mt + ml - wl, want_end) && strstr(mt, "1280 x 720, 50.0 Hz") && strstr(mt, "In 8 s 1920 x 1080, 50.0 Hz comes back."));
            char what[64];
            snprintf(what, sizeof(what), "%s %s picture question", name, md.name);
            int b = view_bounds(what, want.w, want.h) != 0;
            bad += b;
            pages++;
            snprintf(p, sizeof(p), "%s/modes-%s-%s-picture-question.png", out, name, md.name);
            PxRec::Pl g = r.px.place.back();
            png_out(p, md.fw, md.fh, g.x, g.y, g.w, g.h);
        }
        ui_message_clear();
        lv_timer_handler();
        // the Library inside a folder: the file rows, their sizes and the side panel (the longest name of the bench does not fit a narrow column)
        r.m->key(KEY_F3);
        r.m->key('1');
        r.m->key(KEY_RETURN);
        r.m->key(KEY_RETURN);
        ui_menu_render(*r.m);
        lv_timer_handler();
        {
            char what[64];
            snprintf(what, sizeof(what), "%s %s library in a folder", name, md.name);
            int b = view_bounds(what, want.w, want.h) != 0;
            bad += b;
            pages++;
            PxRec::Pl g = r.px.place.back();
            snprintf(p, sizeof(p), "%s/modes-%s-%s-library-files.png", out, name, md.name);
            png_out(p, md.fw, md.fh, g.x, g.y, g.w, g.h);
        }
        printf("MODES %s %-8s canvas %dx%d: %d pages, %d with an object outside or cut\n", name, md.name, want.w, want.h, pages, bad);
        CHECK(bad == 0);
    }
    ui_set_canvas(960, 540);
}






// ---- T187 S1: the list rules (review T1, T2, T6, T7) ----------------------------------------------------------------------------------
// For every core of the board's table, with the board's whole menu chain (menu_build), at the 480p, 720p and 1080p canvases, on every page that is a
// flat list: walk the selection down and up through every index (keys, as a person does), and after each step read back what LVGL drew. The selected
// row lies whole inside the rows' room, the rows drawn fit into it, the position label stays off the first row and says what is hidden, no row has a
// second line "at the next reset", and the legend line is there exactly when a row is marked. Files get a path, so some rows are two lines tall.
// (the window counted in one-line rows again was the board's defect: every selection index of every list is checked)
static int s1fails, s1states, s1lists, s1cores, s1two, s1marked, s1legends;
#define S1CHECK(c, ...) do { int f0_ = fails; CHECK(c); if (fails > f0_) { s1fails += fails - f0_; printf("  S1 context: " __VA_ARGS__); printf("\n"); } } while (0)

static void s1_state(const char *core, const char *cv, int area, int tab, Rig &r, int cw, int ch, const char *shot_out, const char *shot_tag)
{
    UiListProbe p;
    ui_menu_render(*r.m);
    lv_timer_handler();
    if (!ui_list_probe(&p)) { return; }
    int n = r.m->rows(), sel = r.m->selected();
    s1states++;
    S1CHECK(!p.sel_heading, "%s %s area %d tab %d: selected row %d of %d is a heading", core, cv, area + 1, tab, sel, n);
    S1CHECK(!p.last_heading, "%s %s area %d tab %d: sel %d of %d: a heading is the last line of the window (first %d, %d drawn)", core, cv, area + 1, tab, sel, n, p.first, p.nrows);
    S1CHECK(p.val_off_max <= 2, "%s %s area %d tab %d: sel %d: a value is drawn %d px off the middle of its label (P4b, %d values)", core, cv, area + 1, tab, sel, p.val_off_max, p.nvals);
    // T205 P3 (S4): every drawn row stands where the rows above it end (one pixel gap), and its label and its value are the texts of ITS row of the model, drawn inside its
    // own band - a value in the line of another row, or half a row off, fails here, at 480p, 720p and 1080p, in every core's lists, in every selection state
    for (int i = 0; i < p.nrows && i < UiListProbe::UI_PROBE_ROWS; i++) {
        char l[120], v[120], sb[120];
        bool act;
        r.m->row(p.first + i, l, sizeof(l), v, sizeof(v), &act, sb, sizeof(sb));
        S1CHECK(i == 0 || p.row_y[i] == p.row_y[i - 1] + p.row_h[i - 1] + 1, "%s %s area %d tab %d: sel %d: row %d stands at y %d, the row above ends at %d (P3)", core, cv, area + 1, tab, sel, i, p.row_y[i], i ? p.row_y[i - 1] + p.row_h[i - 1] : 0);
        S1CHECK(!strcasecmp(p.lab[i], l), "%s %s area %d tab %d: sel %d: row %d draws the name \"%s\", the model has \"%s\" (P3)", core, cv, area + 1, tab, sel, i, p.lab[i], l);
        if (!r.m->heading(p.first + i)) {
            S1CHECK(p.row_has_val[i] == (v[0] != 0), "%s %s area %d tab %d: sel %d: row \"%s\" %s a value, the model %s (P3)", core, cv, area + 1, tab, sel, l, p.row_has_val[i] ? "draws" : "has no", v[0] ? "has one" : "has none");
            if (p.row_has_val[i]) {
                S1CHECK(!strcmp(p.val[i], v), "%s %s area %d tab %d: sel %d: row \"%s\" draws the value \"%s\", the model has \"%s\" (P3)", core, cv, area + 1, tab, sel, l, p.val[i], v);
                S1CHECK(p.val_cy[i] >= 0 && p.val_cy[i] < p.row_h[i] && p.lab_cy[i] >= 0 && p.lab_cy[i] < p.row_h[i], "%s %s area %d tab %d: sel %d: row \"%s\": the value's middle %d or the name's %d lies outside the row's %d px (P3)", core, cv, area + 1, tab, sel, l, p.val_cy[i], p.lab_cy[i], p.row_h[i]);
            }
        }
    }
    S1CHECK(p.sel_seen, "%s %s area %d tab %d: selected row %d of %d is not among the %d drawn rows (first %d)", core, cv, area + 1, tab, sel, n, p.nrows, p.first);
    S1CHECK(p.sel_y1 >= p.rows_top && p.sel_y2 <= p.rows_bottom, "%s %s area %d tab %d: selected row %d of %d at y %d-%d, the rows' room is %d-%d (drawn %d rows)",
            core, cv, area + 1, tab, sel, n, p.sel_y1, p.sel_y2, p.rows_top, p.rows_bottom, p.nrows);
    S1CHECK(p.drawn_h <= p.rows_bottom - p.rows_top, "%s %s area %d tab %d: sel %d: drawn rows %d px, room %d px", core, cv, area + 1, tab, sel, p.drawn_h, p.rows_bottom - p.rows_top);
    if (p.nrows < n) {
        S1CHECK(p.pos[0] != 0, "%s %s area %d tab %d: %d rows hidden and no position label", core, cv, area + 1, tab, n - p.nrows);
        int pa = 0, pb = 0, pc = 0;                                             // the counter counts settings and information lines: rows hidden that are only headings leave "1-13 of 13"
        bool whole = sscanf(p.pos, "%d-%d of %d", &pa, &pb, &pc) == 3 && pa == 1 && pb == pc;
        S1CHECK(whole || strstr(p.pos, "above") || strstr(p.pos, "below"), "%s %s area %d tab %d: position label \"%s\" does not say what is hidden", core, cv, area + 1, tab, p.pos);
        S1CHECK(p.pos_y2 <= p.rows_top, "%s %s area %d tab %d: position label ends at y %d, the first row starts at %d", core, cv, area + 1, tab, p.pos_y2, p.rows_top);
    }
    // D9: no row has the second line "at the next reset"; the legend is there exactly when a row is marked
    bool any_marked = false;
    for (int i = 0; i < n; i++) {
        char l[120], v[120], sb[120]; bool a;
        r.m->row(i, l, sizeof(l), v, sizeof(v), &a, sb, sizeof(sb));
        S1CHECK(!strstr(sb, "next reset"), "%s area %d tab %d row %d \"%s\" has the second line \"%s\"", core, area + 1, tab, i, l, sb);
        if (sb[0]) { s1two++; }
        if (r.m->row_reset(i)) { any_marked = true; s1marked++; }
    }
    if (any_marked) {
        s1legends++;
        S1CHECK(r.m->status()[0] != 0 || !strcmp(r.m->foot_line(), MenuCtl::reset_legend()) || (r.m->sel_detail()[0] && !strcmp(r.m->foot_line(), r.m->sel_detail())), "%s: the foot of a marked row is neither the ring legend nor the selected row's note", core);   // T216 D10: one line, the row's note or else the legend
    }
    if (shot_out && shot_tag) {
        char fn[512], nm[64];
        snprintf(nm, sizeof(nm), "%s", core);
        for (char *q = nm; *q; q++) { if (!isalnum((unsigned char)*q)) { *q = '_'; } }
        snprintf(fn, sizeof(fn), "%s/s1-%s-area%d-tab%d-%s.png", shot_out, nm, area + 1, tab, shot_tag);
        png(fn, 2);
    }
    (void)cw; (void)ch;
}

static void list_rules(const char *out)
{
    static const struct { const char *name; int fw, fh; } cvs[] = { { "480p", 640, 480 }, { "720p", 1280, 720 }, { "1080p", 1920, 1080 } };
    for (const CoreDesc *const *pc = every_core(); *pc; pc++) {
        const CoreDesc *src = *pc;
        PictureEnv env = { EDID_ROW_MASK, 0, true, VID_SYS_PAL50 };
        CoreDesc *d = board_desc(src, &env);
        char cfg[128];
        snprintf(cfg, sizeof(cfg), "/usb0/cores/s1_%s.cfg", src->cor_name);
        Rig r(d, cfg);
        for (int i = 0; i < d->nsettings; i++) {
            if (d->settings[i].kind == 3) { r.st->set_text(i, "/usb0/roms/some/folder/with/a/file.rom"); }
        }
        r.c.started = true;
        r.c.program_loaded = true;
        ui_open(d);
        s1cores++;
        for (const auto &cv : cvs) {
            TrxCanvas want = trx_canvas_for(cv.fw, cv.fh);
            ui_set_canvas(want.w, want.h);
            bool shots = !strcmp(cv.name, "1080p");
            bool seen[8][10] = {};
            for (int ak = 0; ak < 8; ak++) {
                for (int tk = 0; tk <= 9; tk++) {
                    r.m->open();
                    ui_menu_forget_rows();
                    r.m->key(KEY_F1 + ak);
                    if (tk) { r.m->key('0' + tk); }
                    int area = r.m->area(), tab = r.m->tab();
                    if (area < 0 || area > 7 || tab < 0 || tab > 9 || seen[area][tab]) { continue; }
                    seen[area][tab] = true;
                    ui_menu_render(*r.m);
                    lv_timer_handler();
                    UiListProbe p0;
                    if (!ui_list_probe(&p0)) { continue; }
                    int n = r.m->rows();
                    if (n < 2) { continue; }
                    s1lists++;
                    std::vector<char> visited(n, 0);
                    s1_state(src->cor_name, cv.name, area, tab, r, want.w, want.h, shots && n >= 10 ? out : 0, "top");
                    visited[r.m->selected()] = 1;
                    for (int g = 0; g < n + 4; g++) {                                  // down through the list ...
                        int before = r.m->selected();
                        r.m->key(KEY_DOWN);
                        bool mid = shots && n >= 10 && r.m->selected() == n / 2 && before != n / 2;
                        bool end = shots && n >= 10 && r.m->selected() == n - 1 && before != n - 1;
                        s1_state(src->cor_name, cv.name, area, tab, r, want.w, want.h, mid ? out : end ? out : 0, mid ? "mid" : "end");
                        visited[r.m->selected()] = 1;
                    }
                    for (int g = 0; g < n + 4; g++) {                                  // ... and up again
                        r.m->key(KEY_UP);
                        s1_state(src->cor_name, cv.name, area, tab, r, want.w, want.h, 0, 0);
                        visited[r.m->selected()] = 1;
                    }
                    int v = 0, nh = 0;
                    for (int i = 0; i < n; i++) { v += visited[i]; if (r.m->heading(i)) { nh++; } }
                    S1CHECK(v == n - nh, "%s %s area %d tab %d: the walk reached %d of %d rows (%d headings)", src->cor_name, cv.name, area + 1, tab, v, n - nh, nh);
                }
            }
        }
    }
    ui_set_canvas(960, 540);
    printf("S1 list rules: %d cores, %d lists, %d selection states, %d rows with a second line, %d marked rows, %d legends, %d failed\n",
           s1cores, s1lists, s1states, s1two, s1marked, s1legends, s1fails);
    CHECK(s1cores == n_every(false) && s1lists >= FLOOR.s1lists && s1states >= FLOOR.s1states);   // every core of this build (every_core)
    CHECK(s1two >= FLOOR.s1two);                                            // the control needs two-line rows to see: the files' paths
    CHECK(s1legends >= FLOOR.s1legends && s1marked >= FLOOR.s1marked);
}

// ---- T307 D6: Home's own rows have the window of every list --------------------------------------------------------------------------------------------
// Per core of this build that has a Home tab, at 480p, 720p and 1080p, with the board's whole chain: DOWN to the last row and UP back. After every key the selected row is one of
// the rows drawn, whole inside their room in the session panel and inside every box that holds it, the rows drawn fit the room and are the model's rows of the window; a window
// shorter than the rows says what it hides, right of the title as a list says it; the foot names no paging (the bare + and - are the volume on Home, T296).
// In those modes every core's Home holds all its rows today (measured 2026-12-13: the A1200's 11 fill 480p exactly), so the walk runs once more on a fixture canvas of 640 x 400,
// 80 lines shorter than 480p: there a Home of more than six rows is longer than its panel and the window has to move (the A1200's render.h checks that it did).
static int hw_cores, hw_states, hw_cut, hw_fails;
#define HWCHECK(c, ...) do { int f0_ = fails; CHECK(c); if (fails > f0_) { hw_fails += fails - f0_; printf("  T307 Home context: " __VA_ARGS__); printf("\n"); } } while (0)

static UiListProbe home_state(const char *core, const char *cv, Rig &r)
{
    ui_menu_render(*r.m);
    lv_timer_handler();
    UiListProbe p;
    const bool drawn = ui_home_probe(&p);
    const int n = r.m->rows(), sel = r.m->selected();
    HWCHECK(drawn && r.m->is_home(), "%s %s sel %d: Home's rows are not drawn", core, cv, sel);
    if (!drawn) {
        return p;
    }
    hw_states++;
    HWCHECK(p.sel == sel && p.sel_seen, "%s %s: selected row %d of %d is not among the %d rows drawn (first %d)", core, cv, sel, n, p.nrows, p.first);
    HWCHECK(p.sel_y1 >= p.rows_top && p.sel_y2 <= p.rows_bottom, "%s %s: selected row %d at y %d-%d, the rows' room is %d-%d", core, cv, sel, p.sel_y1, p.sel_y2, p.rows_top, p.rows_bottom);
    HWCHECK(p.sel_boxed, "%s %s: selected row %d (y %d-%d) lies outside a box that holds it", core, cv, sel, p.sel_y1, p.sel_y2);
    HWCHECK(p.drawn_h <= p.rows_bottom - p.rows_top, "%s %s sel %d: the rows drawn take %d px, the room is %d px", core, cv, sel, p.drawn_h, p.rows_bottom - p.rows_top);
    for (int i = 0; i < p.nrows && i < UiListProbe::UI_PROBE_ROWS; i++) {
        char l[120], v[120];
        bool a;
        r.m->row(p.first + i, l, sizeof(l), v, sizeof(v), &a);
        HWCHECK(!strcasecmp(p.lab[i], l), "%s %s sel %d: row %d of the window draws \"%s\", the model's row %d is \"%s\"", core, cv, sel, i, p.lab[i], p.first + i, l);
    }
    if (p.nrows < n) {
        HWCHECK(strstr(p.pos, "above") || strstr(p.pos, "below"), "%s %s sel %d: %d of %d rows drawn and the position says \"%s\"", core, cv, sel, p.nrows, n, p.pos);
        HWCHECK(p.pos_y2 <= p.rows_top, "%s %s: the position label ends at y %d, the rows start at %d", core, cv, p.pos_y2, p.rows_top);
    } else {
        HWCHECK(!p.pos[0], "%s %s: every row drawn and a position label \"%s\"", core, cv, p.pos);
    }
    HWCHECK(!r.m->paged(), "%s %s: the foot names paging on Home (the bare + and - are the volume there)", core, cv);
    return p;
}

// T307 review (coordinator, 2026-12-13): PAGE DOWN on Home moves Home's window to the first row the page asked for (MenuCtl::page_first), and the request is spent on
// Home: a list on another tab comes back with the window it had (T187 rule 5). That list is set up so a request that leaked into it would show: its window starts at row 0
// and is shorter than its rows, its selection lies more than TRX_SCROLL_MARGIN rows down, so a window started from the page's row (> 0) would start lower.
static int hw_paged, hw_kept;
static void home_page_rules(const char *core, const char *cv, Rig &r, int harea, int htab)
{
    static const int AK[8] = { KEY_F1, KEY_F2, KEY_F3, KEY_F4, KEY_F5, KEY_F6, KEY_F7, KEY_F8 };
    auto to = [&](int key, int area, int tab) {                         // the area's key, then the number keys until the tab is the one asked for
        r.m->key(key);
        for (int k = 1; k <= 9 && (r.m->area() != area || r.m->tab() != tab); k++) { r.m->key('0' + k); }
        return r.m->area() == area && r.m->tab() == tab;
    };
    int lkey = -1, larea = -1, ltab = -1, lsel = -1;
    bool seen[8][10] = {};
    for (int ak = 0; ak < 8 && lkey < 0; ak++) {
        for (int tk = 0; tk <= 9 && lkey < 0; tk++) {
            r.m->key(AK[ak]);
            if (tk) { r.m->key('0' + tk); }
            const int area = r.m->area(), tab = r.m->tab(), n = r.m->rows();
            if (area < 0 || area > 7 || tab < 0 || tab > 9 || seen[area][tab] || r.m->is_home() || r.m->list_view() || r.m->browsing() || n < 2) { continue; }
            seen[area][tab] = true;
            for (int g = 0; g < n + 2; g++) { r.m->key(KEY_UP); }
            ui_menu_render(*r.m);
            lv_timer_handler();
            UiListProbe lp;
            if (!ui_list_probe(&lp) || lp.first != 0 || lp.nrows >= n) { continue; }
            for (int g = 0; g < n && lp.first == 0 && lp.sel - TRX_SCROLL_MARGIN <= 0; g++) {
                r.m->key(KEY_DOWN);
                ui_menu_render(*r.m);
                lv_timer_handler();
                if (!ui_list_probe(&lp)) { break; }
            }
            if (lp.nrows > 0 && lp.first == 0 && lp.sel - TRX_SCROLL_MARGIN > 0) { lkey = AK[ak]; larea = area; ltab = tab; lsel = lp.sel; }
        }
    }
    HWCHECK(to(KEY_F1, harea, htab), "%s %s: F1 and the number keys do not come back to Home (area %d tab %d)", core, cv, harea + 1, htab);
    UiListProbe p0 = home_state(core, cv, r);
    const uint32_t rev0 = r.m->page_rev();
    r.m->key(KEY_PAGEDOWN);
    UiListProbe p = home_state(core, cv, r);
    const int asked = r.m->page_first();
    hw_paged++;
    HWCHECK(r.m->page_rev() != rev0 && p.first == asked && (p.first > p0.first || p0.first + p0.nrows >= r.m->rows()),
            "%s %s: PAGE DOWN on Home: the window starts at row %d, the page asked for row %d (rev %u -> %u), it started at row %d", core, cv, p.first, asked, (unsigned)rev0,
            (unsigned)r.m->page_rev(), p0.first);
    if (lkey < 0) {
        printf("T307 HOME PAGE %s %s: PAGE DOWN moved Home's window from row %d to row %d (asked %d); no list of this core is longer than its window to check the request against\n",
               core, cv, p0.first, p.first, asked);
        return;
    }
    HWCHECK(to(lkey, larea, ltab), "%s %s: the area's key and the number keys do not come back to area %d tab %d", core, cv, larea + 1, ltab);
    ui_menu_render(*r.m);
    lv_timer_handler();
    UiListProbe lp;
    const bool drawn = ui_list_probe(&lp);
    hw_kept++;
    HWCHECK(drawn && lp.first == 0 && lp.sel == lsel, "%s %s: back on area %d tab %d the list's window starts at row %d with row %d selected; it had row 0 and row %d (Home's page asked for row %d)",
            core, cv, larea + 1, ltab, lp.first, lp.sel, lsel, asked);
    printf("T307 HOME PAGE %s %s: PAGE DOWN moved Home's window from row %d to row %d (asked %d); back on area %d tab %d the list's window starts at row %d with row %d selected, as it "
           "had (a leaked request would start it at row %d)\n", core, cv, p0.first, p.first, asked, larea + 1, ltab, lp.first, lp.sel,
           lsel - TRX_SCROLL_MARGIN < asked ? lsel - TRX_SCROLL_MARGIN : asked);
}

static void home_rules(const char *out)
{
    static const struct { const char *name; int fw, fh; } cvs[] = { { "480p", 640, 480 }, { "720p", 1280, 720 }, { "1080p", 1920, 1080 }, { "400-fixture", 640, 400 } };
    for (const CoreDesc *const *pc = every_core(); *pc; pc++) {
        const CoreDesc *src = *pc;
        PictureEnv env = { EDID_ROW_MASK, 0, true, VID_SYS_PAL50 };
        CoreDesc *d = board_desc(src, &env);
        char cfg[128];
        snprintf(cfg, sizeof(cfg), "/usb0/cores/hw_%s.cfg", src->cor_name);
        Rig r(d, cfg);
        r.c.started = true;
        r.c.program_loaded = true;
        ui_open(d);
        bool has_home = false;
        for (const auto &cv : cvs) {
            TrxCanvas want = trx_canvas_for(cv.fw, cv.fh);
            ui_set_canvas(want.w, want.h);
            bool home = false;
            for (int tk = 0; tk <= 9 && !home; tk++) {
                r.m->open();
                ui_menu_forget_rows();
                r.m->key(KEY_F1);
                if (tk) { r.m->key('0' + tk); }
                home = r.m->is_home();
            }
            if (!home) {
                continue;
            }
            has_home = true;
            const int harea = r.m->area(), htab = r.m->tab();
            const int n = r.m->rows();
            std::vector<char> visited(n > 0 ? n : 1, 0);
            UiListProbe p = home_state(src->cor_name, cv.name, r);
            const uint32_t ip0 = ui_inplace_moves(), ch0 = ui_cheap_moves();
            if (n > 0) { visited[r.m->selected()] = 1; }
            for (int g = 0; g < n + 4; g++) {                                      // DOWN to the last row ...
                r.m->key(KEY_DOWN);
                p = home_state(src->cor_name, cv.name, r);
                if (n > 0) { visited[r.m->selected()] = 1; }
            }
            hw_cut += p.nrows < n;
            printf("T307 HOME %s %s: %d rows, the window draws %d (first %d), room %d px, last selected %d, position \"%s\"; %u keys restyled, %u written in place\n", src->cor_name,
                   cv.name, n, p.nrows, p.first, p.rows_bottom - p.rows_top, r.m->selected(), p.pos, (unsigned)(ui_cheap_moves() - ch0), (unsigned)(ui_inplace_moves() - ip0));
            if (p.nrows < n) {                                                     // the window moved: the kept rows were written again, the panel was not built per key
                HWCHECK(ui_inplace_moves() > ip0, "%s %s: the window moved and no key was served in place", src->cor_name, cv.name);
            }
            {
                char fn[512], nm[64];
                snprintf(nm, sizeof(nm), "%s", src->cor_name);
                for (char *q = nm; *q; q++) { if (!isalnum((unsigned char)*q)) { *q = '_'; } }
                snprintf(fn, sizeof(fn), "%s/t307-home-%s-%s-end.png", out, nm, cv.name);
                lv_obj_invalidate(lv_screen_active());                             // the whole page into the picture, not only what the last key changed
                lv_timer_handler();
                if (want.w == 960) { png(fn, 2); } else { png_out(fn, want.w, want.h, 0, 0, want.w, want.h); }
            }
            for (int g = 0; g < n + 4; g++) {                                      // ... and UP back
                r.m->key(KEY_UP);
                p = home_state(src->cor_name, cv.name, r);
                if (n > 0) { visited[r.m->selected()] = 1; }
            }
            int v = 0, nh = 0, f0 = -1;
            for (int i = 0; i < n; i++) { v += visited[i]; if (r.m->heading(i)) { nh++; } else if (f0 < 0) { f0 = i; } }
            HWCHECK(n < 1 || (r.m->selected() == f0 && p.first <= f0), "%s %s: UP ends on row %d with the window from row %d, the first row that takes the focus is %d",
                    src->cor_name, cv.name, r.m->selected(), p.first, f0);
            HWCHECK(v == n - nh, "%s %s: the walk reached %d of %d rows (%d headings)", src->cor_name, cv.name, v, n - nh, nh);
            if (p.nrows < n) {                                                     // a window shorter than Home's rows: PAGE DOWN pages it, and the request ends there
                home_page_rules(src->cor_name, cv.name, r, harea, htab);
            }
        }
        hw_cores += has_home;
    }
    ui_set_canvas(960, 540);
    printf("T307 Home window: %d cores with Home, %d states, %d windows shorter than Home's rows, %d paged on Home, %d lists that kept their window after, %d failed\n",
           hw_cores, hw_states, hw_cut, hw_paged, hw_kept, hw_fails);
    CHECK(hw_cores >= 1 && hw_states > 0);
}

// ---- T187 D2, S3, S4, P4b: the page, the places, the focus of F8, the value's line -----------------------------------------------------------
// Per core, with the board's whole chain: (D2) a core with a hotkey map lists ONE row "Hotkeys >" in F5 / Input and none of the seven items; RETURN opens the
// page with the modifier and the six keys, ESC comes back to the same tab with the same selection and first row. (S3) every generic row (the routing
// table's) is in the area and the group its route names (the heading above it, else the tab's name; a page entry "Input > Hotkeys"). (S4) F8 takes its first focus on a row that is neither a heading nor "Reset to host defaults", which is its last row. (P4b) after a value
// changes in place, the value's middle is the label's middle.
static const int FKEYS[8] = { KEY_F1, KEY_F2, KEY_F3, KEY_F4, KEY_F5, KEY_F6, KEY_F7, KEY_F8 };   // the key codes are not consecutive (keyboard.h)
struct UxLoc { std::string label; int area; std::string group; std::string tab; };   // area: the number of its function key (F5 = 5)
static int uxstor, uxfails, uxcores, uxhot, uxcmp, uxf8, uxvals;
#define UXCHECK(c, ...) do { int f0_ = fails; CHECK(c); if (fails > f0_) { uxfails += fails - f0_; printf("  UX context: " __VA_ARGS__); printf("\n"); } } while (0)

static void ux_rowtext(Rig &r, int i, std::string *l, std::string *v, bool *act)
{
    char a[160], b[160]; bool ac = false;
    r.m->row(i, a, sizeof(a), b, sizeof(b), &ac);
    *l = a; *v = b; *act = ac;
}

// The rows of the Hotkeys page by the names the page gives them (T187 gate 1: no "Hotkey:" prefix on a page that is called Hotkeys)
// T216 D11: a dialog task of a settings tab shows ">" like a page row; the pad-mapping tasks are the ones of that kind ("Map buttons, pad N", "Map buttons, port 2")
static bool is_map_task(const std::string &l) { return !strncmp(l.c_str(), "Map ", 4); }

static bool hk_page_label(const std::string &l)
{
    static const char *const n[] = { "Modifier", "Menu open / close", "Volume up", "Volume down", "Reset", "Swap joystick ports", "Picture mode", "Power cycle", "Power off", "Hotkey modifier" };   // T305: the two system actions
    for (const char *p : n) { if (l == p) { return true; } }
    return !strncmp(l.c_str(), "Hotkey:", 7);
}

// Every list of the menu: where each row is. A row that opens a page is followed in (and the way back is checked).
static void ux_collect(const char *core, Rig &r, std::vector<UxLoc> *out, int *nhot_rows, int *nopens, int *page_rows, int *hotkey_items_in_tab)
{
    bool seen[8][10] = {};
    for (int ak = 0; ak < 8; ak++) {
        for (int tk = 0; tk <= 9; tk++) {
            r.m->open();
            ui_menu_forget_rows();
            r.m->key(FKEYS[ak]);
            if (tk) { r.m->key('0' + tk); }
            int area = r.m->area(), tab = r.m->tab();
            if (area < 0 || area > 7 || tab < 0 || tab > 9 || seen[area][tab]) { continue; }
            seen[area][tab] = true;
            ui_menu_render(*r.m); lv_timer_handler();
            int n = r.m->rows();
            if (r.m->screen()) {                                               // a layout (the C64's own pages): its items, a heading names the group of the ones below
                std::string tn = r.m->title(), g = tn;
                for (int i = 0; i < n && n < 200; i++) {
                    MenuCtl::Item it;
                    r.m->item(i, &it);
                    if (it.kind == MenuCtl::IK_HEADING) { g = it.title; continue; }
                    if (it.kind == MenuCtl::IK_VALUE || it.kind == MenuCtl::IK_INFO || !it.title[0]) { continue; }
                    out->push_back({ it.title, ak + 1, g, tn });
                    if (getenv("UXD_OFF")) { printf("  dbgc %s F%d \"%s\" / \"%s\" : %s\n", core, ak + 1, tn.c_str(), g.c_str(), it.title); }
                }
                continue;
            }
            std::string tname = r.m->title(), group = tname;
            for (int i = 0; i < n && n < 200; i++) {
                std::string l, v; bool act;
                ux_rowtext(r, i, &l, &v, &act);
                if (r.m->heading(i)) { group = l; continue; }
                out->push_back({ l, ak + 1, group, tname });
                if (hk_page_label(l) && tname == "Input") { (*hotkey_items_in_tab)++; (void)nhot_rows; }
                if (v.size() >= 1 && v.back() == '>' && l == "Picture") {          // T187 D5: the Picture row opens the page of the modes (a pick stage, the tab stays); it is not a sub-page of the Hotkeys kind
                    r.m->open(); ui_menu_forget_rows();
                    r.m->key(FKEYS[ak]); if (tk) { r.m->key('0' + tk); }
                    select_row(r, i);
                    int sel1 = r.m->selected();
                    r.m->key(KEY_RETURN);
                    ui_menu_render(*r.m); lv_timer_handler();
                    UXCHECK(std::string(r.m->title()) == "Picture" && r.m->rows() >= 1, "%s: RETURN on \"Picture\" opened \"%s\"", core, r.m->title());
                    r.m->key(KEY_ESCAPE);
                    ui_menu_render(*r.m); lv_timer_handler();
                    UXCHECK(r.m->tab() == tab && r.m->selected() == sel1, "%s: ESC from the Picture page: tab %d sel %d, was tab %d sel %d", core, r.m->tab(), r.m->selected(), tab, sel1);
                    ux_rowtext(r, sel1, &l, &v, &act);
                } else if (v.size() >= 1 && v.back() == '>') {
                    int sel0, first0;
                    r.m->open(); ui_menu_forget_rows();
                    r.m->key(FKEYS[ak]); if (tk) { r.m->key('0' + tk); }
                    select_row(r, i);
                    ui_menu_render(*r.m); lv_timer_handler();
                    sel0 = r.m->selected(); first0 = r.m->first_hint();
                    r.m->key(KEY_RETURN);
                    ui_menu_render(*r.m); lv_timer_handler();
                    std::string pname = r.m->title();
                    if (r.m->tab() == tab) {                                  // T216 D11: a dialog task shows ">" too; RETURN opens its dialog and the tab stays - not a page
                        char dtx[200];
                        UXCHECK(strcmp(r.m->dialog(dtx, sizeof(dtx)), "none") != 0 || r.m->mapping() || r.m->status()[0], "%s: RETURN on \"%s\" opened neither a page nor a dialog", core, l.c_str());
                        for (int k = 0; k < 4 && (r.m->mapping() || strcmp(r.m->dialog(dtx, sizeof(dtx)), "none") != 0); k++) {     // leave the dialog or wizard the way a person does
                            r.m->key(KEY_ESCAPE);
                            ui_menu_render(*r.m); lv_timer_handler();
                        }
                        r.m->open(); ui_menu_forget_rows();                      // back to the list as it opens
                        r.m->key(FKEYS[ak]); if (tk) { r.m->key('0' + tk); }
                        ui_menu_render(*r.m); lv_timer_handler();
                        continue;
                    }
                    (*nopens)++;
                    int pn = r.m->rows(), cnt = 0;
                    for (int j = 0; j < pn; j++) {
                        std::string pl, pv; bool pa;
                        ux_rowtext(r, j, &pl, &pv, &pa);
                        if (r.m->heading(j)) { continue; }
                        cnt++;
                        out->push_back({ pl, ak + 1, tname + " > " + pname, tname });
                    }
                    *page_rows = cnt;
                    r.m->key(KEY_ESCAPE);
                    ui_menu_render(*r.m); lv_timer_handler();
                    UXCHECK(r.m->tab() == tab && r.m->selected() == sel0 && r.m->first_hint() == first0,
                            "%s: ESC from the page \"%s\": tab %d sel %d first %d, was tab %d sel %d first %d", core, pname.c_str(), r.m->tab(), r.m->selected(), r.m->first_hint(), tab, sel0, first0);
                    ux_rowtext(r, sel0, &l, &v, &act);
                }
            }
        }
    }
}

static void ux_rules(void)
{
    ui_set_canvas(960, 540);
    PictureEnv env0 = { EDID_ROW_MASK, 0, true, VID_SYS_PAL50 };
    for (const CoreDesc *const *pc = every_core(); *pc; pc++) {
        const CoreDesc *src = *pc;
        CoreDesc *d = board_desc(src, &env0);
        char cfg[128];
        snprintf(cfg, sizeof(cfg), "/usb0/cores/ux_%s.cfg", src->cor_name);
        Rig r(d, cfg);
        r.c.started = true; r.c.program_loaded = true;
        ui_open(d);
        uxcores++;
        bool has_hk = false;
        for (int i = 0; i < d->nsettings; i++) { if (!strcasecmp(d->settings[i].key, HK_KEY_MOD)) { has_hk = true; } }
        const char *swap_key = d->hotkeys && d->hotkeys->swap_key ? d->hotkeys->swap_key : "Joystick ports";
        bool has_swap = false;
        for (int i = 0; i < d->nsettings; i++) { has_swap = has_swap || !strcasecmp(d->settings[i].key, swap_key); }
        std::vector<UxLoc> loc;
        int nh = 0, nopens = 0, prows = 0, hk_in_tab = 0;
        ux_collect(src->cor_name, r, &loc, &nh, &nopens, &prows, &hk_in_tab);
        // D2
        if (has_hk) {
            uxhot++;
            int hkwant = HK_NACT - 1 + 1 + (d->hotkeys && d->hotkeys->core_op ? 1 : 0) + HK_NSYS;     // Modifier + the six common actions + the core's own + T305 power cycle, power off
            if (!has_swap) {
                hkwant--;                                      // T228 R20: the swap hotkey only where the core has the setting it toggles
            }
            UXCHECK(nopens == 1 && prows == hkwant, "%s: %d rows open a page, the page has %d rows (want 1 and %d)", src->cor_name, nopens, prows, hkwant);
            int ones = 0, items = 0;
            for (const UxLoc &u : loc) {
                if (u.label == "Hotkeys") { ones++; }
                if (u.group.find(" > ") == std::string::npos && u.group == "Input" && hk_page_label(u.label)) { items++; }
            }
            UXCHECK(ones == 1 && items == 0, "%s: %d rows \"Hotkeys >\" and %d hotkey items outside the page", src->cor_name, ones, items);
        } else {
            UXCHECK(nopens == 0, "%s: no hotkey map and %d rows open a page", src->cor_name, nopens);
        }
        // S3
        for (int i = 0; i < d->nsettings; i++) {
            if (!menu_route_of(d->settings[i])) { continue; }
            std::string lab = d->settings[i].label ? d->settings[i].label : d->settings[i].key;
            const UxLoc *a = 0;
            for (const UxLoc &u : loc) { if (u.label == lab) { a = &u; break; } }
            if (!a && !has_swap && lab == "Swap joystick ports") {
                continue;                                      // T228 R20: hidden on purpose where the core has no setting to swap
            }
            UXCHECK(a != 0, "%s: the generic row \"%s\" is on no page", src->cor_name, lab.c_str());
            if (!a) { continue; }
            if (lab == "Persist medium mounts" || lab == "Enter home on startup" || lab == "Home directory" || lab == "Menu opens at") {
                // T212 D1/D6: the storage and menu rows are the app's: F7 (APP), under the headings Storage / Menu, never the machine's F5.
                uxstor++;
                const MenuGroupRoute *sr = menu_route_of(d->settings[i]);
                const UxLoc *sa = 0;
                for (const UxLoc &u : loc) { if (u.label == lab && u.area == 7) { sa = &u; break; } }
                UXCHECK(sa != 0 && sa->group == sr->heading, "%s: \"%s\" is in F%d group \"%s\", T212 wants F7 group \"%s\"", src->cor_name, lab.c_str(), a->area, a->group.c_str(), sr->heading);
                for (const UxLoc &u : loc) { UXCHECK(!(u.label == lab && u.area == 5), "%s: \"%s\" is still in F5 group \"%s\"", src->cor_name, lab.c_str(), u.group.c_str()); }
                continue;
            }
            // the route names the area and the tab of the row; every core lists the route's rows in F5 (the route's area), under the same tab name; the page's rows are in "<tab> > <page>"
            const MenuGroupRoute *rt = menu_route_of(d->settings[i]);
            int fk = atoi(rt->area + 1);
            // T212 D12: a page of the app's area F7 is reached from the section "Settings" (the strip is hidden, the title stays): "Settings > <page>"
            std::string want = rt->page ? std::string("Settings > ") + rt->label : std::string(rt->heading);
            for (const UxLoc &u : loc) { if (u.label == lab && u.area == fk) { a = &u; break; } }   // a label that also stands on Home (Reset) is looked up in the route's own area
            uxcmp++;
            UXCHECK(a->area == fk && a->group == want, "%s: \"%s\" is in F%d group \"%s\", the place is F%d \"%s\"", src->cor_name, lab.c_str(), a->area, a->group.c_str(), fk, want.c_str());
        }
        // S4
        {
            r.m->open(); ui_menu_forget_rows();
            r.m->key(KEY_F8);
            ui_menu_render(*r.m); lv_timer_handler();
            int n = r.m->rows(), sel = r.m->selected();
            std::string l, v; bool act;
            ux_rowtext(r, sel, &l, &v, &act);
            uxf8++;
            UXCHECK(!r.m->heading(sel) && l != "Reset to host defaults", "%s: F8 takes its first focus on \"%s\" (row %d of %d, heading %d)", src->cor_name, l.c_str(), sel, n, (int)r.m->heading(sel));
            // T212 D3/D7: the Status section (Build, ROMs, Libraries - information, nothing to press) closes F8 behind the Reset section; the last row that acts is the reset
            std::string tail[3];
            for (int k = 0; k < 3; k++) { ux_rowtext(r, n - 3 + k, &tail[k], &v, &act); UXCHECK(!act, "%s: F8 closes with \"%s\", an information row must not act", src->cor_name, tail[k].c_str()); }
            UXCHECK(tail[0] == "Build" && tail[1] == "ROMs" && tail[2] == "Libraries", "%s: the last rows of F8 are \"%s\", \"%s\", \"%s\"", src->cor_name, tail[0].c_str(), tail[1].c_str(), tail[2].c_str());
            ux_rowtext(r, n - 5, &l, &v, &act);
            UXCHECK(l == "Reset to host defaults" && act && r.m->heading(n - 4), "%s: F8 has \"%s\" where the reset stands (row %d of %d)", src->cor_name, l.c_str(), n - 5, n);
        }
        // P4b: a value changed in place, in every list of F5
        for (int ak = 4; ak <= 4; ak++) {                       // F5
            for (int tk = 1; tk <= 9; tk++) {
                r.m->open(); ui_menu_forget_rows();
                r.m->key(FKEYS[ak]); r.m->key('0' + tk);
                if (r.m->screen()) { continue; }
                int n = r.m->rows();
                for (int i = 0; i < n && n < 40; i++) {
                    std::string l, v; bool act;
                    if (r.m->heading(i)) { continue; }
                    ux_rowtext(r, i, &l, &v, &act);
                    if (!act || v.empty() || v.back() == '>') { continue; }
                    select_row(r, i);
                    if (r.m->selected() != i) { continue; }
                    r.m->key(KEY_RIGHT);
                    ui_menu_render(*r.m); lv_timer_handler();
                    UiListProbe p;
                    if (!ui_list_probe(&p)) { continue; }
                    uxvals++;
                    UXCHECK(p.val_off_max <= 2 && p.nvals > 0, "%s F%d tab %d row \"%s\": after a value change the value is %d px off its label's middle (%d values)", src->cor_name, ak + 1, tk, l.c_str(), p.val_off_max, p.nvals);
                }
            }
        }
    }
    printf("UX rules: %d cores, %d with a hotkey map, %d generic rows compared with their route, %d storage rows in F7, %d F8 focuses, %d value changes, %d failed\n",
           uxcores, uxhot, uxcmp, uxstor, uxf8, uxvals, uxfails);
    CHECK(uxcores == n_every(false) && uxhot >= FLOOR.uxhot && uxcmp >= FLOOR.uxcmp && uxf8 == uxcores && uxvals >= FLOOR.uxvals);
}

// ---- T187 UX gate 1 (R2, R3, R5, R6): the chrome and the lists at every canvas ---------------------------------------------------------------
// Every core, at 1080p, 720p and 480p: in each tab and page the legend fits the canvas (R2) and says BACK as every list does (R5); each rail item's label ends before its
// key (R2); no heading is printed twice in a list (R3); no row of the Hotkeys page carries the page's name as a prefix (R6).
static int ucn_strip, ucn_strip_skip, ucn_f8, ucn_leg, ucn_rail, ucn_lists, ucn_pages, ucn_hk, ucn_cores, ucn_pcnames;
static bool g_pc_core;                                             // the core under test names the keys of the USB keyboard (HkSpec::pc_keys)
static void ux_chrome_check(const char *core, const char *cv, Rig &r, const char *where, bool page)
{
    ui_menu_render(*r.m); lv_timer_handler();
    const TrxTheme &t = trx_theme();
    char txt[300]; int tw = 0;
    if (trx_foot_probe(txt, sizeof(txt), &tw)) {
        ucn_leg++;
        UXCHECK(tw <= trx_canvas_w() - 2 * t.space_md, "%s %s %s: the legend \"%s\" is %d px wide, the canvas holds %d", core, cv, where, txt, tw, trx_canvas_w() - 2 * t.space_md);
        bool list = strstr(txt, "F1-F8 AREA") || strstr(txt, "CHOOSE");
        if (list) {
            UXCHECK(strstr(txt, "BACK") && !strstr(txt, "BACK TO") && (!page || strstr(txt, "<-  BACK")), "%s %s %s: the way back is not worded \"BACK\": \"%s\"", core, cv, where, txt);
        }
    }
    {
        int right, room, nt;                                        // T228 DC12: a strip must end inside the canvas; only a strip of more than 4 tabs that overflows is exempt (7 tabs on F5 of trx64u below 960), and it is said
        if (trx_strip_probe(&right, &room, &nt)) {
            if (right > room && nt > 4) {
                if (ucn_strip_skip++ == 0) { printf("note: %s %s %s: %d-tab strip ends at x %d, the canvas holds %d (DC12: skipped, first of its kind)\n", core, cv, where, nt, right, room); }
            } else {
                ucn_strip++;
                UXCHECK(right <= room, "%s %s %s: the tab strip ends at x %d, the canvas holds %d", core, cv, where, right, room);
            }
        }
    }
    for (int i = 0; i < 8; i++) {
        int lend, room, kx;
        if (!trx_nav_probe(i, &lend, &room, &kx)) { continue; }
        ucn_rail++;
        UXCHECK(kx - lend >= 3, "%s %s %s: rail item %d: the label ends at x %d, its key begins at x %d (gap %d, room for the label to %d)", core, cv, where, i, lend, kx, kx - lend, room);
    }
    std::vector<std::string> heads;
    if (r.m->area() == 7 && !page) {                                // F8: the tab and the title say System; no section repeats it
        std::string tn = r.m->tab_name(), ti = r.m->title();
        for (char &c : tn) { c = (char)toupper((unsigned char)c); }
        for (char &c : ti) { c = (char)toupper((unsigned char)c); }
        int n = r.m->rows();
        for (int i = 0; i < n && n < 200; i++) {
            std::string l, v; bool a;
            if (!r.m->heading(i)) { continue; }
            ux_rowtext(r, i, &l, &v, &a);
            for (char &c : l) { c = (char)toupper((unsigned char)c); }
            ucn_f8++;
            UXCHECK(l != tn && l != ti, "%s %s: F8 section heading \"%s\" repeats the tab/title \"%s\"", core, cv, l.c_str(), tn.c_str());
        }
    }
    if (r.m->screen()) {
        char hb[40][40];
        int nh = screens_headings(hb, 40);
        for (int i = 0; i < nh; i++) { heads.push_back(hb[i]); }
    } else {
        int n = r.m->rows();
        for (int i = 0; i < n && n < 200; i++) {
            std::string l, v; bool a;
            if (!r.m->heading(i)) { continue; }
            ux_rowtext(r, i, &l, &v, &a);
            for (char &c : l) { c = (char)toupper((unsigned char)c); }
            heads.push_back(l);
        }
    }
    ucn_lists++;
    for (size_t i = 0; i < heads.size(); i++) {
        for (size_t j = i + 1; j < heads.size(); j++) {
            UXCHECK(heads[i] != heads[j], "%s %s %s: the heading \"%s\" is printed twice in one list", core, cv, where, heads[i].c_str());
        }
    }
    if (page) {
        int n = r.m->rows();
        for (int i = 0; i < n && n < 200; i++) {
            std::string l, v; bool a;
            ux_rowtext(r, i, &l, &v, &a);
            ucn_hk++;
            UXCHECK(strncmp(l.c_str(), "Hotkey", 6) != 0, "%s %s: a row of the Hotkeys page is called \"%s\"", core, cv, l.c_str());
            if (g_pc_core) {                                       // R6: a core without a C64 keyboard shows no C64 keycap
                ucn_pcnames++;
                UXCHECK(!strstr(v.c_str(), "C=") && !strstr(v.c_str(), "RUN/STOP") && !strstr(v.c_str(), "RESTORE"), "%s %s: the Hotkeys page of a core without a C64 keyboard says \"%s\" for \"%s\"", core, cv, v.c_str(), l.c_str());
            }
        }
    }
}

static void ux_chrome(void)
{
    static const struct { const char *name; int fw, fh; } cvs[] = { { "1080p", 1920, 1080 }, { "720p", 1280, 720 }, { "480p", 640, 480 } };
    PictureEnv env = { EDID_ROW_MASK, 0, true, VID_SYS_PAL50 };
    for (const auto &cv : cvs) {
        TrxCanvas want = trx_canvas_for(cv.fw, cv.fh);
        std::vector<const CoreDesc *> all;
        for (const CoreDesc *const *pc = every_core(); *pc; pc++) { all.push_back(*pc); }
        {
            for (const CoreDesc *one : all) {
                const CoreDesc *src = one;
                CoreDesc *d = board_desc(src, &env);
                const char *core = src->cor_name;
                ui_set_canvas(want.w, want.h);
                char cfg[128];
                snprintf(cfg, sizeof(cfg), "/usb0/cores/uxc_%s.cfg", core);
                Rig r(d, cfg);
                r.c.started = true; r.c.program_loaded = true;
                ui_open(d);
                ucn_cores++;
                g_pc_core = src->hotkeys && src->hotkeys->pc_keys;
                bool seen[8][10] = {};
                for (int ak = 0; ak < 8; ak++) {
                    for (int tk = 0; tk <= 9; tk++) {
                        r.m->open(); ui_menu_forget_rows();
                        r.m->key(FKEYS[ak]);
                        if (tk) { r.m->key('0' + tk); }
                        int area = r.m->area(), tab = r.m->tab();
                        if (area < 0 || area > 7 || tab < 0 || tab > 9 || seen[area][tab]) { continue; }
                        seen[area][tab] = true;
                        char where[40];
                        snprintf(where, sizeof(where), "F%d tab %d", area + 1, tab + 1);
                        ux_chrome_check(core, cv.name, r, where, false);
                        if (r.m->screen()) { continue; }
                        int n = r.m->rows();
                        for (int i = 0; i < n && n < 200; i++) {
                            std::string l, v; bool a;
                            ux_rowtext(r, i, &l, &v, &a);
                            if (r.m->heading(i) || v.empty() || v.back() != '>' || is_map_task(l)) { continue; }
                            r.m->open(); ui_menu_forget_rows();
                            r.m->key(FKEYS[ak]); if (tk) { r.m->key('0' + tk); }
                            select_row(r, i);
                            r.m->key(KEY_RETURN);
                            {                                      // T216 D11: a task row shows ">" too (a core's "F3: 50 / 60 Hz", a key task in F5 since T212 D8): RETURN opens a dialog or runs the task with a toast, no page, the area legend stays
                                char dtx[200];
                                if (r.m->status()[0] && !r.m->mapping() && !strcmp(r.m->dialog(dtx, sizeof(dtx)), "none")) { continue; }     // a task ran and said so (a toast), no page
                                if (r.m->mapping() || strcmp(r.m->dialog(dtx, sizeof(dtx)), "none") != 0) {
                                    for (int k = 0; k < 4 && (r.m->mapping() || strcmp(r.m->dialog(dtx, sizeof(dtx)), "none") != 0); k++) { r.m->key(KEY_ESCAPE); ui_menu_render(*r.m); lv_timer_handler(); }
                                    continue;
                                }
                            }
                            ucn_pages++;
                            snprintf(where, sizeof(where), "F%d page \"%s\"", area + 1, l.c_str());
                            ux_chrome_check(core, cv.name, r, where, true);
                            break;
                        }
                    }
                }
            }
        }
    }
    ui_set_canvas(960, 540);
    printf("UX chrome: %d cores x 3 canvases, %d tab strips (%d skipped, DC12), %d legends, %d rail items, %d lists, %d pages, %d page rows, %d key names of cores with a PC keyboard, %d failed\n", ucn_cores / 3, ucn_strip, ucn_strip_skip, ucn_leg, ucn_rail, ucn_lists, ucn_pages, ucn_hk, ucn_pcnames, uxfails);
    // The floors are what the walk of this build gives (FLOOR); every core of the build is walked at 3 canvases.
    CHECK(ucn_cores == 3 * n_every(false) && ucn_leg >= FLOOR.ucn_leg && ucn_rail >= FLOOR.ucn_rail && ucn_pages >= FLOOR.ucn_pages && ucn_strip >= FLOOR.ucn_strip && ucn_hk >= FLOOR.ucn_hk
          && ucn_pcnames >= FLOOR.ucn_pcnames);
}

// ---- T187 UX gate 1 (R6): the WiFi row of F8 in the states the person can be in --------------------------------------------------------------
// The bench's rig has no network service, so the row used to be shown only as its fallback. A core that registers the two states shows On / Off / No module and the
// line under the row (menuctl.cc, EK_WIFI); a core without them shows "No module", not "Not set".
static int g_wf_mode;                                              // 1 on, 2 off, 3 no module
static const CoreDesc *g_wf_orig;
static const char *wf_onoff(CoreCtx *) { return g_wf_mode == 1 ? "On" : g_wf_mode == 2 ? "Off" : "No module"; }
static const char *wf_line(CoreCtx *)
{
    return g_wf_mode == 1 ? "Connected, TRX-Net, 192.168.1.20" : g_wf_mode == 2 ? "Off, no network, no address" : "No module, no network, no address";
}
static void wf_reg(OpRegistry &r)
{
    if (g_wf_orig && g_wf_orig->register_ops) { g_wf_orig->register_ops(r); }
    r.add_state("wifi.onoff", wf_onoff);
    r.add_state("wifi.line", wf_line);
}
// T239 D17: the shared bench runs it on the made-up core, a core's own build may run it on its core (render.h); `name` names the pictures
static void ux_wifi(const char *out, const CoreDesc *src, const char *name)
{
    int wfn = 0, uf0 = uxfails;
    static const struct { const char *name; int fw, fh; } cvs[] = { { "1080p", 1920, 1080 }, { "480p", 640, 480 } };
    static const struct { const char *tag; int mode; const char *val, *sub; } vars[] = {
        { "on", 1, "On", "Connected, TRX-Net, 192.168.1.20" },
        { "off", 2, "Off", "Off, no network, no address" },
        { "nomodule", 3, "No module", "No module, no network, no address" },
        { "absent", 0, "No module", "" },
    };
    PictureEnv env = { EDID_ROW_MASK, 0, true, VID_SYS_PAL50 };
    for (const auto &cv : cvs) {
        TrxCanvas want = trx_canvas_for(cv.fw, cv.fh);
        for (const auto &vr : vars) {
            ui_set_canvas(want.w, want.h);
            static CoreDesc wd;
            wd = *board_desc(src, &env);
            g_wf_orig = src;
            g_wf_mode = vr.mode;
            if (vr.mode) { wd.register_ops = wf_reg; }
            Rig r(&wd, "/usb0/cores/uxw.cfg");
            r.c.started = true; r.c.program_loaded = true;
            ui_open(&wd);
            r.m->open(); ui_menu_forget_rows();
            r.m->key(KEY_F8);
            ui_menu_render(*r.m); lv_timer_handler();
            int row = -1;
            std::string l, v; bool a; char sub[160] = "";
            for (int i = 0; i < r.m->rows(); i++) {
                char la[160], lb[160], ls[160] = "";
                bool ac;
                r.m->row(i, la, sizeof(la), lb, sizeof(lb), &ac, ls, sizeof(ls));
                if (!strcmp(la, "WiFi")) { row = i; v = lb; snprintf(sub, sizeof(sub), "%s", ls); break; }
            }
            (void)l; (void)a;
            wfn++;
            UXCHECK(row >= 0, "%s %s %s: no WiFi row in F8", name, cv.name, vr.tag);
            UXCHECK(v == vr.val && !strcmp(sub, vr.sub), "%s %s WiFi %s: row \"%s\" / line \"%s\", want \"%s\" / \"%s\"", name, cv.name, vr.tag, v.c_str(), sub, vr.val, vr.sub);
            char fn[512];
            snprintf(fn, sizeof(fn), "%s/ux-%s-F8-wifi-%s-%s.png", out, name, vr.tag, cv.name);
            lv_obj_invalidate(lv_screen_active());
            lv_timer_handler();
            if (want.w == 960) { png(fn, 2); } else { png_out(fn, want.w, want.h, 0, 0, want.w, want.h); }
        }
    }
    ui_set_canvas(960, 540);
    printf("UX WiFi row (%s): %d variants, %d failed\n", name, wfn, uxfails - uf0);
    CHECK(wfn == 8);
}

// ---- T187 UX gate pictures (item 8): the states the review looks at, at 1080p and 480p ------------------------------------------------------
// ---- T207 S4: the Hotkeys page of every core with a hotkey map, learning one: the page, the prompt of a key row, the prompt of the modifier row, the refusal and the
// learned line. Found by name through the menu tree (the modifier row is the page's first), not by area and tab number. At 1080p and 480p; the status line must lie
// below the last drawn row and inside the pane, the legend fits the canvas, nothing is cut. Pictures for three cores of three families.
static int hkl_cores, hkl_states;
// the cores whose learned keys are pictured (T239 D17: a core's own build names its own, render.h RENDER_PART 2; the shared bench pictures none)
#ifndef HKL_PIC
#define HKL_PIC(s) false
#endif
static void hotkey_learn(const char *out)
{
    static const struct { const char *name; int fw, fh; } cvs[] = { { "1080p", 1920, 1080 }, { "480p", 640, 480 } };
    PictureEnv env = { EDID_ROW_MASK, 0, true, VID_SYS_PAL50 };
    for (const auto &cv : cvs) {
        TrxCanvas want = trx_canvas_for(cv.fw, cv.fh);
        for (const CoreDesc *const *pc = every_core(); *pc; pc++) {
            const CoreDesc *src = *pc;
            if (!src->hotkeys) { continue; }
            CoreDesc *d = board_desc(src, &env);
            const char *core = src->cor_name;
            bool pic = HKL_PIC(src);
            char fn[96];
            snprintf(fn, sizeof(fn), "%s", core);
            for (char *q = fn; *q; q++) { if (!isalnum((unsigned char)*q)) { *q = '_'; } }
            ui_set_canvas(want.w, want.h);
            char cfg[128];
            snprintf(cfg, sizeof(cfg), "/usb0/cores/hkl_%s.cfg", core);
            Rig r(d, cfg);
            r.c.started = true; r.c.program_loaded = true;
            ui_open(d);
            hkl_cores++;
            int pa = -1, pp = -1;
            for (int a = 0; a < r.m->tree().nareas && pa < 0; a++) {
                for (int t = 0; t < r.m->tree().a[a].ntabs; t++) {
                    const MenuTab &tb = r.m->tree().a[a].tabs[t];
                    if (tb.page && tb.count > 0 && r.m->tree().e[tb.first].kind == EK_SETTING && !strcasecmp(r.c.desc->settings[r.m->tree().e[tb.first].index].key, HK_KEY_MOD)) { pa = a; pp = tb.parent; break; }
                }
            }
            CHECK(pa >= 0 && pp >= 0);
            if (pa < 0 || pp < 0) { continue; }
            r.m->open(); ui_menu_forget_rows();
            r.m->key(FKEYS[r.m->tree().a[pa].key[1] - '1']); r.m->key('0' + r.m->tree().a[pa].tabs[pp].n);
            for (int i = 0; i < r.m->rows(); i++) {
                std::string l, v; bool a;
                ux_rowtext(r, i, &l, &v, &a);
                if (l == "Hotkeys" && a && !v.empty()) { select_row(r, i); break; }   // an entry that has a value; a section heading of the same name has none
            }
            r.m->key(KEY_RETURN);
            CHECK(r.m->rows() >= 3 && std::string(r.m->title()) != "Input");
            auto shot = [&](bool with_status, const char *state) {
                ui_menu_render(*r.m); lv_timer_handler();
                char w[96], p[512];
                snprintf(w, sizeof(w), "%s %s hotkeys %s", core, cv.name, state);
                CHECK(view_bounds(w, want.w, want.h) == 0);
                ux_chrome_check(core, cv.name, r, state, false);
                UiListProbe lp;
                int sx1, sy1, sx2, sy2; char st[200];
                if (ui_status_probe(&sx1, &sy1, &sx2, &sy2, st, sizeof(st)) && with_status) {
                    CHECK(st[0]);
                    CHECK(ui_list_probe(&lp));
                    UXCHECK(lp.rows_top + lp.drawn_h <= sy1 + 1, "%s %s %s: the status \"%s\" at y %d begins above the end of the rows (%d)", core, cv.name, state, st, sy1, lp.rows_top + lp.drawn_h);
                    UXCHECK(sy2 <= lp.pane_h && sx1 >= 0 && sx2 <= trx_content_w(), "%s %s %s: the status \"%s\" [%d,%d - %d,%d] leaves the pane (%d x %d)", core, cv.name, state, st, sx1, sy1, sx2, sy2, trx_content_w(), lp.pane_h);
                    UXCHECK(trx_text_w(st, trx_theme().caption) <= sx2 - sx1, "%s %s %s: the status \"%s\" is cut", core, cv.name, state, st);
                }
                hkl_states++;
                if (pic) {
                    lv_obj_invalidate(lv_screen_active());          // the whole page into the picture: fb is shared between cores and LVGL repaints only what changed
                    lv_timer_handler();
                    snprintf(p, sizeof(p), "%s/hotkeys-%s-%s-%s.png", out, fn, cv.name, state);
                    if (want.w == 960) { png(p, 2); } else { png_out(p, want.w, want.h, 0, 0, want.w, want.h); }
                }
            };
            shot(false, "page");
            auto press = [&](int k) { r.io.key(k, true); r.io.delay_ms(20); r.m->pump(true); r.io.key(k, false); r.io.delay_ms(20); r.m->pump(true); };
            // the modifier row: RETURN asks for a modifier key; ESC takes it back
            select_row(r, 0);
            r.m->key(KEY_RETURN);
            CHECK(r.m->learning());
            { std::string l, v; bool a; ux_rowtext(r, r.m->selected(), &l, &v, &a); CHECK(l == "Press the new modifier key"); }
            shot(false, "modifier-prompt");
            r.m->key(KEY_ESCAPE);
            CHECK(!r.m->learning());
            // a key row (the first after the modifier): the prompt, a refusal, the learned line
            select_row(r, 1);
            r.m->key(KEY_RETURN);
            CHECK(r.m->learning());
            { std::string l, v; bool a; ux_rowtext(r, r.m->selected(), &l, &v, &a); CHECK(l == "Press the new key"); }
            shot(false, "key-prompt");
            HkMap hm = hk_map_of(&r.c);
            int used = -1;
            for (int a = 2; a < HK_NACT && used < 0; a++) { if (hm.act[a] != HK_NONE && hm.act[a] != 63 && hm.act[a] != 64) { used = hm.act[a]; } }
            CHECK(used >= 0);
            if (used >= 0) {
                press(used);
                CHECK(!r.m->learning() && r.m->status_bad());
                shot(true, "refused");
            }
            int fresh = -1;
            for (int k = 0; k < 60 && fresh < 0; k++) {
                bool taken = k == hm.mod_a || k == hm.mod_b;
                for (int a = 0; a < HK_NACT; a++) { taken = taken || hm.act[a] == k; }
                if (!taken) { fresh = k; }
            }
            r.m->key(KEY_RETURN);
            CHECK(r.m->learning());
            press(fresh);
            CHECK(!r.m->learning() && !r.m->status_bad() && r.m->status()[0]);
            shot(true, "learned");
        }
    }
    ui_set_canvas(960, 540);
    printf("hotkey learn: %d cores x 2 canvases, %d states\n", hkl_cores / 2, hkl_states);
    CHECK(hkl_cores == 2 * n_every(true) && hkl_cores >= FLOOR.hkl_cores);
}

#ifdef RENDER_UX_JOBS                                     // T239 D17: the rows are a core's own build's (render.h RENDER_PART 2); the shared bench has none
static void ux_shots(const char *out)
{
    static const struct { const char *name; int fw, fh; } cvs[] = { { "1080p", 1920, 1080 }, { "480p", 640, 480 } };
    struct St { const char *tag; int key; const char *tabname; int what; };   // what: 0 top, 1 end, 2 page of the first row that opens one
    auto go = [&](Rig &r, const St &st) {
        r.m->open(); ui_menu_forget_rows();
        r.m->key(st.key);
        if (st.tabname) {
            for (int tk = 1; tk <= 9; tk++) {
                r.m->open(); ui_menu_forget_rows();
                r.m->key(st.key); r.m->key('0' + tk);
                if (strstr(r.m->tab_name(), st.tabname)) { break; }
            }
        }
        ui_menu_render(*r.m); lv_timer_handler();
        if (st.what == 1) { r.m->key(KEY_END); }
        if (st.what == 2) {
            for (int i = 0; i < r.m->rows(); i++) {
                std::string l, v; bool a;
                ux_rowtext(r, i, &l, &v, &a);
                if (!r.m->heading(i) && !v.empty() && v.back() == '>' && !is_map_task(l)) { select_row(r, i); r.m->key(KEY_RETURN); break; }
            }
        }
        ui_menu_render(*r.m); lv_timer_handler();
    };
    struct Job { const CoreDesc *src; const char *core; St st[8]; int n; };   // T205: F5 is the core's one settings area (tabs: the core, Video, Audio, Input)
    static const Job jobs[] = {
        RENDER_UX_JOBS
    };
    for (const auto &cv : cvs) {
        TrxCanvas want = trx_canvas_for(cv.fw, cv.fh);
        for (const Job &j : jobs) {
            ui_set_canvas(want.w, want.h);
            PictureEnv env = { EDID_ROW_MASK, 0, true, VID_SYS_PAL50 };
            CoreDesc *d = board_desc(j.src, &env);
            char cfg[128];
            snprintf(cfg, sizeof(cfg), "/usb0/cores/uxs_%s.cfg", j.core);
            Rig r(d, cfg);
            r.c.started = true; r.c.program_loaded = true;
            ui_open(d);
            for (int k = 0; k < j.n; k++) {
                go(r, j.st[k]);
                char fn[512];
                snprintf(fn, sizeof(fn), "%s/ux-%s-%s-%s.png", out, j.core, j.st[k].tag, cv.name);
                lv_obj_invalidate(lv_screen_active());          // the whole page into the picture, as the other benches do: fb is shared between jobs and LVGL repaints only what changed
                lv_timer_handler();
                if (want.w == 960) { png(fn, 2); } else { png_out(fn, want.w, want.h, 0, 0, want.w, want.h); }
            }
        }
    }
    ui_set_canvas(960, 540);
}
#endif

// ---- T228 area shots (the click dummy's pictures, Restart 2026-11-17): every area and every tab of a core (board_desc, the board's chain), at 1080p (the 960 x 540 canvas, 2x) and 480p:
// the top of each list and every further window when it is longer than its window (the last one "end"), the Library inside a folder with a file selected, and the pages the concept names (the drive list, Hotkeys, FTP
// hosts), R5's SID pages and R6's Network settings and Streams. Files mock-<core>-<area>-<tab>-<state>-<canvas>.png and mock-MANIFEST.json in `out`; a MOCK line per picture and a ROW line per row of each list.
// T239 D17: the jobs (the core, the files of its library, the pages it opens, the file to select) are a core's own build's (render.h), which calls mock_shots.
struct MockFile { const char *path; size_t n; };
struct MockPage { const char *area; const char *tab; const char *row; bool prefix; const char *slug; };
struct MockJob { const char *core; const CoreDesc *src; MockFile files[8]; int nfiles; MockPage pages[8]; int npages; const char *pick; };
struct MockShot { std::string file, core, area, area_label, tab_label, state, canvas; int tab_index; };
static std::vector<MockShot> g_mock;
static int mock_overlaps, mock_bounds;

static std::string mock_slug(const char *s)
{
    std::string o;
    for (const char *p = s; p && *p; p++) {
        unsigned char ch = (unsigned char)*p;
        if (isalnum(ch)) { o += (char)tolower(ch); } else if (!o.empty() && o.back() != '-') { o += '-'; }
    }
    while (!o.empty() && o.back() == '-') { o.pop_back(); }
    return o.empty() ? std::string("tab") : o;
}

static std::string mock_json(const std::string &s)
{
    std::string o;
    for (char ch : s) {
        if (ch == '"' || ch == '\\') { o += '\\'; o += ch; } else if ((unsigned char)ch < 0x20) { char b[8]; snprintf(b, sizeof(b), "\\u%04x", ch); o += b; } else { o += ch; }
    }
    return o;
}

static void mock_rows(Rig &r, const char *tag)
{
    for (int i = 0; i < r.m->rows(); i++) {
        std::string l, v; bool a;
        ux_rowtext(r, i, &l, &v, &a);
        printf("ROW %s %2d %s%s%s%s\n", tag, i, r.m->heading(i) ? "[H] " : "", l.c_str(), v.empty() ? "" : " | ", v.c_str());
    }
}

static void mock_shot(Rig &r, const char *out, const char *core, const char *cv, int fw, int fh, int tab_index, const char *tab_label, const std::string &slug,
                      const char *state)
{
    const MenuTree &tr = r.m->tree();
    int a = r.m->area();
    const char *key = a >= 0 && a < tr.nareas ? tr.a[a].key : "F?";
    const char *alabel = a >= 0 && a < tr.nareas && tr.a[a].name ? tr.a[a].name : "";
    char base[300], fn[800], what[340];
    snprintf(base, sizeof(base), "mock-%s-%s-%s-%s-%s.png", core, key, slug.c_str(), state, cv);
    snprintf(fn, sizeof(fn), "%s/%s", out, base);
    snprintf(what, sizeof(what), "mock %s %s %s %s %s", core, key, slug.c_str(), state, cv);
    ui_menu_render(*r.m);
    lv_timer_handler();
    lv_obj_invalidate(lv_screen_active());          // the whole page into the picture: fb is shared between the rigs and LVGL repaints only what changed
    lv_timer_handler();
    if (fw == 960) { png(fn, 2); } else { png_out(fn, fw, fh, 0, 0, fw, fh); }
    mock_overlaps += txt_overlaps(what);
    mock_bounds += view_bounds(what, fw, fh);
    UiListProbe p;
    bool lp = ui_list_probe(&p);
    printf("MOCK %s %s %s tab %d \"%s\" %s: tab \"%s\", %d rows, window first %d, selected %d, paged %d\n", core, cv, key, tab_index, tab_label, state,
           r.m->tab_name(), r.m->rows(), lp ? p.first : -1, r.m->selected(), r.m->paged() ? 1 : 0);
    g_mock.push_back({ base, core, key, alabel, tab_label, state, cv, tab_index });
}

// The windows of a list longer than its window, after its first picture: KEY_DOWN moves the selection one row and the window follows it; a window is shot
// when it has moved on to the last three rows of the one shot before, so no row is left out ("p2", "p3", ...), and the window with the last row is `endname`.
// A list the probe does not read (a layout of its own) gets its end as KEY_END leaves it.
static void mock_windows(Rig &r, const char *out, const char *core, const char *cv, int fw, int fh, int ti, const char *tl, const std::string &slug,
                         const char *prefix, const char *endname)
{
    UiListProbe p;
    if (!ui_list_probe(&p)) {
        r.m->key(KEY_END);
        mock_shot(r, out, core, cv, fw, fh, ti, tl, slug, endname);
        return;
    }
    int shot_first = p.first, shot_n = p.nrows, cur = p.first, sel = r.m->selected(), n = 0;
    bool end_shot = false;
    for (int k = 0; k < 200; k++) {
        r.m->key(KEY_DOWN);
        ui_menu_render(*r.m); lv_timer_handler();
        if (!ui_list_probe(&p)) { break; }
        bool at_end = r.m->selected() == sel || r.m->selected() >= r.m->rows() - 1;
        sel = r.m->selected();
        cur = p.first;
        if (at_end) {
            if (cur != shot_first) { mock_shot(r, out, core, cv, fw, fh, ti, tl, slug, endname); end_shot = true; }
            break;
        }
        if (cur >= shot_first + shot_n - 3) {
            char st[32];
            snprintf(st, sizeof(st), "%sp%d", prefix, n + 2);
            mock_shot(r, out, core, cv, fw, fh, ti, tl, slug, st);
            n++;
            shot_first = cur;
            shot_n = p.nrows;
        }
    }
    if (!end_shot && n > 0) {                                       // the last window shot is the end: its file and its manifest entry say so
        MockShot &s = g_mock.back();
        char base[300];
        snprintf(base, sizeof(base), "mock-%s-%s-%s-%s-%s.png", core, s.area.c_str(), slug.c_str(), endname, cv);
        rename((std::string(out) + "/" + s.file).c_str(), (std::string(out) + "/" + base).c_str());
        printf("MOCK renamed %s -> %s\n", s.file.c_str(), base);
        s.file = base;
        s.state = endname;
    } else if (!end_shot) {
        r.m->key(KEY_END);
        mock_shot(r, out, core, cv, fw, fh, ti, tl, slug, endname);
    }
}

static int mock_find_row(Rig &r, const char *label, bool prefix)
{
    for (int i = 0; i < r.m->rows(); i++) {
        std::string l, v; bool a;
        if (r.m->heading(i)) {
            continue;                                          // a heading of the same name (F7 HOTKEYS) is not the row that opens the page
        }
        ux_rowtext(r, i, &l, &v, &a);
        if (prefix ? !strncmp(l.c_str(), label, strlen(label)) : l == label) { return i; }
    }
    return -1;
}

static void mock_shots(const char *out, const MockJob *jobs, int njobs)
{
    static const struct { const char *name; int fw, fh; } cvs[] = { { "1080p", 1920, 1080 }, { "480p", 640, 480 } };
    for (const auto &cv : cvs) {
        TrxCanvas want = trx_canvas_for(cv.fw, cv.fh);
        for (int ji = 0; ji < njobs; ji++) {
            const MockJob &j = jobs[ji];
            ui_set_canvas(want.w, want.h);
            PictureEnv env = { EDID_ROW_MASK, 0, true, VID_SYS_PAL50 };
            CoreDesc *d = board_desc(j.src, &env);
            char cfg[128];
            snprintf(cfg, sizeof(cfg), "/usb0/cores/mock_%s_%s.cfg", j.core, cv.name);
            Rig r(d, cfg);
            for (int f = 0; f < j.nfiles; f++) { r.fs.put_size(j.files[f].path, j.files[f].n); }
            r.c.started = true;
            r.c.program_loaded = true;
            ui_open(d);
            const MenuTree &tr = r.m->tree();
            bool seen[MENU_AREAS_MAX][MENU_TABS_MAX] = {};
            for (int ak = 0; ak < 8; ak++) {
                char fk[4];
                snprintf(fk, sizeof(fk), "F%d", ak + 1);
                for (int tk = 0; tk <= 9; tk++) {
                    r.m->open(); ui_menu_forget_rows();
                    r.m->key(FKEYS[ak]);
                    if (tk) { r.m->key('0' + tk); }
                    int a = r.m->area(), b = r.m->tab();
                    if (a < 0 || a >= tr.nareas || a >= MENU_AREAS_MAX || strcmp(tr.a[a].key, fk) || b < 0 || b >= tr.a[a].ntabs || tr.a[a].tabs[b].page || seen[a][b]) {
                        continue;
                    }
                    seen[a][b] = true;
                    ui_menu_render(*r.m); lv_timer_handler();
                    const char *tl = tr.a[a].tabs[b].name ? tr.a[a].tabs[b].name : "";
                    int ti = ui_shell_tab(*r.m) + 1;
                    std::string slug = mock_slug(tl);
                    char tag[96];
                    snprintf(tag, sizeof(tag), "%s %s %s/%s", j.core, cv.name, fk, slug.c_str());
                    mock_shot(r, out, j.core, cv.name, want.w, want.h, ti, tl, slug, "top");
                    if (!strcmp(cv.name, "1080p")) { mock_rows(r, tag); }
                    if (r.m->paged()) {
                        mock_windows(r, out, j.core, cv.name, want.w, want.h, ti, tl, slug, "", "end");
                    }
                    auto back_to_tab = [&]() {
                        r.m->open(); ui_menu_forget_rows();
                        r.m->key(FKEYS[ak]);
                        if (tk) { r.m->key('0' + tk); }
                        ui_menu_render(*r.m); lv_timer_handler();
                        return r.m->area() == a && r.m->tab() == b;
                    };
                    if (!strcmp(fk, "F3") && slug == "browse" && back_to_tab()) {             // the Library inside a folder: the media level first, then usb0, then games
                        int u = mock_find_row(r, "usb0", true);
                        if (u < 0) { u = mock_find_row(r, "USB", true); }
                        if (u < 0) { u = 0; }
                        select_row(r, u);
                        r.m->key(KEY_RETURN);
                        ui_menu_render(*r.m); lv_timer_handler();
                        int g = find_dir_row(r, "games");
                        if (g >= 0) { select_row(r, g); r.m->key(KEY_RETURN); ui_menu_render(*r.m); lv_timer_handler(); }
                        int fr = mock_find_row(r, j.pick, true);
                        if (fr >= 0) { select_row(r, fr); }
                        printf("MOCK %s %s F3 folder: usb0 row %d, games row %d, %s row %d\n", j.core, cv.name, u, g, j.pick, fr);
                        mock_shot(r, out, j.core, cv.name, want.w, want.h, ti, tl, slug, "folder");
                        if (!strcmp(cv.name, "1080p")) { std::string t2 = std::string(tag) + "/folder"; mock_rows(r, t2.c_str()); }
                    }
                    for (int pi = 0; pi < j.npages; pi++) {
                        const MockPage &pg = j.pages[pi];
                        if (strcmp(pg.area, fk) || !tr.a[a].tabs[b].id || strcmp(pg.tab, tr.a[a].tabs[b].id) || !back_to_tab()) {
                            continue;
                        }
                        int row = mock_find_row(r, pg.row, pg.prefix);
                        if (row < 0) {
                            printf("MOCK %s %s %s: no row \"%s\" on tab %s, no page picture\n", j.core, cv.name, fk, pg.row, pg.tab);
                            CHECK(row >= 0);
                            continue;
                        }
                        select_row(r, row);
                        r.m->key(KEY_RETURN);
                        ui_menu_render(*r.m); lv_timer_handler();
                        int pa = r.m->area(), pt = r.m->tab();
                        bool is_page = pa == a && pt >= 0 && pt < tr.a[pa].ntabs && tr.a[pa].tabs[pt].page;
                        printf("MOCK %s %s %s: RETURN on \"%s\" (row %d) opens tab %d \"%s\"%s\n", j.core, cv.name, fk, pg.row, row, pt, r.m->tab_name(), is_page ? " (a page)" : " - NOT A PAGE");
                        CHECK(is_page);
                        const char *pl = r.m->tab_name() ? r.m->tab_name() : pg.row;
                        mock_shot(r, out, j.core, cv.name, want.w, want.h, ti, pl, pg.slug, "page");
                        if (!strcmp(cv.name, "1080p")) { std::string t2 = std::string(tag) + "/" + pg.slug; mock_rows(r, t2.c_str()); }
                        if (r.m->paged()) {
                            mock_windows(r, out, j.core, cv.name, want.w, want.h, ti, pl, pg.slug, "page-", "page-end");
                        }
                    }
                }
            }
        }
    }
    ui_set_canvas(960, 540);
    char mf[600];
    snprintf(mf, sizeof(mf), "%s/mock-MANIFEST.json", out);
    FILE *f = fopen(mf, "w");
    if (f) {
        fprintf(f, "[\n");
        for (size_t i = 0; i < g_mock.size(); i++) {
            const MockShot &s = g_mock[i];
            fprintf(f, "  {\"file\": \"%s\", \"core\": \"%s\", \"area\": \"%s\", \"area_label\": \"%s\", \"tab_index\": %d, \"tab_label\": \"%s\", \"state\": \"%s\", \"canvas\": \"%s\"}%s\n",
                    mock_json(s.file).c_str(), mock_json(s.core).c_str(), mock_json(s.area).c_str(), mock_json(s.area_label).c_str(), s.tab_index,
                    mock_json(s.tab_label).c_str(), mock_json(s.state).c_str(), mock_json(s.canvas).c_str(), i + 1 < g_mock.size() ? "," : "");
        }
        fprintf(f, "]\n");
        fclose(f);
    }
    printf("MOCK %zu pictures, %d text overlaps, %d objects outside or cut; manifest %s\n", g_mock.size(), mock_overlaps, mock_bounds, mf);
}


// ---- T187 D5 fixtures: the Picture page on a screen that names 6, 4, 1 modes, none (no EDID) and a corrupt EDID -------------------------------------------------------
// The same table as the host bench (tests/hostapp/render/render.cc, pmfix). A PAL machine: the 50 Hz family and the PC rows. The EDID goes through the functions the board runs
// (video_modes_offered, edid_parse); the page is reached by the person's keys (F5 Video, the Picture row, RETURN).
static int g_pm_applies;
void video_apply(int, int) { g_pm_applies++; }
bool video_apply_gateware(int, int) { g_pm_applies++; return true; }
static void pm_make_edid(uint8_t *e, int *len, const uint8_t *vics, int nv, unsigned pc, bool bad)
{
    memset(e, 0, 256);
    static const uint8_t hdr[8] = { 0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x00 };
    memcpy(e, hdr, 8);
    if (pc & 1) { e[35] |= 0x01; }
    if (pc & 2) { e[36] |= 0x08; }
    for (int i = 0; i < 8; i++) { e[38 + 2 * i] = 0x01; e[39 + 2 * i] = 0x01; }
    if (pc & 4) { e[38] = (uint8_t)(1280 / 8 - 31); e[39] = (uint8_t)(2 << 6); }       // 1280 x 1024 (5:4), 60 Hz
    e[126] = nv ? 1 : 0;
    unsigned t = 0;
    for (int i = 0; i < 127; i++) { t += e[i]; }
    e[127] = (uint8_t)(0x100 - (t & 0xFF));
    if (bad) { e[127] ^= 0x5A; }
    *len = 128;
    if (nv) {
        uint8_t *x = e + 128;
        x[0] = 0x02; x[1] = 0x03;
        int q = 4;
        x[q++] = (uint8_t)((2 << 5) | nv);
        for (int i = 0; i < nv; i++) { x[q++] = vics[i]; }
        x[2] = (uint8_t)q;
        unsigned u = 0;
        for (int i = 0; i < 127; i++) { u += x[i]; }
        x[127] = (uint8_t)(0x100 - (u & 0xFF));
        *len = 256;
    }
}
// T259 D12, T235 D4: the page lists "Default from Host", "Default from EDID" and the resolutions the screen names (no rate in the choice), each resolution once; the rate of a row is the table row of the machine's
// family when the screen names it (a PC mode has only a 60 Hz row). `host_h` / `edid_h`: the resolution the two defaults ask for (the mode the host handed over; the screen's native one, else its best);
// `nat` the native row, `info` the foot line. The names and the rates are the app's own reading of the fixture's EDID (video_modes_offered, tested on its own terms in tests/coreapp/test_edid.cc).
#define PM_RATE " The rate follows the System Mode: PAL 50 Hz."
#define PM_RATE_ONLY "The rate follows the System Mode: PAL 50 Hz."      // the rows that keep their own rate follow it, named from the rows (T259 D12)
struct PmFx { const char *name; uint8_t vics[3]; int nv; unsigned pc; bool bad, none; unsigned nat; int autohdmi; int edid_h; const char *info; };
static unsigned pm_row_dhz(int row)
{
    const EdidRow *er = edid_row(row);
    if (!er) {
        return row >= 3 && row <= 5 ? 500 : 0;       // T316 P4: rows 3-5 (the PC modes at 50 Hz) are not in the host's table; a core's table runs them at 50.000 Hz (tools/hdmi_modes.py)
    }
    uint64_t tot = (uint64_t)er->htotal * er->vtotal;
    return (unsigned)(((uint64_t)er->pixel_hz * 10 + tot / 2) / tot);
}
static void pm_page_case(const char *out, const CoreDesc *src, const char *core, const PmFx &f)
{
    // the frame is the mode's: picture_start puts it up as the board does (576p 720 x 576, 720p 1280 x 720, 1080p 1920 x 1080); the canvas in it is trx_canvas_for's
    int fw = f.autohdmi == VID_HDMI_480_576 ? 720 : f.autohdmi == VID_HDMI_720P ? 1280 : 1920, fh = f.autohdmi == VID_HDMI_480_576 ? 576 : f.autohdmi == VID_HDMI_720P ? 720 : 1080;
    const char *shell = f.autohdmi == VID_HDMI_480_576 ? "576p" : f.autohdmi == VID_HDMI_720P ? "720p" : "1080p";
    char p[512], what[160];
    uint8_t edid[256];
    int len = 0;
    if (f.none) { memset(edid, 0, sizeof(edid)); } else { pm_make_edid(edid, &len, f.vics, f.nv, f.pc, f.bad); }
    EdidInfo ei;
    PictureEnv env = { video_modes_offered(edid, len), 0, true, VID_SYS_PAL50 };
    bool edid_ok = len > 0 && edid_parse(edid, len, &ei);                // as picture_env_read: the flag "no or corrupt EDID" apart from the mask (T235 §5)
    env.no_edid = !edid_ok;
    env.native = edid_ok ? (uint16_t)(ei.native & env.mask) : 0;
    TrxCanvas want = trx_canvas_for(fw, fh);
    CoreDesc *d = board_desc(src, &env);
    snprintf(p, sizeof(p), "/usb0/cores/pmfx_%s_%s.cfg", core, f.name);
    Rig r(d, p);
    r.c.started = true; r.c.program_loaded = true;
    ui_open(d);
    picture_start(&r.c, VID_SYS_PAL50, f.autohdmi);
    r.vid->init();
    CHECK(trx_canvas_w() == want.w && trx_canvas_h() == want.h);
    r.m->open();
    r.m->key(KEY_F5); r.m->key('2');
    int row = -1;
    for (int i = 0; i < r.m->rows(); i++) { std::string l, v; bool a; ux_rowtext(r, i, &l, &v, &a); if (l == "Picture") { row = i; } }
    snprintf(what, sizeof(what), "%s %s %s", core, f.name, shell);
    CHECK(row >= 0);
    if (row < 0) { return; }
    select_row(r, row);
    g_pm_applies = 0;
    r.m->key(KEY_RIGHT); r.m->key(KEY_LEFT);                            // 7: the closed row is no stepper
    CHECK(g_pm_applies == 0 && !picture_confirm_pending());
    r.m->key(KEY_RETURN);
    ui_menu_render(*r.m); lv_timer_handler();
    CHECK(std::string(r.m->title()) == "Picture" && r.m->selected() == 0);
    uint16_t pmask = env.mask;                                           // what the app lists: a mask that names nothing is the television rows
    int lst[VID_HDMI_COUNT];
    int nl = video_modes_hdmi_list(pmask, VID_SYS_PAL50, lst);
    if (nl == 0) { pmask = EDID_LIST_NONE; nl = video_modes_hdmi_list(pmask, VID_SYS_PAL50, lst); }
    // T316 D2: a core that opted into its gateware's table (CoreDesc::picture_rows, the Amiga cores) lists every resolution of the table in the machine's family where the
    // table has it, else at 60 Hz; the screen's EDID only marks rows ("EDID"), and the foot says so. The rows: the table's, in resolution order.
    PictureModes pmq;
    picture_modes(&r.c, &pmq);
    const bool table = pmq.table;
    const uint16_t tbl = (uint16_t)(d->picture_rows & 0x0FFFu);
    const bool no_names = env.no_edid || pmask == EDID_LIST_NONE;       // as picture.cc g_no_edid: no EDID, a corrupt one, or none of the rows named
    const uint16_t named = no_names ? 0 : pmask;
    int trow_of[VID_HDMI_COUNT];
    std::string info = f.info;
    if (table) {
        nl = 0;
        std::vector<std::string> other;
        for (int h = 0; h < VID_HDMI_COUNT; h++) {
            const int rr = (tbl >> h) & 1u ? h : (tbl >> (6 + h)) & 1u ? 6 + h : -1;
            if (rr < 0) { continue; }
            lst[nl] = h;
            trow_of[nl++] = rr;
            if (rr >= 6) { other.push_back(video_hdmi_name(h)); }
        }
        info = no_names ? "The screen did not name its modes." : "EDID marks the modes your screen names.";
        info += PM_RATE;
        if (!other.empty()) {
            std::string names;
            for (size_t k = 0; k < other.size(); k++) { names += (k == 0 ? "" : k + 1 == other.size() ? " and " : ", ") + other[k]; }
            info += " " + names + (other.size() == 1 ? " runs" : " run") + " at 60 Hz.";
        }
    }
    const int nrows = PIC_DEFAULT_ROWS + nl;
    CHECK(r.m->rows() == nrows);                                        // the two defaults and the resolutions
    UXCHECK(!strcmp(r.m->status(), info.c_str()), "%s: the foot says \"%s\", expected \"%s\"", what, r.m->status(), info.c_str());   // 6: the rate follows the System Mode, which rows keep their own rate
    char leg[120];
    r.m->footer_legend(leg, sizeof(leg));
    CHECK(strstr(leg, "RETURN  USE THIS MODE") && strstr(leg, "BROWSE"));  // the key bar
    CHECK(!r.m->toast_text()[0]);                                       // R2: no chip over the question that is not there yet
    int nnow = 0;
    for (int i = 0; i < r.m->rows() && i < nrows; i++) {                // 1: the defaults, then the resolutions in order; the rate of the row's own clock; native from the EDID; Default from Host is the choice: one "now" (T187 D9)
        std::string l, v; bool a;
        ux_rowtext(r, i, &l, &v, &a);
        int hdmi = i == 0 ? f.autohdmi : i == 1 ? f.edid_h : lst[i - PIC_DEFAULT_ROWS];
        int row = 0;
        if (table && i >= PIC_DEFAULT_ROWS) { row = trow_of[i - PIC_DEFAULT_ROWS]; }
        else if (!video_modes_resolve(i < PIC_DEFAULT_ROWS ? (uint16_t)EDID_ROW_MASK : pmask, VID_SYS_PAL50, hdmi, &row)) { row = hdmi; }
        const char *pn = hdmi == VID_HDMI_480_576 ? "576p" : video_hdmi_name(hdmi);              // T259 D12: PAL 50 Hz: the one row is 576p
        if (i == 0) { CHECK(l == std::string("Default from Host (") + pn + ")"); }
        else if (i == 1) { CHECK(l == std::string("Default from EDID (") + pn + ")"); }
        else { CHECK(l == pn); }
        unsigned dh = pm_row_dhz(row);
        bool nat = (f.nat >> row) & 1, now = i == 0;
        char ex[64];
        const bool nm = table && i >= PIC_DEFAULT_ROWS && ((named >> row) & 1u);   // T316 D2: the mark of a table row the screen names
        snprintf(ex, sizeof(ex), "%s%s%s%s%s%s%u.%u Hz", now ? "now" : "", now && nat ? " " : "", nat ? "native" : "", (now || nat) && nm ? " " : "", nm ? "EDID" : "",
                 (now || nat || nm) ? "   " : "", dh / 10, dh % 10);
        UXCHECK(v == ex, "%s: row %d says \"%s\", expected \"%s\"", what, i, v.c_str(), ex);
        nnow += v.find("now") != std::string::npos;
    }
    CHECK(nnow == 1 && r.m->selected() == 0);                           // D9: one mark, on the chosen row (Default from Host); the cursor opened on it
    for (int i = 0; i < nrows; i++) {                                   // 2, 3: every cursor position: the page lies inside the canvas, nothing is cut
        select_row(r, i);
        char w2[200];
        snprintf(w2, sizeof(w2), "%s cursor %d", what, i);
        CHECK(view_bounds(w2, want.w, want.h) == 0);
    }
    select_row(r, 0);
    for (int i = 0; i < nrows; i++) { r.m->key(KEY_DOWN); }             // 4: browsing applies nothing
    for (int i = 0; i < nrows; i++) { r.m->key(KEY_UP); }
    CHECK(g_pm_applies == 0 && !picture_confirm_pending() && r.st->value(picture_index(d)) == 0);
    ui_menu_render(*r.m); lv_timer_handler();
    lv_obj_invalidate(lv_screen_active()); lv_timer_handler();
    snprintf(p, sizeof(p), "%s/pm-%s-%s-%s.png", out, core, f.name, shell);
    { PxRec::Pl g = r.px.place.empty() ? PxRec::Pl{ 32, 114, 960, 540 } : r.px.place.back(); png_out(p, fw, fh, g.x, g.y, g.w, g.h); }
    int autorow = 0;                                                    // the row Default from Host runs: the mode the host handed over
    if (!video_modes_resolve(pmask, VID_SYS_PAL50, f.autohdmi, &autorow)) { autorow = f.autohdmi; }
    if (table) { autorow = (tbl >> f.autohdmi) & 1u ? f.autohdmi : 6 + f.autohdmi; }    // T316 D2: the previous mode is named by the table's row
    int trow = -1;                                                      // the first resolution that is not the mode in force
    for (int i = 0; i < nl; i++) { if (lst[i] != f.autohdmi) { trow = PIC_DEFAULT_ROWS + i; break; } }
    if (trow < 0) {                                                     // one resolution only, the mode in force: both defaults ask for it, so there is nothing to apply
        CHECK(nl == 1);
        r.m->key(KEY_LEFT);
        r.m->key(KEY_ESCAPE);
        CHECK(g_pm_applies == 0);
        return;
    }
    select_row(r, trow);
    r.m->key(KEY_RETURN);                                               // 4: RETURN on a mode: one apply, the question pending
    CHECK(g_pm_applies == 1 && picture_confirm_pending());
    char nw[96], pv[96];
    picture_confirm_names(nw, sizeof(nw), pv, sizeof(pv));
    char want_now[96], want_prev[96];
    {
        int rn = 0;
        if (table) { rn = trow_of[trow - PIC_DEFAULT_ROWS]; }          // T316 D2: a table row is named with its own rate
        else if (!video_modes_resolve(EDID_ROW_MASK, VID_SYS_PAL50, lst[trow - PIC_DEFAULT_ROWS], &rn)) { rn = lst[trow - PIC_DEFAULT_ROWS]; }
        int rp = autorow;
        unsigned dn = pm_row_dhz(rn), dp = pm_row_dhz(rp);
        snprintf(want_now, sizeof(want_now), "%s, %u.%u Hz", video_hdmi_name(rn % 6), dn / 10, dn % 10);
        snprintf(want_prev, sizeof(want_prev), "%s, %u.%u Hz", video_hdmi_name(rp % 6), dp / 10, dp % 10);
    }
    CHECK(!strcmp(nw, want_now) && !strcmp(pv, want_prev));             // 5: the question names the new mode and the one that comes back
    ui_picture_question(8, nw, pv);
    lv_timer_handler();
    lv_obj_invalidate(lv_screen_active()); lv_timer_handler();
    snprintf(p, sizeof(p), "%s/pm-%s-%s-%s-question.png", out, core, f.name, shell);
    { PxRec::Pl g = r.px.place.empty() ? PxRec::Pl{ 32, 114, 960, 540 } : r.px.place.back(); png_out(p, fw, fh, g.x, g.y, g.w, g.h); }
    picture_confirm_revert();                                           // LEFT / ESC: back at once (the next service pass puts the mode back)
    picture_service(&r.c);
    CHECK(!picture_confirm_pending() && r.st->value(picture_index(d)) == 0);
    const char *res = picture_take_result();
    char want_back[120];
    snprintf(want_back, sizeof(want_back), "Picture: back to %s", want_prev);
    CHECK(res && !strcmp(res, want_back));                              // the chip after the revert names the mode that came back
    ui_message_clear();
    r.m->say(res);
    ui_menu_render(*r.m);
    CHECK(!strcmp(ui_chip_say_text(), res));                            // T187 F2: the chip holds the whole message, not its first 31 characters
    lv_timer_handler();
    r.m->key(KEY_LEFT);                                                 // the page closes, nothing more is applied
    int a1 = g_pm_applies;
    r.m->key(KEY_ESCAPE);
    CHECK(g_pm_applies == a1);
}
#if !defined(RENDER_OWN_APP) || defined(RENDER_PM_CORE)
static void pm_page_fixtures(const char *out)
{
    static const PmFx fx[] = {
        { "six",     { 17, 19, 159 }, 3, 7u, false, false, 1u << 2, 2, 2, PM_RATE_ONLY " 800 x 600, 1024 x 768 and 1280 x 1024 run at 60 Hz." },
        { "four",    { 17, 159, 0 },  2, 3u, false, false, 1u << 2, 2, 2, PM_RATE_ONLY " 800 x 600 and 1024 x 768 run at 60 Hz." },
        { "one",     { 147, 0, 0 },   1, 0u, false, false, 1u << 1, 1, 1, "Your screen offers 1 mode. Nothing changes until you pick one." PM_RATE },
        { "none",    { 0, 0, 0 },     0, 0u, false, true,  0,       0, 2, "The screen did not name its modes; the standard TV modes are listed." PM_RATE },
        { "corrupt", { 17, 19, 159 }, 3, 7u, true,  false, 0,       0, 2, "The screen did not name its modes; the standard TV modes are listed." PM_RATE },
    };
    for (const PmFx &f : fx) {
#ifdef RENDER_PM_CORE                                       // T239 D17: a core's own build names its core (render.h RENDER_PART 2)
        pm_page_case(out, RENDER_PM_CORE, f);
#else
        pm_page_case(out, &testcore::desc, "test", f);          // the shared bench: the made-up core
#endif
    }
    ui_set_canvas(960, 540);
}
#endif


#ifndef RENDER_OWN_APP
// T259 P5 D12, D13: the Analog row of every core on a gateware with the A/V port register: it starts at "from Host" and writes the host's value (boot.cfg video=, here S-Video); Off, RGB and S-Video
// write 0, 1, 2 to the register; going back to "from Host" writes the host's value again.
static int g_av_written = -1;
bool video_set_av_gateware(int mode) { g_av_written = mode; return true; }
static int g_avcol_written = -1;
bool video_set_av_colour_gateware(int col) { g_avcol_written = col; return true; }   // T259 D32
static void analog_menu(const char *out)
{
    PictureEnv env = { EDID_ROW_MASK, 0, true, VID_SYS_PAL50 };
    env.av = true;
    CoreDesc *d = board_desc(&testcore::desc, &env);
    Rig r(d, "/usb0/cores/analog_t259.cfg");
    r.fs.put_text("/Flash/boot.cfg", "countdown=5\nautostart_s=5\ndirect=1\ndefault=0\nvideo=-1,-1,2\n");
    r.c.started = true; r.c.program_loaded = true;
    ui_open(d);
    int ai = analog_index(d);
    CHECK(ai >= 0 && d->settings[ai].nvalues == 4 && d->settings[ai].def == 0);
    CHECK(!strcmp(d->settings[ai].values[0], "from Host") && !strcmp(d->settings[ai].values[1], "Off") && !strcmp(d->settings[ai].values[2], "RGB") && !strcmp(d->settings[ai].values[3], "S-Video"));
    g_av_written = -1;
    picture_start(&r.c, VID_SYS_PAL50, VID_HDMI_1080P);
    r.vid->init();
    CHECK(g_av_written == 2);                                           // D13: it starts at from Host, which is the host's S-Video; written at the start, not only when the row is changed (a large core's own bitstream powers up in RGB)
    {   // a stored choice is written at the start too: Off
        Rig o(d, "/usb0/cores/analog_t259_off.cfg");
        o.c.started = true; o.c.program_loaded = true;
        CHECK(o.st->set(ai, 1));
        g_av_written = -1;
        picture_start(&o.c, VID_SYS_PAL50, VID_HDMI_1080P);
        CHECK(g_av_written == 0);
    }
    r.m->open();
    r.m->key(KEY_F5); r.m->key('2');
    int row = -1;
    for (int i = 0; i < r.m->rows(); i++) { std::string l, v; bool a; ux_rowtext(r, i, &l, &v, &a); if (l == "Analog") { row = i; CHECK(v.find("from Host") != std::string::npos); } }
    CHECK(row >= 0);
    if (row < 0) { return; }
    select_row(r, row);
    static const struct { const char *text; int wrote; } step[] = { { "Off", 0 }, { "RGB", 1 }, { "S-Video", 2 } };
    for (const auto &st : step) {
        r.m->key(KEY_RIGHT);
        std::string l, v; bool a;
        ux_rowtext(r, row, &l, &v, &a);
        UXCHECK(v.find(st.text) != std::string::npos && g_av_written == st.wrote, "Analog: expected %s written as %d, row says \"%s\", wrote %d", st.text, st.wrote, v.c_str(), g_av_written);
    }
    r.m->key(KEY_LEFT); r.m->key(KEY_LEFT);                              // S-Video, RGB, Off ...
    g_av_written = -1;
    r.m->key(KEY_LEFT);                                                  // ... from Host: back at the start, the host's value written again
    CHECK(g_av_written == 2);
    r.fs.put_text("/Flash/boot.cfg", "video=-1,-1,0\n");                // the host's row was switched Off meanwhile: from Host reads it again
    r.m->key(KEY_RIGHT);
    g_av_written = -1;
    r.m->key(KEY_LEFT);
    CHECK(g_av_written == 0);
    {   // a boot.cfg above 8 KiB (the host's buffer is BOOT_TEXT_MAX): the line is read, not lost to a failed load
        std::string big = "video=-1,-1,2\n";
        while (big.size() < 8300) { big += "# " + std::string(200, 'x') + "\n"; }
        CHECK(big.size() > 8192 && big.size() <= BOOT_TEXT_MAX);
        r.fs.put_text("/Flash/boot.cfg", big);
        r.m->key(KEY_RIGHT);
        g_av_written = -1;
        r.m->key(KEY_LEFT);
        CHECK(g_av_written == 2);
    }
    ui_menu_render(*r.m); lv_timer_handler();
    lv_obj_invalidate(lv_screen_active()); lv_timer_handler();
    char p[512];
    snprintf(p, sizeof(p), "%s/analog-video-page.png", out);
    { PxRec::Pl g = r.px.place.empty() ? PxRec::Pl{ 32, 114, 960, 540 } : r.px.place.back(); png_out(p, 1920, 1080, g.x, g.y, g.w, g.h); }
}
// T259 D32: the A/V colour row, after Analog, only where the gateware has the setting (env->av_col: the status flag, no core name): Auto, NTSC, PAL, default Auto, written at the start
// and at every change; a gateware with the A/V register but without the setting (the C128, the C64SCPU) gets no row and writes nothing.
static void avcol_menu(void)
{
    PictureEnv env = { EDID_ROW_MASK, 0, true, VID_SYS_PAL50 };
    env.av = true;
    {   // the register without the colour setting: Analog yes, A/V colour no
        CoreDesc *d = board_desc(&testcore::desc, &env);
        CHECK(analog_index(d) >= 0 && avcol_index(d) < 0);
    }
    env.av_col = true;
    CoreDesc *d = board_desc(&testcore::desc, &env);
    Rig r(d, "/usb0/cores/avcol_t259.cfg");
    r.fs.put_text("/Flash/boot.cfg", "countdown=5\nautostart_s=5\ndirect=1\ndefault=0\nvideo=-1,-1,1\n");
    r.c.started = true; r.c.program_loaded = true;
    ui_open(d);
    int ci = avcol_index(d), ai = analog_index(d);
    CHECK(ci == ai + 1 && d->settings[ci].nvalues == 3 && d->settings[ci].def == 0);
    CHECK(!strcmp(d->settings[ci].key, "A/V colour") && !strcmp(d->settings[ci].values[0], "Auto") && !strcmp(d->settings[ci].values[1], "NTSC") && !strcmp(d->settings[ci].values[2], "PAL"));
    g_avcol_written = -1;
    picture_start(&r.c, VID_SYS_PAL50, VID_HDMI_1080P);
    r.vid->init();
    CHECK(g_avcol_written == 0);                                         // Auto at the start: written, a bitstream may hold the last value
    {   // a stored choice is written at the start too: PAL
        Rig o(d, "/usb0/cores/avcol_t259_pal.cfg");
        o.c.started = true; o.c.program_loaded = true;
        CHECK(o.st->set(ci, 2));
        g_avcol_written = -1;
        picture_start(&o.c, VID_SYS_PAL50, VID_HDMI_1080P);
        CHECK(g_avcol_written == 2);
    }
    r.m->open();
    r.m->key(KEY_F5); r.m->key('2');
    int row = -1;
    for (int i = 0; i < r.m->rows(); i++) { std::string l, v; bool a; ux_rowtext(r, i, &l, &v, &a); if (l == "A/V colour") { row = i; CHECK(v.find("Auto") != std::string::npos); } }
    CHECK(row >= 0);
    if (row < 0) { return; }
    select_row(r, row);
    static const struct { const char *text; int wrote; } step[] = { { "NTSC", 1 }, { "PAL", 2 } };
    for (const auto &st : step) {
        r.m->key(KEY_RIGHT);
        std::string l, v; bool a;
        ux_rowtext(r, row, &l, &v, &a);
        UXCHECK(v.find(st.text) != std::string::npos && g_avcol_written == st.wrote, "A/V colour: expected %s written as %d, row says \"%s\", wrote %d", st.text, st.wrote, v.c_str(), g_avcol_written);
    }
    r.m->key(KEY_LEFT); r.m->key(KEY_LEFT);
    CHECK(g_avcol_written == 0);                                         // back at Auto
}
#endif

#ifdef RENDER_CORE_FILE
#define RENDER_PART 3
#include RENDER_CORE_FILE
#undef RENDER_PART
#endif

int main(int argc, char **argv)
{
    const char *out = argc > 1 ? argv[1] : "/tmp/coreapp-render";
#ifdef RENDER_CORE_FIRST                                            // T239 D17: a core's own build, its cases before the shared pages (render.h)
    {
        const int rc = RENDER_CORE_FIRST(out, argc, argv);
        if (rc >= 0) {
            return rc;
        }
    }
#endif

#ifndef RENDER_OWN_APP                                              // T239 D17: the shared bench's cases on the made-up core
    row_rules();
    modes_menu(out, &testcore::desc, "test", ".tst");
#endif
#ifdef RENDER_RTC_CORE
    rtc_menu(out);
    follow_menu(out);
#endif
    ui_set_canvas(960, 540);
#ifdef RENDER_CORE_CANVAS
    RENDER_CORE_CANVAS();
#endif
    list_rules(out);
    home_rules(out);                                                // T307 D6
    ux_rules();
    ux_chrome();
    hotkey_learn(out);
#ifdef RENDER_UX_JOBS
    ux_shots(out);
#endif
#if !defined(RENDER_OWN_APP) || defined(RENDER_PM_CORE)
    pm_page_fixtures(out);
#endif
#ifndef RENDER_OWN_APP
    analog_menu(out);
    avcol_menu();
    ux_wifi(out, &testcore::desc, "test");
#endif
#ifdef RENDER_CORE_LATE
    RENDER_CORE_LATE(out);
#endif
    printf("coreapp render (%s): %d checks, %d failed\n", RENDER_APP_NAME, checks, fails);
    return fails ? 1 : 0;
}
