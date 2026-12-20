// T239.6 D19 (rows 19, 20): the coach of a tour - the mark (four strips), the connector and the small panel over the live view - drawn once, for the host app and the core app.
// The part that is the app's (resolve an anchor on its own screen, name what the panel must not meet) stays in the app; what is measured, placed (tour_place) and
// set on the objects is here. The look is the app's too: CoachStyle names the font and the colours it passes (the core app the theme's caption, the host its small font).
#ifndef COREAPP_COACH_H
#define COREAPP_COACH_H

#include "lvgl.h"
#include "tour.h"

struct CoachStyle {
    const lv_font_t *font;
    uint32_t surface, ok, ink, muted, warn;          // the panel, the mark and its frame, the title and text, the position and the hint, the hint of a key that does nothing
    bool wrap_at_spaces;                             // the text is broken between words only (a file name stays whole: coach_wrap); false: LVGL's wrap
    bool title_one_line;                             // the title is one line, a longer one ends in dots (the core app); false: it wraps (the host)
};

struct CoachObjs {
    lv_obj_t *root, *mk[4], *conn, *panel, *title, *pos, *text, *hint;
};

// One step as the app asks it drawn. `el` is the anchor's rectangle when `found`. `content`: where the panel stays; `markarea`: where a mark may lie; `avoid`: what the panel
// never meets; `labs` / `pgl`: the labels of the page and which of them are page lines (coach_pagelines); `narrow`: the 480p canvas (a second, wider size is offered).
struct CoachIn {
    const char *title, *pos, *text, *hint;           // `hint` is the foot line ("" none); `hinting`: it says which key works (the warn colour)
    bool hinting, found, narrow;
    TRect el, content, markarea;
    const TRect *avoid;
    int navoid;
    const TRect *labs;
    const unsigned char *pgl;
    int nlabs;
};

// The objects, built hidden in `parent` (the app's overlay container; w x h: the screen).
void coach_build(CoachObjs *o, lv_obj_t *parent, int w, int h, const CoachStyle &st);
// Measures, places and sets one step. A new step (another title or position, or the panel hidden) is one TrxPage; a hint or the mark following the view changes the labels in place.
void coach_draw(CoachObjs *o, const CoachStyle &st, const CoachIn &in);

// The helpers the apps' resolvers and avoid lists use (one copy of each).
bool coach_vis(lv_obj_t *o);                                    // the object and every parent are shown
bool coach_rect(lv_obj_t *o, TRect *r);                         // its rectangle on the screen; false when hidden or a point
TRect coach_union(const TRect &a, const TRect &b);
void coach_text_rect(lv_obj_t *c, TRect *r);                    // a one-line label's rectangle cut to its text
int coach_labels(lv_obj_t *page, TRect *out, int n, int max, int depth);   // the visible labels under `page`, each cut to its text; returns the new n
// pgl[i] = 1 for a label that lies in no row (a page line: title, subtitle, hint, info); rows[0..nr) are the page's rows
void coach_pagelines(const TRect *labs, int nl, const TRect *rows, int nr, unsigned char *pgl);
const char *coach_wrap(const char *in, int W, const lv_font_t *f);        // the text broken between words (not after "." or "-") at W; one static buffer

#endif
