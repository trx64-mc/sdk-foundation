// The shared view layer of both applications (T104 D8: one of the two named rebuilds).
//
// It is the LVGL prototype in TRX64-Ultimate/docs/lvgl_ui_project and lvgl_ui_terminal, built: the same
// 960 x 540 canvas our pixel layer has (trx_lv_port.h:21-22), the same geometry (sidebar 148, top bar 36,
// tab strip 38, footer 28), the same palette, and the same two presentations - one navigation engine with
// a style table, not two user interfaces (T104 5.8).
//
// Nothing here knows what a core is. The shell is given a route (areas and tabs) and a content callback;
// where the route comes from is the caller's business: the host application has one area, a core
// application takes its own out of the bundle's descriptor.
#ifndef TRX_VIEW_H
#define TRX_VIEW_H

#include <stdint.h>
#include "lvgl.h"

// ---- skins (T104 5.8: the two prototypes differ in palette and typography, nothing else) --------------
enum TrxSkin { TRX_SKIN_PANEL = 0, TRX_SKIN_TERMINAL = 1 };

struct TrxTheme {
    uint32_t bg, surface, surface2, line, ink, muted;
    uint32_t accent, ok, warn, bad, accent_soft;
    const lv_font_t *caption, *body, *heading, *display, *title;
    uint8_t sidebar_w, topbar_h, tabbar_h, footer_h;
    uint8_t space_xs, space_sm, space_md, space_lg, space_xl;
    uint8_t radius;
    bool uppercase;                  // the terminal skin shouts its labels, the panel skin does not
};

// T164 D10a: the canvas the view is laid out on. 960 x 540 (trx_compact() false), or the mode's own size when the mode is narrower than 960
// (576p: 720 x 540, T259 D17; trx_canvas_for in trxcanvas.h): then the shell has a narrower rail and thinner bars and every caller lays out for the width it is given
// (trx_canvas_w / _h). The caller builds the frame again after a change (trx_shell_forget()).
void trx_canvas_set(int w, int h);
int trx_canvas_w(void);
int trx_canvas_h(void);
bool trx_compact(void);

void trx_skin_set(TrxSkin s);
// One of the seven colour schemes of the panel skin (0 Standard Blue, 1 Ultimate Black = the concept, 2 C128 Style, 3 Commodore Blue, 4-6 Commodore 1-3); the next frame uses it.
void trx_scheme_set(int n);
TrxSkin trx_skin(void);
const TrxTheme &trx_theme(void);

// ---- primitives (the two hostui.cc already had, moved here unchanged in behaviour) --------------------
lv_obj_t *trx_box(lv_obj_t *par, int x, int y, int w, int h, uint32_t bg, int border = 0,
                  uint32_t bcol = 0, uint8_t border_side = LV_BORDER_SIDE_FULL);
lv_obj_t *trx_txt(lv_obj_t *par, int x, int y, const char *s, const lv_font_t *f, uint32_t col, int w = 0);
int trx_text_w(const char *s, const lv_font_t *f);

// ---- the route (T104 5.8: a function key picks an area, a number key picks a visible tab) -------------
#define TRX_TABS_MAX  8
#define TRX_AREAS_MAX 8

struct TrxTab {
    uint8_t n;                       // the printed number, 1..5; a route is learned as F<key>, <n>
    const char *title;
    uint8_t view;                    // what the caller draws there; the shell never interprets it
    const char *arg;                 // optional: the settings group, the host page name
};

struct TrxArea {
    const char *key;                 // "F1".."F8", printed as the logical key, never as Shift+F1
    const char *title;
    const TrxTab *tabs;
    uint8_t ntabs;
};

struct TrxRoute {
    const TrxArea *areas;
    uint8_t nareas;
    bool app_mode;                   // an application's own screens (T104.3 D9.1): no rail of areas, the content takes the whole width
};

// ---- the status line of the top bar -------------------------------------------------------------------
#define TRX_CHIPS_MAX 4
struct TrxChip { const char *label; uint32_t tone; };

// T239.6 row 0: the host application's frame as a variant of the shell (hostui.cc is the only caller). The rail has no tab strip: five areas of
// 38 px items with a key box and an accent bar, the top bar carries a second brand word (TrxShellInfo::section) and the host's own chip set in a
// holder at the right, the foot is a left-aligned legend (one line cut with dots, two lines wrapped on a compact canvas) that the caller
// writes through trx_host_foot_set(). Colours and fonts are the host's (surface panel, Montserrat), not the skin's.
#define TRX_HOST_CHIPS_MAX 8
struct TrxHostLook {
    int nav_w;                       // the rail's width on a compact canvas (as wide as its longest name needs); 170 on the full canvas
    struct { const char *label; bool ok; } chips[TRX_HOST_CHIPS_MAX];   // the first one stands rightmost
    uint8_t nchips;
};

struct TrxShellInfo {
    const char *product;             // "TRX64"
    const char *section;             // "/ UI", "/ BOOT"
    const char *activity;            // "IDLE", "RUNNING"
    TrxChip chips[TRX_CHIPS_MAX];
    uint8_t nchips;
    const char *footer_left;         // "R/S  CLOSE"
    const char *footer_right;        // "F1-F8 AREA  1-5 TAB  R/S CLOSE"
    const TrxHostLook *host;         // null: the core application's frame; set: the host's variant (above)
    bool footer_start;               // the legend stands at the left of the foot, as in the host's frame (the page Apps)
};

// Draws the frame on `scr` and returns the content pane, whose origin is its own (0,0). The caller fills
// the pane and calls this again for the next frame.
//
// The frame is only rebuilt when something in it changed - the area, the tab, a chip, the activity word.
// Moving the selection inside a tab is the common case and then only the content pane is cleared, which
// is the difference between redrawing 960 x 540 and redrawing the list. The core application's menu used
// to feel slow for exactly this kind of reason (T93 5.14).
lv_obj_t *trx_shell(lv_obj_t *scr, const TrxShellInfo &info, const TrxRoute &route, int area, int tab);

// The host variant's parts, for the caller's own writers and probes (null while no host frame stands). The rail items are restyled in place, the
// chips holder and the foot label are kept for the life of the frame.
lv_obj_t *trx_host_nav_item(int i);
lv_obj_t *trx_host_chips_box(void);
lv_obj_t *trx_host_foot_label(void);
// Writes a legend into the host's foot label (any label made by the variant): on the compact canvas a line that is wider than the foot breaks between two keys
// (four spaces), never inside a phrase; the label's width follows its text.
void trx_host_foot_set(lv_obj_t *l, const char *s);

// How often the frame was rebuilt rather than kept. For the benches; it only ever grows.
uint32_t trx_shell_frames(void);
// How often only a part of the frame was redrawn (the top bar, two rail items, the strip's tabs): an area or tab key, a media chip.
uint32_t trx_shell_partials(void);

// The caller cleared the screen behind the shell's back: the next call rebuilds the frame.
void trx_shell_forget(void);

int trx_content_w(void);
int trx_content_h(void);
bool trx_strip_probe(int *right, int *room, int *ntabs);                         // bench: where the last tab of the strip ends, the strip's width, the tab count (false: no strip)
bool trx_nav_probe(int i, int *label_end, int *label_room, int *key_x);   // bench: the rail item i's label text end, the label's room, the key's x
bool trx_foot_probe(char *txt, int n, int *text_w);                      // bench: the legend as drawn and its text's width
// T299 P6: where the rail item of area i (the route's order) and the tab at place i of the strip stand on the screen (a core's tour marks them); false: not drawn
bool trx_nav_rect(int i, int *x, int *y, int *w, int *h);
bool trx_tab_rect(int i, int *x, int *y, int *w, int *h);

// ---- rows: the flat list both prototypes use everywhere ----------------------------------------------
struct TrxRow {
    const char *label;
    const char *value;               // right-aligned, accent when `strong`
    bool selected;
    bool strong;
    bool dim;
    bool mark;                       // T187 D9: a small ring beside the label (a setting that takes effect at the next reset)
    bool heading;                    // T187 D1: a quiet divider that names the group below it: small muted capitals, never selected
    bool warn;                       // T311: the value is drawn amber, selected or not (a chosen ROM file that was not used); last, so the positional initialisers stay as they are
};

// y of the next row. `w` 0 = the full content width. The object is returned by `trx_row_at` so a
// caller can keep it and move the selection without building the row again.
int trx_row(lv_obj_t *par, int x, int y, int w, const TrxRow &r);
lv_obj_t *trx_row_at(lv_obj_t *par, int x, int y, int w, const TrxRow &r, int *next_y);
int trx_row_h(void);                     // T209 D1: every row is one line; the height without the 1 px gap
// The ring of T187 D9 (a value that takes effect at the next reset): one object at x, y of `par`, in the colour `col`; `bg` is what is behind it.
lv_obj_t *trx_reset_mark(lv_obj_t *par, int x, int y, uint32_t col, uint32_t bg);
int trx_reset_mark_w(void);
// T209: `s` cut in the middle ("start...end.ext") until it is at most `w` pixels wide in `font`; `buf` holds the result (s itself when it fits).
const char *trx_fit_mid(const char *s, int w, const lv_font_t *font, char *buf, int n);
// T228 R21, "Filename overflow squeeze" as TRX64-Ultimate (browsable_root.h:186-233): `quarter` 0 None (the name cut at the end, no mark), 1 Beginning, 2 Middle, 3 End: the
// `quarter` -1: T209's trx_fit_mid. The kept characters are split quarter/4 before and the rest after a '~' that takes the first character of the tail. The most characters that fit `w` pixels are kept.
const char *trx_fit_name(const char *s, int w, const lv_font_t *font, char *buf, int n, int quarter);

// Select or deselect a row that already exists: its four selection strips and the value's colour,
// nothing rebuilt. A key that only moves the selection must not redraw the pane (T104, board 2026-10-16:
// the core application took 0.5-1 s per key because every key rebuilt every row).
void trx_row_select(lv_obj_t *row, bool on);

// New text, colours and selection for a row that exists, for a list whose window scrolled or whose value changed. False when the
// row's structure differs (sub line, value): then it has to be built again.
bool trx_row_retext(lv_obj_t *row, const TrxRow &r, int w);
bool trx_row_value_cy(lv_obj_t *row, int *lab_cy, int *val_cy);   // the bench's probe: false when the row has no value
bool trx_row_texts(lv_obj_t *row, char *lab, char *val, int n);    // the bench's T205 P3 probe: the texts the row's label and value objects hold

// Would trx_shell() keep the frame it has, for this screen and this route? Then the caller may update
// the content pane in place instead of letting trx_shell clean it.
bool trx_shell_same(lv_obj_t *scr, const TrxShellInfo &info, const TrxRoute &route, int area, int tab);

// A heading above a group of rows, as "MEDIA" / "MACHINE" in the prototype's C64 screen.
int trx_kicker(lv_obj_t *par, int x, int y, const char *s);

// ---- panels and their parts (the prototype's panel.xml, action_row.xml, status_chip.xml) -------------
// A panel with its kicker line and an optional chip at the right of it. Returns the panel; its inside
// starts below the kicker at `trx_panel_top()`.
lv_obj_t *trx_panel(lv_obj_t *par, int x, int y, int w, int h, const char *kicker,
                    const char *chip, uint32_t chip_tone);
int trx_panel_top(void);

// title + subtitle on the left, a coloured meta word on the right: the STATUS rows of the Home screen.
int trx_action_row(lv_obj_t *par, int x, int y, int w, const char *title, const char *sub,
                   const char *meta, uint32_t tone, bool selected);
// The same, returning the row so its selection can move (trx_row_select) without building the panel again.
lv_obj_t *trx_action_row_at(lv_obj_t *par, int x, int y, int w, const char *title, const char *sub,
                            const char *meta, uint32_t tone, bool selected, int *next_y);

// The prototype's ui_button: a bordered box with a centred label. Returns its width.
int trx_button(lv_obj_t *par, int x, int y, int w, const char *label, bool strong);

// A chip: a word in a rounded box, the status marker of the top bar and the session panel.
int trx_chip(lv_obj_t *par, int x, int y, const char *label, uint32_t tone);

// ---- the concept's widgets (lvgl_ui_project/components: panel, action_row, status_chip, setting_row, ui_button, ui_switch) ----------
// Generic: no widget knows what a core is. Every focusable one (rows, buttons) is built the way trx_row_at builds a row - four selection
// strips as its first children - so trx_row_select() moves the focus without building anything.
enum TrxTone { TT_MUTED = 0, TT_CYAN, TT_VIOLET, TT_AMBER, TT_CORAL };
uint32_t trx_tone_color(TrxTone t);
// The tone a status word is shown in when nobody chose one: nothing there / off is muted, everything else is cyan.
TrxTone trx_tone_of_word(const char *word);

// panel.xml: a card on the bg. `raised` is the lighter one of the side panels. No border, radius 4.
lv_obj_t *trx_card(lv_obj_t *par, int x, int y, int w, int h, bool raised);

// status_chip.xml: a 4 px dot and a muted caption, no box. Returns the width.
int trx_state_chip(lv_obj_t *par, int x, int y, const char *label, TrxTone tone);
int trx_state_chip_w(const char *label);

// The page head: "SETTINGS / TRX64" over the title, a state chip at the right of both. `crumb` may be null. Returns the y below it.
int trx_head(lv_obj_t *par, int x, int y, int w, const char *crumb, const char *title, const char *chip, TrxTone chip_tone);

// action_row.xml, one line (T209 D1): a tone dot, the title, the meta word at the right in the tone (cut in the middle when it would squeeze the title). A line
// under it. `dim` is the greyed row of a function that cannot be used now (the foot line says why).
struct TrxStatusRow {
    const char *title, *meta;
    TrxTone tone;
    bool selected, dim;
};
lv_obj_t *trx_status_row(lv_obj_t *par, int x, int y, int w, const TrxStatusRow &r, int *next_y);
// T262 P9: new texts and colours for a row built by trx_status_row, in place; false: the row has to be built again (its meta word came or went).
bool trx_status_row_retext(lv_obj_t *row, const TrxStatusRow &r, int w);
int trx_status_row_h(void);

// setting_row.xml with its control: a switch (`toggle`, on/off) or the value as text. Returns the row.
struct TrxSettingRow {
    const char *title, *value;
    bool toggle, on, selected, dim;
    bool reset;                      // T187 D9: the ring beside the label (the value takes effect at the next reset)
    TrxTone tone;                    // the switch's colour when on (violet; amber for a risky setting); a value row: the value's colour (T311: amber for a value that was not used), muted = ink
};
lv_obj_t *trx_setting_row(lv_obj_t *par, int x, int y, int w, const TrxSettingRow &r, int *next_y);
bool trx_setting_row_retext(lv_obj_t *row, const TrxSettingRow &r, int w);   // T262 P9: in place; false: built again (a ring, or another kind of control)
int trx_setting_row_h(void);                  // the height without the 1 px gap

// A label at the left, a value at the right (the MACHINE panel of the C64 screen). Returns the y of the next one.
int trx_kv_row(lv_obj_t *par, int x, int y, int w, const char *label, const char *value, TrxTone tone);

// A list row of text cells at fixed columns (the host's Cores and ROMs page: a proportional font does not line up with spaces). Cell k is a
// one-line label at x + col_x[k], as wide as its text at most up to the row's right edge; the cells are children of `par`, no frame.
#define TRX_CELLS_MAX 4
struct TrxCells {
    lv_obj_t *cell[TRX_CELLS_MAX];
    int n;
};
void trx_cells_build(TrxCells *c, lv_obj_t *par, int x, int y, int w, const int *col_x, int n, const lv_font_t *font, uint32_t color);
void trx_cells_set(TrxCells *c, int k, const char *text);       // in place; the label keeps its width to the text's (T101)
void trx_cells_color(TrxCells *c, int k, uint32_t color);

// ---- the host's look of the key/value panel and of the value-box row (T239.6 D19: the F7 network page, the F8 settings and WiFi pages) ----------
// A variant of trx_kv_row / trx_setting_row, not a replacement: the core applications keep theirs. Labels that change while the view stays are as wide as
// their text (at most their room), the way the host has always drawn them: trx_lbl_fit() sets the room (kept in the label's user data), trx_lbl_set()
// writes a text and narrows the label to it, trx_lbl_col() a colour (only when it differs).
lv_obj_t *trx_lbl_fit(lv_obj_t *l, int maxw);
void trx_lbl_set(lv_obj_t *l, const char *s);
void trx_lbl_col(lv_obj_t *l, uint32_t col);
void trx_lbl_hide(lv_obj_t *o, bool hidden);
lv_obj_t *trx_line1(lv_obj_t *l);                              // a label of one line: as high as its font's line, a wider text ends in dots
void trx_lbl_set_mid(lv_obj_t *l, const char *s);            // a file name cut in the middle ("Long na...me.cor") to the label's room

// ---- the page of a host-style view (T239.6 D19): head, lines, the selection strips, the info panel, the confirm panel -------------------------
// The geometry is the caller's; fonts are the host's (title 24, text 16, small 14), colours the theme's ink / muted / surface / accent.
lv_obj_t *trx_page_title(lv_obj_t *p, int x, int y, const char *s);                  // the page's title
lv_obj_t *trx_page_sub(lv_obj_t *p, int x, int y, int w, const char *s, bool compact);   // the explanatory line: in compact one line as wide as the column (dots), else its own width
lv_obj_t *trx_page_line(lv_obj_t *p, int x, int y, int w);                           // a one-line muted label written by trx_lbl_set (a note, a status or head line)
lv_obj_t *trx_page_pos(lv_obj_t *p, int x, int y, int w);                            // "a-b of n", right-aligned in its w
lv_obj_t *trx_page_hint(lv_obj_t *p, int x, int y, const char *s);                   // a muted text line in the text font (an empty list's hint)
lv_obj_t *trx_page_box(lv_obj_t *p, int x, int y, int w, int h);                     // a page's container in the background colour
// The selection of a row: four strips (a frame `t` thick, a bar `bar` wide on the left) in `col`, built hidden; shown and hidden by trx_marks_show.
void trx_marks_build(lv_obj_t **mk, lv_obj_t *par, int x, int y, int w, int h, uint32_t col, int t, int bar);
void trx_marks_show(lv_obj_t **mk, bool on);
// A framed panel of n one-line ink labels at x 12, the first at y 8, `pitch` apart, each written by trx_lbl_set.
lv_obj_t *trx_info_panel(lv_obj_t *p, int x, int y, int w, int h, lv_obj_t **lines, int n, int pitch);
// A confirm panel over the screen: title, text and a key hint, w x h at (x, y) with an accent frame, hidden (shown through TrxPage).
struct TrxConfirm { lv_obj_t *root, *title, *text, *hint; };
void trx_confirm_build(TrxConfirm *c, lv_obj_t *par, int x, int y, int w, int h, const char *hint);

// The key/value panel: a bordered surface, one small muted label at the left and one value label at the column vx of each of `n` lines. The geometry
// (pitch, first line, label column) is the host's and follows trx_compact(). `vals` gets the n value labels (room set; colours as `tones`: 0 ink, else the colour);
// the labels' texts are written by trx_lbl_set(). Returns the panel; trx_kvp_h() is its height.
lv_obj_t *trx_kvp(lv_obj_t *par, int x, int y, int w, int n, const char *const *labels, const uint32_t *tones, lv_obj_t **vals);
int trx_kvp_h(int n);

// The value-box row: a bordered box with its name at x 14 (nw wide) and its value at vx (vw wide), both one line, and the selection strips (a frame and a bar at the left; hidden).
// `marks_first`: the strips are drawn under the labels (the settings list: a descender of the last row is not hidden by the frame), otherwise over them.
// T328 D4: a strip of numbered tabs inside a page (the host's F8): the core application's tab (a number in a keycap, then the label, tab_item.xml), drawn at (x, y) of `par`. The active
// tab is restyled by trx_tabstrip_set (only the two that changed are drawn again). The strip is trx_tabstrip_h() high.
struct TrxTabStrip {
    lv_obj_t *par, *tab[TRX_TABS_MAX];
    const char *title[TRX_TABS_MAX];
    int x[TRX_TABS_MAX], y, n, active, pad;     // pad: the room round each tab (-1: the theme's)
};
int trx_tabstrip_h(void);
void trx_tabstrip_build(lv_obj_t *par, int x, int y, const char *const *titles, int n, int active, TrxTabStrip *s, int max_w = 0);   // max_w > 0: the page is a host page (T352: five tabs on the compact canvas are drawn closer)
void trx_tabstrip_set(TrxTabStrip *s, int active);
// A line across a page that sets the rows below it apart from those above (T328 D5, D11): the divider of the lists.
lv_obj_t *trx_divider(lv_obj_t *par, int x, int y, int w);
// The letter of an action row in a keycap at the right edge of the row's box (T328 D5): `h` is the row box's height.
lv_obj_t *trx_row_keycap(lv_obj_t *row, int w, int h, char key);
struct TrxBoxRow { lv_obj_t *box, *name, *val, *mk[4]; };
void trx_brow(lv_obj_t *par, int x, int y, int w, int h, int ty, int nw, int vx, int vw, const char *name, bool marks_first, TrxBoxRow *r);
void trx_brow_select(TrxBoxRow *r, bool on);

// The help area under a list: an info text that wraps (up to four lines at 480p) and a one-line note in its place, at the same y under the `n` rows that are shown.
struct TrxHelp { lv_obj_t *help, *note; int top, pitch, y; };
void trx_help(lv_obj_t *par, int x, int w, int top, int pitch, int first_y, TrxHelp *h);
void trx_help_place(TrxHelp *h, int nrows);

// ui_button.xml: secondary (outlined), primary (violet), warn (amber outline); `disabled` is the greyed one. Focusable like a row.
enum TrxBtnStyle { TB_SECONDARY = 0, TB_PRIMARY, TB_WARN };
int trx_btn_w(const char *label, char key = 0);
lv_obj_t *trx_btn(lv_obj_t *par, int x, int y, int w, const char *label, TrxBtnStyle style, bool selected, bool disabled, char key = 0);
int trx_btn_h(void);

// The source chips of the library: one outlined button per source, the open one in violet. Returns the width used.
// flags (optional, one byte a chip): bit 0 the medium is absent (drawn greyed), bit 1 the chip has the focus (the path row of the uniform browser).
int trx_source_chips(lv_obj_t *par, int x, int y, const char *const *names, int n, int active, const uint8_t *flags = 0);

// A text that is a key and what it does ("F2  OPEN TIMEWARP"): caption, in the tone. Focusable like a row, so a link can be a target.
lv_obj_t *trx_link(lv_obj_t *par, int x, int y, int w, const char *label, TrxTone tone, bool selected);

// The "LIVE C64" area: filled with the layer's colour key, so a bitstream that has the colour key shows the core's own picture through it.
#define TRX_LIVE_KEY_RGB 0x080808       // = 0x0841 in RGB565, what trx_lv_set_key() is given
#define TRX_LIVE_KEY_565 0x0841
lv_obj_t *trx_live_box(lv_obj_t *par, int x, int y, int w, int h);

// ---- the window: which rows fit, with the selection inside it ----------------------------------------
struct TrxWindow { int first, count, total; };
// T209 D3: the window scrolls before the selection reaches its edge: TRX_SCROLL_MARGIN rows stay below (above) the selection, except where the list ends.
#define TRX_SCROLL_MARGIN 2
TrxWindow trx_window(int total, int sel, int first, int rows);
// T187: the window of a list whose rows differ in height. h(i, ctx) is the pixels row i takes in the pane (its gap included); room is the pane's
// height for rows. The selected row is always whole inside the window, the window keeps `first` while it can, and at the end of the list it fills
// the room from the back. A row taller than the room is shown alone.
TrxWindow trx_window_h(int total, int sel, int first, int room, int (*h)(int idx, void *ctx), void *ctx);

// T167: a progress bar of two boxes (track, fill); trx_pbar_set() changes only the fill. Not lv_bar: see trxview.cc.
lv_obj_t *trx_pbar(lv_obj_t *par, int x, int y, int w, int h, uint32_t track, uint32_t fill);
void trx_pbar_set(lv_obj_t *bar, int value, int range);

// ---- the flow page (T239.6 row 18): the page every host flow draws (rename, convert, restore, update, format, copy, ...) ------------------------
// A scrim over the content area with a framed box in it, sized to its lines and centred: title, up to TRX_FLOW_LINES toned lines, a percentage right-aligned
// on the last line, an input box, a bar, a message and the key line (the page's keys, one blank line under what it says). The page is data (TrxFlowData);
// a new page (title, frame, input, bar being there, a line's tone) is one TrxPage on the scrim, a tick changes the labels in place.
#define TRX_FLOW_LINES 8
#define TRX_FLOW_TYPED 28
struct TrxFlowData {
    char title[72];
    uint32_t border;                 // the frame colour
    char line[TRX_FLOW_LINES][124];
    uint32_t lcol[TRX_FLOW_LINES];   // the colour of each line
    bool input;
    char typed[TRX_FLOW_TYPED];
    char msg[124];
    uint32_t mcol;
    int bar;                         // -1 = hidden, else 0..100
    char hint[124];                  // the key line
    char pct[16];                    // "37 %", right-aligned on the last line
    bool hint_foot;                  // the keys are not repeated at the end of the box (the footer says them)
};
struct TrxFlowPage {
    lv_obj_t *root, *box, *title, *l[TRX_FLOW_LINES], *pctl, *inbox, *in, *msg, *bar, *key;
    int w, pitch, h;                                // the box's width, the lines' pitch, the scrim's height
    bool up;
    uint32_t border_shown;
    TrxFlowData shown;
};
// Built in steps, one each (a step of the lazy build stays short): trx_flow_build makes the scrim (x, y, w, h: the content area), the box
// (box_w wide, box_h its first height) and the title; trx_flow_build_line the line i (0 .. TRX_FLOW_LINES - 1, `pitch` apart); trx_flow_build_rest the rest.
void trx_flow_build(TrxFlowPage *p, int x, int y, int w, int h, int box_w, int pitch, int box_h);
void trx_flow_build_line(TrxFlowPage *p, int i);
void trx_flow_build_rest(TrxFlowPage *p);
bool trx_flow_is_new(const TrxFlowPage *p, const TrxFlowData &d);      // true: the page changes (title, frame, input, bar, a tone), not only a tick
void trx_flow_apply(TrxFlowPage *p, const TrxFlowData &d);              // draws it (a new page through TrxPage); the caller runs the LVGL handler
void trx_flow_hide(TrxFlowPage *p);
void trx_flow_forget(TrxFlowPage *p);                                   // the screen was cleaned: zeroes the page, the next draw is a new page

// T167: the parent of every panel drawn over the screen (progress pages, questions, the splash). Not lv_layer_top(): see trxview.cc.
// trx_overlay_gen() moves when the container is deleted (a frame rebuild with lv_obj_clean(scr) deletes it with its panels) and when it is made again.
lv_obj_t *trx_overlay(void);
uint32_t trx_overlay_gen(void);

// T167 5.9: the page change of an overlay panel, in one place. A page is the panel (a child of trx_overlay()) with its labels, colours, bar and
// hidden flags. TrxPage first invalidates the panel's whole rectangle: LVGL drops every smaller area it is given afterwards, so all changes of the
// page land in ONE area that is drawn once from the panel down (as when the panel is shown), not label by label with the lines of the old and the new page
// side by side. The destructor shows the panel (and fronts the container). Scope it around the changes, and call the LVGL handler after it.
// trx_page_hide() is the only way to take a panel away. A progress tick that changes a number or the bar only must NOT open a TrxPage.
class TrxPage {
public:
    // keep: an object inside the panel that the page change does not touch (the start page's progress bar). The panel is then invalidated as the strips
    // above and below it (two areas that do not overlap, so LVGL does not join them): the bar's row is not drawn again from the panel colour up, which
    // would show the track colour on the filled part for the length of one draw (T164).
    explicit TrxPage(lv_obj_t *root, lv_obj_t *keep = 0);
    ~TrxPage();
private:
    lv_obj_t *root_;
};
void trx_page_hide(lv_obj_t *root);

// ---- the start-up splash (T101 S9): the first thing on the pixel layer, before the slow work ---------
// Drawn once by trx_splash_open() (name, what runs, version, an empty bar); trx_splash_step() then changes only the bar's
// value and the step label (a few hundred pixels, never the whole screen). trx_splash_close() removes it.
// The caller renders (lv_refr_now / its handler) after each call; nothing here waits.
void trx_splash_open(lv_obj_t *scr, const char *product, const char *what, const char *version, int nsteps);
// The canvas changed (trx_canvas_set) while the splash is up: it is built again for the new size, at the step it was (T164 D10a).
void trx_splash_relayout(lv_obj_t *scr);
void trx_splash_step(int step, const char *label);     // step 0..nsteps-1 is running; the bar shows the steps behind it
bool trx_splash_up(void);
void trx_splash_close(void);

// ---- the search overlay (T192.4, C= SPACE): a solid box over the content area and one panel in it, children of trx_overlay() (not of lv_layer_top(): see trxview.cc), drawn from this plain struct for both applications (find.h fills it) ----
#define TRX_FIND_ROWS 8
struct TrxFindRow { const char *tag, *label, *path, *value; bool dim; };
struct TrxFindView {
    const char *query;
    bool empty;                      // no query typed: the hint and the recents
    int total, selected, first, nrow;
    const char *reason;              // why the selected row cannot run now (null: it can); shown once, in the foot
    TrxFindRow row[TRX_FIND_ROWS];
};
// Shows the state: the box stays while the state changes, the panel in it is made again (a state change is a few labels). trx_find_hide takes the box away. Nothing else on the screen is touched.
// A frame rebuild of the page deletes the container with the box: trx_find_up() is false then, and the caller shows the state again.
void trx_find_show(const TrxFindView &v);
void trx_find_hide(void);
bool trx_find_up(void);
// bench: where the panel's rows end (x of the label column's right edge) and the first row's text width, to see that nothing overflows
bool trx_find_probe(int *panel_x, int *panel_w, int *panel_bottom);

// ---- the questions (T239.6 D19): one component for what the host asks and arms --------------------------------------------------------------------
// A question is a line (the note slot or a page's head line: its text in a tone) and the key bar (the legend of its keys); the caller names the variant by what it
// passes: "RETURN yes, any other key no" (F3 replace, F8 power), "Y yes, RETURN or any key no" (the .txp register question), "Y only, twice" (the two delete
// questions of Cores and ROMs, tones warn then bad), the arm note (the first of DEL DEL / F F: the note says what the second key does, tone as the caller
// gives it). The picture question is a box (trx_qbox_*). Labels are one-line labels as wide as their text (trx_lbl_fit / trx_lbl_set).
// The question's line: text and tone colour.
void trx_question_line(lv_obj_t *line, const char *text, uint32_t col);
// The question's key bar. A compact canvas has a two-line bar: a line breaks between two keys (four blanks), never inside a phrase; `maxw` is the width a line may take.
void trx_lbl_keys(lv_obj_t *bar, const char *keys, bool compact, int maxw);
// The picture question (T164 Q7): a box in the middle of the content: the title, two lines, a blank, the keys. Built hidden; shown with the seconds left.
struct TrxQBox { lv_obj_t *root, *title, *l0, *l1, *keys; };
void trx_qbox_build(TrxQBox *b, int cw);                             // under trx_overlay(), hidden; as wide as 560 or cw - 40
void trx_qbox_show(TrxQBox *b, int cw, int ch, const char *title, const char *l0, const char *l1, const char *keys);   // a second call only changes the two lines
void trx_qbox_hide(TrxQBox *b);
bool trx_qbox_up(const TrxQBox *b);

// ---- the start panel (T239.6 D19 row 21): the steps of a core start, one bar over the whole start, the stop hint ---------
// Resident on the overlay container, hidden until opened. The two build steps are one each (an area is built step by step, a step is one pass of the loop).
// trx_start_open / trx_start_update change labels only; the bar's row stays while a step changes (TrxPage keep).
struct TrxStartPanel {
    lv_obj_t *root, *title, *text, *pct, *bar, *hint, *err;
};
void trx_start_build(TrxStartPanel *p, int step);                       // step 0: the panel and its title, step 1: line, number, bar, hint, error line
void trx_start_forget(TrxStartPanel *p);                                // the objects are gone with the frame
void trx_start_open(TrxStartPanel *p, const char *title, const char *text, const char *hint);   // shown at 0 percent
void trx_start_step(TrxStartPanel *p, const char *text, const char *hint);                      // a new step: line and hint together, one page change
void trx_start_text(TrxStartPanel *p, const char *text);                                        // the line changes within a step: one label
void trx_start_bar(TrxStartPanel *p, int pct);                                                  // the number beside the line and the bar's fill; pct < 0: no number, no bar (T356: the panel opens so)
void trx_start_error(TrxStartPanel *p, const char *text);                                      // the failure line under the hint
void trx_start_notice(TrxStartPanel *p, const char *text);                                     // T414: the same line directly under the step's, above the hint (no bar then); "" puts it back
void trx_start_close(TrxStartPanel *p);
int trx_start_bar_px(const TrxStartPanel *p, int *track_w);              // bench: the fill in pixels (0: hidden) and the track's width

// ---- the colour test (row 24): swatches with their RGB, a text line, and a full-screen layer for the pattern the display is checked with ----
// 'r' 'g' 'b' 'k': a solid screen; 'v' / 'h': red lines every second column / row on black; anything else: nothing (the layer hidden).
struct TrxColorTest {
    lv_obj_t *screen, *layer;
};
#define TRX_COLORTEST_STEPS 6                                            // build steps: the screen, four of swatches, the text and the layer
void trx_colortest_build(TrxColorTest *c, lv_obj_t *par, int step, const char *text);   // a step needs the earlier ones; the screen is made hidden
void trx_colortest_pattern(TrxColorTest *c, char pat);

#endif
