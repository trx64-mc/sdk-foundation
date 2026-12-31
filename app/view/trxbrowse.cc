// The file browser's drawing, see trxbrowse.h. The geometry, fonts and colours are the host app's F3 of before T239.6 (D17: the picture stays).
#include "trxbrowse.h"

#include <string.h>
#include "trxview.h"

#define C_PANEL (trx_theme().surface)
#define C_INK   (trx_theme().ink)
#define C_MUTED (trx_theme().muted)
#define C_HOST  (trx_theme().accent)
#define C_OK    (trx_theme().ok)
#define F_TEXT  (&lv_font_montserrat_16)
#define F_SMALL (&lv_font_montserrat_14)

#define ROW_Y0 36                                           // the first list row; the pitch of the rows
#define ROW_P 26
#define MARK_T 2                                            // selection mark: frame thickness, the bar on the left
#define MARK_BAR 5

static void put_cell(lv_obj_t *l, const TrxBrowseCell &c)
{
    if (c.text) {
        trx_lbl_set(l, c.text);
    }
    if (c.has_col) {
        trx_lbl_col(l, c.col);
    }
}

// ---- geometry --------------------------------------------------------------------------------------------------------------------------------
int trx_browse_top(bool compact) { return compact ? 64 : 74; }

int trx_browse_rows(int h, bool compact)
{
    int n = (h - trx_browse_top(compact) - 30 - 40) / ROW_P;     // the panel ends above the note line; the last row sits inside it
    return n < 1 ? 1 : (n > TRX_BROWSE_ROWS_MAX ? TRX_BROWSE_ROWS_MAX : n);
}

void trx_browse_forget(TrxBrowse &b)
{
    memset(&b, 0, sizeof(b));
    b.keys_mode = -1;
    b.shown_y = 34;
}

// ---- build -----------------------------------------------------------------------------------------------------------------------------------
void trx_browse_build_list(TrxBrowse &b, lv_obj_t *p, const TrxBrowseGeo &g)
{
    // the list on the left, the file's panel on the right; the compact layout gives the panel 40 % and the list the rest
    b.compact = g.compact;
    b.rw = g.compact ? (g.w - 16) * 2 / 5 : g.w / 2 - 8;
    b.lw = g.compact ? g.w - 16 - b.rw : g.w / 2 - 8;
    b.top = trx_browse_top(g.compact);
    b.ph = g.h - b.top - 30;                                  // the panels end 4 px above the note line, not under it
    b.szw = g.compact ? 70 : 86;
    // the value column of the right panel: compact, it starts after the longest key of either mode (a key is never cut to dots)
    static const char *const key_words[] = { "Version", "Contract", "FPGA", "Core", "Application", "SHA-256", "Status", "Size", "Contents", "Boot menu", "Access", "Format" };
    b.rk = 130;
    if (g.compact) {
        int kw = 0;
        for (const char *k : key_words) {
            lv_point_t ksz;
            lv_text_get_size(&ksz, k, F_SMALL, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
            kw = ksz.x > kw ? ksz.x : kw;
        }
        b.rk = 12 + kw + 10;
    }
    b.ky = g.compact ? 36 : 44;
    b.kp = g.compact ? 20 : 22;
    b.keys_mode = -1;
    b.shown_y = 34;
    const int lw = b.lw;
    b.left = trx_box(p, g.x, b.top, lw, b.ph, C_PANEL, 1);
    b.right = 0;
    b.path = trx_lbl_fit(trx_txt(b.left, 10, 6, "", F_TEXT, C_OK, lw - 20), lw - 20);
    b.pos = trx_txt(b.left, lw - 10 - 130, 8, "", F_SMALL, C_MUTED, 130);      // "13-24 of 784" on the path's line, right-aligned
    lv_obj_set_style_text_align(b.pos, LV_TEXT_ALIGN_RIGHT, 0);
    b.empty = trx_txt(b.left, 10, 40, "", F_SMALL, C_MUTED);
    const int x = 4, y = 34, w = lw - 8, h = 24;
    trx_marks_build(b.hl, b.left, x, y, w, h, C_HOST, MARK_T, MARK_BAR);
    b.x = g.x;
}

void trx_browse_build_row(TrxBrowse &b, int i)
{
    const int y = ROW_Y0 + i * ROW_P, lw = b.lw, szw = b.szw;
    b.mark[i] = trx_txt(b.left, 12, y, "", F_SMALL, C_MUTED);
    b.name[i] = trx_lbl_fit(trx_txt(b.left, 34, y, "", F_SMALL, C_INK, lw - 34 - szw - 20), lw - 34 - szw - 20);
    b.size[i] = trx_lbl_fit(trx_txt(b.left, lw - szw - 10, y, "", F_SMALL, C_MUTED, szw), szw);
}

void trx_browse_build_panel(TrxBrowse &b, lv_obj_t *p)
{
    b.right = trx_box(p, b.x + b.lw + 16, b.top, b.rw, b.ph, C_PANEL, 1);
    b.title = trx_lbl_fit(trx_txt(b.right, 12, b.compact ? 8 : 10, "", F_TEXT, C_INK, b.rw - 24), b.rw - 24);
}

void trx_browse_build_kv(TrxBrowse &b, int i0, int i1)
{
    static const char *keys[TRX_BROWSE_KV] = { "Version", "Contract", "FPGA", "Core", "Application", "SHA-256", "Status" };
    for (int i = i0; i < TRX_BROWSE_KV && i < i1; i++) {
        b.key[i] = trx_lbl_fit(trx_txt(b.right, 12, b.ky + i * b.kp, keys[i], F_SMALL, C_MUTED, b.compact ? b.rk - 12 : 0), b.compact ? b.rk - 12 : 200);
        b.val[i] = trx_lbl_fit(trx_txt(b.right, b.rk, b.ky + i * b.kp, "", F_SMALL, C_INK, b.rw - b.rk - 12), b.rw - b.rk - 12);
    }
}

void trx_browse_build_msgs(TrxBrowse &b)
{
    b.msg = trx_txt(b.right, 12, b.ky + TRX_BROWSE_KV * b.kp + 8, "", F_SMALL, C_OK, b.rw - 24);
    b.err = trx_txt(b.right, 12, 40, "", F_SMALL, C_MUTED, b.rw - 24);
}

// ---- update ----------------------------------------------------------------------------------------------------------------------------------
static int text_w(const char *s, const lv_font_t *f)
{
    lv_point_t sz;
    lv_text_get_size(&sz, s, f, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    return sz.x;
}

void trx_browse_set_head(TrxBrowse &b, const char *path, const char *pos, const char *empty)
{
    const int posw = pos[0] ? text_w(pos, F_SMALL) + 4 : 0;       // the position takes what its text needs, the path the rest
    if (posw && lv_obj_get_style_width(b.pos, LV_PART_MAIN) != posw) {
        lv_obj_set_width(b.pos, posw);
        lv_obj_set_x(b.pos, b.lw - 10 - posw);
    }
    const int pw = b.lw - 20 - (posw ? posw + 10 : 0);
    lv_obj_set_width(b.path, pw);
    lv_obj_set_user_data(b.path, (void *)(intptr_t)pw);
    trx_lbl_set(b.pos, pos);
    // a path that does not fit keeps what stands before it ("Copy to: ") and its last folder; if that is too wide as well, the folder alone
    const char *first = strchr(path, '/');
    char cut[256];
    if (first && text_w(path, F_TEXT) > pw - 4) {
        const char *last = strrchr(path, '/');
        if (last != first && (size_t)(first - path) + strlen(last) + 4 < sizeof(cut)) {
            const size_t lead = (size_t)(first - path);
            memcpy(cut, path, lead);
            strcpy(cut + lead, "...");
            strcat(cut, last);
            path = text_w(cut, F_TEXT) > pw - 4 ? cut + lead : cut;
        } else {
            path = first;                                  // "/SD": the words before it give way, the line under the title says them
        }
    }
    trx_lbl_set_mid(b.path, path);
    trx_lbl_set(b.empty, empty);
}

void trx_browse_set_row(TrxBrowse &b, int i, bool on, const char *mark, const char *name, const char *size, bool marked)
{
    trx_lbl_hide(b.mark[i], !on);
    trx_lbl_hide(b.name[i], !on);
    trx_lbl_hide(b.size[i], !on);
    if (!on) {
        return;
    }
    trx_lbl_set(b.mark[i], mark);
    trx_lbl_set_mid(b.name[i], name);                             // a long name is cut in the middle
    trx_lbl_col(b.name[i], marked ? C_HOST : C_INK);
    trx_lbl_set(b.size[i], size);
}

// The mark follows the selection: its four strips move to the row (the old and the new place are redrawn, nothing else).
void trx_browse_set_mark(TrxBrowse &b, bool on, int sel)
{
    int y = ROW_Y0 + sel * ROW_P - 2;
    for (int i = 0; i < 4; i++) {
        trx_lbl_hide(b.hl[i], !on);
    }
    if (y != b.shown_y) {
        static const int dy[4] = { 0, 22, 0, 0 };
        for (int i = 0; i < 4; i++) {
            lv_obj_set_y(b.hl[i], y + dy[i]);
        }
        b.shown_y = y;
    }
}

void trx_browse_set_panel(TrxBrowse &b, const TrxBrowsePanel &p)
{
    if (p.keys_mode != b.keys_mode) {
        for (int i = 0; i < TRX_BROWSE_KV; i++) {
            trx_lbl_set(b.key[i], p.keys[i]);
        }
        b.keys_mode = p.keys_mode;
    }
    for (int i = 0; i < TRX_BROWSE_KV; i++) {
        trx_lbl_hide(b.key[i], !p.kv_vis[i]);
        trx_lbl_hide(b.val[i], !p.kv_vis[i]);
    }
    trx_lbl_hide(b.msg, !p.msg_vis);
    trx_lbl_hide(b.err, !p.err_vis);
    if (p.title.text) {
        trx_lbl_set_mid(b.title, p.title.text);                   // a file's name: two long ones differ at the end too
    }
    if (p.title.has_col) {
        trx_lbl_col(b.title, p.title.col);
    }
    for (int i = 0; i < TRX_BROWSE_KV; i++) {
        put_cell(b.val[i], p.val[i]);
    }
    put_cell(b.msg, p.msg);
    put_cell(b.err, p.err);
}
