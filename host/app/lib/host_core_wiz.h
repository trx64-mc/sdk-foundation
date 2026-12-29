// The setup wizard (T294) as the core holds it: the flow (wizard.h, D3), the page in view, the data of the practical steps (picture D2, core folders, ROMs D5)
// and what RETURN does on them. The screen draws hc_wiz_view() when hc_wiz_rev() moved; every key is the wizard's while it is open (context HCX_WIZARD).
// The mark of the first start (D6) is the screen's (host.cfg, hostsetup.h): the core only opens and closes. No LVGL, no FreeRTOS.
// RAM: the flow, the cores, the picture step's and the ROM step's lists are one block of the heap while the wizard is open (hc_wiz_open / hc_wiz_close).
#ifndef HOST_HOSTCORE_WIZ_H
#define HOST_HOSTCORE_WIZ_H

#include <stdint.h>
#include "wizard.h"

struct HcMoveOffer {
    char where[48];                            // "SD card", "USB stick (USB0, 7.4 GB)"; several: ""
    bool card;                                 // an SD card, else a stick
    bool several;                              // more than one MultiCore folder: the move asks which one
    bool over;                                 // settings that lie there already are replaced
};

struct HcWizEnv {
    CmFs *cm;                                                                // the cores (the listing, the records)
    FoFs *fo;                                                                // the files (the folders, the .cfg)
    // T299: a file of the host (WZ_FLOW_PATH, WZ_UPDATE_PATH, WZ_TOURS_DIR/<name>.toml): its length, -1 when there is none, -2 when it cannot be read
    int (*load)(void *ctx, const char *path, char *buf, int cap);
    // T299 P6: brings up the view a coach step needs (`goto`, expanded: nav.*, set.cores_open, a declared row, browse:<path>); false when it could not
    bool (*go)(void *ctx, const char *name);
    bool (*progress)(void *ctx, const char *what, int done, int total, const char *file);   // a scan step (the ROM step, the picture step); true: ESC
    void (*log)(const char *line);                                           // a console line, no newline; null: none
    // D7: a host.cfg choice item by its label (hostsetup.h hs_item_get / hs_item_set; set also makes the host's picture read its default again). Null: none.
    bool (*host_get)(const char *section, const char *item, char *out, int cap);
    bool (*host_set)(const char *section, const char *item, const char *label);
    // T358 D19: the question whether the settings move to the MultiCore folder. move_offer: true when it is due and the move would be accepted now (*o says where to). move_answer: yes starts
    // the move (null: it runs; else the sentence why not now), no is kept for good. Null: never asked.
    bool (*move_offer)(void *ctx, HcMoveOffer *o);
    const char *(*move_answer)(void *ctx, bool yes);
    void *ctx;
};
void hc_wiz_env(const HcWizEnv *e);

// T299 P1: the occasions (tour.h TO_*), and HCW_PICK: F8 > Setup's pick list (D8: the whole run, then one row per tour).
#define HCW_PICK 0
void hc_wiz_open(int occasion);            // reads the occasion's flow (P1: the file whose `occasion` holds it, else the built-in one), page 1; its state is allocated here
void hc_wiz_open_tour(const char *name);   // P12: one tour by itself; it ends at its last step and writes nothing but what its do steps did (S27)
bool hc_wiz_open_move(void);               // T358 D19: the question by itself (the medium came after the update flow, or at a later start); false: nothing to ask now
bool hc_wiz_asks_move(void);               // the flow that is open holds the question
void hc_wiz_close(void);                   // ... and freed here
bool hc_wiz_is_open(void);
uint32_t hc_wiz_rev(void);                 // moves with every change of what the page shows
// T299 P7: a key in a coach step. `wact`: what the key does on every wizard page (HCA_WIZ_NEXT, HCA_WIZ_BACK, HCA_BACK, else HCA_NONE); `vact`: the intent it takes in
// the view's context. Returns tour.h TC_*: TC_PASS / TC_WAIT the screen's core hands vact to the view and then calls hc_wiz_coach_ran; the others are done here.
bool hc_wiz_coach(void);                   // a coach step (mark, do) is up: the view under it is live
int hc_wiz_coach_key(int wact, int vact);
void hc_wiz_coach_ran(int vact, bool done);    // done: the intent ran and was not refused (S18)
void hc_wiz_relayout(void);                // the canvas was laid out again or the view built again: the mark is resolved again (S12)
void hc_wiz_key(int act);                  // HCA_WIZ_NEXT (RETURN: what the selected choice says, then the next page), HCA_WIZ_BACK (LEFT), HCA_BACK (ESC ends), the cursor and page intents

#define HC_WIZ_ROWS 12                     // the most a page shows (720p: 11 under a text of two lines); each is 8 LVGL objects of the panel
enum { HCW_PIC_NONE = 0, HCW_PIC_OK, HCW_PIC_BAD, HCW_PIC_UNKNOWN };
struct HcWizRow {
    char a[72];                            // the row's text
    char b[72];                            // its second column ("" none)
    char cnt[6];                           // the ROM step: the missing count in the pictogram
    uint8_t pic;                           // HCW_PIC_*
    uint8_t tone;                          // HcTone of `a`
    uint8_t tone_b;                        // HcTone of `b` (HCT_NONE: muted)
    bool sel;                              // the cursor is on it
};
struct HcWizView {
    char title[80];                        // "Setup 2/6 - System Mode"
    const char *text;                      // the step's lines ('\n' between them)
    int nrows;                             // rows filled (at most the `rows` asked for)
    HcWizRow row[HC_WIZ_ROWS];
    int first, total;                      // the list's window: its first row, the rows the list has
    bool counted;                          // the list shows its position when it is longer than the page (the ROM step): the screen keeps room for it beside the text
    char pos[24];                          // "1-11 of 17" when the list is longer than the page ("" otherwise)
    bool cursor;                           // the page has a cursor (ROMs, the choices of the picture and the folder step)
    char foot1[CM_MISS + 16];              // the ROM step: what the selected core misses (within foot_chars); the folder step: that every core has its folders
    uint8_t foot1_tone;
    char foot2[CM_PATH + 16];              // the ROM step: its roms/ folder
    char note[160];                        // this page's own: why the built-in flow runs, a scan stopped with ESC (what a step did is on the last page)
    uint8_t note_tone;
    char keys[200];                        // the legend of the page
    // T299 P6: a coach step (mark, do): no backdrop, the live view, a mark and a small panel
    bool coach;
    char anchor[64];                       // the element to mark, $core expanded ("" none: a centred panel); the screen resolves it
    char tpos[12];                         // the position inside the tour ("2/7"; "" in a tour of the whole run, which counts as one step, and outside a tour)
    bool hint;                             // a key that does nothing was pressed: the panel's foot says which key works (S16)
    char hint_text[96];
    bool pick;                             // D8: F8 > Setup's pick list (rows: the whole run, then one per tour)
};
// What the page shows now; `rows`: the list rows the panel holds (the window follows the cursor); `foot_chars`: about how many characters the two lines of
// foot1 hold (0: no limit) - what is listed there is cut to it with "and N more" or "(+N more names)", so the screen's clip at two lines cuts nothing named;
// the folder step's row of the cores without folders (directly above its choices) takes half of it.
void hc_wiz_view(HcWizView *v, int rows, int foot_chars);

#endif
