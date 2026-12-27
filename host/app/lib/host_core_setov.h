// The settings overlay of a core, opened from the page (T360 D13, D): the state, its keys and its rows (host_core_setov.cc); the loader is host_core_webcfg.cc, the screen's drawing hostui.cc,
// the page's drawing host_core_model.cc overlay(). One state, two displays.
#ifndef HOST_HOSTCORE_SETOV_H
#define HOST_HOSTCORE_SETOV_H

#include <stdint.h>
#include "descrec.h"

#define HC_SETOV_ROWS 8                                  // rows of the window, the board's config overlay's rows
enum { HC_SETROW_HEAD = 0, HC_SETROW_SAVED, HC_SETROW_DEFAULT, HC_SETROW_LOCKED };
struct HcSetRow {
    char name[64];
    char value[104];
    uint8_t act;                                         // 0 nothing, 1 LEFT/RIGHT step a choice, 2 RETURN edits a text
    uint8_t kind;                                        // HC_SETROW_*: a group heading, a value the file holds, the record's default, a value that cannot be changed
};
struct HcSetView {
    char title[100];
    char sub[96];
    char msg[200];
    char legend[120];
    int tone;                                            // HcTone of msg
    int n, sel, first, total;                            // rows of the window, the cursor's place in it, the window's first item, all items (headings included)
    HcSetRow row[HC_SETOV_ROWS];
};
enum { HC_SETOV_NO = 0, HC_SETOV_TAKEN, HC_SETOV_CLOSED, HC_SETOV_TEXT };   // hc_setov_key: not open / the key was the overlay's / it closed / RETURN on a text: open the text entry

// Writes one value into the core's file (0 done, else the status with the sentence in why).
typedef int (*HcSetWrite)(const char *cor, int entry, const char *key, const char *value, const char *config, const char **why);
// Opens the overlay on a record and the file's text (may be null: nothing saved yet). Takes over `rec` and `d` (freed when it closes; also when it does not open). `ro`: the whole list is read only
// for that reason ("" or null: not).
bool hc_setov_start(uint8_t *rec, DescRecord *d, const char *text, int len, const char *ro, const char *cor_path, const char *title, int entry, const char *config, HcSetWrite wr, const char **why);
void hc_setov_close();
bool hc_setov_is_open();
uint32_t hc_setov_rev();                                 // moves with every change of what it shows
int hc_setov_key(int k);
const char *hc_setov_text(int *max);                     // the text of the row under the cursor and the most it takes
int hc_setov_text_commit(const char *text, const char **why);   // the board's text entry ended with `text`: 0 or the status, the sentence in why
void hc_setov_view(HcSetView *v);

#endif
