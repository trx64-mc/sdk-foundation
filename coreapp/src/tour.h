// T299: the player's pure parts, shared by the host and the core application (P3, P4, P11): the reader of a flow or tour file, the one set of step types, the
// occasions a flow is for, the anchor grammar, what a key does in a coach step and where the coach panel goes. No LVGL, no FreeRTOS, no app names: each app
// passes what it knows (TourApp) and resolves the anchors on its own screen. The host plays it in host/app/lib/host_core_wiz.cc, the core app in menuctl.cc.
// Not named "wizard": the core app has a MenuWizard of its own (menuflows.h, the pad-mapping wizard).
#ifndef COREAPP_TOUR_H
#define COREAPP_TOUR_H

#include <stdint.h>

#define TOUR_STEPS 12                               // D13: a file holds at most 12 steps
#define TOUR_FILE_MAX 8192                          // ... and at most 8192 bytes; a longer one does not parse
#define TOUR_LINES 12                               // the text lines of one page
#define TOUR_LINE 120                               // the characters of one line
#define TOUR_POOL 8192                              // the strings of one file
#define TOUR_NAMES 6                                // wait / allow names of one step
#define TOUR_WARNS 6                                // the degraded keys of one file the console names (S13)
#define TOUR_NAME_MAX 24                            // a tour's name ("menu": /Flash/trx/tours/menu.toml)

// ---- P4: the step types, defined once ----------------------------------------------------------------------------------------------------------------------
enum TourType { TT_INFO = 0, TT_PICTURE, TT_FOLDERS, TT_ROMS, TT_TOUR, TT_MARK, TT_DO, TT_N };
#define TT_BIT(t) (1u << (t))
#define TOUR_TYPES_HOST (TT_BIT(TT_INFO) | TT_BIT(TT_PICTURE) | TT_BIT(TT_FOLDERS) | TT_BIT(TT_ROMS) | TT_BIT(TT_TOUR) | TT_BIT(TT_MARK) | TT_BIT(TT_DO))
#define TOUR_TYPES_CORE (TT_BIT(TT_INFO) | TT_BIT(TT_MARK) | TT_BIT(TT_DO))
const char *tour_type_name(int t);                  // "info" .. "do"
bool tour_is_coach(int t);                          // mark, do: a coach page over the live view

// ---- P1: the occasions a flow is for -----------------------------------------------------------------------------------------------------------------------
enum { TO_NEW = 1, TO_UPDATE = 2, TO_HAND = 4 };
#define TO_DEFAULT (TO_NEW | TO_HAND)               // a flow without `occasion` (T294's files)

struct TourStep {
    uint8_t type;                                   // TourType
    uint8_t nwait, nallow;
    uint16_t line;                                  // the line of its [[step]]
    const char *title;                              // the page title after "Setup n/N - " ("" in a tour file: the tour's title)
    const char *text;                               // the lines, joined by '\n' ("" none)
    const char *rows;                               // an info step: its rows, joined by '\n', each "left | right"
    const char *setting, *value;                    // the picture step: the core setting it offers and the value it writes
    const char *yes, *no;                           // the picture and the folder step: their two choices
    const char *tour;                               // a tour step: the tour's name
    const char *anchor;                             // mark, do: the element it marks ("" none: a centred panel)
    const char *go;                                 // mark, do: the view the step brings up ("" the one that is up)
    const char *hint;                               // do: the line when another key is pressed ("" the player's)
    const char *about;                              // a step with a tour: what the tour shows, the row's words in F8 > Setup ("" none)
    const char *wait[TOUR_NAMES];                   // do: the intents that end the step when they ran
    const char *allow[TOUR_NAMES];                  // mark, do: the intents that pass through to the view
};

struct TourWarn {
    uint16_t line;
    char why[80];
};

struct TourFlow {
    int n;
    uint8_t occ;                                    // TO_* bits
    const char *title;                              // a tour file's name for F8 > Setup ("" none)
    TourStep step[TOUR_STEPS];
    int nwarn;                                      // S13: keys the app does not know; the steps run without them
    TourWarn warn[TOUR_WARNS];
    char pool[TOUR_POOL];
    int used;
};

// What the app knows (P11: the names are the app's, the grammar is this module's). Each answers whether a name may be used; false and why (a short phrase).
struct TourApp {
    uint32_t types;                                 // TT_BIT of the types it plays
    const char *types_text;                         // "info, mark, do": the message of a type it does not play
    bool (*intent)(const char *name, char *why, int whylen);                    // a `wait` / `allow` name (S17: never one that costs data or starts a machine)
    bool (*go)(const char *name, char *why, int whylen);                        // a `goto`
    bool (*anchor)(const char *kind, const char *name, char *why, int whylen);   // an anchor of a known kind
};

// Reads a flow or a tour: top-level `occasion` (a string or an array: new, update, hand) and `title`; [[step]] tables with type, title, text (an array of
// strings, a line each), rows, setting, value, yes, no, tour, anchor, goto, wait, allow, hint. Keys it does not know are skipped; a UTF-8 byte order mark too.
// text and rows hold at most TOUR_LINES lines of TOUR_LINE characters ("\n" starts a line too); every other key one string of one line. False and why
// ("line 7: type \"x\" is not a step here (info, mark, do)") when the file does not parse or a step is incomplete; *out is then empty. An anchor, a goto or a
// wait/allow name the app refuses is not an error (S13): it is dropped, out->warn names it, and a `do` step left without a wait runs as a `mark` step.
bool tour_parse(const char *text, int len, const TourApp &app, TourFlow *out, char *why, int whylen);

// A file through `load` (its length, -1 when there is none, -2 when it is there but cannot be read; at most cap bytes): TFR_FILE its steps are in *out;
// TFR_NONE no file; TFR_BROKEN it cannot be read, does not parse or is longer than TOUR_FILE_MAX (why says so); TFR_NOMEM no buffer. The buffer exists only for
// the call.
enum { TFR_NONE = 0, TFR_FILE, TFR_BROKEN, TFR_NOMEM };
int tour_read(int (*load)(void *ctx, const char *name, char *buf, int cap), void *ctx, const char *name, const TourApp &app, TourFlow *out, char *why, int whylen);

// ---- P11: the anchors --------------------------------------------------------------------------------------------------------------------------------------
// "kind" or "kind:name". The kinds: nav, key, row, part, item, status, title, tab. False when the string has no known kind.
bool tour_anchor_split(const char *anchor, char *kind, int kcap, const char **name);
bool tour_anchor_kind(const char *kind);

// ---- P6, P7: a key in a coach step -------------------------------------------------------------------------------------------------------------------------
enum { TC_NONE = 0, TC_NEXT, TC_BACK, TC_END, TC_PASS, TC_WAIT, TC_HINT };
// What a key does: `wiz` is what the key does on every wizard page (TC_NEXT for RETURN, TC_BACK for LEFT, TC_END for ESC, else TC_NONE: D6, they win),
// `view` the name of the intent the key takes in the view's context ("" none). TC_WAIT: hand it to the view; the step goes on when it ran (tour_waited).
// TC_PASS: hand it to the view, the step stays. TC_HINT: nothing happens; the panel says which key to press.
int tour_coach_key(const TourStep &s, int wiz, const char *view);
bool tour_waits_for(const TourStep &s, const char *intent);
// Did the intent end the step: it is waited for and it was not refused (S18).
bool tour_waited(const TourStep &s, const char *intent, bool done);

// ---- P6: where the mark and the panel go (rules 1-5 of §3, T299) --------------------------------------------------------------------------------------------
struct TRect {
    int x, y, w, h;
};
bool trect_meets(const TRect &a, const TRect &b);
struct TourPlace {
    TRect mark;                                     // the element grown by 3 px, cut to the mark area (w 0: no mark)
    TRect panel;
    TRect conn;                                     // the connector, 2 px (w 0: none)
    int side;                                       // 0 below, 1 right, 2 above, 3 left (beside the mark), TOUR_SIDE_FREE (free space, no connector), -1 centred
    int cover;                                      // the row text it covers, in px (labels grown by TOUR_LABEL_PAD); -1: not weighed (no memory for the labels)
    int cover_page;                                 // the page lines it covers (title, subtitle, hint, info), in px
    int size;                                       // the index of the size it took (sizes[size]: its width and height)
};
struct TourSize {
    int w, h;                                       // a panel size: the text laid out at w - 24 px
};
#define TOUR_SIZES 4                                // the sizes a caller offers at most (the first is the natural one)
#define TOUR_MARK_GROW 3
#define TOUR_GAP 10
#define TOUR_INSET 12                               // the panel keeps this far inside the content area: never flush on the rail, the strip or the key bar
#define TOUR_LABEL_PAD 4                            // a label counts this much larger: a panel that touches text covers it
#define TOUR_SIDE_FREE 4
// `found`: the anchor is on the screen (elem is its rectangle). `markarea`: where a mark may be (the screen under the header: a rail item and a key of the key
// bar are marked where they are). `content`: right of the rail, between the header (or the strip) and the key bar: the panel stays in it, TOUR_INSET inside.
// `avoid`: what the panel never meets besides the mark: the status line, the key bar, the header chips, the selected row, the anchor's row. `labels`: every
// visible label of the page, a row's value and badges included; `page_line[i]` non-zero marks a page line (title, subtitle, hint, info: covered before any
// row text), null: none. `sizes`: the panel sizes to try (1 to TOUR_SIZES; the first is the natural one, a wider one has fewer lines, a narrower one fits a gap).
// 1. A side beside the mark (below, right, above, left, in this order; the sizes in order) wins only when it covers no label. 2. Else the least cost over the
// content: positions at the label lines' edges, a 16 px grid across, the column gap, the corners; the least row text wins, then the least page lines, then the
// earlier size, then the spot nearest the mark; no connector. Not found: centred when that covers no row text, else the least cost (nearest the middle).
// 3. Nothing valid: centred, no connector. The connector (side 0-3 only) is a straight bar across the gap where mark and panel face each other; none when they
// touch or the bar would cross a line or a column of text.
void tour_place(const TRect &elem, bool found, const TRect &markarea, const TRect &content, const TRect *avoid, int navoid, const TRect *labels,
                const unsigned char *page_line, int nlabels, const TourSize *sizes, int nsizes, TourPlace *out);

#endif
