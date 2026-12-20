// The wizard's panel (wizpanel.h): moved from the host's hostui.cc (build_start, wz_foot_chars, wz_fill).
#include <string.h>
#include <stdio.h>
#include <stdint.h>
#include "wizpanel.h"
#include "trxview.h"

void wizpanel_build(WizPanel *p, lv_obj_t *parent, int rootw, int rooth, int x, int y, int w, int h, const WizStyle &st)
{
    p->w = w;
    p->h = h;
    p->y = y;
    p->root = trx_box(parent, 0, 0, rootw, rooth, 0x05080e, 0);          // transparent: the live view under it is the backdrop, no dimmer
    lv_obj_set_style_bg_opa(p->root, LV_OPA_TRANSP, 0);
    trx_page_hide(p->root);
    p->panel = trx_box(p->root, x, y, w, h, st.surface, 2, st.frame);   // the coach panel's look: 2 px frame in the mark's colour
    p->title = trx_lbl_fit(trx_txt(p->panel, 20, 10, "", st.title, st.ink, w - 40), w - 40);
    p->text = trx_txt(p->panel, 20, 48, "", st.text, st.ink, w - 40);   // the step's lines; a line longer than the panel wraps
    p->pos = trx_txt(p->panel, w - 20 - 140, 48 + (st.compact ? 0 : 2), "", st.small, st.muted, 140);   // "1-11 of 17", right-aligned on the text's first line
    lv_obj_set_style_text_align(p->pos, LV_TEXT_ALIGN_RIGHT, 0);
}

void wizpanel_build_row(WizPanel *p, int i, const WizStyle &st)
{
    const int w = p->w;
    trx_marks_build(p->mk[i], p->panel, 12, 0, w - 24, st.row_h - 2, st.mark, st.mark_t, st.mark_bar);
    p->pb[i] = trx_box(p->panel, 24, 0, st.pic_w, st.row_h - 8, st.pic_ok, 0);
    p->pl[i] = trx_txt(p->pb[i], 0, st.compact ? 0 : 1, "", st.small, st.pic_ink, st.pic_w);
    lv_obj_set_style_text_align(p->pl[i], LV_TEXT_ALIGN_CENTER, 0);
    trx_lbl_hide(p->pb[i], true);
    p->a[i] = trx_lbl_fit(trx_txt(p->panel, 24, 0, "", st.small, st.ink, w - 48), w - 48);
    p->b[i] = trx_lbl_fit(trx_txt(p->panel, w / 2, 0, "", st.small, st.muted, w / 2 - 24), w / 2 - 24);
    trx_lbl_hide(p->a[i], true);
    trx_lbl_hide(p->b[i], true);
}

void wizpanel_build_foot(WizPanel *p, const WizStyle &st)
{
    const int w = p->w, h = p->h;
    p->foot1 = trx_txt(p->panel, 20, h - 92, "", st.small, st.muted, w - 40);                // two lines at most: the missing files of a core
    lv_obj_set_height(p->foot1, 2 * lv_font_get_line_height(st.small));                      // a third line is cut with "...", never drawn over foot2
    p->foot2 = trx_lbl_fit(trx_txt(p->panel, 20, h - 54, "", st.small, st.muted, w - 40), w - 40);
    p->note = trx_lbl_fit(trx_txt(p->panel, 20, h - 30, "", st.small, st.muted, w - 40), w - 40);
}

int wizpanel_head(WizPanel *p, const WizStyle &st, const char *title, const char *text, bool counted, int total)
{
    trx_lbl_set(p->title, title);
    int tw = p->w - 40;
    if (counted) {                                           // D15: the text gives way to the list's position (its widest form for this list)
        char w[32];
        snprintf(w, sizeof(w), "%d-%d of %d", total, total, total);
        lv_point_t sz;
        lv_text_get_size(&sz, w, st.small, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
        tw -= sz.x + 16;
    }
    if (lv_obj_get_style_width(p->text, LV_PART_MAIN) != tw) {
        lv_obj_set_width(p->text, tw);
    }
    trx_lbl_set(p->text, text);
    lv_obj_update_layout(p->text);
    return lv_obj_get_y(p->text) + lv_obj_get_height(p->text) + 12;
}

int wizpanel_rows_fit(const WizPanel *p, const WizStyle &st, int top, bool feet)
{
    const int rows = (p->h - (feet ? 100 : 16) - top) / st.row_h;
    return rows < 1 ? 1 : rows > WIZP_ROWS ? WIZP_ROWS : rows;
}

int wizpanel_foot_chars(const WizPanel *p, const WizStyle &st)
{
    static const char sample[] = "Kernal: kernal-901486-07.bin, basic-4-c000.bin or ";
    lv_point_t sz;
    lv_text_get_size(&sz, sample, st.small, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    const int per_line = sz.x > 0 ? (p->w - 40) * (int)(sizeof(sample) - 1) / sz.x : 80;
    return 2 * per_line - 24;
}

void wizpanel_draw(WizPanel *p, const WizStyle &st, const WizPageV &v, int top, int (*snap)(int bottom))
{
    const int w = p->w, h = p->h;
    bool pics = false;
    for (int i = 0; i < v.nrows; i++) {
        pics = pics || v.row[i].pic != WIZP_PIC_NONE;
    }
    // The columns come from the text, not from a share of the width (T299 round 2, T294 S11: nothing is cut at the right, 480p's panel is 482 px wide): the first column is as wide as
    // its widest cell, at most 45 % of the panel (a longer cell wraps); the second takes the rest. A list with a window (the ROM page) keeps one line per row, the others (a flow's rows, the
    // pick list) wrap a cell onto the next line, up to three, and the row grows with it.
    const int xa = pics ? 24 + st.pic_w + 10 : 24, right = w - 24, lh = lv_font_get_line_height(st.small);
    int wa = 0, wb = 0;
    for (int i = 0; i < v.nrows && i < WIZP_ROWS; i++) {
        lv_point_t sz;
        lv_text_get_size(&sz, v.row[i].a, st.small, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
        wa = sz.x > wa ? sz.x : wa;
        lv_text_get_size(&sz, v.row[i].b, st.small, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
        wb = sz.x > wb ? sz.x : wb;
    }
    int xb = xa + wa + 20;
    if (!v.counted && xb > w * 45 / 100) {
        xb = w * 45 / 100;
    }
    if (xb + wb > right) {                                      // the second column does not fit beside the first as wide as it is: it takes what the first leaves, down to its share
        const int need = right - wb;
        xb = need > xa + 80 ? need : xb;
    }
    const int cap = v.counted ? 1 : 3;
    int y = top;
    for (int i = 0; i < WIZP_ROWS; i++) {
        const WizRowV &r = v.row[i];
        const bool on = i < v.nrows && r.a[0];
        trx_lbl_hide(p->a[i], !on);
        trx_lbl_hide(p->b[i], !(on && r.b[0]));
        trx_lbl_hide(p->pb[i], !(on && r.pic != WIZP_PIC_NONE));
        trx_marks_show(p->mk[i], on && r.sel);
        if (!on) {
            continue;
        }
        const int wa_i = (r.b[0] ? xb - 12 : right) - xa, wb_i = right - xb;
        lv_point_t sz;
        int na = 1, nb = 1;
        if (cap > 1) {
            lv_text_get_size(&sz, r.a, st.small, 0, 0, wa_i, LV_TEXT_FLAG_NONE);
            na = sz.y / lh < 1 ? 1 : sz.y / lh > cap ? cap : sz.y / lh;
            if (r.b[0]) {
                lv_text_get_size(&sz, r.b, st.small, 0, 0, wb_i, LV_TEXT_FLAG_NONE);
                nb = sz.y / lh < 1 ? 1 : sz.y / lh > cap ? cap : sz.y / lh;
            }
        }
        const int nl = na > nb ? na : nb, rh = st.row_h + (nl - 1) * lh;
        lv_obj_set_y(p->mk[i][0], y);
        lv_obj_set_y(p->mk[i][1], y + rh - 2 - st.mark_t);
        lv_obj_set_y(p->mk[i][2], y);
        lv_obj_set_y(p->mk[i][3], y);
        lv_obj_set_height(p->mk[i][2], rh - 2);
        lv_obj_set_height(p->mk[i][3], rh - 2);
        lv_obj_set_pos(p->a[i], xa, y + 3);
        lv_obj_set_height(p->a[i], na * lh);
        lv_obj_set_width(p->a[i], wa_i);
        lv_obj_set_user_data(p->a[i], (void *)(intptr_t)wa_i);
        trx_lbl_set(p->a[i], r.a);
        trx_lbl_col(p->a[i], r.ca);
        if (r.b[0]) {
            lv_obj_set_pos(p->b[i], xb, y + 3);
            lv_obj_set_height(p->b[i], nb * lh);
            lv_obj_set_width(p->b[i], wb_i);
            lv_obj_set_user_data(p->b[i], (void *)(intptr_t)wb_i);
            trx_lbl_set(p->b[i], r.b);
            trx_lbl_col(p->b[i], r.cb);
        }
        if (r.pic != WIZP_PIC_NONE) {
            lv_obj_set_y(p->pb[i], y + 3);
            lv_obj_set_style_bg_color(p->pb[i], lv_color_hex(r.pic == WIZP_PIC_OK ? st.pic_ok : r.pic == WIZP_PIC_UNKNOWN ? st.pic_warn : st.pic_bad), 0);   // D5: green and red, the boot menu's pictogram pair (T209 D10); T318: yellow for UNKNOWN
            trx_lbl_set(p->pl[i], r.pic == WIZP_PIC_OK ? "OK" : r.pic == WIZP_PIC_UNKNOWN ? "?" : r.cnt);
        }
        y += rh;
    }
    const int rows_end = y;
    trx_lbl_set(p->pos, v.pos);
    trx_lbl_set(p->foot1, v.foot1);
    trx_lbl_col(p->foot1, v.foot1_col);
    trx_lbl_set(p->foot2, v.foot2);
    trx_lbl_set(p->note, v.note);
    trx_lbl_col(p->note, v.note_col);
    // R11 (T299 UX re-review): the frame as high as its content (the welcome page, a Done page); a paged list keeps the full height, its pages do not jump
    const bool feet = v.foot1[0] || v.foot2[0] || v.note[0];
    int ph = v.counted ? h : rows_end + (feet ? 100 : 16);
    ph = ph > h ? h : ph < 160 ? 160 : ph;
    if (snap) {
        ph = snap(p->y + ph) - p->y;
    }
    if (lv_obj_get_style_height(p->panel, LV_PART_MAIN) != ph) {
        lv_obj_set_height(p->panel, ph);
        lv_obj_set_y(p->foot1, ph - 92);
        lv_obj_set_y(p->foot2, ph - 54);
        lv_obj_set_y(p->note, ph - 30);
    }
}
