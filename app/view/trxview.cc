// The shared view layer (T104 D8/5.8). See trxview.h.
//
// Geometry and palette are the prototype's consts (lvgl_ui_project/globals.xml): sidebar 148, top bar 36,
// tab strip 38, footer 28, spacing 2/4/6/10/18/28, radius 2/4, and the ten colours sampled from
// trex64-dev.github.io. The fonts are the ones this build already carries (lv_conf.h): Montserrat for the
// panel skin, UNSCII for the terminal skin, so no font binary is added to the repository.
#include <ctype.h>
#include "trxview.h"
#include "trx_scheme_names.h"
#include <string.h>
#include <stdio.h>

#include "../video/trxcanvas.h"

// The canvas the frame is laid out on (T164 D10a): 960 x 540, or the mode's own size below 960 wide (the compact layout).
static int g_sw = TRX_CANVAS_FULL_W, g_sh = TRX_CANVAS_FULL_H;
#define SW g_sw
#define SH g_sh

static TrxTheme k_panel = {
    0x070a12, 0x0d1220, 0x111827, 0x273047, 0xf4f2fb, 0x9da6bd,
    0x8376ff, 0x6de7ff, 0xffc15a, 0xff7a72, 0x1c1a3f,
    &lv_font_montserrat_14, &lv_font_montserrat_14, &lv_font_montserrat_16,
    &lv_font_montserrat_16, &lv_font_montserrat_24,
    148, 36, 38, 28,
    4, 6, 10, 18, 28,
    0,                               // the concept's radius is 4 (2 for buttons); the build has LV_DRAW_SW_COMPLEX off (coreapp/src/lv_conf.h: a masked fill costs ~2 ms per 1,000 px), where a box with a radius is not drawn at all
    false,
};

// The terminal prototype: the same layout, a green monochrome palette and the pixel font.
static TrxTheme k_terminal = {
    0x050806, 0x070c08, 0x0a110c, 0x1c3324, 0xd6f5df, 0x6f9b7e,
    0x58d08b, 0x58d08b, 0xffc15a, 0xff7a72, 0x0f2015,
    &lv_font_unscii_8, &lv_font_unscii_8, &lv_font_unscii_16,
    &lv_font_unscii_16, &lv_font_unscii_16,
    148, 36, 38, 28,
    4, 6, 10, 18, 28,
    0,
    true,
};

static TrxSkin g_skin = TRX_SKIN_PANEL;

void trx_skin_set(TrxSkin s) { g_skin = s; }

// The colour schemes of Gideon's "Color Scheme" item (userinterface.cc `colors`): the panel skin's eleven colours, in the order of TrxTheme (bg, surface, surface2,
// line, ink, muted, accent, ok, warn, bad, accent_soft). Scheme 1, "Ultimate Black", is the concept's own palette.
static const uint32_t k_schemes[TRX_SCHEME_COUNT][11] = {
    { 0x2b2070, 0x352879, 0x40318d, 0x5a4ab0, 0xe8e0ff, 0xb0a6e8, 0xffffff, 0x8bdc8b, 0xffd070, 0xff8080, 0x4a3da0 },     // Standard Blue
    { 0x070a12, 0x0d1220, 0x111827, 0x273047, 0xf4f2fb, 0x9da6bd, 0x8376ff, 0x6de7ff, 0xffc15a, 0xff7a72, 0x1c1a3f },     // Ultimate Black
    { 0x0a140c, 0x101e12, 0x16281a, 0x2a4a30, 0xd8f4da, 0x86b08a, 0x70e070, 0x70e0b0, 0xe8d060, 0xff7a72, 0x143018 },     // C128 Style
    { 0x10104a, 0x181860, 0x202078, 0x3c3ca0, 0xe0e0ff, 0xa0a0e0, 0x8080ff, 0x70d8ff, 0xffd060, 0xff7a72, 0x282880 },     // Commodore Blue
    { 0x1a1208, 0x251a0c, 0x30220f, 0x5a4020, 0xf6e8d0, 0xb89c70, 0xe09040, 0x90d070, 0xffc040, 0xff7a60, 0x3a2810 },     // Commodore 1
    { 0x101010, 0x1a1a1a, 0x242424, 0x404040, 0xf0f0f0, 0xa0a0a0, 0xffffff, 0x80e080, 0xffc060, 0xff7070, 0x303030 },     // Commodore 2
    { 0x1c0a10, 0x28101a, 0x341624, 0x5c2a40, 0xfae0e8, 0xc090a0, 0xe85a6a, 0x80d8a0, 0xffc060, 0xff9090, 0x40182a },     // Commodore 3
};
void trx_scheme_set(int n)
{
    if (n < 0 || n >= TRX_SCHEME_COUNT) {
        return;
    }
    const uint32_t *c = k_schemes[n];
    k_panel.bg = c[0]; k_panel.surface = c[1]; k_panel.surface2 = c[2]; k_panel.line = c[3]; k_panel.ink = c[4]; k_panel.muted = c[5];
    k_panel.accent = c[6]; k_panel.ok = c[7]; k_panel.warn = c[8]; k_panel.bad = c[9]; k_panel.accent_soft = c[10];
}
TrxSkin trx_skin(void) { return g_skin; }
const TrxTheme &trx_theme(void) { return g_skin == TRX_SKIN_TERMINAL ? k_terminal : k_panel; }

// The shell's measures of the two layouts. Compact: a narrower rail, thinner bars; the fonts stay, they are the readable ones.
static void metrics_apply(TrxTheme &t, bool compact)
{
    t.sidebar_w = compact ? 124 : 148;                  // T187 gate 1: SETTINGS and its key (and the shifted keys) fit the compact rail with a gap
    t.topbar_h = compact ? 34 : 36;
    t.tabbar_h = compact ? 34 : 38;
    t.footer_h = compact ? 26 : 28;
}

void trx_canvas_set(int w, int h)
{
    if (w <= 0 || h <= 0) {
        return;
    }
#ifdef TRX_CANVAS_FIXED                       // the bench's negative control: the old fixed 960 x 540 view, whatever the mode
    return;
#endif
    g_sw = w;
    g_sh = h;
    metrics_apply(k_panel, trx_compact());
    metrics_apply(k_terminal, trx_compact());
}
int trx_canvas_w(void) { return g_sw; }
int trx_canvas_h(void) { return g_sh; }
bool trx_compact(void) { return g_sw < TRX_CANVAS_FULL_W; }

lv_obj_t *trx_box(lv_obj_t *par, int x, int y, int w, int h, uint32_t bg, int border, uint32_t bcol,
                  uint8_t border_side)
{
    const TrxTheme &t = trx_theme();
    lv_obj_t *o = lv_obj_create(par);
    lv_obj_set_flag(o, LV_OBJ_FLAG_SCROLLABLE, false);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, w, h);
    lv_obj_set_style_pad_all(o, 0, 0);
    lv_obj_set_style_radius(o, 0, 0);
    lv_obj_set_style_bg_color(o, lv_color_hex(bg), 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(o, border, 0);
    lv_obj_set_style_border_side(o, (lv_border_side_t)border_side, 0);
    lv_obj_set_style_border_color(o, lv_color_hex(bcol ? bcol : t.line), 0);
    return o;
}

lv_obj_t *trx_txt(lv_obj_t *par, int x, int y, const char *s, const lv_font_t *f, uint32_t col, int w)
{
    lv_obj_t *l = lv_label_create(par);
    lv_label_set_text(l, s ? s : "");
    lv_obj_set_style_text_font(l, f, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(col), 0);
    if (w) {
        lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_DOTS);
        lv_obj_set_width(l, w);
    }
    lv_obj_set_pos(l, x, y);
    return l;
}

int trx_text_w(const char *s, const lv_font_t *f)
{
    if (!s || !*s) {
        return 0;
    }
    lv_point_t p;
    lv_text_get_size(&p, s, f, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    return p.x;
}

// ---- the frame ---------------------------------------------------------------------------------------
static int g_content_w, g_content_h;

int trx_content_w(void) { return g_content_w; }
int trx_content_h(void) { return g_content_h; }

// A navigation item of the rail: the label on the left, the logical key on the right, a bar of accent
// down the left edge when it is the open area (nav_item.xml).
// Both prototypes print the rail and the tabs in capitals, whatever the label is called elsewhere. A brand keeps its spelling inside the
// capitals (T228 R18, Alex 2026-11-18: the heading reads "reDIP:SID", not "REDIP:SID").
static const char *const g_brands[] = { "reDIP:SID", 0 };

static const char *shout(const char *s)
{
    static char buf[4][40];
    static int n;
    char *b = buf[n++ & 3];
    int i = 0;
    while (s && s[i] && i < 39) {
        size_t bl = 0;
        for (int k = 0; g_brands[k] && !bl; k++) {
            size_t l = strlen(g_brands[k]);
            if (i + (int)l <= 39 && !strncmp(s + i, g_brands[k], l)) {
                bl = l;
            }
        }
        if (bl) {
            memcpy(b + i, s + i, bl);
            i += (int)bl;
            continue;
        }
        b[i] = (s[i] >= 'a' && s[i] <= 'z') ? (char)(s[i] - 32) : s[i];
        i++;
    }
    b[i] = 0;
    return b;
}

#define RAIL_GAP 4

static lv_obj_t *nav_item(lv_obj_t *par, int y, const char *label, const char *key, bool active)
{
    const TrxTheme &t = trx_theme();
    label = shout(label);
    int w = t.sidebar_w - 2 * t.space_sm;
    lv_obj_t *row = trx_box(par, t.space_sm, y, w, 17, active ? t.accent_soft : t.surface);
    if (active) {
        trx_box(row, 0, 0, 2, 17, t.accent);
    }
    int kw = trx_text_w(key, t.caption);
    trx_txt(row, t.space_sm, 2, label, t.caption, active ? t.ink : t.muted, w - kw - t.space_xs - t.space_sm - RAIL_GAP);   // a gap between the label and the key
    trx_txt(row, w - kw - t.space_xs, 2, key, t.caption, active ? t.accent : t.muted);
    return row;
}

// A tab of the strip: the number in a keycap, then the label (tab_item.xml).
static int tab_item(lv_obj_t *par, int x, int y, int n, const char *label, bool active, lv_obj_t **obj, int pad = -1)
{
    const TrxTheme &t = trx_theme();
    char num[4];
    num[0] = (char)('0' + (n % 10));
    num[1] = 0;
    label = shout(label);
    int lw = trx_text_w(label, t.caption);
    const int sp = pad < 0 ? t.space_sm : pad;                 // T352: a strip that does not fit its page is drawn with less room round each tab
    int w = 14 + t.space_xs + lw + 2 * sp;
    lv_obj_t *b = trx_box(par, x, y, w, 20, active ? t.accent_soft : t.surface2);
    lv_obj_t *cap = trx_box(b, sp, 3, 12, 14, active ? t.accent : t.line);
    trx_txt(cap, 3, 1, num, t.caption, active ? t.bg : t.muted);
    trx_txt(b, sp + 14 + t.space_xs, 3, label, t.caption, active ? t.ink : t.muted);
    if (obj) {
        *obj = b;
    }
    return w;
}

// What the frame draws, in three numbers: the parts that never change while the application runs (product, section, footer, skin, the
// route's identity), the top bar (activity word and chips: the media chip changes when a stick mounts) and the navigation (area and tab).
// A change in the first rebuilds the frame; a change in the others redraws only those parts: the top bar, two items of the rail, the
// tab strip (T104 5.11: an area key used to build the whole screen again, 518,400 px, for a rail item and a strip that changed).
static uint32_t fnv(uint32_t h, const char *p)
{
    for (; p && *p; p++) {
        h = (h ^ (uint8_t)*p) * 16777619u;
    }
    return (h ^ 0xFF) * 16777619u;                  // FNV-1a, as the browser's directory check uses
}

static uint32_t static_key(const TrxShellInfo &i, const TrxRoute &r)
{
    uint32_t h = 2166136261u;
    h = fnv(h, i.product);
    h = fnv(h, i.section);
    h = fnv(h, i.footer_left);
    h = (h ^ (uint32_t)r.nareas) * 16777619u;
    h = (h ^ (uint32_t)(uintptr_t)r.areas) * 16777619u;
    for (int a = 0; a < r.nareas && a < TRX_AREAS_MAX; a++) {       // the same array can hold another route (a core's name, its tabs): the rail and the strip show these texts
        h = fnv(h, r.areas[a].key);
        h = fnv(h, r.areas[a].title);
        for (int k = 0; k < r.areas[a].ntabs && k < TRX_TABS_MAX; k++) {
            h = fnv(h, r.areas[a].tabs[k].title);
        }
    }
    h = (h ^ (uint32_t)r.app_mode) * 16777619u;
    h = (h ^ (uint32_t)trx_skin()) * 16777619u;
    if (i.host) {                                   // the host's variant: its rail width and the canvas it is laid out on
        h = (h ^ (uint32_t)i.host->nav_w) * 16777619u;
        h = (h ^ (uint32_t)SW) * 16777619u;
        h = (h ^ (uint32_t)SH) * 16777619u;
        h = (h ^ 0x4F57u) * 16777619u;
    }
    return h;
}

static uint32_t top_key(const TrxShellInfo &i)
{
    uint32_t h = 2166136261u;
    h = fnv(h, i.activity);
    for (int k = 0; k < i.nchips && k < TRX_CHIPS_MAX; k++) {
        h = fnv(h, i.chips[k].label);
    }
    if (i.host) {
        for (int k = 0; k < i.host->nchips && k < TRX_HOST_CHIPS_MAX; k++) {
            h = fnv(h, i.host->chips[k].label);
            h = (h ^ (uint32_t)i.host->chips[k].ok) * 16777619u;
        }
    }
    return h;
}

static lv_obj_t *g_content, *g_top, *g_rail, *g_strip;
static lv_obj_t *g_nav[TRX_AREAS_MAX], *g_tabw[TRX_TABS_MAX];
static int g_nav_y[TRX_AREAS_MAX], g_tab_x[TRX_TABS_MAX];
static int g_strip_w;                  // the strip's width (the bench checks the tabs end inside it)
static uint32_t g_k_static, g_k_top, g_k_foot;
static lv_obj_t *g_foot_lbl;
static int g_area = -2, g_tab = -2;
static bool g_has_strip;
static lv_obj_t *g_frame_scr;
static uint32_t g_frames, g_partials;

uint32_t trx_shell_frames(void) { return g_frames; }
uint32_t trx_shell_partials(void) { return g_partials; }

void trx_shell_forget(void)
{
    g_content = 0;
    g_frame_scr = 0;
    g_k_static = 0;
}

static bool route_has_strip(const TrxRoute &route, int area)
{
    return area >= 0 && area < route.nareas && route.areas[area].ntabs;
}

// ---- the host application's frame (T239.6 row 0) ---------------------------------------------------------------------------
// Geometry, colours and fonts are the host's own (hostui.cc had them as box()/txt() calls): top bar 40 / 34 px, rail 170 px (compact: the caller's
// width), items 38 px at a pitch of 42, foot 30 / 40 px. The core application never gets here: TrxShellInfo::host is null for it.
static const TrxHostLook *g_host;
static lv_obj_t *g_chips_box;
#define H_TITLE (&lv_font_montserrat_24)
#define H_TEXT  (&lv_font_montserrat_16)
#define H_SMALL (&lv_font_montserrat_14)
static int host_top_h(void) { return trx_compact() ? 34 : 40; }
static int host_foot_h(void) { return trx_compact() ? 40 : 30; }
static int host_nav_w(const TrxShellInfo &i) { return trx_compact() ? i.host->nav_w : 170; }

lv_obj_t *trx_host_nav_item(int i) { return g_host && g_content && i >= 0 && i < TRX_AREAS_MAX ? g_nav[i] : 0; }
lv_obj_t *trx_host_chips_box(void) { return g_host && g_content ? g_chips_box : 0; }
lv_obj_t *trx_host_foot_label(void) { return g_host && g_content ? g_foot_lbl : 0; }

static void host_chips(const TrxShellInfo &info)
{
    const TrxTheme &t = trx_theme();
    lv_obj_clean(g_chips_box);
    int xr = trx_compact() ? SW - 130 : 770;                        // the holder's width: the chips are right aligned in it
    for (int i = 0; i < info.host->nchips && i < TRX_HOST_CHIPS_MAX; i++) {
        const char *s = info.host->chips[i].label ? info.host->chips[i].label : "";
        int w = trx_text_w(s, H_SMALL) + 18;
        if (xr - w < 0) {
            continue;                                               // not enough room left in the holder (a narrow canvas): the chip is left out
        }
        lv_obj_t *c = trx_box(g_chips_box, xr - w, trx_compact() ? 5 : 8, w, 24, t.surface2, 1);
        lv_obj_t *l = trx_txt(c, 8, 2, s, H_SMALL, info.host->chips[i].ok ? t.ok : t.muted);
        lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_CLIP);
        lv_obj_set_width(l, trx_text_w(s, H_SMALL) + 2);
        xr -= w + 6;
    }
}

// the top bar: the product and its second word at the left, the chips' holder at the right
static void host_draw_top(lv_obj_t *top, const TrxShellInfo &info)
{
    const TrxTheme &t = trx_theme();
    bool cp = trx_compact();
    trx_box(top, 0, host_top_h() - 1, SW, 1, t.line);
    trx_txt(top, cp ? 10 : 14, cp ? 3 : 6, info.product, H_TITLE, t.ink);
    int brand_x = cp ? 10 + trx_text_w(info.product, H_TITLE) + 6 : 100;       // compact: the second word follows the measured first one, at any canvas width
    if (info.section) {
        trx_txt(top, brand_x, cp ? 7 : 10, info.section, H_TEXT, t.ok);
    }
    int cw = cp ? SW - 130 : 770;
    g_chips_box = trx_box(top, SW - cw - 10, 0, cw, host_top_h() - 1, 0);
    lv_obj_set_style_bg_opa(g_chips_box, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(g_chips_box, 0, 0);
    host_chips(info);
}

static void host_nav_style(int i, bool active)
{
    const TrxTheme &t = trx_theme();
    if (!g_nav[i]) {
        return;
    }
    lv_obj_set_style_bg_color(g_nav[i], lv_color_hex(active ? t.accent_soft : t.surface), 0);
    lv_obj_set_flag(lv_obj_get_child(g_nav[i], 0), LV_OBJ_FLAG_HIDDEN, !active);
}

// A rail item: the accent bar (hidden unless current), the key in a box, the name. Only the two items that change are restyled (host_nav_style).
static lv_obj_t *host_nav_item(lv_obj_t *par, int y, int w, const char *label, const char *key, bool active)
{
    const TrxTheme &t = trx_theme();
    bool cp = trx_compact();
    lv_obj_t *row = trx_box(par, 0, y, w, 38, active ? t.accent_soft : t.surface);
    lv_obj_t *bar = trx_box(row, 0, 0, 3, 38, t.accent);
    lv_obj_set_flag(bar, LV_OBJ_FLAG_HIDDEN, !active);
    lv_obj_t *k = trx_box(row, cp ? 8 : 14, 8, cp ? 28 : 30, 22, t.surface, 1);
    trx_txt(k, 4, 2, key, H_SMALL, t.muted);
    lv_obj_t *nl = trx_txt(row, cp ? 42 : 54, cp ? 10 : 8, label, cp ? H_SMALL : H_TEXT, t.muted, cp ? w - 42 - 1 : 0);
    if (cp) {
        lv_obj_set_height(nl, lv_font_get_line_height(H_SMALL));    // one line: the name is cut with dots before it wraps into the entry below
    }
    return row;
}

// The whole host frame on `scr`; returns the (transparent, empty) pane beside the rail, in which the host's pages sit on their own container.
static lv_obj_t *host_shell(lv_obj_t *scr, const TrxShellInfo &info, const TrxRoute &route, int area)
{
    const TrxTheme &t = trx_theme();
    int th = host_top_h(), fh = host_foot_h(), nw = host_nav_w(info);
    bool cp = trx_compact();
    g_host = info.host;
    g_top = trx_box(scr, 0, 0, SW, th, t.surface, 0);
    host_draw_top(g_top, info);

    for (int i = 0; i < TRX_AREAS_MAX; i++) {
        g_nav[i] = 0;
    }
    g_rail = trx_box(scr, 0, th, nw, SH - th - fh, t.surface, 0);
    trx_box(g_rail, nw - 1, 0, 1, SH - th - fh, t.line);
    for (int i = 0; i < route.nareas && i < TRX_AREAS_MAX; i++) {
        g_nav_y[i] = 14 + i * 42;
        g_nav[i] = host_nav_item(g_rail, g_nav_y[i], nw - 1, route.areas[i].title, route.areas[i].key, i == area);
    }
    g_strip = 0;
    g_has_strip = false;
    g_area = area;
    g_tab = 0;

    lv_obj_t *foot = trx_box(scr, 0, SH - fh, SW, fh, t.surface, 0);
    trx_box(foot, 0, 0, SW, 1, t.line);
    if (cp) {                                       // two lines: the keys of a page are not cut to fit 640 pixels
        g_foot_lbl = trx_txt(foot, 10, 4, "", H_SMALL, t.muted, SW - 20);
        lv_label_set_long_mode(g_foot_lbl, LV_LABEL_LONG_MODE_WRAP);
        lv_obj_set_height(g_foot_lbl, 2 * lv_font_get_line_height(H_SMALL));
    } else {
        g_foot_lbl = trx_txt(foot, 14, 6, "", H_SMALL, t.muted, SW - 28);
        lv_obj_set_height(g_foot_lbl, lv_font_get_line_height(H_SMALL));
        lv_obj_set_user_data(g_foot_lbl, (void *)(intptr_t)(SW - 28));
        lv_label_set_long_mode(g_foot_lbl, LV_LABEL_LONG_MODE_DOTS);
    }
    g_k_foot = 0;

    g_content_w = SW - nw;
    g_content_h = SH - th - fh;
    g_content = trx_box(scr, nw, th, g_content_w, g_content_h, 0);
    lv_obj_set_style_bg_opa(g_content, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(g_content, 0, 0);
    return g_content;
}

// the top bar: product, section, then the chips and the activity dot on the right
static void draw_top(lv_obj_t *top, const TrxShellInfo &info)
{
    const TrxTheme &t = trx_theme();
    int x = t.space_md;
    trx_txt(top, x, 9, info.product, t.heading, t.ink);
    x += trx_text_w(info.product, t.heading) + t.space_sm;
    if (info.section) {
        trx_txt(top, x, 13, info.section, t.caption, t.muted);
        x += trx_text_w(info.section, t.caption) + t.space_sm;
    }
    int rx = SW - t.space_md;
    if (info.activity) {
        int aw = trx_text_w(info.activity, t.caption);
        trx_txt(top, rx - aw, 13, info.activity, t.caption, t.muted);
        rx -= aw + t.space_sm;
        trx_box(top, rx - 4, 16, 4, 4, t.accent);
        rx -= 4 + t.space_md;
    }
    for (int i = (int)info.nchips - 1; i >= 0; i--) {
        const TrxChip &c = info.chips[i];
        if (!c.label) {
            continue;
        }
        int cw = trx_text_w(c.label, t.caption) + 2 * t.space_sm;
        if (rx - cw < x + t.space_sm) {
            continue;                               // a chip that would run into the title does not fit this canvas: it is left out, never drawn over
        }
        lv_obj_t *chip = trx_box(top, rx - cw, 8, cw, 18, t.surface2);
        trx_txt(chip, t.space_sm, 2, c.label, t.caption, c.tone ? c.tone : t.ok);
        rx -= cw + t.space_xs;
    }
}

static void draw_tab(const TrxRoute &route, int area, int i, bool active)
{
    const TrxArea &a = route.areas[area];
    if (g_tabw[i]) {
        lv_obj_delete(g_tabw[i]);
        g_tabw[i] = 0;
    }
    tab_item(g_strip, g_tab_x[i], 9, a.tabs[i].n, a.tabs[i].title, active, &g_tabw[i]);
}

// The strip of the open area: every tab, remembering where each stands so one tab can be drawn again alone.
static void draw_strip(const TrxRoute &route, int area, int tab)
{
    const TrxTheme &t = trx_theme();
    const TrxArea &a = route.areas[area];
    int tx = t.space_sm;
    for (int i = 0; i < TRX_TABS_MAX; i++) {
        g_tabw[i] = 0;
    }
    for (int i = 0; i < a.ntabs && i < TRX_TABS_MAX; i++) {
        g_tab_x[i] = tx;
        tx += tab_item(g_strip, tx, 9, a.tabs[i].n, a.tabs[i].title, i == tab, &g_tabw[i]) + t.space_xs;
    }
}

bool trx_strip_probe(int *right, int *room, int *ntabs)
{
    if (!g_content || !g_strip) {
        return false;
    }
    int r = 0, n = 0;
    for (int i = 0; i < TRX_TABS_MAX; i++) {
        if (g_tabw[i]) {
            n++;
        }
        if (g_tabw[i] && g_tab_x[i] + (int)lv_obj_get_width(g_tabw[i]) > r) {
            r = g_tab_x[i] + (int)lv_obj_get_width(g_tabw[i]);
        }
    }
    *right = r;
    *room = g_strip_w;
    *ntabs = n;
    return true;
}

// The bench's look at the rail: where the label's text ends and where the key begins, in the rail item i (false: no such item).
bool trx_nav_probe(int i, int *label_end, int *label_room, int *key_x)
{
    if (!g_content || g_host || i < 0 || i >= TRX_AREAS_MAX || !g_nav[i]) {     // the core app's rail item (label, key); the host's is another shape
        return false;
    }
    uint32_t n = lv_obj_get_child_count(g_nav[i]);
    if (n < 2) {
        return false;
    }
    lv_obj_t *lab = lv_obj_get_child(g_nav[i], (int32_t)n - 2), *key = lv_obj_get_child(g_nav[i], (int32_t)n - 1);
    lv_obj_update_layout(g_nav[i]);
    *label_end = lv_obj_get_x(lab) + trx_text_w(lv_label_get_text(lab), trx_theme().caption);
    *label_room = lv_obj_get_x(lab) + lv_obj_get_width(lab);
    *key_x = lv_obj_get_x(key);
    return true;
}

// The bench's look at the foot: the legend as drawn and how wide its text is (the line the canvas holds ends at the margin).
bool trx_foot_probe(char *txt, int n, int *text_w)
{
    if (!g_content || g_host || !g_foot_lbl) {      // the core app's foot; the host's legend is in its own font
        return false;
    }
    snprintf(txt, (size_t)n, "%s", lv_label_get_text(g_foot_lbl));
    *text_w = trx_text_w(txt, trx_theme().caption);
    return true;
}

// T299 P6: an object's rectangle on the screen (its layout brought up to date first)
static bool obj_rect(lv_obj_t *o, int *x, int *y, int *w, int *h)
{
    if (!o) {
        return false;
    }
    lv_obj_update_layout(o);
    lv_area_t a;
    lv_obj_get_coords(o, &a);
    *x = a.x1;
    *y = a.y1;
    *w = a.x2 - a.x1 + 1;
    *h = a.y2 - a.y1 + 1;
    return *w > 1 && *h > 1;
}

bool trx_nav_rect(int i, int *x, int *y, int *w, int *h)
{
    return g_content && i >= 0 && i < TRX_AREAS_MAX && obj_rect(g_nav[i], x, y, w, h);
}

bool trx_tab_rect(int i, int *x, int *y, int *w, int *h)
{
    return g_content && g_strip && i >= 0 && i < TRX_TABS_MAX && obj_rect(g_tabw[i], x, y, w, h);
}

static void draw_nav(const TrxRoute &route, int i, bool active)
{
    if (!g_rail) {
        return;                                     // an application's screens have no rail
    }
    if (g_host) {
        host_nav_style(i, active);                  // the host restyles its items in place
        return;
    }
    if (g_nav[i]) {
        lv_obj_delete(g_nav[i]);
    }
    g_nav[i] = nav_item(g_rail, g_nav_y[i], route.areas[i].title, route.areas[i].key, active);
}

// The frame stands; bring the parts up to date that differ (top bar, rail, strip) and count it.
// The legend at the foot follows the row (T104.2 UI: the uniform browser says what its keys do for the row under the cursor): its text is written in place.
static void foot_patch(const TrxShellInfo &info)
{
    uint32_t kf = fnv(2166136261u, info.footer_right);
    if (kf == g_k_foot || !g_foot_lbl) {
        return;
    }
    const TrxTheme &t = trx_theme();
    lv_label_set_text(g_foot_lbl, info.footer_right ? info.footer_right : "");
    int fw = trx_text_w(info.footer_right, t.caption);
    if (fw > SW - 2 * t.space_md) {
        fw = SW - 2 * t.space_md;                   // a legend wider than the canvas ends in dots
    }
    lv_obj_set_width(g_foot_lbl, fw > 0 ? fw : 1);
    lv_obj_set_pos(g_foot_lbl, info.footer_start ? t.space_md : SW - fw - t.space_md, 8);
    g_k_foot = kf;
}

static void frame_patch(const TrxShellInfo &info, const TrxRoute &route, int area, int tab)
{
    if (!g_host) {
        foot_patch(info);                           // the host writes its legend itself (trx_host_foot_set)
    }
    uint32_t kt = top_key(info);
    if (kt != g_k_top) {
        if (g_host) {
            host_chips(info);                       // only the holder: the brand and its line stay
        } else {
            lv_obj_clean(g_top);
            draw_top(g_top, info);
        }
        g_k_top = kt;
        g_partials++;
    }
    if (area != g_area) {
        if (g_area >= 0 && g_area < route.nareas && g_area < TRX_AREAS_MAX) {
            draw_nav(route, g_area, false);
        }
        if (area >= 0 && area < route.nareas && area < TRX_AREAS_MAX) {
            draw_nav(route, area, true);
        }
        if (g_has_strip) {
            lv_obj_clean(g_strip);
            draw_strip(route, area, tab);
        }
        g_area = area;
        g_tab = tab;
        g_partials++;
    } else if (tab != g_tab) {
        if (g_has_strip) {
            if (g_tab >= 0 && g_tab < route.areas[area].ntabs && g_tab < TRX_TABS_MAX) {
                draw_tab(route, area, g_tab, false);
            }
            if (tab >= 0 && tab < route.areas[area].ntabs && tab < TRX_TABS_MAX) {
                draw_tab(route, area, tab, true);
            }
        }
        g_tab = tab;
        g_partials++;
    }
}

// Would a call of trx_shell() keep the whole frame? Then the caller keeps the content too (its rows are written in place). A top bar
// that changed (the media chip) is redrawn here, in place, and does not make the answer "no".
bool trx_shell_same(lv_obj_t *scr, const TrxShellInfo &info, const TrxRoute &route, int area, int tab)
{
    if (!g_content || g_frame_scr != scr || g_k_static != static_key(info, route) || area != g_area || tab != g_tab ||
        route_has_strip(route, area) != g_has_strip) {
        return false;
    }
    frame_patch(info, route, area, tab);
    return true;
}

lv_obj_t *trx_shell(lv_obj_t *scr, const TrxShellInfo &info, const TrxRoute &route, int area, int tab)
{
    const TrxTheme &t = trx_theme();
    uint32_t ks = static_key(info, route);
    bool strip = route_has_strip(route, area);
#ifndef TRX_SHELL_FULL_REBUILD                                  // the bench's control: every area or tab key builds the whole frame again
    if (g_content && g_frame_scr == scr && g_k_static == ks && g_has_strip == strip) {
        frame_patch(info, route, area, tab);
        if (!info.host) {                           // the host's pane holds nothing: cleaning it would invalidate the whole content area
            lv_obj_clean(g_content);                // the frame stands; only the pane is redrawn
        }
        return g_content;
    }
#endif
    g_k_static = ks;
    g_k_top = top_key(info);
    g_frame_scr = scr;
    g_frames++;
    g_host = 0;
    if (!info.host) {                               // the host cleans its screen itself (a new canvas) and keeps what lies on it at boot (the splash)
        lv_obj_clean(scr);
    }
    lv_obj_set_style_bg_color(scr, lv_color_hex(t.bg), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    if (info.host) {
        return host_shell(scr, info, route, area);
    }

    g_top = trx_box(scr, 0, 0, SW, t.topbar_h, t.bg, 1, t.line, LV_BORDER_SIDE_BOTTOM);
    draw_top(g_top, info);

    // the rail: the areas in the route's order (T228 D4), the close hint at the bottom. An application's own screens have none (T104.3 D9.1): its keys are its own.
    int body_y = t.topbar_h;
    int body_h = SH - t.topbar_h - t.footer_h;
    int sbw = route.app_mode ? 0 : t.sidebar_w;
    for (int i = 0; i < TRX_AREAS_MAX; i++) {
        g_nav[i] = 0;
    }
    g_rail = 0;
    if (!route.app_mode) {
        g_rail = trx_box(scr, 0, body_y, t.sidebar_w, body_h, t.surface, 1, t.line, LV_BORDER_SIDE_RIGHT);
        lv_obj_t *rail = g_rail;
        int y = t.space_sm;
        // T228 D4 / DC2: one list in the order of the route, no SHIFTED and no DIRECT heading
        for (int i = 0; i < route.nareas && i < TRX_AREAS_MAX; i++) {
            const TrxArea &a = route.areas[i];
            g_nav_y[i] = y;
            g_nav[i] = nav_item(rail, y, a.title, a.key, i == area);
            y += 19;
        }
        if (info.footer_left) {
            trx_txt(rail, t.space_sm, body_h - 16, info.footer_left, t.caption, t.muted);
        }
    }

    // the tab strip of the open area
    int cx = sbw;
    int cy = body_y;
    int cw = SW - sbw;
    g_strip = 0;
    if (strip) {
        g_strip = trx_box(scr, cx, cy, cw, t.tabbar_h, t.bg, 1, t.line, LV_BORDER_SIDE_BOTTOM);
        g_strip_w = cw;
        draw_strip(route, area, tab);
        cy += t.tabbar_h;
    }
    g_has_strip = strip;
    g_area = area;
    g_tab = tab;

    // the footer legend, the one line that never changes meaning
    lv_obj_t *foot = trx_box(scr, 0, SH - t.footer_h, SW, t.footer_h, t.bg, 1, t.line, LV_BORDER_SIDE_TOP);
    if (info.footer_right) {
        int fw = trx_text_w(info.footer_right, t.caption);
        if (fw > SW - 2 * t.space_md) {
            fw = SW - 2 * t.space_md;
        }
        g_foot_lbl = trx_txt(foot, info.footer_start ? t.space_md : SW - fw - t.space_md, 8, info.footer_right, t.caption, t.muted, fw);
        g_k_foot = fnv(2166136261u, info.footer_right);
    }

    g_content_w = cw;
    g_content_h = body_y + body_h - cy;
    g_content = trx_box(scr, cx, cy, g_content_w, g_content_h, t.bg);
    return g_content;
}

// ---- rows --------------------------------------------------------------------------------------------
// T209 D1/D2: every row is one line, 1 + 14 + 3 px, and the rows sit 1 px apart (a pitch of 19).
#define ROW_TOP 1
int trx_row_h(void) { return 18; }

int trx_kicker(lv_obj_t *par, int x, int y, const char *s)
{
    const TrxTheme &t = trx_theme();
    trx_txt(par, x, y, s, t.caption, t.muted);
    return y + 16;
}

// The selection of a row is four thin strips - a bar on the left, a hairline above, below and right - always built and hidden while
// the row is not selected, so trx_row_select() shows them without building anything and a move redraws those strips, not two rows
// (T104 5.11: the tinted row it replaces cost 31,000 px a key press). Children 0..3 are the strips, then the label, the sub line when
// there is one, and the value label as the last child - the row's user data says whether the value exists.
#define ROW_MARKS 4
#define ROW_BAR 3
static void row_marks(lv_obj_t *row, int w, int h, bool on, uint32_t col = 0)
{
    const TrxTheme &t = trx_theme();
    lv_obj_t *m[ROW_MARKS];
    if (!col) {
        col = t.accent;
    }
    m[0] = trx_box(row, 0, 0, ROW_BAR, h, col);
    m[1] = trx_box(row, 0, 0, w, 1, col);
    m[2] = trx_box(row, 0, h - 1, w, 1, col);
    m[3] = trx_box(row, w - 1, 0, 1, h, col);
    for (int i = 0; i < ROW_MARKS; i++) {
        lv_obj_set_flag(m[i], LV_OBJ_FLAG_CLICKABLE, false);
        if (!on) {
            lv_obj_add_flag(m[i], LV_OBJ_FLAG_HIDDEN);
        }
    }
}
// A label's box is as wide as its text (up to the row's room) so that a changed text repaints its own extent and not the row's width.
static void set_label_w(lv_obj_t *lab, const char *s, const lv_font_t *f, int room)
{
    int tw = trx_text_w(s, f) + 4;
    int want = tw < room ? tw : room;
    if (lv_obj_get_width(lab) != want) {
        lv_obj_set_width(lab, want);
    }
}

// The row's user data: what the row was last given, so a change can be written without reading LVGL's styles back.
enum { ROW_VAL = 1, ROW_SEL = 2, ROW_DIM = 4, ROW_STRONG = 8, ROW_MARK = 16, ROW_HEAD = 32, ROW_TOGGLE = 64, ROW_WARN = 128 };

// T187 D9: a ring with a gap at the top right, 10 px, beside a label: "takes effect at the next reset". One object (its notch is a child of it, not of the row).
#define RESET_MARK_D 10
int trx_reset_mark_w(void) { return RESET_MARK_D; }
lv_obj_t *trx_reset_mark(lv_obj_t *par, int x, int y, uint32_t col, uint32_t bg)
{
    (void)bg;
    lv_obj_t *box = trx_box(par, x, y, RESET_MARK_D, RESET_MARK_D, col);               // the frame; its own fill is taken away: the strokes lie on the row
    lv_obj_set_style_bg_opa(box, LV_OPA_TRANSP, 0);
    lv_obj_set_flag(box, LV_OBJ_FLAG_CLICKABLE, false);
    // a ring that is open at the top right with an arrowhead there: "again". Strokes of one pixel, 10 x 10.
    static const int8_t S[][4] = { { 2, 0, 4, 1 }, { 0, 2, 1, 6 }, { 2, 9, 6, 1 }, { 9, 5, 1, 3 }, { 1, 1, 1, 1 }, { 1, 8, 1, 1 }, { 8, 8, 1, 1 },
                                   { 6, 0, 4, 1 }, { 9, 0, 1, 4 } };
    for (unsigned i = 0; i < sizeof(S) / sizeof(S[0]); i++) {
        lv_obj_t *s = trx_box(box, S[i][0], S[i][1], S[i][2], S[i][3], col);
        lv_obj_set_flag(s, LV_OBJ_FLAG_CLICKABLE, false);
    }
    return box;
}

// The value (caption size) sits on the first line of the row, centred on the label's line (body size): the same middle, not the same top.
static int value_y(const TrxTheme &t)
{
#ifdef TRX_VALUE_TOP                                            // the bench's control: the value on the label's top plus 4 again
    return 4;
#endif
    int d = (lv_font_get_line_height(t.body) - lv_font_get_line_height(t.caption)) / 2;
    return ROW_TOP + (d > 0 ? d : 0);
}

// "start...end" by hand: "%.*s" in the RISC-V image printed "......" and then the whole name (ue2emu, 2026-11-12), so no printf precision here.
static void join_mid(char *buf, int n, const char *s, int a, int b)
{
    int len = (int)strlen(s), o = 0;
    for (int i = 0; i < a && o < n - 1; i++) {
        buf[o++] = s[i];
    }
    for (int i = 0; i < 3 && o < n - 1; i++) {
        buf[o++] = '.';
    }
    for (int i = b; i < len && o < n - 1; i++) {
        buf[o++] = s[i];
    }
    buf[o] = 0;
}

const char *trx_fit_mid(const char *s, int w, const lv_font_t *font, char *buf, int n)
{
    if (!s || trx_text_w(s, font) <= w) {
        return s;
    }
    int len = (int)strlen(s);
    if (len >= n) {
        len = n - 1;
    }
    for (int drop = 1; drop < len; drop++) {                    // drop characters around the middle until "start...end" fits
        int keep_l = (len - drop + 1) / 2, keep_r = len - drop - keep_l;
        int a = keep_l, b = len - keep_r;
        while (a > 0 && ((uint8_t)s[a] & 0xC0) == 0x80) {
            a--;
        }
        while (b < len && ((uint8_t)s[b] & 0xC0) == 0x80) {
            b++;
        }
        join_mid(buf, n, s, a, b);
        if (trx_text_w(buf, font) <= w) {
            return buf;
        }
    }
    if (len > 8) {                                              // nothing fits: still the first and last two characters (the label clips), never a bare "..."
        int a = 2, b = len - 2;
        while (b < len && ((uint8_t)s[b] & 0xC0) == 0x80) {
            b++;
        }
        join_mid(buf, n, s, a, b);
        return buf;
    }
    snprintf(buf, n, "...");
    return buf;
}

const char *trx_fit_name(const char *s, int w, const lv_font_t *font, char *buf, int n, int quarter)
{
    if (quarter < 0 || quarter > 3) {
        return trx_fit_mid(s, w, font, buf, n);
    }
    if (!s || trx_text_w(s, font) <= w) {
        return s;
    }
    int len = (int)strlen(s);
    if (len >= n) {
        len = n - 1;
    }
    for (int k = len - 1; k > 0; k--) {                            // k characters are kept, as many as fit
        int cut = quarter ? k * quarter / 4 : k, tail = k - cut;
        int a = cut, b = len - tail;
        while (a > 0 && ((uint8_t)s[a] & 0xC0) == 0x80) {
            a--;
        }
        while (b < len && ((uint8_t)s[b] & 0xC0) == 0x80) {
            b++;
        }
        int o = 0;
        for (int i = 0; i < a && o < n - 1; i++) {
            buf[o++] = s[i];
        }
        if (quarter && b < len) {
            buf[o++] = '~';                                         // FW: the first character of the tail becomes the mark
            for (int i = b + 1; i < len && o < n - 1; i++) {
                buf[o++] = s[i];
            }
        }
        buf[o] = 0;
        if (trx_text_w(buf, font) <= w) {
            return buf;
        }
    }
    buf[0] = 0;
    return buf;
}

// A value that would squeeze its label is cut in the middle (a file name keeps its start and its extension): the label keeps its own width up to 45% of the row's room.
static const char *fit_value(const char *label, const char *val, int w, char *buf, int n)
{
    const TrxTheme &t = trx_theme();
    if (!val) {
        return 0;
    }
    int room = w - 2 * t.space_md;
    int lab = trx_text_w(label ? label : "", t.body) + 4;
    int keep = room * 45 / 100;
    int vmax = room - (lab < keep ? lab : keep) - t.space_md;
    return trx_fit_mid(val, vmax, t.caption, buf, n);
}

lv_obj_t *trx_row_at(lv_obj_t *par, int x, int y, int w, const TrxRow &r_in, int *next_y)
{
    TrxRow r = r_in;
    char vbuf[160];
    const TrxTheme &t = trx_theme();
    int h = trx_row_h();
    if (!w) {
        w = g_content_w - 2 * x;
    }
    lv_obj_t *row = trx_box(par, x, y, w, h, t.bg);
    row_marks(row, w, h, r.selected);
    if (r.heading) {                                            // T187 D1: the group's name, quiet; the same children as every row (marks hidden, the label), so a window move needs no special case
        const char *hl = shout(r.label);
        set_label_w(trx_txt(row, t.space_md, 3, hl, t.caption, t.muted, w - 2 * t.space_md), hl, t.caption, w - 2 * t.space_md);
        lv_obj_set_user_data(row, (void *)(uintptr_t)(ROW_DIM | ROW_HEAD));
        if (next_y) {
            *next_y = y + h + 1;
        }
        return row;
    }
    r.value = fit_value(r.label, r.value, w, vbuf, sizeof(vbuf));
    uint32_t ink = r.dim ? t.muted : t.ink;
    int vw = r.value ? trx_text_w(r.value, t.caption) : 0;
    int lw = w - 2 * t.space_md - (vw ? vw + t.space_md : 0);
    lv_obj_t *lab = trx_txt(row, t.space_md, ROW_TOP, r.label, t.body, ink, lw - (r.mark ? RESET_MARK_D + t.space_sm : 0));
    set_label_w(lab, r.label, t.body, lw - (r.mark ? RESET_MARK_D + t.space_sm : 0));
    if (r.mark) {
        int lwid = trx_text_w(r.label, t.body) + 4;
        if (lwid > lw - RESET_MARK_D - t.space_sm) {
            lwid = lw - RESET_MARK_D - t.space_sm;
        }
        trx_reset_mark(row, t.space_md + lwid + t.space_sm, ROW_TOP + (lv_font_get_line_height(t.body) - RESET_MARK_D) / 2 + 1, t.muted, t.bg);
    }
    if (r.value) {
        trx_txt(row, w - vw - t.space_md, value_y(t), r.value, t.caption, r.warn ? t.warn : r.strong ? t.accent : t.muted);
    }
    lv_obj_set_user_data(row, (void *)(uintptr_t)((r.value ? ROW_VAL : 0u) | (r.selected ? ROW_SEL : 0u) | (r.dim ? ROW_DIM : 0u) |
                                                  (r.strong ? ROW_STRONG : 0u) | (r.mark ? ROW_MARK : 0u) | (r.warn ? ROW_WARN : 0u)));
    if (next_y) {
        *next_y = y + h + 1;
    }
    return row;
}

int trx_row(lv_obj_t *par, int x, int y, int w, const TrxRow &r)
{
    int ny = y;
    trx_row_at(par, x, y, w, r, &ny);
    return ny;
}

void trx_row_select(lv_obj_t *row, bool on)
{
    if (!row) {
        return;
    }
    const TrxTheme &t = trx_theme();
    uintptr_t ud = (uintptr_t)lv_obj_get_user_data(row);
    lv_obj_set_user_data(row, (void *)((ud & ~(uintptr_t)(ROW_SEL | ROW_STRONG)) | (on ? ROW_SEL | ROW_STRONG : 0)));
#ifdef TRX_ROW_TINT                                             // the bench's control: the selection as a tinted row again (31,000 px a move)
    lv_obj_set_style_bg_color(row, lv_color_hex(on ? t.accent_soft : t.bg), 0);
#endif
    for (int i = 0; i < ROW_MARKS; i++) {
        lv_obj_t *mark = lv_obj_get_child(row, i);
        if (mark && lv_obj_has_flag(mark, LV_OBJ_FLAG_HIDDEN) == on) {
            lv_obj_set_flag(mark, LV_OBJ_FLAG_HIDDEN, !on);
        }
    }
    if (ud & ROW_VAL) {                                         // the value label is the last child
        uint32_t n = lv_obj_get_child_count(row);
        lv_obj_t *val = n ? lv_obj_get_child(row, (int32_t)n - 1) : 0;
        if (val) {
            lv_obj_set_style_text_color(val, lv_color_hex((ud & ROW_WARN) ? t.warn : on ? t.accent : t.muted), 0);
        }
    }
}

// The bench's P4b probe (T187): the vertical middle of the row's label and of its value (the last child), as LVGL has them laid out. False: the row has no value.
bool trx_row_value_cy(lv_obj_t *row, int *lab_cy, int *val_cy)
{
    uintptr_t ud = row ? (uintptr_t)lv_obj_get_user_data(row) : 0;
    uint32_t n = row ? lv_obj_get_child_count(row) : 0;
    if (!(ud & ROW_VAL) || n < (uint32_t)(ROW_MARKS + 2)) {
        return false;
    }
    lv_obj_t *lab = lv_obj_get_child(row, ROW_MARKS), *val = lv_obj_get_child(row, (int32_t)n - 1);
    *lab_cy = lv_obj_get_y(lab) + lv_obj_get_height(lab) / 2;
    *val_cy = lv_obj_get_y(val) + lv_obj_get_height(val) / 2;
    return true;
}

// The bench's T205 P3 probe: the texts the row's label and value objects really hold (value "" when the row has none). False: not a row of trx_row_at().
bool trx_row_texts(lv_obj_t *row, char *lab, char *val, int n)
{
    uintptr_t ud = row ? (uintptr_t)lv_obj_get_user_data(row) : 0;
    uint32_t cnt = row ? lv_obj_get_child_count(row) : 0;
    if (cnt < (uint32_t)(ROW_MARKS + 1)) {
        return false;
    }
    snprintf(lab, n, "%s", lv_label_get_text(lv_obj_get_child(row, ROW_MARKS)));
    val[0] = 0;
    if (ud & ROW_VAL) {
        snprintf(val, n, "%s", lv_label_get_text(lv_obj_get_child(row, (int32_t)cnt - 1)));
    }
    return true;
}

// Give an existing row new content without building it again. A row object made by trx_row_at() is changed in place between a heading and a
// setting, and a value is added or removed; false (the caller builds the pane again) only when a ring is to be added or taken away, the row's height is
// not a setting's, or the object is not a trx_row_at() row. Only what differs is written, so LVGL invalidates the labels whose text moved and
// nothing else: a window that scrolls by one row changes the text of the rows, not their objects.
bool trx_row_retext(lv_obj_t *row, const TrxRow &r_in, int w)
{
    TrxRow r = r_in;
    char vbuf[160];
    const TrxTheme &t = trx_theme();
    if (!row) {
        return false;
    }
    uintptr_t ud = (uintptr_t)lv_obj_get_user_data(row);
    const bool was_head = (ud & ROW_HEAD) != 0;
    const uint32_t nch = lv_obj_get_child_count(row);
    if (nch != (uint32_t)(ROW_MARKS + 1 + (was_head ? 0 : ((ud & ROW_MARK) ? 1 : 0) + ((ud & ROW_VAL) ? 1 : 0)))) {
        return false;                                           // not a row of trx_row_at() (or one that was changed behind its back)
    }
    if (!w) {
        w = g_content_w - 2 * lv_obj_get_x(row);
    }
    lv_obj_t *lab = lv_obj_get_child(row, ROW_MARKS);
    // A window that moves by one row moves a group's heading into or out of it: the row object that held a group's name holds a setting now, or the other way
    // round. The object is changed to what trx_row_at() makes of the other kind (the label's font, colour and place, the value and the mark that a heading
    // has not) instead of the pane being built again; the same properties, so the same picture.
    if (was_head != r.heading) {
        if (lv_obj_get_height(row) != trx_row_h() || (!r.heading && r.mark)) {   // a heading has no ring: a setting with one is built, the row is not changed halfway
            return false;
        }
        if (r.heading) {
            while (lv_obj_get_child_count(row) > (uint32_t)(ROW_MARKS + 1)) {
                lv_obj_delete(lv_obj_get_child(row, (int32_t)lv_obj_get_child_count(row) - 1));
            }
            if (ud & ROW_SEL) {
                trx_row_select(row, false);
            }
            lv_obj_set_style_text_font(lab, t.caption, 0);
            lv_obj_set_style_text_color(lab, lv_color_hex(t.muted), 0);
            lv_obj_set_y(lab, 3);
            ud = ROW_DIM | ROW_HEAD;
        } else {
            lv_obj_set_style_text_font(lab, t.body, 0);
            lv_obj_set_style_text_color(lab, lv_color_hex(r.dim ? t.muted : t.ink), 0);
            lv_obj_set_y(lab, ROW_TOP);
            ud = r.dim ? (uintptr_t)ROW_DIM : 0;
        }
        lv_obj_set_user_data(row, (void *)ud);
    }
    if (r.heading) {                                            // the row is a heading now (changed above if it was a setting); it may be another group's (a window that moved by pages)
        const char *txt = shout(r.label);
        if (strcmp(lv_label_get_text(lab), txt)) {
            lv_label_set_text(lab, txt);
        }
        set_label_w(lab, txt, t.caption, lv_obj_get_width(row) - 2 * t.space_md);
        return true;
    }
    bool has_val = (ud & ROW_VAL) != 0;
    bool has_mark = (ud & ROW_MARK) != 0;
    if (has_mark != r.mark || lv_obj_get_height(row) != trx_row_h()) {
        return false;                                           // a ring is made or taken away only by building the row
    }
    r.value = fit_value(r.label, r.value, w, vbuf, sizeof(vbuf));
    // a value that the row did not have is made, one that it no longer has is removed (a folder row has no size, a file row has one)
    if (has_val && !r.value) {
        lv_obj_delete(lv_obj_get_child(row, (int32_t)lv_obj_get_child_count(row) - 1));
        ud &= ~(uintptr_t)(ROW_VAL | ROW_STRONG);
        lv_obj_set_user_data(row, (void *)ud);
        has_val = false;
    } else if (!has_val && r.value) {
        int nvw = trx_text_w(r.value, t.caption);
        trx_txt(row, w - nvw - t.space_md, value_y(t), r.value, t.caption, r.warn ? t.warn : r.strong ? t.accent : t.muted);
        ud |= ROW_VAL | (r.strong ? ROW_STRONG : 0u) | (r.warn ? ROW_WARN : 0u);
        lv_obj_set_user_data(row, (void *)ud);
        has_val = true;
    }
    if (((ud & ROW_SEL) != 0) != r.selected) {
        trx_row_select(row, r.selected);                        // the whole row repaints: only when the selection moved
        ud = (uintptr_t)lv_obj_get_user_data(row);
    }
    int vw = r.value ? trx_text_w(r.value, t.caption) : 0;
    int lw = w - 2 * t.space_md - (vw ? vw + t.space_md : 0);
    if (strcmp(lv_label_get_text(lab), r.label ? r.label : "")) {
        lv_label_set_text(lab, r.label ? r.label : "");
    }
    set_label_w(lab, r.label, t.body, lw - (has_mark ? RESET_MARK_D + t.space_sm : 0));
    if (has_mark) {
        lv_obj_t *mk = lv_obj_get_child(row, ROW_MARKS + 1);
        int lwid = trx_text_w(r.label, t.body) + 4;
        if (lwid > lw - RESET_MARK_D - t.space_sm) {
            lwid = lw - RESET_MARK_D - t.space_sm;
        }
        int mx = t.space_md + lwid + t.space_sm;
        if (lv_obj_get_x(mk) != mx) {
            lv_obj_set_x(mk, mx);
        }
    }
    if (((ud & ROW_DIM) != 0) != r.dim) {
        lv_obj_set_style_text_color(lab, lv_color_hex(r.dim ? t.muted : t.ink), 0);
        ud = r.dim ? (ud | ROW_DIM) : (ud & ~(uintptr_t)ROW_DIM);
    }
    if (has_val) {
        lv_obj_t *val = lv_obj_get_child(row, (int32_t)lv_obj_get_child_count(row) - 1);
        if (strcmp(lv_label_get_text(val), r.value)) {
            lv_label_set_text(val, r.value);
        }
        if (lv_obj_get_x(val) != w - vw - t.space_md) {
            lv_obj_set_x(val, w - vw - t.space_md);
        }
        if (((ud & ROW_STRONG) != 0) != r.strong || ((ud & ROW_WARN) != 0) != r.warn) {
            lv_obj_set_style_text_color(val, lv_color_hex(r.warn ? t.warn : r.strong ? t.accent : t.muted), 0);
            ud = r.strong ? (ud | ROW_STRONG) : (ud & ~(uintptr_t)ROW_STRONG);
            ud = r.warn ? (ud | ROW_WARN) : (ud & ~(uintptr_t)ROW_WARN);
        }
    }
    lv_obj_set_user_data(row, (void *)ud);
    return true;
}

// ---- panels (panel.xml, action_row.xml, ui_button.xml, status_chip.xml) ------------------------------
int trx_chip(lv_obj_t *par, int x, int y, const char *label, uint32_t tone)
{
    const TrxTheme &t = trx_theme();
    label = shout(label);
    int w = trx_text_w(label, t.caption) + 2 * t.space_sm;
    lv_obj_t *c = trx_box(par, x, y, w, 18, t.surface2);
    lv_obj_set_style_radius(c, t.radius, 0);
    trx_txt(c, t.space_sm, 2, label, t.caption, tone ? tone : t.ok);
    return w;
}

int trx_panel_top(void) { return 24; }

lv_obj_t *trx_panel(lv_obj_t *par, int x, int y, int w, int h, const char *kicker,
                    const char *chip, uint32_t chip_tone)
{
    const TrxTheme &t = trx_theme();
    lv_obj_t *p = trx_box(par, x, y, w, h, t.surface, 1, t.line);
    lv_obj_set_style_radius(p, t.radius, 0);
    int ccw = chip ? trx_text_w(shout(chip), t.caption) + 2 * t.space_sm : 0;
    if (kicker) {
        int room = w - 2 * t.space_md - (ccw ? ccw + t.space_sm : 0);       // a kicker that would run into the chip ends in dots (a narrow canvas)
        const char *k = shout(kicker);
        bool cut = trx_text_w(k, t.caption) > room;
        lv_obj_t *kl = trx_txt(p, t.space_md, t.space_sm, k, t.caption, t.muted, cut ? room : 0);
        if (cut) {
            lv_obj_set_height(kl, lv_font_get_line_height(t.caption));      // one line: a label of automatic height wraps into the row below instead of ending in dots
        }
    }
    if (chip) {
        trx_chip(p, w - ccw - t.space_md, t.space_xs, chip, chip_tone);
    }
    return p;
}

lv_obj_t *trx_action_row_at(lv_obj_t *par, int x, int y, int w, const char *title, const char *sub,
                            const char *meta, uint32_t tone, bool selected, int *next_y)
{
    const TrxTheme &t = trx_theme();
    // action_row.xml: transparent on its panel, separated by a line under it; the selection is the row's marks (trx_row_select)
    int h = sub && *sub ? 36 : 20;                  // T187 F7: the value line had no room above the separator, the selection box clipped it
    lv_obj_t *row = trx_box(par, x, y, w, h, t.surface, 1, t.line, LV_BORDER_SIDE_BOTTOM);
    row_marks(row, w, h, selected);
    int mw = meta && *meta ? trx_text_w(shout(meta), t.caption) : 0;
    const int room = w - 2 * t.space_sm - (mw ? mw + t.space_sm : 0);
    char tb[160], sb[160];                           // T209: each is one line, cut in the middle to the room (a label of automatic height wraps into the line below)
    lv_label_set_long_mode(trx_txt(row, t.space_sm, 1, trx_fit_mid(title, room, t.body, tb, sizeof(tb)), t.body, t.ink, room), LV_LABEL_LONG_MODE_CLIP);
    if (sub && *sub) {
        lv_label_set_long_mode(trx_txt(row, t.space_sm, 17, trx_fit_mid(sub, room, t.caption, sb, sizeof(sb)), t.caption, t.muted, room), LV_LABEL_LONG_MODE_CLIP);
    }
    if (mw) {
        trx_txt(row, w - mw - t.space_sm, 3, shout(meta), t.caption, tone ? tone : t.muted);
    }
    lv_obj_set_user_data(row, (void *)(uintptr_t)(selected ? ROW_SEL | ROW_STRONG : 0u));
    if (next_y) {
        *next_y = y + h + 1;
    }
    return row;
}

int trx_action_row(lv_obj_t *par, int x, int y, int w, const char *title, const char *sub,
                   const char *meta, uint32_t tone, bool selected)
{
    int ny = y;
    trx_action_row_at(par, x, y, w, title, sub, meta, tone, selected, &ny);
    return ny;
}

int trx_button(lv_obj_t *par, int x, int y, int w, const char *label, bool strong)
{
    const TrxTheme &t = trx_theme();
    label = shout(label);
    int lw = trx_text_w(label, t.caption);
    if (!w) {
        w = lw + 2 * t.space_lg;
    }
    lv_obj_t *b = trx_box(par, x, y, w, 22, strong ? t.accent : t.surface2, 1,
                          strong ? t.accent : t.line);
    lv_obj_set_style_radius(b, t.radius, 0);
    trx_txt(b, (w - lw) / 2, 4, label, t.caption, strong ? t.bg : t.ink);
    return w;
}

// ---- the concept's widgets (see trxview.h) -----------------------------------------------------------------------------------------
uint32_t trx_tone_color(TrxTone tone)
{
    const TrxTheme &t = trx_theme();
    switch (tone) {
    case TT_CYAN: return t.ok;
    case TT_VIOLET: return t.accent;
    case TT_AMBER: return t.warn;
    case TT_CORAL: return t.bad;
    default: return t.muted;
    }
}

TrxTone trx_tone_of_word(const char *word)
{
    static const char *const quiet[] = { "EMPTY", "NONE", "OFF", "OFFLINE", "N/A", "-", "NO IMAGE", "NO LINK", 0 };
    if (!word || !*word) {
        return TT_MUTED;
    }
    for (int i = 0; quiet[i]; i++) {
        const char *a = word, *b = quiet[i];
        while (*a && *b && ((*a | 32) == (*b | 32))) {
            a++;
            b++;
        }
        if (!*a && !*b) {
            return TT_MUTED;
        }
    }
    return TT_CYAN;
}

lv_obj_t *trx_card(lv_obj_t *par, int x, int y, int w, int h, bool raised)
{
    const TrxTheme &t = trx_theme();
    lv_obj_t *c = trx_box(par, x, y, w, h, raised ? t.surface2 : t.surface);
    return c;
}

int trx_state_chip_w(const char *label)
{
    const TrxTheme &t = trx_theme();
    return 4 + t.space_xs + trx_text_w(shout(label), t.caption);
}

int trx_state_chip(lv_obj_t *par, int x, int y, const char *label, TrxTone tone)
{
    const TrxTheme &t = trx_theme();
    label = shout(label);
    trx_box(par, x, y + 6, 4, 4, trx_tone_color(tone));
    trx_txt(par, x + 4 + t.space_xs, y, label, t.caption, t.muted);
    return 4 + t.space_xs + trx_text_w(label, t.caption);
}

int trx_head(lv_obj_t *par, int x, int y, int w, const char *crumb, const char *title, const char *chip, TrxTone chip_tone)
{
    const TrxTheme &t = trx_theme();
    int ty = y;
    if (crumb) {
        trx_txt(par, x, y, shout(crumb), t.caption, t.muted);
        ty += 18;
    }
    int tw = chip ? w - trx_state_chip_w(chip) - 2 * t.space_lg : w;
    char tb[160];
    lv_obj_t *tl = trx_txt(par, x, ty, trx_fit_mid(title, tw - 4, t.title, tb, sizeof(tb)), t.title, t.ink, tw);   // T209: one line, a long title is cut in the middle
    lv_label_set_long_mode(tl, LV_LABEL_LONG_MODE_CLIP);
    if (chip) {
        trx_state_chip(par, x + w - trx_state_chip_w(chip), crumb ? y + 18 : y + 8, chip, chip_tone);
    }
    return ty + 34;
}

int trx_status_row_h(void) { return 22; }
int trx_setting_row_h(void) { return 28; }

static uint32_t dimmer(const TrxTheme &t)
{
    lv_color_t c = lv_color_mix(lv_color_hex(t.muted), lv_color_hex(t.bg), 150);
    return ((uint32_t)c.red << 16) | ((uint32_t)c.green << 8) | c.blue;
}

lv_obj_t *trx_status_row(lv_obj_t *par, int x, int y, int w, const TrxStatusRow &r, int *next_y)
{
    const TrxTheme &t = trx_theme();
    int h = trx_status_row_h();
    lv_obj_t *row = trx_box(par, x, y, w, h, t.surface, 1, t.line, LV_BORDER_SIDE_BOTTOM);
    row_marks(row, w, h - 1, r.selected);
    const char *meta = r.meta && *r.meta ? r.meta : 0;                   // values read in sentence case; a chip the author wrote in capitals stays so
    int tx = t.space_sm + 4 + t.space_md;
    char mbuf[160];
    if (meta) {                                                          // T209 R5: a long value is cut in the middle and never takes more than the title's share below 45% of the row
        int lab = trx_text_w(r.title ? r.title : "", t.body) + 4;
        int keep = (w - tx) * 45 / 100;
        meta = trx_fit_mid(meta, w - tx - t.space_sm - t.space_md - (lab < keep ? lab : keep), t.caption, mbuf, sizeof(mbuf));
    }
    int mw = meta ? trx_text_w(meta, t.caption) : 0;
    int room = w - tx - t.space_sm - (mw ? mw + t.space_md : 0);
    trx_box(row, t.space_sm + 2, 9, 4, 4, r.dim ? t.line : trx_tone_color(r.tone));
    char tbuf[160];
    const char *ttl = r.title ? trx_fit_mid(r.title, room, t.body, tbuf, sizeof(tbuf)) : r.title;
    lv_label_set_long_mode(trx_txt(row, tx, 2, ttl, t.body, r.dim ? (r.selected ? t.muted : dimmer(t)) : t.ink, room), LV_LABEL_LONG_MODE_CLIP);
    if (meta) {
        trx_txt(row, w - mw - t.space_sm, 2 + (lv_font_get_line_height(t.body) - lv_font_get_line_height(t.caption)) / 2, meta, t.caption, r.dim ? t.muted : trx_tone_color(r.tone));
    }
    lv_obj_set_user_data(row, (void *)(uintptr_t)(r.selected ? ROW_SEL | ROW_STRONG : 0u));
    if (next_y) {
        *next_y = y + h + 1;
    }
    return row;
}

// T262 P9: a status row given new texts and colours without building it again, so that a value that changed in the menu repaints that row's labels and not the pane. False
// (the caller builds the pane again) when the row is not one of trx_status_row() or has a meta word that the new content has not, or the other way round.
bool trx_status_row_retext(lv_obj_t *row, const TrxStatusRow &r, int w)
{
    const TrxTheme &t = trx_theme();
    if (!row) {
        return false;
    }
    const char *meta = r.meta && *r.meta ? r.meta : 0;
    if (lv_obj_get_child_count(row) != (uint32_t)(ROW_MARKS + 2 + (meta ? 1 : 0))) {
        return false;
    }
    int tx = t.space_sm + 4 + t.space_md;
    char mbuf[160], tbuf[160];
    if (meta) {
        int lab = trx_text_w(r.title ? r.title : "", t.body) + 4;
        int keep = (w - tx) * 45 / 100;
        meta = trx_fit_mid(meta, w - tx - t.space_sm - t.space_md - (lab < keep ? lab : keep), t.caption, mbuf, sizeof(mbuf));
    }
    int mw = meta ? trx_text_w(meta, t.caption) : 0;
    int room = w - tx - t.space_sm - (mw ? mw + t.space_md : 0);
    lv_obj_t *dot = lv_obj_get_child(row, ROW_MARKS), *title = lv_obj_get_child(row, ROW_MARKS + 1);
    lv_obj_set_style_bg_color(dot, lv_color_hex(r.dim ? t.line : trx_tone_color(r.tone)), 0);
    const char *ttl = r.title ? trx_fit_mid(r.title, room, t.body, tbuf, sizeof(tbuf)) : r.title;
    if (strcmp(lv_label_get_text(title), ttl ? ttl : "")) {
        lv_label_set_text(title, ttl ? ttl : "");
    }
    if (lv_obj_get_width(title) != room) {
        lv_obj_set_width(title, room);
    }
    lv_obj_set_style_text_color(title, lv_color_hex(r.dim ? (r.selected ? t.muted : dimmer(t)) : t.ink), 0);
    if (meta) {
        lv_obj_t *ml = lv_obj_get_child(row, ROW_MARKS + 2);
        if (strcmp(lv_label_get_text(ml), meta)) {
            lv_label_set_text(ml, meta);
        }
        if (lv_obj_get_x(ml) != w - mw - t.space_sm) {
            lv_obj_set_x(ml, w - mw - t.space_sm);
        }
        lv_obj_set_style_text_color(ml, lv_color_hex(r.dim ? t.muted : trx_tone_color(r.tone)), 0);
    }
    return true;
}

// The same for a setting row with no ring: its title, its value or its switch. False when the row has a ring or the new content has another kind of control.
bool trx_setting_row_retext(lv_obj_t *row, const TrxSettingRow &r, int w)
{
    const TrxTheme &t = trx_theme();
    if (!row || r.reset || (((uintptr_t)lv_obj_get_user_data(row) & ROW_TOGGLE) != 0) != r.toggle) {   // a switch row is never written with a value, nor a value row with a switch
        return false;
    }
    const char *val = r.toggle ? 0 : r.value;
    if (lv_obj_get_child_count(row) != (uint32_t)(ROW_MARKS + 1 + ((r.toggle || val) ? 1 : 0))) {
        return false;
    }
    char vbuf[160];
    if (val) {
        int lab = trx_text_w(r.title ? r.title : "", t.body) + 4;
        int keep = (w - 2 * t.space_md) * 45 / 100;
        val = trx_fit_mid(val, w - 2 * t.space_md - t.space_lg - (lab < keep ? lab : keep), t.body, vbuf, sizeof(vbuf));
    }
    int cw = r.toggle ? 34 : (val ? trx_text_w(val, t.body) : 0);
    int room = w - 2 * t.space_md - (cw ? cw + t.space_lg : 0);
    lv_obj_t *title = lv_obj_get_child(row, ROW_MARKS);
    if (strcmp(lv_label_get_text(title), r.title ? r.title : "")) {
        lv_label_set_text(title, r.title ? r.title : "");
    }
    if (lv_obj_get_width(title) != room) {
        lv_obj_set_width(title, room);
    }
    lv_obj_set_style_text_color(title, lv_color_hex(r.dim ? t.muted : t.ink), 0);
    if (r.toggle) {
        lv_obj_t *tr = lv_obj_get_child(row, ROW_MARKS + 1);
        uint32_t on_col = r.tone == TT_MUTED ? t.accent : trx_tone_color(r.tone);
        lv_obj_set_style_bg_color(tr, lv_color_hex(r.on ? on_col : t.line), 0);
        lv_obj_t *knob = lv_obj_get_child(tr, 0);
        if (knob && lv_obj_get_x(knob) != (r.on ? 34 - 16 : 2)) {
            lv_obj_set_x(knob, r.on ? 34 - 16 : 2);
        }
    } else if (val) {
        lv_obj_t *vl = lv_obj_get_child(row, ROW_MARKS + 1);
        if (strcmp(lv_label_get_text(vl), val)) {
            lv_label_set_text(vl, val);
        }
        if (lv_obj_get_x(vl) != w - cw - t.space_md) {
            lv_obj_set_x(vl, w - cw - t.space_md);
        }
        lv_obj_set_style_text_color(vl, lv_color_hex(r.dim ? t.muted : r.tone == TT_MUTED ? t.ink : trx_tone_color(r.tone)), 0);
    }
    return true;
}

lv_obj_t *trx_setting_row(lv_obj_t *par, int x, int y, int w, const TrxSettingRow &r, int *next_y)
{
    const TrxTheme &t = trx_theme();
    int h = trx_setting_row_h();
    lv_obj_t *row = trx_box(par, x, y, w, h, t.surface, 1, t.line, LV_BORDER_SIDE_BOTTOM);
    row_marks(row, w, h - 1, r.selected);
    char vbuf[160];
    const char *val = r.toggle ? 0 : r.value;
    if (val) {                                                           // T209 R5: a long value is cut in the middle, the label keeps up to 45% of the row
        int lab = trx_text_w(r.title ? r.title : "", t.body) + 4;
        int keep = (w - 2 * t.space_md) * 45 / 100;
        val = trx_fit_mid(val, w - 2 * t.space_md - t.space_lg - (lab < keep ? lab : keep), t.body, vbuf, sizeof(vbuf));
    }
    int cw = r.toggle ? 34 : (val ? trx_text_w(val, t.body) : 0);
    int room = w - 2 * t.space_md - (cw ? cw + t.space_lg : 0);
    const int ty = (h - 1 - lv_font_get_line_height(t.body)) / 2;
    trx_txt(row, t.space_md, ty, r.title, t.body, r.dim ? t.muted : t.ink, room - (r.reset ? RESET_MARK_D + t.space_sm : 0));
    if (r.reset) {                                                       // T187 D9: the ring beside the label
        int tw = trx_text_w(r.title, t.body) + 2;
        int lwid = tw < room - RESET_MARK_D - t.space_sm ? tw : room - RESET_MARK_D - t.space_sm;
        trx_reset_mark(row, t.space_md + lwid + t.space_sm, ty + (lv_font_get_line_height(t.body) - RESET_MARK_D) / 2 + 1, t.muted, t.surface);
    }
    if (r.toggle) {
        uint32_t on_col = r.tone == TT_MUTED ? t.accent : trx_tone_color(r.tone);
        lv_obj_t *tr = trx_box(row, w - 34 - t.space_md, (h - 1 - 18) / 2, 34, 18, r.on ? on_col : t.line);
        trx_box(tr, r.on ? 34 - 16 : 2, 2, 14, 14, t.ink);
    } else if (val) {
        trx_txt(row, w - cw - t.space_md, ty, val, t.body, r.dim ? t.muted : r.tone == TT_MUTED ? t.ink : trx_tone_color(r.tone));
    }
    lv_obj_set_user_data(row, (void *)(uintptr_t)((r.selected ? ROW_SEL | ROW_STRONG : 0u) | (r.toggle ? ROW_TOGGLE : 0u)));
    if (next_y) {
        *next_y = y + h + 1;
    }
    return row;
}

int trx_kv_row(lv_obj_t *par, int x, int y, int w, const char *label, const char *value, TrxTone tone)
{
    const TrxTheme &t = trx_theme();
    trx_txt(par, x, y, label, t.body, t.muted);
    int vw = trx_text_w(value, t.body);
    trx_txt(par, x + w - vw, y, value, t.body, tone == TT_MUTED ? t.ink : trx_tone_color(tone));
    return y + 24;
}

void trx_cells_build(TrxCells *c, lv_obj_t *par, int x, int y, int w, const int *col_x, int n, const lv_font_t *font, uint32_t color)
{
    c->n = n < TRX_CELLS_MAX ? n : TRX_CELLS_MAX;
    for (int k = 0; k < TRX_CELLS_MAX; k++) {
        c->cell[k] = 0;
    }
    for (int k = 0; k < c->n; k++) {
        const int cw = w - col_x[k];
        lv_obj_t *l = trx_txt(par, x + col_x[k], y, "", font, color, cw);
        lv_obj_set_height(l, lv_font_get_line_height(lv_obj_get_style_text_font(l, LV_PART_MAIN)));
        lv_obj_set_width(l, cw);
        lv_obj_set_user_data(l, (void *)(intptr_t)cw);
        c->cell[k] = l;
    }
}

void trx_cells_set(TrxCells *c, int k, const char *text)
{
    trx_lbl_set(k >= 0 && k < c->n ? c->cell[k] : 0, text);
}

void trx_cells_color(TrxCells *c, int k, uint32_t color)
{
    trx_lbl_col(k >= 0 && k < c->n ? c->cell[k] : 0, color);
}

// ---- the host's key/value panel and value-box row (declared next to trx_btn in trxview.h) ----------------------------------------------------
lv_obj_t *trx_lbl_fit(lv_obj_t *l, int maxw)
{
    lv_obj_set_height(l, lv_font_get_line_height(lv_obj_get_style_text_font(l, LV_PART_MAIN)));
    lv_obj_set_width(l, maxw);
    lv_obj_set_user_data(l, (void *)(intptr_t)maxw);
    return l;
}

void trx_lbl_set(lv_obj_t *l, const char *s)
{
    if (!l || !s) {
        return;
    }
    if (strcmp(lv_label_get_text(l), s)) {
        int maxw = (int)(intptr_t)lv_obj_get_user_data(l);
        if (maxw > 0) {
            lv_point_t sz;
            lv_text_get_size(&sz, s, lv_obj_get_style_text_font(l, LV_PART_MAIN), 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
            int w = sz.x + 4 < maxw ? sz.x + 4 : maxw;
            if (w < 1) {
                w = 1;
            }
            if (lv_obj_get_style_width(l, LV_PART_MAIN) != w) {
                lv_obj_set_width(l, w);
            }
        }
        lv_label_set_text(l, s);
    }
}

void trx_lbl_set_mid(lv_obj_t *l, const char *s)
{
    static char buf[256];
    const lv_font_t *f = lv_obj_get_style_text_font(l, LV_PART_MAIN);
    const int room = (int)(intptr_t)lv_obj_get_user_data(l) - 4;
    lv_point_t sz;
    lv_text_get_size(&sz, s, f, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    if (room <= 0 || sz.x <= room || strlen(s) >= sizeof(buf) - 4) {
        trx_lbl_set(l, s);
        return;
    }
    const int n = (int)strlen(s);
    int head = n / 2, tail = n - head;                 // start from the whole text and take one character off the longer side per step
    for (;;) {
        int h = head, t = tail;
        while (h > 0 && ((unsigned char)s[h] & 0xC0) == 0x80) {
            h--;                                       // never cut inside a UTF-8 sequence
        }
        while (t < n && ((unsigned char)s[n - t] & 0xC0) == 0x80) {
            t--;
        }
        memcpy(buf, s, (size_t)h);
        memcpy(buf + h, "...", 3);
        memcpy(buf + h + 3, s + n - t, (size_t)t);
        buf[h + 3 + t] = 0;
        lv_text_get_size(&sz, buf, f, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
        if (sz.x <= room || h + t <= 2) {
            break;
        }
        if (head >= tail) {
            head--;
        } else {
            tail--;
        }
    }
    trx_lbl_set(l, buf);
}

void trx_lbl_keys(lv_obj_t *bar, const char *keys, bool compact, int maxw)
{
    static char buf[256];
    if (!compact || strlen(keys) >= sizeof(buf)) {
        trx_lbl_set(bar, keys);
        return;
    }
    const lv_font_t *f = lv_obj_get_style_text_font(bar, LV_PART_MAIN);
    lv_point_t sz;
    lv_text_get_size(&sz, keys, f, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    if (sz.x <= maxw) {
        trx_lbl_set(bar, keys);
        return;
    }
    snprintf(buf, sizeof(buf), "%s", keys);
    char *cut = 0;
    for (char *c = strstr(buf, "    "); c; c = strstr(c + 4, "    ")) {
        char keep = *c;
        *c = 0;
        lv_text_get_size(&sz, buf, f, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
        *c = keep;
        if (sz.x > maxw) {
            break;
        }
        cut = c;
    }
    if (cut) {
        *cut = '\n';
        memmove(cut + 1, cut + 4, strlen(cut + 4) + 1);
    }
    trx_lbl_set(bar, buf);
}

// The host's key legend in the frame's foot: two lines in compact, broken between two keys (T209).
void trx_host_foot_set(lv_obj_t *l, const char *s)
{
    trx_lbl_keys(l, s, trx_compact(), SW - 24);
}

void trx_lbl_col(lv_obj_t *l, uint32_t col)
{
    if (!l) {
        return;
    }
    lv_color_t c = lv_color_hex(col);
    lv_color_t o = lv_obj_get_style_text_color(l, LV_PART_MAIN);
    if (o.red != c.red || o.green != c.green || o.blue != c.blue) {
        lv_obj_set_style_text_color(l, c, 0);
    }
}

lv_obj_t *trx_line1(lv_obj_t *l)
{
    lv_obj_set_height(l, lv_font_get_line_height(lv_obj_get_style_text_font(l, LV_PART_MAIN)));
    return l;
}

void trx_lbl_hide(lv_obj_t *o, bool hidden)
{
    if (o && lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN) != hidden) {
        lv_obj_set_flag(o, LV_OBJ_FLAG_HIDDEN, hidden);
    }
}

int trx_kvp_h(int n) { return n * (trx_compact() ? 19 : 22) + (trx_compact() ? 12 : 14); }

lv_obj_t *trx_kvp(lv_obj_t *par, int x, int y, int w, int n, const char *const *labels, const uint32_t *tones, lv_obj_t **vals)
{
    const TrxTheme &t = trx_theme();
    const bool c = trx_compact();
    const int pitch = c ? 19 : 22;
    int vx = c ? 126 : 160;
    for (int i = 0; i < n; i++) {                       // the value column starts after the longest label (T328: "Active IP address" is wider than the column of the shorter names)
        lv_point_t sz;
        lv_text_get_size(&sz, labels[i], &lv_font_montserrat_14, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
        vx = 12 + sz.x + 12 > vx ? 12 + sz.x + 12 : vx;
    }
    const int vw = w - vx - 12;
    lv_obj_t *pn = trx_box(par, x, y, w, trx_kvp_h(n), t.surface, 1);
    int ly = c ? 6 : 7;
    for (int i = 0; i < n; i++) {
        trx_txt(pn, 12, ly, labels[i], &lv_font_montserrat_14, t.muted);
        vals[i] = trx_lbl_fit(trx_txt(pn, vx, ly, "", &lv_font_montserrat_14, tones && tones[i] ? tones[i] : t.ink, vw), vw);
        ly += pitch;
    }
    return pn;
}

#define BROW_MARK_T 2
#define BROW_MARK_BAR 5

void trx_brow(lv_obj_t *par, int x, int y, int w, int h, int ty, int nw, int vx, int vw, const char *name, bool marks_first, TrxBoxRow *r)
{
    const TrxTheme &t = trx_theme();
    r->box = trx_box(par, x, y, w, h, t.surface, 1, t.line);
    if (marks_first) {
        trx_marks_build(r->mk, r->box, 0, 0, w, h, trx_theme().accent, BROW_MARK_T, BROW_MARK_BAR);
    }
    r->name = trx_lbl_fit(trx_txt(r->box, 14, ty, name, &lv_font_montserrat_16, t.ink, nw), nw);
    r->val = trx_lbl_fit(trx_txt(r->box, vx, ty, "", &lv_font_montserrat_16, t.ink, vw), vw);
    if (!marks_first) {
        trx_marks_build(r->mk, r->box, 0, 0, w, h, trx_theme().accent, BROW_MARK_T, BROW_MARK_BAR);
    }
}

void trx_brow_select(TrxBoxRow *r, bool on)
{
    for (int i = 0; i < 4; i++) {
        trx_lbl_hide(r->mk[i], !on);
    }
}

int trx_tabstrip_h(void) { return 20; }

void trx_tabstrip_build(lv_obj_t *par, int x, int y, const char *const *titles, int n, int active, TrxTabStrip *s, int max_w)
{
    const TrxTheme &t = trx_theme();
    s->pad = max_w > 0 && n >= 5 && trx_compact() ? 3 : -1;   // T352: five tabs on the compact canvas (480p, 576p) take less room round each tab
    s->par = par;
    s->y = y;
    s->n = n < TRX_TABS_MAX ? n : TRX_TABS_MAX;
    s->active = active;
    int tx = x;
    for (int i = 0; i < s->n; i++) {
        s->title[i] = titles[i];
        s->x[i] = tx;
        tx += tab_item(par, tx, y, i + 1, titles[i], i == active, &s->tab[i], s->pad) + t.space_xs;
    }
}

void trx_tabstrip_set(TrxTabStrip *s, int active)
{
    if (!s->par || active == s->active) {
        return;
    }
    const int was = s->active;
    s->active = active;
    for (int k = 0; k < 2; k++) {
        const int i = k ? active : was;
        if (i < 0 || i >= s->n) {
            continue;
        }
        if (s->tab[i]) {
            lv_obj_delete(s->tab[i]);
            s->tab[i] = 0;
        }
        tab_item(s->par, s->x[i], s->y, i + 1, s->title[i], i == active, &s->tab[i], s->pad);
    }
}

lv_obj_t *trx_divider(lv_obj_t *par, int x, int y, int w)
{
    return trx_box(par, x, y, w, 1, trx_theme().line);
}

lv_obj_t *trx_row_keycap(lv_obj_t *row, int w, int h, char key)
{
    const TrxTheme &t = trx_theme();
    const int cw = 18, ch = h - 8 < 14 ? h - 4 : h - 8;
    lv_obj_t *cap = trx_box(row, w - cw - 10, (h - ch) / 2 - 1, cw, ch, t.surface, 1, t.warn);
    char k[2] = { key, 0 };
    trx_txt(cap, 0, -1, k, &lv_font_montserrat_14, t.warn, cw - 2);
    lv_obj_set_style_text_align(lv_obj_get_child(cap, 0), LV_TEXT_ALIGN_CENTER, 0);
    return cap;
}

void trx_help(lv_obj_t *par, int x, int w, int top, int pitch, int first_y, TrxHelp *h)
{
    const uint32_t m = trx_theme().muted;
    h->top = top;
    h->pitch = pitch;
    h->y = first_y;
    h->help = trx_txt(par, x, first_y, "", &lv_font_montserrat_14, m, w);
    h->note = trx_txt(par, x, first_y, "", &lv_font_montserrat_14, m, w);        // T352: a note is as long as the info text it takes the place of: it wraps (up to four lines) and is never cut
}

void trx_help_place(TrxHelp *h, int nrows)
{
    if (h->top + nrows * h->pitch != h->y) {
        h->y = h->top + nrows * h->pitch;
        lv_obj_set_y(h->help, h->y);
        lv_obj_set_y(h->note, h->y);
    }
}

int trx_btn_h(void) { return 28; }

int trx_btn_w(const char *label, char key)
{
    const TrxTheme &t = trx_theme();
    return trx_text_w(shout(label), t.caption) + 2 * t.space_md + (key ? 14 + t.space_xs : 0);
}

lv_obj_t *trx_btn(lv_obj_t *par, int x, int y, int w, const char *label, TrxBtnStyle style, bool selected, bool disabled, char key)
{
    const TrxTheme &t = trx_theme();
    label = shout(label);
    int lw = trx_text_w(label, t.caption);
    int kw = key ? 14 + t.space_xs : 0;                                   // the letter in the tab strip's keycap, before the label
    if (!w) {
        w = lw + 2 * t.space_md + kw;
    }
    int h = trx_btn_h();
    uint32_t bg = t.surface2, bord = t.line, ink = t.ink;
    bool primary = style == TB_PRIMARY && !disabled;
    if (primary) {
        bg = bord = t.accent;
        ink = t.bg;
    } else if (style == TB_WARN && !disabled) {
        bord = ink = t.warn;
    }
    if (disabled) {                                                      // flat and dim: no border, the text well below an active button's
        bg = t.surface;
        bord = t.surface;
        lv_color_t c = lv_color_mix(lv_color_hex(t.muted), lv_color_hex(t.bg), 130);
        ink = ((uint32_t)c.red << 16) | ((uint32_t)c.green << 8) | c.blue;
    }
    lv_obj_t *b = trx_box(par, x, y, w, h, bg, 1, bord);
    row_marks(b, w, h, selected, primary ? t.ink : 0);
    int lx = (w - lw - kw) / 2 + kw;
    if (key) {
        lv_color_t kc = lv_color_mix(lv_color_hex(t.line), lv_color_hex(t.muted), 150);               // a keycap that stands out from the button, as on the tabs
        uint32_t kcap = ((uint32_t)kc.red << 16) | ((uint32_t)kc.green << 8) | kc.blue;
        lv_color_t dc = lv_color_mix(lv_color_hex(t.line), lv_color_hex(t.bg), 130);
        (void)dc;
        uint32_t capbg = disabled ? t.line : (primary ? t.bg : kcap);
        lv_obj_t *cap = trx_box(b, lx - kw, (h - 14) / 2, 12, 14, capbg, 0, 0);
        char ks[2] = { (char)toupper((unsigned char)key), 0 };
        trx_txt(cap, 3, -1, ks, t.caption, primary ? t.accent : (disabled ? t.muted : t.ink));
    }
    trx_txt(b, lx, key ? (h - 14) / 2 : (h - 16) / 2, label, t.caption, ink);
    lv_obj_set_user_data(b, (void *)(uintptr_t)(selected ? ROW_SEL | ROW_STRONG : 0u));
    return b;
}

int trx_source_chips(lv_obj_t *par, int x, int y, const char *const *names, int n, int active, const uint8_t *flags)
{
    const TrxTheme &t = trx_theme();
    int cx = x;
    for (int i = 0; i < n; i++) {
        const char *l = shout(names[i]);
        bool absent = flags && (flags[i] & 1), focus = flags && (flags[i] & 2);
        int w = trx_text_w(l, t.caption) + 2 * t.space_md;
        lv_obj_t *b = trx_box(par, cx, y, w, 24, i == active ? t.accent_soft : t.surface2, focus ? 2 : 1, focus || i == active ? t.accent : t.line);
        trx_txt(b, t.space_md, 3, l, t.caption, absent ? t.line : (i == active ? t.ink : t.muted));
        cx += w + t.space_sm;
    }
    return cx - x;
}

lv_obj_t *trx_link(lv_obj_t *par, int x, int y, int w, const char *label, TrxTone tone, bool selected)
{
    const TrxTheme &t = trx_theme();
    label = shout(label);
    int lw = trx_text_w(label, t.caption);
    if (!w) {
        w = lw + 2 * t.space_sm;
    }
    lv_obj_t *l = trx_box(par, x, y, w, 20, t.surface2);
    lv_obj_set_style_bg_opa(l, LV_OPA_TRANSP, 0);
    row_marks(l, w, 20, selected);
    trx_txt(l, t.space_sm, 2, label, t.caption, trx_tone_color(tone));
    lv_obj_set_user_data(l, (void *)(uintptr_t)(selected ? ROW_SEL | ROW_STRONG : 0u));
    return l;
}

lv_obj_t *trx_live_box(lv_obj_t *par, int x, int y, int w, int h)
{
    const TrxTheme &t = trx_theme();
    lv_obj_t *b = trx_box(par, x, y, w, h, TRX_LIVE_KEY_RGB);
    return b;
}

TrxWindow trx_window(int total, int sel, int first, int rows)
{
    TrxWindow w;
    if (rows < 1) {
        rows = 1;
    }
    int mg = (rows - 1) / 2 < TRX_SCROLL_MARGIN ? (rows - 1) / 2 : TRX_SCROLL_MARGIN;   // T209 D3: rows kept below and above the selection; a window of 1-2 rows has none
    if (first > sel - mg) {
        first = sel - mg;
    }
    if (sel > first + rows - 1 - mg) {
        first = sel - rows + 1 + mg;
    }
    if (first > total - rows) {
        first = total - rows;
    }
    if (first < 0) {
        first = 0;
    }
    w.first = first;
    w.count = total - first < rows ? total - first : rows;
    if (w.count < 0) {
        w.count = 0;
    }
    w.total = total;
    return w;
}

TrxWindow trx_window_h(int total, int sel, int first, int room, int (*h)(int idx, void *ctx), void *ctx)
{
    TrxWindow w;
    w.total = total;
    w.first = 0;
    w.count = 0;
    if (total < 1) {
        return w;
    }
    if (sel < 0) {
        sel = 0;
    }
    if (sel > total - 1) {
        sel = total - 1;
    }
    if (first > sel - TRX_SCROLL_MARGIN) {               // T209 D3: the window scrolls up while TRX_SCROLL_MARGIN rows still lie above the selection
        first = sel - TRX_SCROLL_MARGIN;
    }
    if (first < 0) {
        first = 0;
    }
    int below = sel + TRX_SCROLL_MARGIN < total - 1 ? sel + TRX_SCROLL_MARGIN : total - 1;   // ... and down while that many lie below it, as far as the room holds them
    int sum = 0;
    for (int i = first; i <= below; i++) {
        sum += h(i, ctx);
    }
    while (sum > room && first < sel) {                  // the selected row has to lie whole inside: the window starts later (the margin below gives way first)
        sum -= h(first, ctx);
        first++;
    }
    int count = 0, used = 0;
    while (first + count < total && (count == 0 || used + h(first + count, ctx) <= room)) {
        used += h(first + count, ctx);
        count++;
    }
    if (first + count == total) {                        // the list's end: the room is filled from the back
        while (first > 0 && used + h(first - 1, ctx) <= room) {
            first--;
            used += h(first, ctx);
            count++;
        }
    }
    w.first = first;
    w.count = count;
    return w;
}

// ---- the overlay root (T167) ---------------------------------------------------------------------------------------------
// LVGL draws a changed rectangle from the topmost opaque object of the ACTIVE SCREEN that covers it (lv_refr_get_top_obj) and the
// top layer afterwards, unconditionally. A panel on lv_layer_top() is never that object: the screen under it is drawn into the
// rectangle first, and with one frame buffer shown directly (both applications) the person sees it for a moment. This container is the
// last child of the active screen, transparent; a panel inside it is found by the search, and nothing under the panel is drawn.
static lv_obj_t *g_ov;
static uint32_t g_ov_gen;

static void ov_gone(lv_event_t *)
{
    g_ov = 0;
    g_ov_gen++;                      // T260 fix review: the panels went with the container now, not at the next trx_overlay() (ui_dialog_render reads the generation before it)
}

lv_obj_t *trx_overlay(void)
{
#ifdef TRX_OVERLAY_ON_TOP_LAYER      // the bench's negative control: the old parent
    return lv_layer_top();
#else
    lv_obj_t *scr = lv_screen_active();
    if (g_ov && lv_obj_get_parent(g_ov) != scr) {
        g_ov = 0;                    // another screen is active: the container of the old one stays with it
    }
    if (!g_ov) {
        g_ov = lv_obj_create(scr);
        lv_obj_remove_style_all(g_ov);
        lv_obj_set_pos(g_ov, 0, 0);
        lv_obj_set_size(g_ov, SW, SH);
        lv_obj_set_flag(g_ov, LV_OBJ_FLAG_SCROLLABLE, false);
        lv_obj_set_flag(g_ov, LV_OBJ_FLAG_CLICKABLE, false);
        lv_obj_add_event_cb(g_ov, ov_gone, LV_EVENT_DELETE, 0);
        g_ov_gen++;
    } else if (lv_obj_get_child(scr, -1) != g_ov) {
        lv_obj_move_foreground(g_ov);
    }
    return g_ov;
#endif
}

uint32_t trx_overlay_gen(void)
{
    return g_ov_gen;
}

// ---- the page change of an overlay panel (T167 5.9) -------------------------------------------------------------------------
TrxPage::TrxPage(lv_obj_t *root, lv_obj_t *keep) : root_(root)
{
    trx_overlay();                                 // the container exists and is the last child of the screen
#ifndef TRX_PAGE_NO_INVALIDATE                     // the bench's negative control: the changes invalidate their own, smaller areas
    if (root_ && !lv_obj_has_flag(root_, LV_OBJ_FLAG_HIDDEN)) {
        if (keep) {
            lv_obj_update_layout(root_);
            lv_area_t r, k, a;
            lv_obj_get_coords(root_, &r);
            lv_obj_get_coords(keep, &k);
            a = r;
            a.y2 = k.y1 - 1;                       // the strip above the kept object ...
            if (a.y2 >= a.y1) {
                lv_obj_invalidate_area(root_, &a);
            }
            a = r;
            a.y1 = k.y2 + 1;                       // ... and the strip below it
            if (a.y2 >= a.y1) {
                lv_obj_invalidate_area(root_, &a);
            }
        } else {
            lv_obj_invalidate(root_);              // first: every later, smaller area lies inside this one and is dropped
        }
    }
#endif
}

TrxPage::~TrxPage()
{
    if (root_ && lv_obj_has_flag(root_, LV_OBJ_FLAG_HIDDEN)) {
        lv_obj_set_flag(root_, LV_OBJ_FLAG_HIDDEN, false);
    }
}

void trx_page_hide(lv_obj_t *root)
{
    if (root && !lv_obj_has_flag(root, LV_OBJ_FLAG_HIDDEN)) {
        lv_obj_set_flag(root, LV_OBJ_FLAG_HIDDEN, true);
    }
}

// ---- the progress bar (T167) ---------------------------------------------------------------------------------------------
// Two plain boxes: a track and, inside it, the fill. lv_bar redraws its whole track (and the indicator over it) whenever the value changes, so
// the filled part flashes the track colour for a moment with one frame buffer shown directly. The fill alone is an opaque object that covers
// what it has to redraw when it grows: LVGL draws it and nothing else.
lv_obj_t *trx_pbar(lv_obj_t *par, int x, int y, int w, int h, uint32_t track, uint32_t fill)
{
    lv_obj_t *t = trx_box(par, x, y, w, h, track);
    lv_obj_t *f = trx_box(t, 0, 0, 1, h, fill);
    lv_obj_set_flag(f, LV_OBJ_FLAG_HIDDEN, true);
    return t;
}

void trx_pbar_set(lv_obj_t *bar, int value, int range)
{
    lv_obj_t *f = lv_obj_get_child(bar, 0);
    if (!f) {
        return;
    }
    int w = lv_obj_get_width(bar);
    int fw = range > 0 && value > 0 ? (int)((int64_t)w * (value > range ? range : value) / range) : 0;
    if (fw <= 0) {
        if (!lv_obj_has_flag(f, LV_OBJ_FLAG_HIDDEN)) {
            lv_obj_set_flag(f, LV_OBJ_FLAG_HIDDEN, true);
        }
        return;
    }
    if (lv_obj_get_width(f) != fw) {
        lv_obj_set_width(f, fw);
    }
    if (lv_obj_has_flag(f, LV_OBJ_FLAG_HIDDEN)) {
        lv_obj_set_flag(f, LV_OBJ_FLAG_HIDDEN, false);
    }
}

// ---- the flow page (T239.6 row 18): the look of the host's flow pages, moved here from hostui.cc unchanged ----------------------------------------

static void fl_place(lv_obj_t *o, int x, int y)
{
    if (lv_obj_get_x(o) != x || lv_obj_get_y(o) != y) {
        lv_obj_set_pos(o, x, y);
    }
}

void trx_flow_build(TrxFlowPage *p, int x, int y, int w, int h, int box_w, int pitch, int box_h)
{
    const TrxTheme &t = trx_theme();
    const lv_font_t *ft = &lv_font_montserrat_24;
    memset(p, 0, sizeof(*p));
    p->border_shown = 0xFFFFFFFFu;                // no frame colour set yet: the first draw sets it, whatever its tone (as after trx_flow_forget)
    p->w = box_w;
    p->pitch = pitch;
    p->h = h;
    p->root = trx_box(trx_overlay(), x, y, w, h, t.bg, 0, 0);
    trx_page_hide(p->root);
    p->box = trx_box(p->root, (w - box_w) / 2, 20, box_w, box_h, t.surface, 3, t.bad);
    p->title = trx_lbl_fit(trx_txt(p->box, 20, 12, "", ft, t.ink, box_w - 40), box_w - 40);
}

void trx_flow_build_line(TrxFlowPage *p, int i)
{
    const int box_w = p->w;
    p->l[i] = trx_lbl_fit(trx_txt(p->box, 20, 58 + i * p->pitch, "", &lv_font_montserrat_16, trx_theme().ink, box_w - 40), box_w - 40);
}

void trx_flow_build_rest(TrxFlowPage *p)
{
    const TrxTheme &t = trx_theme();
    const lv_font_t *fx = &lv_font_montserrat_16;
    const int box_w = p->w;
    p->pctl = trx_txt(p->box, box_w - 140, 58, "", fx, t.ink, 120);
    lv_obj_set_style_text_align(p->pctl, LV_TEXT_ALIGN_RIGHT, 0);
    p->inbox = trx_box(p->box, 20, 236, box_w - 40, 34, t.bg, 1, t.line);
    p->in = trx_lbl_fit(trx_txt(p->inbox, 10, 6, "", fx, t.ink, box_w - 60), box_w - 60);
    p->msg = trx_lbl_fit(trx_txt(p->box, 20, 282, "", fx, t.warn, box_w - 40), box_w - 40);
    p->bar = trx_pbar(p->box, 20, 330, box_w - 40, 10, t.surface2, t.accent);
    p->key = trx_lbl_fit(trx_txt(p->box, 20, 380, "", fx, t.accent, box_w - 40), box_w - 40);
}

void trx_flow_forget(TrxFlowPage *p)
{
    memset(p, 0, sizeof(*p));                     // the screen was cleaned: the objects went with it
    p->border_shown = 0xFFFFFFFFu;
}

bool trx_flow_is_new(const TrxFlowPage *p, const TrxFlowData &d)
{
    const TrxFlowData &s = p->shown;
    if (!p->up || strcmp(s.title, d.title) || s.border != d.border || s.input != d.input || (s.bar < 0) != (d.bar < 0) || s.mcol != d.mcol) {
        return true;
    }
    for (int i = 0; i < TRX_FLOW_LINES; i++) {
        if (s.lcol[i] != d.lcol[i]) {
            return true;
        }
    }
    return false;
}

// The page is as high as what it shows: title, the lines up to the last one, the input box, the bar, the message under it. A page with a bar keeps the
// message row (it appears and goes within one page), so a tick never changes the height.
static void fl_layout(TrxFlowPage *p, const TrxFlowData &d)
{
    const int P = p->pitch;
    if (p->border_shown != d.border) {
        lv_obj_set_style_border_color(p->box, lv_color_hex(d.border), 0);
        p->border_shown = d.border;
    }
    trx_lbl_set(p->title, d.title);
    int n = 0;
    for (int i = 0; i < TRX_FLOW_LINES; i++) {
        trx_lbl_set(p->l[i], d.line[i]);
        trx_lbl_col(p->l[i], d.lcol[i]);
        if (d.line[i][0]) {
            n = i + 1;
        }
    }
    int y = 58 + n * P + 6;
    if (d.input) {
        fl_place(p->inbox, 20, y);
        y += 44;
    }
    trx_lbl_hide(p->inbox, !d.input);
    trx_lbl_set(p->in, d.typed);
    trx_lbl_set(p->pctl, d.pct);
    fl_place(p->pctl, p->w - 140, 58 + (n ? n - 1 : 0) * P);
    trx_lbl_hide(p->pctl, !d.pct[0]);
    trx_lbl_hide(p->bar, d.bar < 0);
    if (d.bar >= 0) {
        fl_place(p->bar, 20, y + 4);
        trx_pbar_set(p->bar, d.bar, 100);
        y += 26;
    }
    fl_place(p->msg, 20, y);
    trx_lbl_set(p->msg, d.msg);
    trx_lbl_col(p->msg, d.mcol);
    if (d.msg[0] || d.bar >= 0) {
        y += 34;
    }
    trx_lbl_hide(p->key, !d.hint[0] || d.hint_foot);
    if (d.hint[0] && !d.hint_foot) {
        y += P;
        fl_place(p->key, 20, y);
        trx_lbl_set(p->key, d.hint);
        y += P;
    }
    int h = y + 14 < 140 ? 140 : y + 14;
    if (lv_obj_get_height(p->box) != h) {
        lv_obj_set_height(p->box, h);
    }
    fl_place(p->box, lv_obj_get_x(p->box), (p->h - h) / 2);      // the scrim's height as built (a new object has no laid-out height yet)
}

void trx_flow_apply(TrxFlowPage *p, const TrxFlowData &d)
{
    if (trx_flow_is_new(p, d)) {
        TrxPage page(p->root);
        fl_layout(p, d);
    } else {
        fl_layout(p, d);
    }
    p->shown = d;
    p->up = true;
}

void trx_flow_hide(TrxFlowPage *p)
{
    if (p->root) {
        trx_page_hide(p->root);
    }
    p->up = false;
}

// ---- the start-up splash -------------------------------------------------------------------------------
static lv_obj_t *sp_root, *sp_bar, *sp_label;
static int sp_n;
static void sp_gone(lv_event_t *)
{
    sp_root = sp_bar = sp_label = 0;  // the splash went with its screen (a clean): a later close or relayout finds nothing to delete
}

static char sp_product[48], sp_what[48], sp_version[96], sp_text[96];   // what the splash shows, to draw it again for another canvas
static int sp_step;

void trx_splash_open(lv_obj_t *scr, const char *product, const char *what, const char *version, int nsteps)
{
    trx_splash_close();
    const TrxTheme &t = trx_theme();
    sp_n = nsteps > 0 ? nsteps : 1;
    snprintf(sp_product, sizeof(sp_product), "%s", product ? product : "");
    snprintf(sp_what, sizeof(sp_what), "%s", what ? what : "");
    snprintf(sp_version, sizeof(sp_version), "%s", version ? version : "");
    sp_text[0] = 0;
    sp_step = 0;
    sp_root = trx_box(scr, 0, 0, SW, SH, t.bg);
    lv_obj_add_event_cb(sp_root, sp_gone, LV_EVENT_DELETE, 0);
    int oy = (SH - TRX_CANVAS_FULL_H) / 2;           // the splash block stays centred when the canvas is shorter or taller than 540
    int bw = SW < 480 ? SW - 40 : 400, bx = (SW - bw) / 2;
    int w = trx_text_w(product, t.title);
    trx_txt(sp_root, (SW - w) / 2, 170 + oy, product, t.title, t.ink);
    w = trx_text_w(what, t.heading);
    trx_txt(sp_root, (SW - w) / 2, 214 + oy, what, t.heading, t.ok);
    w = trx_text_w(version, t.caption);
    trx_txt(sp_root, (SW - w) / 2, 252 + oy, version, t.caption, t.muted);
    sp_bar = trx_pbar(sp_root, bx, 310 + oy, bw, 6, t.surface2, t.accent);
    trx_pbar_set(sp_bar, 0, sp_n);
    sp_label = trx_txt(sp_root, bx, 326 + oy, "", t.body, t.muted, bw);
}

// The canvas changed while the splash is up: it is drawn again for the new size, at the step it was.
void trx_splash_relayout(lv_obj_t *scr)
{
    if (!sp_root) {
        return;
    }
    char pr[sizeof(sp_product)], wh[sizeof(sp_what)], ve[sizeof(sp_version)], tx[sizeof(sp_text)];
    int n = sp_n, st = sp_step;
    snprintf(pr, sizeof(pr), "%s", sp_product);
    snprintf(wh, sizeof(wh), "%s", sp_what);
    snprintf(ve, sizeof(ve), "%s", sp_version);
    snprintf(tx, sizeof(tx), "%s", sp_text);
    trx_splash_open(scr, pr, wh, ve, n);
    trx_splash_step(st, tx);
}

void trx_splash_step(int step, const char *label)
{
    if (!sp_root) {
        return;
    }
    trx_pbar_set(sp_bar, step < 0 ? 0 : (step > sp_n ? sp_n : step), sp_n);
    lv_label_set_text(sp_label, label ? label : "");
    sp_step = step;
    snprintf(sp_text, sizeof(sp_text), "%s", label ? label : "");
}

bool trx_splash_up(void) { return sp_root != 0; }

void trx_splash_close(void)
{
    if (sp_root) {
        lv_obj_delete(sp_root);
    }
    sp_root = sp_bar = sp_label = 0;
}

// ---- the search overlay (T192.4) ---------------------------------------------------------------------
#define FIND_QSHOW 31
static lv_obj_t *g_find, *g_find_pn;                 // the backdrop (kept across keys) and the panel (made again per state)
static int g_find_x, g_find_w, g_find_bottom, g_find_cw, g_find_ch;

// The backdrop is a child of trx_overlay(): the last child of the active screen, which LVGL's search for the topmost covering object finds, so nothing under the panel is drawn (on the top layer
// the page under it is drawn into the frame first, and both applications show that one frame buffer directly). A frame rebuild (lv_obj_clean of the screen) deletes the container with the backdrop:
// the hook forgets both pointers, trx_find_up() says false, and the caller shows the state again.
static void find_gone(lv_event_t *)
{
    g_find = g_find_pn = 0;
}

bool trx_find_up(void) { return g_find != 0; }

void trx_find_hide(void)
{
    lv_obj_t *o = g_find;
    g_find = g_find_pn = 0;
    if (o) {
        lv_obj_delete(o);
    }
}

bool trx_find_probe(int *panel_x, int *panel_w, int *panel_bottom)
{
    if (!g_find) {
        return false;
    }
    *panel_x = g_find_x;
    *panel_w = g_find_w;
    *panel_bottom = g_find_bottom;
    return true;
}

void trx_find_show(const TrxFindView &v)
{
    const TrxTheme &t = trx_theme();
    const int cw = trx_canvas_w(), ch = trx_canvas_h(), gut = 16;
    const int pw = cw - 2 * gut < 800 ? cw - 2 * gut : 800;
    const int px = (cw - pw) / 2;
    const int top = t.topbar_h;
    const int py = 14;
    const int rh = trx_row_h() + 6, qh = 44, fh = 30;
    const int hh = v.empty && v.nrow ? (int)lv_font_get_line_height(t.caption) + 10 : 0;     // "Recent" heading over the first row
    const int ph = qh + hh + TRX_FIND_ROWS * rh + fh + 6;
    // One solid box over the whole content area under the top bar (a blend would read the destination: about 100 ms for a full screen on the board): the page's rail, values,
    // badges, "1-9 of 13" and its own key bar stay behind it; the panel's footer is the only key bar while the overlay is open. The box stays while the state changes; only the panel is made again.
    if (g_find && (g_find_cw != cw || g_find_ch != ch || lv_obj_get_parent(g_find) != trx_overlay())) {
        trx_find_hide();
    }
    if (!g_find) {
        g_find = trx_box(trx_overlay(), 0, top, cw, ch - top, t.bg);
        lv_obj_add_event_cb(g_find, find_gone, LV_EVENT_DELETE, 0);
        g_find_cw = cw;
        g_find_ch = ch;
    }
    if (g_find_pn) {
        lv_obj_delete(g_find_pn);
        g_find_pn = 0;
    }
    lv_obj_t *pn = trx_box(g_find, px, py, pw, ph, t.surface, 2, t.accent);
    g_find_pn = pn;
    const int iw = pw - 4;                                           // the panel's inside: the 2 px border is not part of it, a child of the full width would paint over the border
    g_find_x = px;
    g_find_w = pw;
    g_find_bottom = top + py + ph;
    // the query line
    char q[FIND_QSHOW + 4];
    snprintf(q, sizeof(q), "%s_", v.query ? v.query : "");
    trx_txt(pn, 14, (qh - (int)lv_font_get_line_height(t.caption)) / 2, "Find", t.caption, t.muted);
    trx_txt(pn, 14 + trx_text_w("Find", t.caption) + 12, (qh - (int)lv_font_get_line_height(t.heading)) / 2, q, t.heading, t.ink, iw - 100);
    trx_box(pn, 0, qh - 1, iw, 1, t.line);
    if (hh) {
        trx_txt(pn, 14, qh + 5, "Recent", t.caption, t.muted);
    }
    // the rows: tag, label, path, value. The three columns are as wide as the longest text of the window needs (a short value or none leaves its width to the label); when they do not fit,
    // the label keeps at least 35% of the rest and the value and the path share what is left.
    const int tagw = 60, lx = 14 + tagw + 10, rw = iw - 28, gap = 8;
    int lnat = 0, pnat = 0, vnat = 0;
    for (int i = 0; i < v.nrow; i++) {
        const int l = trx_text_w(v.row[i].label ? v.row[i].label : "", t.body);
        const int a = trx_text_w(v.row[i].path ? v.row[i].path : "", t.caption);
        const int b = v.row[i].value && v.row[i].value[0] ? trx_text_w(v.row[i].value, t.caption) : 0;
        lnat = l > lnat ? l : lnat;
        pnat = a > pnat ? a : pnat;
        vnat = b > vnat ? b : vnat;
    }
    const int avail = rw - tagw - 10 - gap * (vnat ? 2 : 1);
    int pcol = pnat, vcol = vnat, lw = avail - pnat - vnat;
    if (lnat + pnat + vnat > avail) {
        const int lmin = lnat < avail * 35 / 100 ? lnat : avail * 35 / 100, rest = avail - lmin;
        const int vcap = rest * 50 / 100;
        vcol = vnat < vcap ? vnat : vcap;
        pcol = pnat < rest - vcol ? pnat : rest - vcol;
        lw = avail - pcol - vcol;
    }
    const int pxc = lx + lw + gap, vx = pxc + pcol + gap;
    for (int i = 0; i < TRX_FIND_ROWS; i++) {
        const int y = qh + hh + i * rh;
        if (i >= v.nrow) {
            continue;
        }
        const TrxFindRow &r = v.row[i];
        const bool sel = v.first + i == v.selected;
        if (sel) {
            trx_box(pn, 0, y, iw, rh, t.accent_soft);
        }
        const uint32_t ink = r.dim ? t.muted : t.ink;
        const int yb = y + (rh - (int)lv_font_get_line_height(t.body)) / 2, yc = y + (rh - (int)lv_font_get_line_height(t.caption)) / 2;
        trx_txt(pn, 14, yc, r.tag, t.caption, r.dim ? t.muted : t.accent);
        char b1[96], b2[96], b3[96];
        trx_txt(pn, lx, yb, trx_fit_mid(r.label, lw, t.body, b1, sizeof(b1)), t.body, ink);
        trx_txt(pn, pxc, yc, trx_fit_mid(r.path, pcol, t.caption, b2, sizeof(b2)), t.caption, t.muted);
        if (r.value && r.value[0] && vcol > 20) {
            trx_txt(pn, vx, yc, trx_fit_mid(r.value, vcol, t.caption, b3, sizeof(b3)), t.caption, t.muted);
        }
    }
    if (v.nrow == 0 && v.empty) {
        trx_txt(pn, 14, qh + 12, "Type to search settings, pages and actions", t.body, t.muted);
    } else if (v.nrow == 0) {
        trx_txt(pn, 14, qh + 12, "No match - try fewer letters", t.body, t.muted);
    }
    // the footer: the keys that work in this state (the one key bar while the overlay is open)
    const int fy = qh + hh + TRX_FIND_ROWS * rh;
    trx_box(pn, 0, fy, iw, 1, t.line);
    char f[32];
    f[0] = 0;
    if (v.total > 0) {
        snprintf(f, sizeof(f), "%d of %d", v.selected + 1, v.total);
    }
    const int fw = f[0] ? trx_text_w(f, t.caption) + 14 : 0;
    if (v.reason && v.reason[0]) {                                   // the selected row cannot run now: its reason, once, in place of the key hints (RETURN on it does nothing)
        char rb[160];
        trx_txt(pn, 14, fy + 9, trx_fit_mid(v.reason, iw - 28 - fw - 12, t.caption, rb, sizeof(rb)), t.caption, t.warn);
    } else {
        trx_txt(pn, 14, fy + 9, v.nrow ? "RETURN open   CRSR move   + - page   <- close" : "type to search   <- close", t.caption, t.muted);
    }
    if (f[0]) {
        trx_txt(pn, iw - 14 - trx_text_w(f, t.caption), fy + 9, f, t.caption, t.ink);
    }
}

// ---- the questions (T239.6 D19) ----------------------------------------------------------------------------------------------------------

void trx_question_line(lv_obj_t *line, const char *text, uint32_t col)
{
    trx_lbl_set(line, text);
    trx_lbl_col(line, col);
}

#define QB_P(compact) ((compact) ? 24 : 28)
void trx_qbox_build(TrxQBox *b, int cw)
{
    const TrxTheme &t = trx_theme();
    const bool cp = trx_compact();
    const int qw = 560 < cw - 40 ? 560 : cw - 40, p = QB_P(cp);
    const lv_font_t *ft = &lv_font_montserrat_24, *fx = &lv_font_montserrat_16;
    b->root = trx_box(trx_overlay(), (cw - qw) / 2, 150, qw, 58 + 4 * p + 14, t.surface, 3, t.accent);
    trx_page_hide(b->root);
    b->title = trx_lbl_fit(trx_txt(b->root, 20, 12, "", ft, t.ink, qw - 40), qw - 40);
    b->l0 = trx_lbl_fit(trx_txt(b->root, 20, 58, "", fx, t.ink, qw - 40), qw - 40);
    b->l1 = trx_lbl_fit(trx_txt(b->root, 20, 58 + p, "", fx, t.muted, qw - 40), qw - 40);
    b->keys = trx_lbl_fit(trx_txt(b->root, 20, 58 + 3 * p, "", fx, t.accent, qw - 40), qw - 40);
}

bool trx_qbox_up(const TrxQBox *b) { return b->root && !lv_obj_has_flag(b->root, LV_OBJ_FLAG_HIDDEN); }

void trx_qbox_hide(TrxQBox *b)
{
    if (trx_qbox_up(b)) {
        trx_page_hide(b->root);
    }
}

void trx_qbox_show(TrxQBox *b, int cw, int ch, const char *title, const char *l0, const char *l1, const char *keys)
{
    if (!b->root) {
        return;
    }
    const int qw = 560 < cw - 40 ? 560 : cw - 40, h = 58 + 4 * QB_P(trx_compact()) + 14;
    if (!trx_qbox_up(b)) {
        TrxPage page(b->root);
        lv_obj_set_size(b->root, qw, h);
        lv_obj_set_pos(b->root, (cw - qw) / 2, (ch - h) / 2);
        trx_lbl_set(b->title, title);
        trx_lbl_set(b->l0, l0);
        trx_lbl_set(b->l1, l1);
        trx_lbl_set(b->keys, keys);
    } else {
        trx_lbl_set(b->l0, l0);
        trx_lbl_set(b->l1, l1);
    }
}

// ---- the start panel ------------------------------------------------------------------------------------------------

void trx_start_build(TrxStartPanel *p, int step)
{
    const TrxTheme &t = trx_theme();
    const int w = 600;
    if (step == 0) {
        p->root = trx_box(trx_overlay(), (SW - w) / 2, 130 + (SH - TRX_CANVAS_FULL_H) / 2, w, 190, t.surface, 1);
        trx_page_hide(p->root);
        p->title = trx_txt(p->root, 20, 14, "", &lv_font_montserrat_24, t.ink, w - 40);
    } else if (p->root) {
        p->text = trx_txt(p->root, 20, 66, "", H_TEXT, t.ink, w - 110);
        p->pct = trx_txt(p->root, w - 80, 66, "", H_TEXT, t.muted);
        p->bar = trx_pbar(p->root, 20, 104, w - 40, 6, t.surface2, t.accent);
        p->hint = trx_txt(p->root, 20, 126, "", H_SMALL, t.muted, w - 40);
        p->err = trx_txt(p->root, 20, 146, "", H_SMALL, t.bad, w - 40);
    }
}

void trx_start_forget(TrxStartPanel *p)
{
    p->root = p->title = p->text = p->pct = p->bar = p->hint = p->err = 0;
}

void trx_start_open(TrxStartPanel *p, const char *title, const char *text, const char *hint)
{
    TrxPage page(p->root);
    trx_lbl_set(p->title, title);
    trx_lbl_set(p->err, "");
    trx_lbl_set(p->text, text);
    trx_lbl_set(p->pct, "");
    trx_lbl_set(p->hint, hint);
    trx_pbar_set(p->bar, 0, 100);
    trx_lbl_hide(p->bar, true);          // T356: a start has no bar until it counts bytes (trx_start_bar)
}

void trx_start_step(TrxStartPanel *p, const char *text, const char *hint)
{
    TrxPage page(p->root, p->bar);       // line and hint together: one redraw of the panel, its bar row stays as it is
    if (text) {
        trx_lbl_set(p->text, text);
    }
    trx_lbl_set(p->hint, hint);
}

void trx_start_text(TrxStartPanel *p, const char *text)
{
    trx_lbl_set(p->text, text);
}

void trx_start_bar(TrxStartPanel *p, int pct)
{
    if (pct < 0) {                       // T356: a step that counts nothing shows its line of text only
        trx_lbl_set(p->pct, "");
        trx_lbl_hide(p->bar, true);
        return;
    }
    trx_lbl_hide(p->bar, false);
    char sp[8];
    snprintf(sp, sizeof(sp), "%d", pct);
    strcat(sp, "%");                     // not through the format: the firmware's printf has no %%
    trx_lbl_set(p->pct, sp);
    trx_pbar_set(p->bar, pct, 100);
}

void trx_start_error(TrxStartPanel *p, const char *text)
{
    trx_lbl_set(p->err, text);
}

void trx_start_notice(TrxStartPanel *p, const char *text)
{
    lv_obj_set_y(p->err, text[0] ? 96 : 146);
    trx_lbl_set(p->err, text);
}

void trx_start_close(TrxStartPanel *p)
{
    if (p->root) {
        trx_page_hide(p->root);
    }
}

int trx_start_bar_px(const TrxStartPanel *p, int *track_w)
{
    lv_obj_t *f = p->bar && !lv_obj_has_flag(p->bar, LV_OBJ_FLAG_HIDDEN) ? lv_obj_get_child(p->bar, 0) : NULL;     // T356: a bar that is not shown has no fill
    if (track_w) {
        *track_w = p->bar ? lv_obj_get_width(p->bar) : 0;
    }
    return f && !lv_obj_has_flag(f, LV_OBJ_FLAG_HIDDEN) ? lv_obj_get_width(f) : 0;
}

// ---- the colour test ------------------------------------------------------------------------------------------------
void trx_colortest_build(TrxColorTest *c, lv_obj_t *par, int step, const char *text)
{
    static const uint32_t sw[] = { 0x000000, 0x070a12, 0x0d1220, 0x111827, 0x273047, 0x404040, 0x808080, 0xc0c0c0, 0xffffff,
                                   0xff0000, 0x00ff00, 0x0000ff, 0x800000, 0x008000, 0x000080, 0x8376ff, 0x6de7ff, 0xff7a72, 0xffc15a };
    const TrxTheme &t = trx_theme();
    const int n = (int)(sizeof(sw) / sizeof(sw[0]));
    const bool compact = trx_compact();
    if (step == 0) {
        c->screen = trx_box(par, 0, 0, SW, SH, t.bg, 0);
        lv_obj_set_flag(c->screen, LV_OBJ_FLAG_HIDDEN, true);
        c->layer = 0;
    } else if (step <= 4 && c->screen) {
        for (int i = (step - 1) * 5; i < n && i < step * 5; i++) {
            int cols = compact ? 4 : 5, pitch = compact ? 150 : 180, bw = compact ? 134 : 160, bh = compact ? 62 : 90, py = compact ? 76 : 110;
            int x = 20 + (i % cols) * pitch, y = (compact ? 48 : 60) + (i / cols) * py;
            trx_box(c->screen, x, y, bw, bh, sw[i], 0);
            char b[16];
            snprintf(b, sizeof(b), "%06x", (unsigned)sw[i]);
            trx_txt(c->screen, x, y + bh + 2, b, H_SMALL, t.ink);
        }
    } else if (c->screen) {
        lv_obj_t *ct = trx_txt(c->screen, 20, 12, text, H_TEXT, t.ink, compact ? SW - 40 : 0);
        if (compact) {
            lv_obj_set_height(ct, lv_font_get_line_height(lv_obj_get_style_text_font(ct, LV_PART_MAIN)));
        }
        c->layer = trx_box(c->screen, 0, 0, SW, SH, 0x000000, 0);
        lv_obj_set_flag(c->layer, LV_OBJ_FLAG_HIDDEN, true);
    }
}

void trx_colortest_pattern(TrxColorTest *c, char pat)
{
    lv_obj_t *l = c->layer;
    if (!l) {
        return;
    }
    if (!pat) {
        if (!lv_obj_has_flag(l, LV_OBJ_FLAG_HIDDEN)) {
            lv_obj_set_flag(l, LV_OBJ_FLAG_HIDDEN, true);
        }
        return;
    }
    lv_obj_clean(l);
    static const uint32_t col[] = { 0xff0000, 0x00ff00, 0x0000ff, 0x000000 };
    static const char names[] = "rgbk";
    const char *f = strchr(names, pat);
    if (f) {
        lv_obj_set_style_bg_color(l, lv_color_hex(col[f - names]), 0);
    } else {
        lv_obj_set_style_bg_color(l, lv_color_hex(0x000000), 0);
        if (pat == 'v') {
            for (int x = 0; x < SW; x += 2) trx_box(l, x, 0, 1, SH, 0xff0000, 0);
        } else if (pat == 'h') {
            for (int y = 0; y < SH; y += 2) trx_box(l, 0, y, SW, 1, 0xff0000, 0);
        }
    }
    if (lv_obj_has_flag(l, LV_OBJ_FLAG_HIDDEN)) {
        lv_obj_set_flag(l, LV_OBJ_FLAG_HIDDEN, false);
    }
}

// ---- the page of a host-style view (T239.6 D19) --------------------------------------------------------------------------------------------
lv_obj_t *trx_page_title(lv_obj_t *p, int x, int y, const char *s)
{
    return trx_txt(p, x, y, s, &lv_font_montserrat_24, trx_theme().ink);
}

lv_obj_t *trx_page_sub(lv_obj_t *p, int x, int y, int w, const char *s, bool compact)
{
    lv_obj_t *l = trx_txt(p, x, y, s, &lv_font_montserrat_14, trx_theme().muted, compact ? w : 0);
    if (compact) {
        lv_obj_set_height(l, lv_font_get_line_height(&lv_font_montserrat_14));
    }
    return l;
}

lv_obj_t *trx_page_line(lv_obj_t *p, int x, int y, int w)
{
    return trx_lbl_fit(trx_txt(p, x, y, "", &lv_font_montserrat_14, trx_theme().muted, w), w);
}

lv_obj_t *trx_page_pos(lv_obj_t *p, int x, int y, int w)
{
    lv_obj_t *l = trx_txt(p, x, y, "", &lv_font_montserrat_14, trx_theme().muted, w);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_RIGHT, 0);
    return l;
}

lv_obj_t *trx_page_hint(lv_obj_t *p, int x, int y, const char *s)
{
    return trx_txt(p, x, y, s, &lv_font_montserrat_16, trx_theme().muted);
}

lv_obj_t *trx_page_box(lv_obj_t *p, int x, int y, int w, int h)
{
    return trx_box(p, x, y, w, h, trx_theme().bg, 0);
}

void trx_marks_build(lv_obj_t **mk, lv_obj_t *par, int x, int y, int w, int h, uint32_t col, int t, int bar)
{
    mk[0] = trx_box(par, x, y, w, t, col, 0);
    mk[1] = trx_box(par, x, y + h - t, w, t, col, 0);
    mk[2] = trx_box(par, x, y, bar, h, col, 0);
    mk[3] = trx_box(par, x + w - t, y, t, h, col, 0);
    for (int i = 0; i < 4; i++) {
        lv_obj_set_flag(mk[i], LV_OBJ_FLAG_CLICKABLE, false);
        lv_obj_add_flag(mk[i], LV_OBJ_FLAG_HIDDEN);
    }
}

void trx_marks_show(lv_obj_t **mk, bool on)
{
    if (!mk[0]) {
        return;
    }
    for (int i = 0; i < 4; i++) {
        if (lv_obj_has_flag(mk[i], LV_OBJ_FLAG_HIDDEN) == on) {   // only a change invalidates the strip
            if (on) {
                lv_obj_remove_flag(mk[i], LV_OBJ_FLAG_HIDDEN);
            } else {
                lv_obj_add_flag(mk[i], LV_OBJ_FLAG_HIDDEN);
            }
        }
    }
}

lv_obj_t *trx_info_panel(lv_obj_t *p, int x, int y, int w, int h, lv_obj_t **lines, int n, int pitch)
{
    const TrxTheme &t = trx_theme();
    lv_obj_t *pn = trx_box(p, x, y, w, h, t.surface, 1);
    for (int i = 0; i < n; i++) {
        lines[i] = trx_lbl_fit(trx_txt(pn, 12, 8 + i * pitch, "", &lv_font_montserrat_14, t.ink, w - 24), w - 24);
    }
    return pn;
}

void trx_confirm_build(TrxConfirm *c, lv_obj_t *par, int x, int y, int w, int h, const char *hint)
{
    const TrxTheme &t = trx_theme();
    c->root = trx_box(par, x, y, w, h, t.surface, 1, t.accent);
    trx_page_hide(c->root);
    c->title = trx_txt(c->root, 20, 14, "", &lv_font_montserrat_24, t.ink, w - 40);
    c->text = trx_txt(c->root, 20, 60, "", &lv_font_montserrat_16, t.ink, w - 40);
    c->hint = trx_txt(c->root, 20, 160, hint, &lv_font_montserrat_14, t.muted, w - 40);
}
