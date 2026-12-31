// The pick lists and the text entry of the view layer (trxpick.h).
#include "trxpick.h"
#include "trxview.h"
#include <stdio.h>
#include <string.h>
#include <stddef.h>

#define SW trx_canvas_w()
#define SH trx_canvas_h()
#define COMPACT (trx_compact())
#define C_BG (trx_theme().bg)
#define C_PANEL (trx_theme().surface)
#define C_PANEL2 (trx_theme().surface2)
#define C_INK (trx_theme().ink)
#define C_MUTED (trx_theme().muted)
#define C_LINE (trx_theme().line)
#define C_HOST (trx_theme().accent)
#define C_WARN (trx_theme().warn)
#define F_TITLE (&lv_font_montserrat_24)
#define F_TEXT (&lv_font_montserrat_16)
#define F_SMALL (&lv_font_montserrat_14)
#define MARK_T 2                         // the selection (trx_marks_build): a frame this thick and a bar on the left
#define MARK_BAR 5
#define DEF_W (COMPACT ? 70 : 78)        // the width of a badge

// ---- the modal pick list ----
struct PickGeo { int w, rp, hdr, ftr, rows, h, xb, xc, yb; };
static PickGeo pick_geo(int cw, int ah)                     // the column the panel stands in, and its height
{
    PickGeo g;
    g.w = cw - 40 < 700 ? cw - 40 : 700;
    g.rp = COMPACT ? 22 : 26;
    g.hdr = 76;
    g.ftr = 54;
    g.rows = (ah - 24 - g.hdr - g.ftr) / g.rp;
    g.rows = g.rows > TRX_PICK_MAX ? TRX_PICK_MAX : (g.rows < 3 ? 3 : g.rows);
    g.h = g.hdr + g.rows * g.rp + g.ftr;
    g.xb = g.w - 20 - 250;
    g.xc = g.w - 20 - 90;
    g.yb = g.hdr + g.rows * g.rp + 6;
    return g;
}

void trx_pick_build_panel(TrxPickList *p, int col_x, int col_w, int top, int foot_h)
{
    p->cw = col_w;
    p->ah = SH - top - foot_h;
    const PickGeo g = pick_geo(p->cw, p->ah);
    p->rows = g.rows;
    p->root = trx_box(trx_overlay(), col_x, top, col_w, p->ah, C_BG, 0);                   // T352: alone in the column, the page behind and the rail stay out of the picture
    trx_page_hide(p->root);
    p->panel = trx_box(p->root, (col_w - g.w) / 2, (p->ah - g.h) / 2, g.w, g.h, C_PANEL, 3, C_HOST);
    p->title = trx_lbl_fit(trx_txt(p->panel, 20, 12, "", F_TITLE, C_INK, g.w - 40), g.w - 40);
    p->sub = trx_lbl_fit(trx_txt(p->panel, 20, 46, "", F_SMALL, C_MUTED, g.w - 40), g.w - 40);
}

void trx_pick_build_row(TrxPickList *p, int i)
{
    const PickGeo g = pick_geo(p->cw, p->ah);
    const int y = g.hdr + i * g.rp;
    trx_marks_build(p->mk[i], p->panel, 12, y, g.w - 24, g.rp - 2, C_HOST, MARK_T, MARK_BAR);
    p->a[i] = trx_lbl_fit(trx_txt(p->panel, 24, y + (COMPACT ? 2 : 3), "", F_TEXT, C_INK, g.xb - 36), g.xb - 36);
    p->b[i] = trx_lbl_fit(trx_txt(p->panel, g.xb, y + (COMPACT ? 3 : 4), "", F_SMALL, C_MUTED, 150), 150);
    p->c[i] = trx_lbl_fit(trx_txt(p->panel, g.xc, y + (COMPACT ? 3 : 4), "", F_SMALL, C_INK, 80), 80);
    lv_obj_set_style_text_align(p->c[i], LV_TEXT_ALIGN_RIGHT, 0);
}

void trx_pick_build_foot(TrxPickList *p)
{
    const PickGeo g = pick_geo(p->cw, p->ah);
    p->msg = trx_lbl_fit(trx_txt(p->panel, 20, g.yb, "", F_SMALL, C_WARN, g.w - 40), g.w - 40);
    p->keys = trx_line1(trx_txt(p->panel, 20, g.yb + 22, "", F_SMALL, C_MUTED, g.w - 40));
}

void trx_pick_fill(TrxPickList *p, const TrxPickFill &f)
{
    trx_lbl_set(p->title, f.title);
    trx_lbl_set(p->sub, f.sub);
    trx_lbl_col(p->sub, f.subcol);
    for (int i = 0; i < TRX_PICK_MAX; i++) {
        const int k = f.first + i;
        const bool on = i < p->rows && k < f.n;
        trx_lbl_hide(p->a[i], !on);
        trx_lbl_hide(p->b[i], !on);
        trx_lbl_hide(p->c[i], !on);
        trx_marks_show(p->mk[i], on && k == f.sel);
        if (on) {
            const bool alone = (!f.item[k].b || !f.item[k].b[0]) && (!f.item[k].c || !f.item[k].c[0]);
            const PickGeo g = pick_geo(p->cw, p->ah);
            const int aw = alone ? g.w - 48 : g.xb - 36;                    // a row without the other two columns has the whole line (T358: the list of the move)
            if ((int)(intptr_t)lv_obj_get_user_data(p->a[i]) != aw) {
                trx_lbl_fit(p->a[i], aw);
            }
            trx_lbl_set(p->a[i], f.item[k].a);
            trx_lbl_set(p->b[i], f.item[k].b);
            trx_lbl_set(p->c[i], f.item[k].c);
            trx_lbl_col(p->c[i], f.item[k].ccol);
        }
    }
    trx_lbl_set(p->msg, f.msg);
    trx_lbl_col(p->msg, f.msgcol);
    trx_lbl_set(p->keys, f.keys);
}

// ---- the config overlay ----
static void cfgov_geo(TrxCfgOv *o)
{
    o->ow = SW - 40 < 600 ? SW - 40 : 600;
    o->hdr = 76;
    o->ftr = 34;
    o->rp = (SH - o->foot_h - 24 - o->hdr - o->ftr) / TRX_CFGOV_MAX;
    o->rp = o->rp > (COMPACT ? 26 : 32) ? (COMPACT ? 26 : 32) : o->rp;            // one line per row
    o->ay = (o->rp - 2 - lv_font_get_line_height(F_TEXT)) / 2;
}
#define CFGOV_MIN 5

void trx_cfgov_build_panel(TrxCfgOv *o, int foot_h)
{
    o->foot_h = foot_h;
    cfgov_geo(o);
    o->h = o->hdr + CFGOV_MIN * o->rp + o->ftr;
    o->root = trx_box(trx_overlay(), 0, 0, SW, SH - foot_h, 0x05080e, 0);          // the dimmer is the page's root: one TrxPage shows both
    lv_obj_set_style_bg_opa(o->root, 184, 0);                                      // 72 %, as the mock-up's dimmer
    trx_page_hide(o->root);
    o->panel = trx_box(o->root, (SW - o->ow) / 2, (SH - foot_h - o->h) / 2, o->ow, o->h, C_PANEL, 3, C_HOST);
    o->title = trx_lbl_fit(trx_txt(o->panel, 20, 12, "", F_TITLE, C_INK, o->ow - 40), o->ow - 40);
    o->sub = trx_lbl_fit(trx_txt(o->panel, 20, 46, "", F_SMALL, C_MUTED, o->ow - 40), o->ow - 40);
}

void trx_cfgov_build_row(TrxCfgOv *o, int i)
{
    cfgov_geo(o);
    const int ow = o->ow, y = o->hdr + i * o->rp;
    trx_marks_build(o->mk[i], o->panel, 12, y, ow - 24, o->rp - 2, C_HOST, MARK_T, MARK_BAR);
    o->a[i] = trx_lbl_fit(trx_txt(o->panel, 24, y + o->ay, "", F_TEXT, C_INK, ow - 48 - DEF_W - 8), ow - 48 - DEF_W - 8);
    o->df[i] = trx_box(o->panel, ow - 24 - DEF_W, y + (o->rp - 2 - 22) / 2, DEF_W, 22, C_HOST, 0);          // the boot menu row's "auto" badge
    lv_obj_set_style_text_align(trx_txt(o->df[i], 0, 2, "auto", F_SMALL, C_BG, DEF_W), LV_TEXT_ALIGN_CENTER, 0);
    trx_lbl_hide(o->df[i], true);
    o->pb[i] = trx_box(o->panel, ow - 24 - DEF_W, y + (o->rp - 2 - 22) / 2, DEF_W, 22, C_PANEL2, 1, C_HOST);   // a patch row's badge, in the look of the "N configs" badge
    o->pl[i] = trx_txt(o->pb[i], 0, 2, "", F_SMALL, C_HOST, DEF_W);
    lv_obj_set_style_text_align(o->pl[i], LV_TEXT_ALIGN_CENTER, 0);
    trx_lbl_hide(o->pb[i], true);
}

void trx_cfgov_build_foot(TrxCfgOv *o)
{
    cfgov_geo(o);
    o->msg = trx_lbl_fit(trx_txt(o->panel, 20, o->hdr + CFGOV_MIN * o->rp + 6, "", F_SMALL, C_WARN, o->ow - 40), o->ow - 40);
}

void trx_cfgov_fill(TrxCfgOv *o, const TrxCfgFill &f)
{
    const int rows = f.n < CFGOV_MIN ? CFGOV_MIN : (f.n > TRX_CFGOV_MAX ? TRX_CFGOV_MAX : f.n);
    const int h = o->hdr + rows * o->rp + o->ftr;
    if (h != o->h) {
        o->h = h;
        lv_obj_set_height(o->panel, h);
        lv_obj_set_y(o->panel, (SH - o->foot_h - h) / 2);
        lv_obj_set_y(o->msg, o->hdr + rows * o->rp + 6);
    }
    {
        // the title is "<entry name> - start with": a name that does not fit is cut with "..." in front of the suffix, the suffix stays
        char t[96];
        const char *title = f.title ? f.title : "";
        const char *suf = strstr(title, " - start with");                // the suffix stays in the title: the loop below writes it back behind the dots
        const size_t sl = suf ? strlen(suf) : 0;
        size_t head = suf ? (size_t)(suf - title) : strlen(title);
        if (head + sl >= sizeof(t)) {                                       // a name too long for the buffer: its head, then the suffix
            head = sizeof(t) - 1 - sl;
        }
        memcpy(t, title, head);                                             // by hand: the board's printf (small_printf.cc) has no "%.*s", it reads the length as the string's address
        snprintf(t + head, sizeof(t) - head, "%s", suf ? suf : "");
        const lv_font_t *font = lv_obj_get_style_text_font(o->title, LV_PART_MAIN);
        const int room = (int)(intptr_t)lv_obj_get_user_data(o->title) - 4;
        char *dots = t + head;
        for (;;) {
            lv_point_t sz;
            lv_text_get_size(&sz, t, font, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
            if (sz.x <= room || dots - t <= 1) {
                break;
            }
            dots--;                                                         // drop one more character of the name (UTF-8 continuation bytes with it)
            while (dots > t + 1 && ((unsigned char)*dots & 0xC0) == 0x80) {
                dots--;
            }
            snprintf(dots, sizeof(t) - (size_t)(dots - t), "...%s", suf ? suf : "");
        }
        trx_lbl_set(o->title, t);
    }
    trx_lbl_set(o->sub, f.sub);
    trx_lbl_col(o->sub, f.subcol);
    for (int i = 0; i < TRX_CFGOV_MAX; i++) {
        const bool on = i < f.n;
        trx_lbl_hide(o->a[i], !on);
        trx_marks_show(o->mk[i], on && i == f.sel);
        trx_lbl_hide(o->df[i], !(on && f.item[i].autob));
        trx_lbl_hide(o->pb[i], !(on && f.item[i].patch && f.item[i].patch != 6));
        if (on) {
            trx_lbl_set(o->a[i], f.item[i].name);
            const int pk = f.item[i].patch;                                 // 1 a patch, 2 a greyed patch (its firmware is another one now: its reason where the badge is);
                                                                            // the settings overlay (T360 D13): 3 a saved value, 4 the record's default, 5 a value that cannot be changed, 6 a group heading (no badge)
            const bool grey = pk == 2 || pk == 5 || pk == 6, wide = pk >= 2;
            trx_lbl_col(o->a[i], pk == 2 || pk == 6 ? C_MUTED : C_INK);
            if (pk && pk != 6) {
                const int bw = wide ? (COMPACT ? 190 : 214) : DEF_W;
                lv_obj_set_width(o->pb[i], bw);
                lv_obj_set_x(o->pb[i], o->ow - 24 - bw);
                const uint32_t col = pk == 4 ? C_MUTED : grey ? C_WARN : C_HOST;
                lv_obj_set_style_border_color(o->pb[i], lv_color_hex(col), 0);
                lv_obj_set_width(o->pl[i], bw);
                trx_lbl_col(o->pl[i], col);
                trx_lbl_set(o->pl[i], f.item[i].patch_text);
            }
            lv_obj_set_x(o->df[i], o->ow - 24 - DEF_W - (f.item[i].patch ? DEF_W + 6 : 0));
        }
    }
    trx_lbl_set(o->msg, f.msg);
    trx_lbl_col(o->msg, f.msgcol);
}

// ---- the text entry ----
void trx_entry_build(TrxEntry *e, bool cursor, const char *keys, int col_x, int col_w, int top, int foot_h)
{
    if (col_w <= 0) {                                                       // no column given: the whole canvas
        col_x = 0;
        col_w = SW;
    }
    const int w = col_w - 40 < 700 ? col_w - 40 : 700;
    if (top >= 0) {
        e->root = trx_box(trx_overlay(), col_x, top, col_w, SH - top - foot_h, C_BG, 0);
        trx_page_hide(e->root);
        e->panel = trx_box(e->root, (col_w - w) / 2, 70, w, 150, C_PANEL, 3, C_HOST);
    } else {
        e->root = e->panel = trx_box(trx_overlay(), col_x + (col_w - w) / 2, 150 + (SH - 540) / 2, w, 220, C_PANEL, 3, C_HOST);
        trx_page_hide(e->root);
    }
    lv_obj_t *const pn = e->panel;
    e->title = trx_lbl_fit(trx_txt(pn, 20, 12, "", F_TITLE, C_INK, w - 40), w - 40);
    e->sub = trx_txt(pn, 20, 42, "", F_SMALL, C_MUTED, w - 40);                    // T352: two lines at most (the registry's address hint is longer than the 480p panel), then dots
    lv_obj_set_height(e->sub, 2 * lv_font_get_line_height(F_SMALL));
    lv_obj_t *inbox = trx_box(pn, 20, 80, w - 40, 40, C_BG, 1, C_LINE);
    e->in = trx_lbl_fit(trx_txt(inbox, 10, 10, "", F_TEXT, C_INK, w - 80), w - 80);
    e->cur = cursor ? trx_box(inbox, 10, 7, 2, 24, C_HOST, 0) : 0;
    e->msg = trx_lbl_fit(trx_txt(pn, 20, 130, "", F_SMALL, C_WARN, w - 40), w - 40);
    e->keys = trx_line1(trx_txt(pn, 20, 168, keys ? keys : "", F_SMALL, C_MUTED, w - 40));
    if (top >= 0) {
        lv_obj_add_flag(e->keys, LV_OBJ_FLAG_HIDDEN);
    }
}

void trx_entry_head(TrxEntry *e, const char *title, const char *sub, const char *keys)
{
    if (title) {
        trx_lbl_set(e->title, title);
    }
    if (sub) {
        trx_lbl_set(e->sub, sub);
    }
    if (keys) {
        trx_lbl_set(e->keys, keys);
    }
}

void trx_entry_input(TrxEntry *e, const char *text, int cur)
{
    if (!text) {
        text = "";
    }
    if (!e->cur || cur < 0) {
        trx_lbl_set(e->in, text);
        return;
    }
    // the field scrolls so that the cursor stays in it: what stands before the shown part is "...", the label's own dots cut what stands behind
    char shown[260];
    const int len = (int)strlen(text);
    int n = cur < len ? cur : len;                                       // the cursor never past the text's end
    const int room = (int)(intptr_t)lv_obj_get_user_data(e->in) - 24;    // less the dots at the end
    int from = 0, x;
    for (;;) {
        const int lead = from ? 3 : 0;
        int k = n - from;
        k = k < (int)sizeof(shown) - 4 ? k : (int)sizeof(shown) - 4;
        memcpy(shown, "...", (size_t)lead);
        memcpy(shown + lead, text + from, (size_t)k);
        shown[lead + k] = 0;
        lv_point_t sz;
        sz.x = 0;
        if (lead + k) {
            lv_text_get_size(&sz, shown, F_TEXT, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
        }
        x = sz.x;
        if (x <= room || from >= n) {
            break;
        }
        from++;
        while (from < n && (text[from] & 0xC0) == 0x80) {
            from++;                                                      // never cut inside a UTF-8 sequence
        }
    }
    const int k = (int)strlen(shown);
    snprintf(shown + k, sizeof(shown) - (size_t)k, "%s", text + n);
    trx_lbl_set(e->in, shown);
    lv_obj_set_x(e->cur, 10 + x);
}

void trx_entry_msg(TrxEntry *e, const char *text) { trx_lbl_set(e->msg, text); }

// ---- the page of framed rows ----
struct PageGeo { int sh, sp, y0, nw, hx, hw, tx, ty; };
static PageGeo page_geo(void)
{
    PageGeo g;
    g.sh = COMPACT ? 24 : 30;
    g.sp = g.sh + (COMPACT ? 3 : 4);
    g.y0 = COMPACT ? 76 : 96;
    g.nw = COMPACT ? 250 : 330;
    g.hx = 14 + g.nw + 10;
    g.hw = COMPACT ? 90 : 120;
    g.tx = g.hx + g.hw + 10;
    g.ty = COMPACT ? 2 : 4;
    return g;
}

void trx_pickpage_build_head(TrxPickPage *pg, lv_obj_t *parent, const TrxPickPageGeo &g, const char *title)
{
    pg->root = trx_box(parent, 0, 0, g.page_w, g.page_h, C_BG, 0);
    lv_obj_set_flag(pg->root, LV_OBJ_FLAG_HIDDEN, true);
    pg->title = trx_txt(pg->root, g.x0, COMPACT ? 8 : 14, title, F_TITLE, C_INK);
    pg->info = trx_txt(pg->root, g.x0, COMPACT ? 40 : 48, "", F_SMALL, C_MUTED, g.w);
}

void trx_pickpage_build_row(TrxPickPage *pg, int i, const TrxPickPageGeo &g)
{
    const PageGeo p = page_geo();
    pg->box[i] = trx_box(pg->root, g.x0, p.y0 + i * p.sp, g.w, p.sh, C_PANEL, 1, C_LINE);
    pg->name[i] = trx_lbl_fit(trx_txt(pg->box[i], 14, p.ty, "", F_TEXT, C_INK, p.nw), p.nw);
    pg->hz[i] = trx_lbl_fit(trx_txt(pg->box[i], p.hx, p.ty, "", F_TEXT, C_MUTED, p.hw), p.hw);
    pg->tag[i] = trx_lbl_fit(trx_txt(pg->box[i], p.tx, p.ty, "", F_TEXT, C_HOST, g.w - p.tx - 16), g.w - p.tx - 16);
    trx_marks_build(pg->mk[i], pg->box[i], 0, 0, g.w, p.sh, C_HOST, MARK_T, MARK_BAR);
}

void trx_pickpage_build_foot(TrxPickPage *pg, const TrxPickPageGeo &g)
{
    pg->note = trx_lbl_fit(trx_txt(pg->root, g.x0, g.y_note, "", F_SMALL, C_MUTED, g.w), g.w);
}

void trx_pickpage_show(TrxPickPage *pg, bool on) { trx_lbl_hide(pg->root, !on); }
void trx_pickpage_info(TrxPickPage *pg, const char *text) { trx_lbl_set(pg->info, text); }

void trx_pickpage_row(TrxPickPage *pg, int i, bool on, const char *name, const char *hz, const char *tag, bool selected)
{
    trx_lbl_hide(pg->box[i], !on);
    if (!on) {
        return;
    }
    trx_lbl_set(pg->name[i], name);
    trx_lbl_set(pg->hz[i], hz);
    trx_lbl_set(pg->tag[i], tag);
    trx_marks_show(pg->mk[i], selected);
}

void trx_pickpage_note(TrxPickPage *pg, const char *text, uint32_t col)
{
    trx_lbl_set(pg->note, text);
    trx_lbl_col(pg->note, col);
}
