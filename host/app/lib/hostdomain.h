// The host application's side of the UI service (T192.1 MVP, T192 D21): a UicDomain that walks the declaration (hostdecl.h) over the app's model
// (hostmodel.h). The snapshot, the ids, the intents and their routing come from the tables; the routes are the service's generic ones.
// Pure C++11 (uicore + the declaration): the board's pieces (FreeRTOS critical sections, the access key's file) are handed in through HostApiPlatform.
//
// Threads: ONE UI task calls everything on this page except what is marked "network side" in uic.h (the service's own functions). hostui.cc is the UI task.
#ifndef HOST_HOSTDOMAIN_H
#define HOST_HOSTDOMAIN_H

#include "hostmodel.h"
#include "uic.h"

struct HostApiPlatform {
    void (*lock)(void);
    void (*unlock)(void);
    bool (*on_ui)(void);
    void (*sleep_ms)(int ms);
    int (*entropy)(uint8_t *out, int n);
    uint32_t (*now_ms)(void);
    int (*file_load)(char *buf, int cap);           // the access key, ui.token beside the settings; -1 when there is none, UIC_FILE_BAD when it cannot be read; null (both): no key, no authentication
    bool (*file_save)(const char *buf, int n);
};

// hostapi_board.cc: FreeRTOS and the key's file; call from the UI task.
const HostApiPlatform *hostapi_board_platform();

// Registers the domain over `model` and starts the service. The snapshot buffer lives inside.
void hostapi_init(HostModel *model, const HostApiPlatform *plat);
UicService *hostapi_service();                       // null before hostapi_init

// ---- the UI task -----------------------------------------------------------------------------------------------------------------------
// The main loop, once per pass. `changed`: a key was taken or the screen was redrawn. Returns true when a remote intent was applied (redraw).
bool hostapi_pass(bool changed);
// A modal wait or a long step calls this (host_getch, a progress callback): the service runs, remote keys and answers arrive. Not re-entrant.
void hostapi_pump();
// hostapi_pump after a step that changed the screen (a download's bar): the snapshot is built again, so the page shows it while the UI task is inside the job.
void hostapi_progress();
// The board's own key enters through the same dispatcher as a remote `key` (T192.1-S7); the result is in the queue below.
void hostapi_local_key(int k);
// The screen tells the service that the arm with this token ended by itself (HArmEnd in hostmodel.h): the question about it closes, once, as the screen's answer.
void hostapi_arm_end(uint32_t token, int how);
// True while the key the screen handles now came from the board, false when it came from the API's queue.
bool hostapi_watched();                  // a client of the UI service (the web page) is connected: it sees more than the rows on the screen
bool hostapi_key_local();
// The queue both paths fill and on_key / the modal waits drain. -1: none.
int hostapi_pop_key();
bool hostapi_push_key(int k);
// The Network page's REST row: what the server is doing (it listens on WEB_PORT once the network has an address) and whether there is an access key.
void hostapi_rest_text(bool net, char *out, int n);
// An intent applied on the UI task now, as the service applies one that came in over the network (the old web page's commands enter here, hostui.cc's web_pump).
void hostapi_apply(const UicIntent &in, UicReply *r);
void hostapi_bind_model(HostModel *model);          // the model the dispatcher acts on, when the service is not started (a bench); hostapi_init sets it itself
// The v2 snapshot as the UI task renders it now (a bench).
int hostapi_render(char *out, int cap);

// ---- the app tells the service what it is doing --------------------------------------------------------------------------------------
// A page of a flow (hostui.cc's FmPage): the lines, the typed text, the bar. A page with a bar is progress; one that waits for a key is a question.
struct HostChoice {              // T389 D8: an answer and the key that gives it at the board
    char id[12];
    char label[24];
    int key;
};
struct HostPageInfo {
    char title[72];
    char line[8][124];
    int nlines;
    char hint[124];
    char msg[124];
    char typed[48];
    bool input;                // a text field: the typed name is part of the page
    int bar;                   // -1: none, else 0..100
    char pct[16];
    bool scroll;               // the lines are a window of a longer list: the page's keys move it
    char yes[24];              // what the yes key does ("Copy", "Close"); empty: Yes
    bool late;                 // the flow has begun to write or erase: its question waits for an answer for ever
    char ask[124];             // the question's words when the lines change while it waits; empty: title and lines
    int nchoice;               // the answers; none: yes_key and no_key are yes and no
    HostChoice choice[UIC_CHOICES];
};
// yes_key / no_key: the keys the page takes as yes and no (RETURN / ESC unless it says otherwise); destructive: the question writes or erases.
void hostapi_page(const HostPageInfo &p, int yes_key, int no_key, bool destructive);
void hostapi_page_end();
// The text entry modal (a name, an address): `typed` is what the field holds now.
void hostapi_entry(const char *title, const char *sub, const char *typed, const char *hint, bool secret = false);   // secret: `typed` is stars, only their number is published ("masked")
void hostapi_entry_end();
// A pick list modal (the access points, the authentication): the rows and the cursor. Choosing a row moves the cursor there and presses RETURN.
void hostapi_pick(const char *title, const char *const *labels, int n, int sel, const char *hint);
// T360 D13: what the page also draws of a pick list that is the config overlay: a badge per row ("auto", "Patch" or the reason a patch is greyed), the message line, whether the
// overlay is armed for its second DEL. Call it after hostapi_pick; null badges: none.
void hostapi_pick_cfg(const char *const *badges, const char *msg, int tone, bool armed);   // tone: HcTone of the message line
void hostapi_pick_end();
// T360 D13: an upload that runs (hostui.cc draws its page), and the name typed at the board's text entry.
void hostapi_hold(const char *kind);                                // "upload" or null: what the board's page holds, for the snapshot
int hostapi_name_commit(int kind, const char *path, const char *name, const char **why);   // 0 rename the file at path, 1 make the folder `name` in path, 2 make the config `name` under the open overlay (path unused), 3 the text of the row the settings overlay is on; 0 done, else the status

// T324 D5: a question of an application is up (up) or gone. qkind: 0 one of the page's choices or rows (the page answers), else UQ_TEXT, UQ_FILE or UQ_FOLDER with its title;
// `answer` then takes the client's text (null: cancel).
void hostapi_app_question(bool up, int qkind, const char *title, bool (*answer)(const char *text, char *why, int n));
// The modal wait itself: host_getch calls it so the service knows the screen waits for an answer now.
void hostapi_waiting();
// The page of the settings that asks (Cores and ROMs, delete): its text and the keys, or an empty text when it does not ask.
// remote: the question was raised by a remote client (web.start); like every API question it answers no after 60 s. The board's own RETURN has no time-out.
// T360 D17: the access key of the board. hostapi_key_new makes one and ends the old one at once (the caller lets the open sockets go: webnet_drop_pages); false: it could not be stored, the old
// one stays. hostapi_key_text: the key, false when there is none. UI task. Never for a log or a report.
bool hostapi_key_new();
bool hostapi_key_text(char out[UIC_TOKEN_LEN + 1]);
bool hostapi_pin_set(const char *pin);                       // T360 D21: the PIN of the web page (uic_pin_set, uic_pin_text). UI task. Never for a log or a report
bool hostapi_pin_text(char out[UIC_PIN_LEN + 1]);
bool hostapi_key_unread();              // none in memory and the file cannot be read now (uic_key_unread)
// A file or folder changed under the board's feet (the page's upload, rename, delete, copy, move, new folder). Any task may call it; the UI task asks hostapi_fs_changed() and the board's
// file browser reloads its rows (once per change).
void hostapi_fs_touched();

// ---- T360: the page's reads and actions on the host's own models (F5, ROM needs, F8) --------------------------------------------------------------------------------
// The models live on the UI task; the app hands the service these calls (hostui.cc fills them from host_core_dl.h, host_core_web.h and the board). Null: the page's route answers 503.
struct HostWebModel {
    bool (*view_busy)(void);                                                        // the board's screen is on F5: the page does not share its list
    bool (*reg_open)(void);                                                         // the client and the kept list; never a read (hc_dl_web_open)
    void (*reg_close)(void);
    bool (*reg_is_open)(void);
    int (*reg_json)(char *out, int cap);
    int (*roms_json)(const char *cor_path, char *out, int cap, int *status);
    bool (*update_run)(const char *txu_path);                                       // the checked .txu goes to the host update's own flow (it asks at the board)
    int (*cfg_op)(int op, const char *cor_path, int entry, const char *a, const char *b, const char *c, const char **why);
    bool (*set_tab)(const char *field, int *tab);                                   // F8's tab of a settings field (the board's five tabs), false: on none
    const char *(*tab_title)(int tab);
    void (*add_progress)(void (*cb)(uint32_t done, uint32_t total, void *ctx), void *ctx);   // the hash of an added core runs in slices: the page's job and the board's screen go on between them
    bool (*reg_select)(const char *rid);                                            // T360 D13: the board's own F5 cursor goes to the row (the page's click)
    int (*reg_live)(char *out, int cap);                                            // T360 D13: what the board's F5 shows now (its row, question, note, bar) as a JSON object
    int (*set_data)(int tab, char *out, int cap);                                   // T360 D14: the data boxes of F8's tab that the board has up, as `,"data":{...}` (0: none, -1: no room)
    int (*set_order)(char *out, int cap);                                           // T360 D13: the rows of F8 per tab in the board's own order, the member "order" of the page's settings (-1: no room)
    bool (*roms_drop)(const char *drive, const char **why);                         // T373: an empty folder on the drive for the ROM files dropped on the page
    bool (*roms_run)(const char *folder);                                           // T373: the ROM files the page dropped into `folder` go to the cores (the board's import, its list and its question)
};
void hostapi_set_web_model(const HostWebModel *m);
enum { HWR_REGISTRY = 1, HWR_ROMS = 2, HWR_SETTINGS = 3, HWR_LIST = 4 };      // HWR_LIST: hostlists.h
// From a network task: the UI task makes the read (it owns the models) and the answer lands in `out` (a few seconds at most; false: the board is busy, *status 503). The UI task itself reads directly.
bool hostapi_web_read(int kind, const char *query, char *out, int cap, int *status, int *n);
bool hostapi_fs_changed();
// T360 B/2 (S3): a question the page raised shows on the screen as well: pending once (its text), open while it waits, answered from the board.
void hostapi_set_version(const char *v);                 // T360: what `hello` names as the host's version (the page shows it); set once at start
void hostapi_ask(const char *text, int yes_key, int no_key, bool remote = false);
// A flow of the app as a job (progress, cancel). begin returns false when a flow runs already (the app starts nothing second).
bool hostapi_flow_begin(const char *kind, const char *title, bool cancelable);
bool hostapi_flow_remote(bool set = false);                    // an operation started the flow; set: this one goes on with such a flow
void hostapi_flow_cancelable(bool on, const char *why);       // T389: the flow reaches or leaves a part that cannot be stopped, and why
void hostapi_flow_progress(int done, int total, const char *step);
// The board's screen between the chunks of a job the page asked for (a copy, a move, an add to the menu): the screen draws `text` as its note and returns true when it drew (it
// limits itself to a few draws a second); the service then runs once, so a cancel arrives. Null (a test): the job runs without.
void hostapi_set_job_tick(bool (*tick)(const char *text));
void hostapi_flow_end(bool ok, const char *text);
bool hostapi_flow_running();
// The line the screen flashes at the bottom (set_note): it goes out as a toast event; `bad` marks a failure (the running flow ends not ok).
void hostapi_note(const char *text, bool bad);
// A line typed and sent: kept for the history (D19d), RAM only.
void hostapi_history(const char *text);

// ---- T389: the operations of the register (hostops.cc). UI task, except hostapi_running. The int is a UicR (uic.h), `why` its words ------------------------------
int hostapi_setting_count(void);
bool hostapi_put_setting(int i, char *out, int cap, int *p);                       // one row of F8 as JSON; false: no room
int hostapi_setting_set(const char *name, const char *value, char *why, int n);
int hostapi_action(const char *name, int row, char *why, int n);                   // an action of the declaration, queued with the keys
int hostapi_add(const char *path, char *why, int n);                               // begins the job "add"; it runs after the reply
int hostapi_update_check(const char *path, char *np, int cap, const char **why);   // 0, or 400 / 403 / 404 / 423
// The gate of an operation that asks (OD_ASKS). True: the person said yes, go on. False: the question is open now, at the board and outside; the handler returns and is called again,
// with the same arguments, after the yes. (Or nobody can be asked: then no question is open and the handler's own result is the reply.)
bool hostapi_op_confirmed(const char *title, const char *text);
void hostapi_op_answered(bool yes);                                                // the screen: the page of that question is gone
void hostapi_running(char *job, int n, char *question, int qn);                    // any task

#endif
