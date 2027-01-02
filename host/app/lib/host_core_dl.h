// T328 D14-D22, T239.4.2 (UI-2): F5 Download and the registry rows of F8 tab 4 Registries as the core runs them. The registry client is reached through
// regaccess.h only (reg_open / reg_close, the public methods of regclient.h; T239.4.2 D9). The page is data (HcDlView), drawn by the screen; a download is
// synchronous and reports its bytes through HcDlEnv (the screen paints the bar and reads <-). D10: the read of the indexes runs on a task the screen starts
// (HcDlEnv::spawn) behind the kept list; the screen's loop calls hc_dl_poll, <- sets the read's cancel. No LVGL, no FreeRTOS, no key wait of its own.
#ifndef HOST_HOSTCORE_DL_H
#define HOST_HOSTCORE_DL_H

#include <stdint.h>

// The screen's side.
struct HcDlEnv {
    void (*paint)(void *ctx);                                    // draws the view that is up now and runs the LVGL handler (a long action shows where it is)
    bool (*abort_key)(void *ctx);                                // <- (ESC) or RUN/STOP is pressed: the download that runs stops (the cursor key LEFT does not)
    void (*update)(void *ctx, const char *txu_path);             // the host update (T239.4.2 S24): the checked .txu goes to the existing update flow with its confirmation
    int (*media)(void *ctx, char out[][12], int max);            // the media a core can be installed on ("SD", "Usb0"; never Flash), for the home question (S16)
    uint32_t (*now)(void *ctx);
    bool (*spawn)(void *ctx, void (*fn)(void *), void *arg);    // D10: fn(arg) on a task of its own (false: none could be had; the read then runs on this one)
    void (*when)(void *ctx, uint32_t utc, char *out, int n);    // D10: the wall-clock second as the screen shows a time ("2026/12/18 14:05")
    void (*menu_changed)(void *ctx);                             // an install, update or remove may have written boot.cfg: the boot menu reads its entries again
    void *ctx;
    // #499: a host update is about to start and the flash is locked: the screen has put its question up (true), nothing is downloaded. Null: never locked (a bench)
    bool (*locked)(void *ctx);
};
void hc_dl_init(const HcDlEnv *e);

// ---- F5 Download --------------------------------------------------------------------------------------------------------------------------------
enum { HDL_CLOSED = 0, HDL_LOADING, HDL_NOCLIENT, HDL_GATE, HDL_NOINDEX, HDL_LIST };   // not opened, reading, no client (reg_open said why), the four checks, no source answered, the list
enum { HDQ_NONE = 0, HDQ_REMOVE, HDQ_ALL, HDQ_HOME, HDQ_PREVIOUS };                       // the question that is up
#define HC_DL_ROWS 16                                                       // the rows a window holds at most

struct HcDlRow {
    char name[66], ver[24], reg[48], mark[12];
    uint8_t mark_tone;                                                      // HcTone
    bool host;                                                              // the host update (T328 D18): the first row, set apart
};
struct HcDlView {
    int state;                                                              // HDL_*
    char sub[128];                                                          // the line under the title
    int n, first, rows, sel;                                                // the list, its window
    HcDlRow row[HC_DL_ROWS];
    char pos[24];                                                           // "1-9 of 25", empty while the list fits
    char empty[128];                                                        // the line of an empty list
    // T328 D20: the box of the four checks
    char gate_lab[4][24], gate_val[4][64];
    uint8_t gate_tone[4];
    char why[160];                                                          // what is missing and what to do (the gate), or why there is no client / no list
    // T328 D22: the bar of the download that runs; T239.4.2 D10: the same box, in the middle, for the read of the indexes, with the step it is at
    bool busy;
    // T356 D1: a bar only while bytes of a file are counted (pbar); the read of the registries and every wait for a connection show text only: pbytes and ppct are empty then
    bool pbar;
    // T407 E8: files of cores are read behind the list: core prog_k of prog_n (0: no bar)
    int prog_k, prog_n;
    char ptitle[96], pwhat[96], pbytes[64], pstep[80], ppct[8];
    int pval, prange;
    // the info area under the list (T328 D6's rule on F5): the selected row's help, and the question or the last note in its place
    char help[200];
    char note[200];
    uint8_t note_tone;                                                      // HcTone
    int foot;                                                               // HcFoot, -1: none (the registries are being read)
};
void hc_dl_geometry(int rows);                                              // the rows the screen's window holds
void hc_dl_enter(void);                                                     // F5 opens: reg_open, the kept list (D10), and the read behind it at the first F5 of a start
bool hc_dl_link(void);                                                      // T347 D9, when no key is near: one slice of the comparison of a core that came by ZIP, package or FTP with the registry's entry; true: a row changed (the page is drawn again)
void hc_dl_resume(void);                                                    // #499: the question before a host update was answered yes ("once"): the update goes on
bool hc_dl_poll(void);                                                      // D10, each pass of the screen's loop: true when the page is to be drawn again
void hc_dl_leave(void);                                                     // F5 is left: the question ends, reg_close
void hc_dl_view(HcDlView *v);
const char *hc_dl_foot(const HcDlView *v);                               // the key bar of the view: v->foot, with "+/- page" when the list is longer than its window
int hc_dl_ctx(void);                                                        // HCX_DOWNLOAD, or the question's / the gate's / the bar's context
void hc_dl_key(int act);                                                    // an intent of those contexts
#ifdef HOSTUI_RENDER_TEST
struct RcWatch;
void hc_dl_test_overlay(HcDlView *v, const RcWatch &w, bool busy, uint32_t done, uint32_t total);    // the bench: the overlay at a state of the watch (T356 S4)
#endif
int hc_dl_state(void);
bool hc_dl_busy(void);                                                      // a download runs (nothing else starts)
bool hc_dl_reading(void);                                                   // D10: the indexes are being read (on their task)

// T389: the install of a row by its id (the list `cores`): 0 it began (a host update that is locked asks first), 1 no such row, 2 not now or not at all (msg says why)
int hc_dl_act_now(const char *id, int what);                               // cores.install (1) and cores.download (2) at the board: 0 done, 1 no such row, 2 not (the note says why, or a question is up)
void hc_dl_update_all_now(void);                                           // cores.update_all at the board
void hc_dl_read_now(void);                                                 // cores.read at the board: R, and RETURN on the box of the checks
int hc_dl_install_start(const char *id, char *msg, int n);
bool hc_dl_op_row(const char *id, char *msg, int n, int *code);            // the row by its id, the cursor on it; false: code 1 no such row, 2 not now
int hc_dl_download_start(const char *id, char *msg, int n);                // D: as hc_dl_install_start
int hc_dl_update_all_start(char *msg, int n);                              // U after its question
int hc_dl_updates(char *msg, int n);                                       // how many updates U would install; -1: the list is not there, msg says why
bool hc_dl_removable(const char *id, char *name, int nn, char *msg, int n, int *code);     // DEL is offered on this row
bool hc_dl_remove_run(const char *id, char *msg, int n);                   // DEL after its question
void hc_dl_before_text(char *out, int n);                                  // T412: " and its version before (1.0.0)" of the selected row, "" when it has none
bool hc_dl_previous_ask(const char *id, char *ask, int an, char *msg, int n, int *code);   // T412 D3: B on this row: its question; false: not possible (msg, code as hc_dl_removable)
bool hc_dl_previous_run(const char *id, char *msg, int n);                 // B after its question
bool hc_dl_read_start(char *msg, int n);                                   // R: the read runs behind the list, state "reading"
class HcJob;
struct HcFlowEnv;
HcJob *hc_dl_install_job(const HcFlowEnv &env);                             // HUF_INSTALL
const char *hc_dl_note(int *tone);                                          // how the last action ended
bool hc_dl_asks(char *text, int n, int *nmedia);   // the board's F5 has a question up; nmedia > 0: which medium, by hc_dl_medium
const char *hc_dl_medium(int i);
void hc_dl_medium_pick(const char *name);                                   // ... the answer (RETURN takes it)

// ---- F8 tab 4 Registries: the sources (T328 D14, D16, D19; T239.4.2 D1, S21) ----------------------------------------------------------------------
#define HC_REG_SRC_MAX 8
bool hc_reg_read(void);                                                     // reads the sources once and says nothing on the screen; false: hc_reg_why()
void hc_reg_refresh(void);                                                  // the tab opens: the list of sources is read once (reg_open, copied, reg_close)
int hc_reg_count(void);                                                     // sources (0: the client could not be had; hc_reg_why says why)
const char *hc_reg_name(int i);                                             // "trx64-mc/registry"
const char *hc_reg_url(int i);
bool hc_reg_official(int i);                                                // the first: the default, not removable
bool hc_reg_read_ok(int i);                                                 // T360 D13: the source's index was read at the last load of the client (the tab's copy)
const char *hc_reg_read_why(int i);                                         // when not: what the client said ("" = nothing read yet)
const char *hc_reg_why(void);
bool hc_reg_remove_ask(int i, char *q, int qn);                             // DEL: the question (false: the official one, nothing to ask; q is the note)
bool hc_reg_remove(int i, char *note, int n);                               // RETURN on that question: removed (note says so) or not
bool hc_reg_add(const char *typed, char *note, int n);                      // the typed URL (T239.4.2 D1): added, or note says why not
bool hc_reg_show_test(void);                                                // "Show test entries" (T239.4.2 D6, S30): host.cfg [Registry]
bool hc_reg_show_test_toggle(char *note, int n);

// ---- T360: the page's F5 (the same client and rows as above, on the UI task, whatever the board shows; the caller does not use it while the board is on F5) -----------------
bool hc_dl_web_open(void);                               // the kept list (the client is loaded when needed); never a read of the registries: that is F5's, on the board and in the page
void hc_dl_web_close(void);                              // lets the client go (a read that runs is stopped, the client goes when it has ended)
bool hc_dl_web_open_now(void);
int hc_dl_web_more(char *out, int cap);                  // what the list cores says beside its rows: state, the read's step, the gate, the sources; -1 when it does not fit
bool hc_dl_web_put(int i, char *out, int cap, int *p);   // one row of it; false: no room
const char *hc_dl_web_state(int *rows, const char **why);   // "list", "reading", "noindex", "gate", "noclient", "closed"; the rows there are now
bool hc_dl_web_select(const char *rid);                  // T360 D13: the board's own cursor of F5 goes to the row; false: not in the list now, or the board is in a question or a download
int hc_dl_web_live(char *out, int cap);                  // what the board's F5 shows now: its row, its question, its note and its bar (JSON object; -1 when it does not fit)

#endif
