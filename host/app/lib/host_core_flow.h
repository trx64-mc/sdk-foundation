// The host application's flows as the core runs them (T192.2 P2, T192 D23): a flow is a sequence of pages (data) with questions, progress and a result, run by the core
// against an environment (HcFlowEnv) that draws a page, reads a key and reaches the board. The pages are data (HcPage: the lines with tones, the hint, the bar), so
// the screen draws them and the service tells them, and a bench runs the flow with no screen at all. No LVGL, no FreeRTOS, no key wait of its own.
#ifndef HOST_HOSTCORE_FLOW_H
#define HOST_HOSTCORE_FLOW_H

#include <stdint.h>
#include "host_core.h"
#include "hostfs.h"
#include "flashfw.h"
#include "txu.h"

enum HcTone { HCT_NONE = 0, HCT_INK, HCT_MUTED, HCT_OK, HCT_WARN, HCT_BAD, HCT_HOST };      // HCT_NONE: not set (an empty line, no message)

#define HC_PAGE_LINES 8
#define HC_CHOICES 6
struct HcChoice {                    // T389 D8: an answer of a page and the key that gives it at the board
    char id[12];
    char label[24];
    int key;
};
struct HcPage {
    char title[72];
    uint8_t border;                  // HcTone
    char line[HC_PAGE_LINES][124];
    uint8_t lcol[HC_PAGE_LINES];     // HcTone
    bool input;
    char typed[52];
    char msg[124];
    uint8_t mcol;
    int bar;                         // -1 = hidden
    char hint[124];                  // the page's keys: the footer says them while the page is up
    char pct[16];                    // "37 %", right-aligned on the last line (the one progress number, beside what is being done)
    bool hint_foot;                  // the keys are in the footer only, not again at the end of the page (a page with many lines on a small screen)
    bool scroll;                     // the lines are a window of a longer list: UP / DOWN and a page key move it (the web page offers them, too)
    // T389 D8: what the page waits for. `input` with no choice: a text; `rows`: one of a list (valid while the page is drawn); choices: one of them; none of these: nothing, a page that only shows.
    uint8_t nchoice;
    HcChoice choice[HC_CHOICES];
    char ask[124];                   // the question's words where the lines change while it waits (a countdown, a scrolled list); empty: the title and the lines
    const char *const *rows;
    int nrows, sel;
};

void hp_page(HcPage *pg, int border, const char *title);                 // a page with a frame colour and a title, no bar
void hp_line(HcPage *pg, int i, int tone, const char *text);
void hp_choice(HcPage *pg, const char *id, const char *label, int key);  // one more answer
void hp_ok(HcPage *pg, const char *label = "OK");                        // the page only has to be left: one answer, `ok`
void hp_yesno(HcPage *pg, const char *yes, int yes_key, const char *no = "Cancel");

// The environment of a flow: the screen's side and the board's side. Every function gets `ctx`.
struct HcFlowEnv {
    void (*draw)(void *ctx, const HcPage &pg, bool force);               // draws the page and tells the service; force: even when it was drawn a moment ago
    int (*getch_nowait)(void *ctx);                                      // the next key, -1 none
    int (*getch)(void *ctx);                                             // one key, or -1 after the service ran once (callers loop)
    void (*idle)(void *ctx);                                             // between keys: the service runs
    void (*sleep_ms)(void *ctx, int ms);
    void (*hook)(void *ctx, int phase, uint64_t a, uint64_t b);          // the bench presses a key or takes a picture at a point of the flow (null: none)
    void (*note)(void *ctx, const char *text, int tone);                 // the line at the bottom of the screen
    void (*refused)(void *ctx, const char *first_line);                  // a refusal page was drawn (the bench reads the reason)
    void (*write_failed)(void *ctx, const char *why);                    // a write failed (the bench reads the reason)
    void (*log)(void *ctx, const char *line);                            // the console line ("[host] ...")
    uint32_t (*now)(void *ctx);
    Flash *(*flash)(void *ctx);
    uint8_t *(*bit_buf)(void *ctx);                                      // where the host bitstream waits (DDR2 on the board)
    uint8_t *(*app_buf)(void *ctx);
    CorSource *(*open)(void *ctx, const char *path);                     // null: cannot open; the caller deletes it
    int (*list)(void *ctx, const char *dir, HostDirEntry *out, int max, bool only_bundles);
    bool (*power_cycle)(void *ctx, const char **why);                    // the ESP32 control module restarts the board
    void *ctx;
    // T299 D15: a MultiCore update was written and verified: the host's next start plays the update flow once (hostsetup.h hs_wizard_mark_update). False: the mark
    // did not land (the console says so); null: nothing is marked (a bench)
    bool (*updated)(void *ctx);
    // #499: the flash is locked now (Protect Flash, held until the power is removed): a host update asks before it reads anything (null: never locked, a bench)
    bool (*flash_locked)(void *ctx);
    // #499: Protect Flash is on, the chip is open (a core started by a power cycle clears the lock) and this update was not yet allowed: the update asks first ("Deactivate once and update?"). Null: never
    bool (*flash_ask_once)(void *ctx);
};

bool hc_is_zip_name(const char *name);                    // T197: ".zip" in any case (host_core_flow_zip.cc)

// ---- the MultiCore update from a .txu (T152 D3/D5): refuse pages, the check, the questions, the write, the result ---------------------------------------------
// Returns true when something was written and verified. Every refusal is a page of its own and returns false.
bool hc_update_run(const HcFlowEnv &env, const char *path);
class HcJob;
HcJob *hc_update_job(const HcFlowEnv &env, const char *path);
HcJob *hc_unlock_job(const HcFlowEnv &env, bool once);                        // #499: only the question "the flash is protected, deactivate and reboot?" (once: "deactivate once and update?"; ok when the person said yes to that one) (the F5 host update asks before it downloads)     // the same as a job: the caller steps it (host_core_job.h) and deletes it
// T389: one call that takes seconds, after the reply of its operation: fn(arg) runs in the second step; msg is the note and how the job ended
// `look` runs before it: over 0 msg is a question, and fn runs after a yes; 0 there is nothing to do, below 0 it failed (msg says so).
HcJob *hc_call_job(const HcFlowEnv &env, const char *title, bool (*fn)(const char *arg, char *msg, int n), const char *arg, int (*look)(const char *arg, char *msg, int n) = 0);
const char *hc_call_title(const HcJob *j);
HcJob *hc_ask_job(const HcFlowEnv &env, const char *title, const char *text);    // T389: the question of an operation (RETURN yes, <- no); ok = yes
int hc_update_writes(void);                  // writes started (the bench's counter)

#endif
