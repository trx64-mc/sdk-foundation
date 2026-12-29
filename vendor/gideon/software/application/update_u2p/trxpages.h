// T351: the pages of the first installer (D18: the look of docs/specs/T351-installer.petmate). Drawing only: no flash, no files, no keys. update_trx.cc fills in the texts
// (trxtexts.h) and the data; tests/updater/pages_dump.cc draws the same pages on the Mac. Rows 0-11 stay on every page (trx_screen.h) except row 8, the heading and the step;
// the body is rows 12-23 and row 24 is the hint. A text starts in column 3 and ends before column 38, a longer one is cut with "..", so no name can break a page.
#ifndef TRXPAGES_H
#define TRXPAGES_H
#include <stdint.h>

#define PG_TOP     12           // screen row of body row 0
#define PG_ROWS    12           // body rows
#define PG_X       3
#define PG_W       35
#define PG_HEAD_ROW 8
#define PG_FOOT_ROW 24

#define PG_WHITE  1
#define PG_CYAN   3
#define PG_GREEN  5
#define PG_YELLOW 7
#define PG_MID    12
#define PG_LGREEN 13
#define PG_GREY   15

#define PG_CHECK      0x19      // tools/installer_screen.py
#define PG_CHECK_INV  0x1A
#define PG_DITHER     0x1B
#define PG_FULL       0xA0
#define PG_TIP        0x88      // PG_TIP + n: n pixels solid, the rest dithered

enum pg_state { PG_DONE, PG_NOW, PG_WAIT };

typedef void (*pg_cell_fn)(int x, int y, uint8_t code, uint8_t color);

void pg_init(pg_cell_fn cell, const char *title);       // title: "MultiCore 0.4.0", in the bar under the logo
void pg_frame(void);                                    // the whole screen: logo, bar, empty progress bar, empty body
void pg_step(int step, int total);                      // 0 = no step number
void pg_bar(uint32_t done, uint32_t total);             // draws only what changed; never goes back
void pg_bar_reset(void);
void pg_clear(void);                                    // body and hint
void pg_head(uint8_t color, const char *text);          // a new page: clears, then the heading; PG_YELLOW is a warning. A long heading takes the step's place.
void pg_text(int row, uint8_t color, const char *text); // one body row, the rest of it empty; PG_YELLOW is a warning
void pg_right(int row, uint8_t color, const char *text);     // set right in the row, over what is there
void pg_field(int row, const char *label, const char *value);    // the summary
// an answer: the whole row; mid may be NULL and stands at column 20 or further left, right ends at column 37
void pg_answer(int row, const char *left, const char *mid, const char *right, bool selected);
// two answers side by side in one row, at columns 5 and 16
void pg_buttons(int row, const char *const *names, int sel);
void pg_item(int row, pg_state state, const char *name, const char *value);     // a step of the work with its mark
void pg_part(int row, pg_state state, const char *name, const char *value);     // a part of the flash
void pg_foot(const char *left, const char *right);
// D19: the selected row breathes, warnings change between yellow and white, and once a rainbow runs through the logo. Colour only; called while waiting and between two blocks.
void pg_tick(uint32_t ms);
void pg_rainbow(uint32_t ms);                           // starts the rainbow at this time

#endif
