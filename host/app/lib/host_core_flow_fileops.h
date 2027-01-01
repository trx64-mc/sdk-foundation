// The File Browser's file operations as the core runs them (T139 D1/D2, T192.2 P2, T192 D23): delete, copy and move with their checks, the target-folder pick, the
// question "replace the file that is there?", and the add / recheck of a boot menu entry. The rules are fileops.cc's; this file holds the state of the pick and the decisions,
// and says what happened as a note (text + tone) through the environment. The screen keeps the browser's rows, the mode of the browser and the arm of the destructive
// keys (T192 D21: the service owns the question). No LVGL, no FreeRTOS, no key wait of its own.
#ifndef HOST_HOSTCORE_FLOW_FILEOPS_H
#define HOST_HOSTCORE_FLOW_FILEOPS_H

#include <stdint.h>
#include "fonames.h"
#include "host_core_flow.h"
#include "fileops.h"
#include "cor.h"
#include "cfw.h"
#include "coremaint.h"
#include "txp.h"

// The screen's side of the file operations. Every function gets `ctx`; the notes go through base->note (tone = HcTone).
struct HcFoEnv {
    const HcFlowEnv *base;
    uint8_t *buf;                                                        // the block buffer of copy and move
    uint32_t buf_size;
    bool (*scope_begin)(void *ctx, const char *kind, const char *title, bool cancelable);   // the flow the service tells (returns whether this call opened it)
    void (*scope_end)(void *ctx, bool own);
    void (*progress)(void *ctx, int pct, const char *label, const char *text);   // text null: the line is not due; else the note line to draw at once
    void (*busy)(void *ctx, const char *text);                           // a note, drawn now, before a long check
    void (*pick_end)(void *ctx);                                         // the browser comes back from the target pick
    void (*mark)(void *ctx, int entry);                                  // the menu entry is read again
    void (*after_add)(void *ctx, int added, const char *path);           // an entry was added (HcResult of the add): the screen follows it
    void (*reload)(void *ctx);                                           // the browser reads its folder again
    void (*ask)(void *ctx, const char *text);                            // the question for the service (RETURN yes, ESC no); null text: gone
    void *ctx;
    void (*batch_end)(void *ctx, const char *from, const FoNames *left);  // T393 D2: a list of marks is done: what was left out of the folder `from` stays marked (null: nobody marks)
};

// One row of the browser as the checks need it: valid is false at the media level or outside the list.
struct HcFoRow {
    bool valid;
    const char *dir;                 // the folder the browser shows
    const char *name;
    bool is_dir;
    bool cut;                        // T393: `name` is cut (HostDirEntry::cut): nothing is done with it
};

// ---- the target pick (copy / move) ----
bool hc_fo_pick_start(const HcFoEnv &e, bool move, bool at_media, const char *sel_path, const char *bpath, int bsel, const FoNames *marks = 0);   // false: refused, the note says why
bool hc_fo_copy_to(const HcFoEnv &e, bool move, const char *src, const char *dir);      // files.copy and files.move at the board: RETURN on the folder the browser shows; true: run hc_fo_job
const char *hc_fo_pick_src(void);                                                       // the file the pick is for (of a list: the first)
const FoNames *hc_fo_pick_marks(void);                                                  // T393 D3: the marks the pick took along; 0: it is for the row under the cursor
void hc_fo_register_next(const char *path);                                             // the next hc_fo_job registers this .txp (menu.add from outside)
void hc_fo_pick_roms_start(const char *bpath, int bsel);                             // T373: the browser picks the folder of the ROM import
bool hc_fo_pick_roms(void);
void hc_fo_pick_mc_start(const char *bpath, int bsel);                               // T358 D9 (#423): the browser picks the folder MultiCore moves to
bool hc_fo_pick_mc(void);
bool hc_fo_pick_move(void);                                                         // the pick copies or moves
const char *hc_fo_pick_back(void);                                                  // the folder the browser comes back to
int hc_fo_pick_bsel(void);                                                          // ... and the row
bool hc_fo_replace_is_reg(void);                                                    // T271: ... and it is the registering of a .txp
bool hc_fo_replace_pending(void);                                                   // the question "replace?" waits
void hc_fo_replace_drop(void);                                                      // the question is answered or gone
void hc_fo_replace_run(const HcFoEnv &e);                                           // the answer is yes

// ---- T324 D16: app.add, an application file into the apps folder of the MultiCore folder ----
// What an application is, whether it may be added and what is said at the end is hostapps.cc's, which sets hc_app_add.
struct HcAppPlan {
    char dir[FO_PATH_MAX];                    // "<MultiCore folder>/cores/apps"
    char as[128];                             // the name of the copy: the file of the same application there, else "<name>.u2a"
    char name[16];
    uint32_t ver, old_ver;                    // old_ver: of the file that is replaced
};
struct HcAppAdd {
    bool (*plan)(const char *path, HcAppPlan *plan, char *why, int n);            // false: refused, why says it in one sentence; nothing is written
    void (*done)(const HcAppPlan &plan, const char *dst, char *note, int n);      // the copy is there: the folders are read again, note is the closing sentence
    int (*kind)(const char *path);                                                // the header's U2A3_KIND_*, -1: no application file
};
extern const HcAppAdd *hc_app_add;
void hc_fo_app_next(const char *path);                                             // the next hc_fo_job adds this application file
// ---- copy and move with their paths, as a job (T389) ----
// Checks and plans; null: hc_fo_job runs it (it asks when the target is there), else why not, and *gone: something named is not there.
const char *hc_fo_paths(bool move, const char *from, const char *to, char *why, int n, bool *gone);
class HcJob;
HcJob *hc_fo_job(const HcFoEnv &e);

// ---- register a .txp (T271) ----
void hc_fo_register_txp(const HcFoEnv &e, const char *path);                        // P on a .txp: checks it, copies it to /SD/patches, says which cores offer it

// ---- delete (T393: a folder with everything in it, and a list of marks) ----
bool hc_fo_delete_folder(const HcFoRow &row, const char *path);                            // a folder that holds something: it is deleted by the job
// The list looked at: 0 and the question (`again`: the board's "DEL again ..."), or 2 and `*warn`.
int hc_fo_delete_list(const char *dir, const FoNames &names, bool again, char *ask, int cap, const char **warn);
void hc_fo_delete_next(const char *dir, const FoNames &names, bool marked);                // the next hc_fo_job deletes them
// 0: go on (`path` is the row's); 1: nothing to do, the key says nothing; 2: refused, `*warn` is the note. look false: the folder's tree is not looked at (the caller does it itself).
int hc_fo_delete_check(const HcFoRow &row, char *path, int cap, const char **warn, bool look = true);
void hc_fo_delete_arm_text(const HcFoRow &row, const char *path, char *out, int cap);     // what the first DEL says
bool hc_fo_delete_run(const HcFoEnv &e, const HcFoRow &row, const char *path);            // the second DEL

// ---- add and recheck an entry of the boot menu ----
void hc_fo_refuse(cor_result_t r, const CorInfo &ci, char *out, int cap, int *tone);
void hc_fo_refuse_full(cfw_result_t r, char *out, int cap, int *tone);
// T360: the SHA-256 of a large core runs part by part; this is called per chunk (the page's job and the board's screen go on in it). Null: none (F3's own add).
void hc_fo_set_verify_progress(void (*cb)(uint32_t done, uint32_t total, void *ctx), void *ctx);
bool hc_fo_add_full(const HcFoEnv &e, const char *path, const char *name, uint32_t size, const char *old_name = nullptr);   // old_name: T254 D7
void hc_fo_browse_add(const HcFoEnv &e, const char *path, bool full, cfw_result_t bcw_res, const CfwInfo &bcw, cor_result_t bci_res, const CorInfo &bci);
void hc_fo_recheck(const HcFoEnv &e, int sel);                                      // R in the menu: the entry again, in full

// ---- Cores and ROMs: delete what belongs to no core (T148) ----
void hc_fo_cores_delete(const HcFlowEnv &e, const CmReport &rep, CmDelete *out, char *msg, int cap, int *tone);

#endif
