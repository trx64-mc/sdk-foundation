// T239.6 D19 (row 19): the setup wizard's panel - the one drawing of every page type (info, picture, folders, roms, tour, mark, do) of the player in tour.h: the title, the step's
// text with the list's position at its right, the page's rows (two columns, a selection mark, the count box of the ROM page: green "OK" or the missing count in red), two foot
// lines and the note. The page's content (which text, which rows) is the app's (host_core_wiz.h); what is laid out and set on the objects is here. No app names.
#ifndef COREAPP_WIZPANEL_H
#define COREAPP_WIZPANEL_H

#include "lvgl.h"

#define WIZP_ROWS 12                                    // the most rows a panel holds (each is 8 objects)

struct WizStyle {
    const lv_font_t *title, *text, *small;              // the title, the step's text (the first page's), a row and a foot line
    uint32_t surface, frame, ink, muted, mark;          // the panel, its 2 px frame, the text, a second column, the selection mark
    uint32_t pic_ok, pic_bad, pic_warn, pic_ink;        // the count box: its three colours (OK, BAD, UNKNOWN) and the colour of its text
    int row_h, pic_w;                                   // a row's height, the count box's width
    int mark_t, mark_bar;                               // the selection mark's frame and bar
    bool compact;                                       // the 480p canvas: the text in the small font, a line higher
};

struct WizPanel {
    lv_obj_t *root, *panel, *title, *text, *pos, *a[WIZP_ROWS], *b[WIZP_ROWS], *pb[WIZP_ROWS], *pl[WIZP_ROWS], *mk[WIZP_ROWS][4], *foot1, *foot2, *note;
    int w, h, y;                                        // the panel's size and its top on the screen
};

enum { WIZP_PIC_NONE = 0, WIZP_PIC_OK, WIZP_PIC_BAD, WIZP_PIC_UNKNOWN };   // UNKNOWN (T318): a yellow box with "?"
struct WizRowV {
    const char *a, *b;                                  // the two cells ("" none)
    uint32_t ca, cb;                                    // their colours
    bool sel;                                           // the cursor is on it
    int pic;                                            // WIZP_PIC_*: a count box at the left; `cnt` is its text when BAD
    const char *cnt;
};
struct WizPageV {
    const char *title, *text, *pos, *foot1, *foot2, *note;
    uint32_t foot1_col, note_col;
    bool counted;                                       // the list shows its position beside the text; `total` rows: the room for its widest form
    int total;
    int nrows;
    const WizRowV *row;
};

// Built in steps, one each (a step of the lazy build stays short): wizpanel_build makes a transparent root of rootw x rooth in `parent`
// (hidden) and the panel of w x h at (x, y) in it with its title, text and position; wizpanel_build_row the row i (0 .. WIZP_ROWS - 1);
// wizpanel_build_foot the foot lines.
void wizpanel_build(WizPanel *p, lv_obj_t *parent, int rootw, int rooth, int x, int y, int w, int h, const WizStyle &st);
void wizpanel_build_row(WizPanel *p, int i, const WizStyle &st);
void wizpanel_build_foot(WizPanel *p, const WizStyle &st);
// The title and the text set; returns the y under the text, where the rows start.
int wizpanel_head(WizPanel *p, const WizStyle &st, const char *title, const char *text, bool counted, int total);
// How many rows fit under `top`: with room for the foot lines (the default) or without (a page that has none).
int wizpanel_rows_fit(const WizPanel *p, const WizStyle &st, int top, bool feet);
// About how many characters of the small font two foot lines hold: the app cuts what it lists to it.
int wizpanel_foot_chars(const WizPanel *p, const WizStyle &st);
// The rows, the foot lines, the note and the panel's height; `snap(bottom)` (null: none) moves the panel's lower edge to the end of the row of the page behind that it would cut.
void wizpanel_draw(WizPanel *p, const WizStyle &st, const WizPageV &v, int top, int (*snap)(int bottom));

#endif
