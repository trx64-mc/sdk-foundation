// The coach drawing (coach.h): moved from the core app's ui.cc (co_build, co_draw's measuring and placing, co_apply) and the host's hostui.cc, which drew it a second time.
#include <string.h>
#include <stdio.h>
#include "coach.h"
#include "trxview.h"

#define CO_FRAME 3

void coach_build(CoachObjs *o, lv_obj_t *parent, int w, int h, const CoachStyle &st)
{
    o->root = trx_box(parent, 0, 0, w, h, st.surface, 0);              // transparent: the page under it is the subject (no dimmer, rule 6)
    lv_obj_set_style_bg_opa(o->root, LV_OPA_TRANSP, 0);
    trx_page_hide(o->root);
    for (int k = 0; k < 4; k++) {
        o->mk[k] = trx_box(o->root, 0, 0, 1, 1, st.ok, 0);
    }
    o->conn = trx_box(o->root, 0, 0, 1, 1, st.ok, 0);
    o->panel = trx_box(o->root, 0, 0, 100, 60, st.surface, 2, st.ok);
    o->title = trx_txt(o->panel, 12, 8, "", st.font, st.ink, 300);
    if (st.title_one_line) {
        lv_obj_set_height(o->title, lv_font_get_line_height(st.font));     // one line: a long title ends in dots, never over the text
    }
    o->pos = trx_txt(o->panel, 12, 8, "", st.font, st.muted, 60);
    lv_obj_set_style_text_align(o->pos, LV_TEXT_ALIGN_RIGHT, 0);
    o->text = trx_txt(o->panel, 12, 30, "", st.font, st.ink, 300);
    o->hint = trx_txt(o->panel, 12, 60, "", st.font, st.muted, 300);
}

bool coach_vis(lv_obj_t *o)
{
    for (; o; o = lv_obj_get_parent(o)) {
        if (lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) {
            return false;
        }
    }
    return true;
}

bool coach_rect(lv_obj_t *o, TRect *r)
{
    if (!o || !coach_vis(o)) {
        return false;
    }
    lv_area_t a;
    lv_obj_get_coords(o, &a);
    *r = { a.x1, a.y1, a.x2 - a.x1 + 1, a.y2 - a.y1 + 1 };
    return r->w > 1 && r->h > 1;
}

TRect coach_union(const TRect &a, const TRect &b)
{
    if (a.w <= 0) {
        return b;
    }
    const int x0 = a.x < b.x ? a.x : b.x, y0 = a.y < b.y ? a.y : b.y;
    const int x1 = a.x + a.w > b.x + b.w ? a.x + a.w : b.x + b.w, y1 = a.y + a.h > b.y + b.h ? a.y + a.h : b.y + b.h;
    return { x0, y0, x1 - x0, y1 - y0 };
}

void coach_text_rect(lv_obj_t *c, TRect *r)
{
    lv_point_t sz;
    const lv_font_t *f = lv_obj_get_style_text_font(c, LV_PART_MAIN);
    lv_text_get_size(&sz, lv_label_get_text(c), f, lv_obj_get_style_text_letter_space(c, LV_PART_MAIN), 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    if (sz.x >= r->w || sz.y > lv_font_get_line_height(f) || sz.x <= 0) {
        return;                                                      // wrapped, cut with dots or empty: the label's own rectangle
    }
    const lv_text_align_t al = lv_obj_get_style_text_align(c, LV_PART_MAIN);
    r->x += al == LV_TEXT_ALIGN_RIGHT ? r->w - sz.x : al == LV_TEXT_ALIGN_CENTER ? (r->w - sz.x) / 2 : 0;
    r->w = sz.x;
}

int coach_labels(lv_obj_t *p, TRect *out, int n, int max, int depth)
{
    const uint32_t cn = p && depth < 4 ? lv_obj_get_child_count(p) : 0;
    for (uint32_t i = 0; i < cn && n < max; i++) {
        lv_obj_t *c = lv_obj_get_child(p, (int32_t)i);
        if (lv_obj_has_flag(c, LV_OBJ_FLAG_HIDDEN)) {
            continue;
        }
        if (lv_obj_check_type(c, &lv_label_class)) {
            if (lv_label_get_text(c)[0] && coach_rect(c, &out[n])) {
                coach_text_rect(c, &out[n]);
                n++;
            }
        } else {
            n = coach_labels(c, out, n, max, depth + 1);
        }
    }
    return n;
}

void coach_pagelines(const TRect *labs, int nl, const TRect *rows, int nr, unsigned char *pgl)
{
    for (int i = 0; i < nl; i++) {                                       // a label in no row is a page line: the title, a session line, a hint
        const int x = labs[i].x + labs[i].w / 2, y = labs[i].y + labs[i].h / 2;
        pgl[i] = 1;
        for (int r = 0; r < nr && pgl[i]; r++) {
            pgl[i] = !(y >= rows[r].y && y < rows[r].y + rows[r].h && x >= rows[r].x && x < rows[r].x + rows[r].w);
        }
    }
}

// The text broken between words, as LVGL would break it at `W`, but only at a space: LVGL also breaks after a "." or a "-", which cut a file name ("kernal.|bin", T299 round 2
// item 8). An explicit line break stays; a word wider than W is left to LVGL. A text longer than `out`, or with a word of more than 95 characters, comes back as
// it is (LVGL breaks it then): never cut.
const char *coach_wrap(const char *in, int W, const lv_font_t *f)
{
    static char out[640];
    if (strlen(in) >= sizeof(out) - 2) {
        return in;
    }
    for (const char *q = in, *w = in; ; q++) {
        if (!*q || *q == ' ' || *q == '\n') {
            if (q - w > 95) {
                return in;
            }
            if (!*q) {
                break;
            }
            w = q + 1;
        }
    }
    int o = 0, line_start = 0;
    const char *p = in;
    while (*p && o < (int)sizeof(out) - 2) {
        const char *e = p;
        while (*e && *e != ' ' && *e != '\n') {
            e++;
        }
        const int wl = (int)(e - p);
        char word[96];                                          // copied by hand: the board's printf has no "%.*s" (small_printf reads the length as the string)
        const int wn = wl < 95 ? wl : 95;
        memcpy(word, p, wn);
        word[wn] = 0;
        lv_point_t sz;
        char cand[640];
        const int ln = o - line_start < (int)sizeof(cand) - 1 ? o - line_start : (int)sizeof(cand) - 1;
        memcpy(cand, out + line_start, ln);
        cand[ln] = 0;
        const int clen = ln;
        snprintf(cand + clen, sizeof(cand) - clen, "%s%s", clen ? " " : "", word);
        lv_text_get_size(&sz, cand, f, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
        if (clen && sz.x > W) {
            out[o++] = '\n';
            line_start = o;
        } else if (clen) {
            out[o++] = ' ';
        }
        for (const char *q = word; *q && o < (int)sizeof(out) - 2; q++) {
            out[o++] = *q;
        }
        if (*e == '\n') {
            out[o++] = '\n';
            line_start = o;
            e++;
        } else if (*e == ' ') {
            e++;
            while (*e == ' ') {
                e++;
            }
        }
        p = e;
    }
    out[o] = 0;
    return out;
}

struct Lay {
    TourPlace pl;
    int lh;
    lv_point_t ps, xs;
};

static void apply(CoachObjs *o, const CoachStyle &st, const CoachIn &in, const Lay &L, const char *text)
{
    const TourPlace &pl = L.pl;
    const TRect &mk = pl.mark;
    const bool mon = mk.w > 2 * CO_FRAME && mk.h > 2 * CO_FRAME;     // the mark: four strips of CO_FRAME px on the inside of the grown rectangle (rule 1)
    const TRect strips[4] = { { mk.x, mk.y, mk.w, CO_FRAME }, { mk.x, mk.y + mk.h - CO_FRAME, mk.w, CO_FRAME }, { mk.x, mk.y, CO_FRAME, mk.h },
                              { mk.x + mk.w - CO_FRAME, mk.y, CO_FRAME, mk.h } };
    for (int k = 0; k < 4; k++) {
        trx_lbl_hide(o->mk[k], !mon);
        if (mon) {
            lv_obj_set_pos(o->mk[k], strips[k].x, strips[k].y);
            lv_obj_set_size(o->mk[k], strips[k].w, strips[k].h);
        }
    }
    trx_lbl_hide(o->conn, pl.conn.w <= 0);
    if (pl.conn.w > 0) {
        lv_obj_set_pos(o->conn, pl.conn.x, pl.conn.y);
        lv_obj_set_size(o->conn, pl.conn.w, pl.conn.h);
    }
    lv_obj_set_pos(o->panel, pl.panel.x, pl.panel.y);
    lv_obj_set_size(o->panel, pl.panel.w, pl.panel.h);
    const int iw = pl.panel.w - 24, lh = L.lh;
    lv_obj_set_width(o->title, iw - L.ps.x - 12 > 20 ? iw - L.ps.x - 12 : 20);
    trx_lbl_set(o->title, in.title);
    lv_obj_set_pos(o->pos, pl.panel.w - 12 - L.ps.x - 4, 8);
    lv_obj_set_width(o->pos, L.ps.x + 4);
    trx_lbl_set(o->pos, in.pos);
    lv_obj_set_pos(o->text, 12, 8 + lh + 8);
    lv_obj_set_width(o->text, iw);
    trx_lbl_set(o->text, text);
    lv_obj_set_pos(o->hint, 12, 8 + lh + 8 + L.xs.y + 6);
    lv_obj_set_width(o->hint, iw);
    trx_lbl_set(o->hint, in.hint);
    const lv_color_t hc = lv_color_hex(in.hinting ? st.warn : st.muted);
    const lv_color_t oc = lv_obj_get_style_text_color(o->hint, LV_PART_MAIN);
    if (oc.red != hc.red || oc.green != hc.green || oc.blue != hc.blue) {
        lv_obj_set_style_text_color(o->hint, hc, 0);
    }
    trx_lbl_hide(o->hint, !in.hint[0]);
}

void coach_draw(CoachObjs *o, const CoachStyle &st, const CoachIn &in)
{
    const lv_font_t *f = st.font;
    // the panel's size (rule 2): the widest line plus 24 px, at most 400 and at most the content less TOUR_INSET on both sides (tour_place never trims a panel whose
    // height was laid out for its width)
    const TRect &content = in.content;
    const int maxw = content.w - 2 * TOUR_INSET < 400 ? content.w - 2 * TOUR_INSET : 400;
    const char *foot = in.hint;
    lv_point_t ts, ps, xs, hs;
    lv_text_get_size(&ts, in.title, f, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    lv_text_get_size(&ps, in.pos, f, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    const int lh = lv_font_get_line_height(f);
    auto txt_at = [&](int W) -> const char * { return st.wrap_at_spaces ? coach_wrap(in.text, W - 24, f) : in.text; };
    auto size_at = [&](int W) -> TourSize {                             // at most W wide: the widest line (text, title with its position, hint) plus 24 px
        lv_text_get_size(&xs, txt_at(W), f, 0, 0, W - 24, LV_TEXT_FLAG_NONE);
        lv_text_get_size(&hs, foot, f, 0, 0, W - 24, LV_TEXT_FLAG_NONE);
        int w = xs.x;
        w = ts.x + 16 + ps.x > w ? ts.x + 16 + ps.x : w;
        w = hs.x > w ? hs.x : w;
        w = w + 24 > W ? W : w + 24;
        return TourSize{ w, 8 + lh + 8 + xs.y + (foot[0] ? 6 + hs.y : 0) + 10 };
    };
    // R2: the natural size; on the 480p canvas the content's width (fewer lines); a narrow one that fits a gap between columns
    TourSize sizes[TOUR_SIZES];
    int ns = 0;
    sizes[ns++] = size_at(maxw);
    if (in.narrow) {
        const TourSize wd = size_at(content.w - 2 * TOUR_INSET);
        if (wd.h < sizes[0].h) {
            sizes[ns++] = wd;
        }
    }
    const int nw = ts.x + 16 + ps.x + 24 > 200 ? ts.x + 16 + ps.x + 24 : 200;
    if (sizes[0].w > nw + 40) {
        const TourSize nz = size_at(nw);
        if (nz.h <= content.h - 2 * TOUR_INSET) {
            sizes[ns++] = nz;
        }
    }
    Lay L;
    tour_place(in.el, in.found, in.markarea, content, in.avoid, in.navoid, in.labs, in.pgl, in.nlabs, sizes, ns, &L.pl);
    size_at(L.pl.panel.w);                                               // the text and the hint as the panel's width lays them out
    L.lh = lh;
    L.ps = ps;
    L.xs = xs;
    const char *text = txt_at(L.pl.panel.w);
    if (lv_obj_has_flag(o->root, LV_OBJ_FLAG_HIDDEN) || strcmp(lv_label_get_text(o->title), in.title) || strcmp(lv_label_get_text(o->pos), in.pos)) {
        TrxPage page(o->root);                                           // a new step: one page change
        apply(o, st, in, L, text);
    } else {
        apply(o, st, in, L, text);                                       // a hint or the mark following the page: the strips and labels in place (S30)
    }
}
