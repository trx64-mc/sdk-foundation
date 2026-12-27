// The pick lists and the text entry of the view layer (T239.6 D19): the building blocks the host application draws its modal pick list (WiFi access
// points, authentication), its config overlay over the boot menu, its text entry (WiFi SSID, password, addresses; the rename of a menu entry) and the
// Picture page's mode rows with. Each is built once, in steps (a step is a few objects: the host's staged build calls them one by one), and then changes
// only texts, colours, visibility and the selection (trx_pick_fill / trx_cfgov_fill / trx_entry_* / trx_pickpage_*). Nothing here knows what a core is.
// The geometry and colours are the ones the host drew with before; every size comes from the canvas (trx_canvas_w / _h, trx_compact) and the theme.
#ifndef TRX_PICK_H
#define TRX_PICK_H

#include <stdint.h>
#include "lvgl.h"

// ---- the modal pick list: title, sub line, rows of up to three columns (name, a muted detail, a right-aligned toned one), a message, a key line ----
#define TRX_PICK_MAX 10                  // rows built (the canvas shows as many as fit, at least three)
struct TrxPickList {
    lv_obj_t *root, *panel, *title, *sub, *msg, *keys;       // root is the backdrop that covers the column, panel stands in it
    lv_obj_t *a[TRX_PICK_MAX], *b[TRX_PICK_MAX], *c[TRX_PICK_MAX], *mk[TRX_PICK_MAX][4];
    int rows;                            // the rows this canvas holds (set by trx_pick_build_panel)
    int cw, ah;                          // the column's width and the height below its top down to the foot, the panel is centred in them
};
struct TrxPickItem {
    const char *a, *b, *c;
    uint32_t ccol;                       // the colour of the last column
};
struct TrxPickFill {
    const char *title, *sub;
    uint32_t subcol;
    const TrxPickItem *item;
    int n, sel, first;
    const char *msg;
    uint32_t msgcol;
    const char *keys;
};
// Steps: the panel (root, title, sub; also sets p->rows), one per row i (0 .. TRX_PICK_MAX - 1), the foot (message and keys). All of them may be called again on the
// same struct (the staged build runs through again): they read the canvas, they keep nothing but the objects.
void trx_pick_build_panel(TrxPickList *p, int col_x, int col_w, int top, int foot_h);   // the panel is centred in the column (x, w) between the top and the foot, an opaque backdrop covers the page
void trx_pick_build_row(TrxPickList *p, int i);
void trx_pick_build_foot(TrxPickList *p);
void trx_pick_fill(TrxPickList *p, const TrxPickFill &f);                     // the caller opens the page (TrxPage) around it

// ---- the config overlay: a dimmer over the page (not over the key bar, `foot_h` high) and a panel in it, one line a row, an "auto" badge and a patch badge at the right ----
#define TRX_CFGOV_MAX 8
struct TrxCfgOv {
    lv_obj_t *root, *panel, *title, *sub, *msg;
    lv_obj_t *a[TRX_CFGOV_MAX], *df[TRX_CFGOV_MAX], *mk[TRX_CFGOV_MAX][4], *pb[TRX_CFGOV_MAX], *pl[TRX_CFGOV_MAX];
    int rp, hdr, ftr, h, ay, ow, foot_h;  // row pitch, header, foot, panel height, the name's offset in its row, panel width, the key bar's height
};
struct TrxCfgItem {
    const char *name;
    bool autob;                          // the "auto" badge
    int patch;                           // 0 none, 1 a patch badge with `patch_text`, 2 a greyed patch: `patch_text` is the reason, in the warning colour; the settings overlay: 3 a saved value, 4 the default (muted), 5 a value that cannot be changed (warning), 6 a group heading (no badge)
    const char *patch_text;
};
struct TrxCfgFill {
    const char *title, *sub;             // the title is "<entry name> - start with": a name that does not fit is cut with "..." before the suffix
    uint32_t subcol;
    const TrxCfgItem *item;
    int n, sel;
    const char *msg;
    uint32_t msgcol;
};
void trx_cfgov_build_panel(TrxCfgOv *o, int foot_h);
void trx_cfgov_build_row(TrxCfgOv *o, int i);
void trx_cfgov_build_foot(TrxCfgOv *o);
void trx_cfgov_fill(TrxCfgOv *o, const TrxCfgFill &f);

// ---- the text entry: a panel over the screen with a title, a sub line, one input line, a message, a key line ----
struct TrxEntry {
    lv_obj_t *root, *panel, *title, *sub, *in, *cur, *msg, *keys;   // root is the panel, or the backdrop that holds it (top >= 0)
};
// cursor: a bar after the typed text (trx_entry_input gets the caret index); keys: the key line the panel starts with (null: empty).
// col_x, col_w: the content column the panel is centred in (the screen right of the rail, so the rail stays visible); col_w 0: the whole canvas.
// top >= 0: the panel stands alone in the column below y = top down to the foot (foot_h): an opaque backdrop hides the page and its key line, and
// the panel has no key line of its own (the caller puts the keys into the screen's foot, as the config overlay does).
void trx_entry_build(TrxEntry *e, bool cursor, const char *keys, int col_x = 0, int col_w = 0, int top = -1, int foot_h = 0);
void trx_entry_head(TrxEntry *e, const char *title, const char *sub, const char *keys);   // null: that line stays
void trx_entry_input(TrxEntry *e, const char *text, int cur);                              // cur < 0: no cursor move
void trx_entry_msg(TrxEntry *e, const char *text);

// ---- a page of framed rows with up to three columns (the Picture page): a title, an info line, the rows, a note line at the foot ----
#define TRX_PICKPAGE_MAX 8
struct TrxPickPage {
    lv_obj_t *root, *title, *info, *note;
    lv_obj_t *box[TRX_PICKPAGE_MAX], *name[TRX_PICKPAGE_MAX], *hz[TRX_PICKPAGE_MAX], *tag[TRX_PICKPAGE_MAX], *mk[TRX_PICKPAGE_MAX][4];
};
// The page's room: `x0` the left margin and `w` the width of its rows (the content column), `page_w` x `page_h` the pane the root fills, `y_note` where the note stands.
struct TrxPickPageGeo { int x0, w, page_w, page_h, y_note; };
void trx_pickpage_build_head(TrxPickPage *pg, lv_obj_t *parent, const TrxPickPageGeo &g, const char *title);
void trx_pickpage_build_row(TrxPickPage *pg, int i, const TrxPickPageGeo &g);
void trx_pickpage_build_foot(TrxPickPage *pg, const TrxPickPageGeo &g);
void trx_pickpage_show(TrxPickPage *pg, bool on);
void trx_pickpage_info(TrxPickPage *pg, const char *text);
void trx_pickpage_row(TrxPickPage *pg, int i, bool on, const char *name, const char *hz, const char *tag, bool selected);
void trx_pickpage_note(TrxPickPage *pg, const char *text, uint32_t col);

#endif
