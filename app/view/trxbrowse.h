// The file browser's drawing (T239.6 D18, work list row 2): the list of a medium's folders and files on the left (path line, position "a-b of n",
// rows of mark / name / size, the selection mark), the panel of the selection on the right (a title, up to seven key / value lines, a hint and an
// error line). It draws; what a row or a cell says, which key is pressed and what a file action does is the caller's.
//
// The look is the host app's F3 (list and panel side by side, the compact layout gives the panel a third). The building is split in small steps
// (the caller may take one step per frame, T229); every update touches only the labels whose text or colour changes.
#ifndef TRX_BROWSE_H
#define TRX_BROWSE_H

#include <stdint.h>
#include "lvgl.h"

#define TRX_BROWSE_ROWS_MAX 16
#define TRX_BROWSE_KV 7

struct TrxBrowse {
    lv_obj_t *left, *right, *path, *pos, *empty;
    lv_obj_t *hl[4];                                        // the selection mark of the list: four strips
    lv_obj_t *mark[TRX_BROWSE_ROWS_MAX], *name[TRX_BROWSE_ROWS_MAX], *size[TRX_BROWSE_ROWS_MAX];
    lv_obj_t *title, *key[TRX_BROWSE_KV], *val[TRX_BROWSE_KV], *msg, *err;
    int lw, rw, top, ph, rk, szw, ky, kp;                   // set by trx_browse_build_list: the layout the later steps use
    int keys_mode;                                          // which labels the key column shows (the caller's number); -1 none yet
    int shown_y, x;
    bool compact;
};

// What the canvas gives the browser: x and width of the content column, the content height, the layout.
struct TrxBrowseGeo { int x, w, h; bool compact; };

// Where the page's title and key line end: the top of the two panels.
int trx_browse_top(bool compact);
// How many rows the list holds in the content height h (the model's window: the caller gives it to its navigation).
int trx_browse_rows(int h, bool compact);

// A cell of the panel: the text when non-null, the colour when has_col.
struct TrxBrowseCell { const char *text; bool has_col; uint32_t col; };

struct TrxBrowsePanel {
    int keys_mode;
    const char *keys[TRX_BROWSE_KV];
    bool kv_vis[TRX_BROWSE_KV], msg_vis, err_vis;
    TrxBrowseCell title, val[TRX_BROWSE_KV], msg, err;
};

// Forget the objects (the page was deleted with the canvas): the next build starts clean.
void trx_browse_forget(TrxBrowse &b);

// The build steps, in this order, each a few objects: the list's frame / path / position / mark, one list row, the panel's frame and title,
// kv lines [i0, i1), the hint and the error line.
void trx_browse_build_list(TrxBrowse &b, lv_obj_t *page, const TrxBrowseGeo &g);
void trx_browse_build_row(TrxBrowse &b, int i);
void trx_browse_build_panel(TrxBrowse &b, lv_obj_t *page);
void trx_browse_build_kv(TrxBrowse &b, int i0, int i1);
void trx_browse_build_msgs(TrxBrowse &b);

// The path line gives way to the position text; the empty-list text.
void trx_browse_set_head(TrxBrowse &b, const char *path, const char *pos, const char *empty);
void trx_browse_set_row(TrxBrowse &b, int i, bool on, const char *mark, const char *name, const char *size, bool marked = false);
// The selection mark: shown when the list has rows, at row `sel` (0-based inside the window).
void trx_browse_set_mark(TrxBrowse &b, bool on, int sel);
void trx_browse_set_panel(TrxBrowse &b, const TrxBrowsePanel &p);

#endif
