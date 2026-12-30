// The runtime state a core application passes to its descriptor's hooks (T93 D3, D4).
#ifndef COREAPP_CTX_H
#define COREAPP_CTX_H

#include <strings.h>
#include "desc.h"
#include "settings.h"
#include "handover.h"
#include "fsif.h"
#include "board.h"

class Video;
class OpRegistry;
class Executor;
class CoreLock;
class CoreDialogs;

// What the Library shows and has marked (T104.2 UI): the menu writes it as the browser moves, the file operations (fileops.cc) read it. One writer, and the
// operations run while the menu waits for them, so there is no lock.
struct LibSel {
    char dir[200];                        // the folder the browser is on ("/" the list of media)
    char cur[FS_PATH_MAX];                    // the full path under the cursor, "" when there is none
    bool cur_dir;                         // ... and it is a folder
    // GitHub #93: the marks and the clipboard grow with the folder (heap, one row per marked name), bounded by a quarter of the free heap (ListGrow::fit).
    // What the budget leaves out is counted (`marked_cut`, `clip_cut`) and every operation says how many it did not take - never silent.
    char (*marked)[FS_NAME_MAX + 1];      // names marked in `dir` (SPACE)
    int nmarked, cap_marked, marked_cut;
    char (*clip)[FS_PATH_MAX];            // the clipboard: full paths
    int nclip, cap_clip, clip_cut;
    bool clip_move;                       // cut, not copy
    bool mark_all, mark_none;             // asked by an operation, taken by the menu
    char home[200];                       // the home folder ("" none)
    char want_dir[200];                   // an operation asks the Library to open this folder (the Home desk), taken by the menu
    char want_name[FS_NAME_MAX + 1];      // with want_dir (T262 D4): the entry the cursor stands on after the folder is read ("" none: the top)
    bool want_sheet;                      // with want_name: the action sheet of that entry opens, as RETURN on it (MenuCtl::take_screen)
};

struct CoreCtx {
    const CoreDesc *desc;
    CoreIo *io;
    const BoardProfile *board;            // what the hardware answered at the start (board.h); null: the MultiCore host, as before T104.2
    CoreFs *fs;
    Settings *settings;                   // the layered settings (settings.h); null before they are loaded
    Video *video;                         // the core's picture on the pixel layer; null before the window is set up
    // T366 D4: starts this core again from its start state (bitstream, application, ROMs) with the named config, through the host; does not come back when it works, else 1 and the
    // reason. Null when the host does not know the request (before 0.4.0) or the application has no way to it: the caller does what a running core can.
    int (*restart_core)(CoreCtx *c, const char *config, char *msg, int msglen);
    int start_again;                    // T366 D5, the start file's "again=": 1 this start answers a request to start the core again, 0 it does not, -1 the host did not say
    char cor_path[HANDOVER_PATH_MAX];     // "" when the application started without a hand-over (JTAG, developer)
    char cfg_path[HANDOVER_PATH_MAX];     // "" when there is no .cor path: then there is no .cfg either
    char core_version[24];
    char host_version[24];      // T221: the host gateware SemVer from the hand-over ("" = a host that names none)
    char config[48];                      // T198: the config this run started with or has loaded (configs/<name>.cfg), "" = the core's own .cfg
    char settings_path[HANDOVER_PATH_MAX];   // T198: the file the settings are read from and written to: the config's, or "" = cfg_path
    uint32_t host_key;                    // the build of the host that started the core, from the hand-over (8 hex digits); 0: none named
    void *state;                          // the descriptor's own state (mounted disks, loaded program)
    bool started;                         // the core has been released once
    uint32_t rom_key_loaded;              // T216 D16: desc->rom_key() of the settings the ROMs in the machine were put for
    LibSel lib;                           // the Library's cursor, marks and clipboard
    bool paused;                          // Pause (T104.2 UI): the machine stays held after the menu closes, until Resume
    bool frozen;                          // the machine is stopped for the menu (Freeze); a poll of a contributor that does not
                                          // declare poll_when_frozen waits for it to end
    bool menu_open;                       // the menu is on screen, frozen or not; nothing gates a poll on it (T104.1 D6)
    // T228 R1: the screen of the menu an operation asks for ("F1/timewarp", the operation menu.screen of a Home row or a hotkey), taken by the menu: it goes
    // there now, or when it opens (a hotkey while the core runs opens it). "" none.
    char want_screen[32];
    // T305 S3: the fixed row of the menu (an EntryKind: Power cycle, Power off) whose question a hotkey raises, taken by the menu when it opens (it goes to the row and
    // asks, MenuCtl::take_screen). 0 none.
    uint8_t want_ask;
    // A question an operation puts to the person (ops_ask_text, ops_ask_list in ops_glue.h): the menu shows a text prompt or a list of choices and calls `op` again with
    // the answer ("phase" = the step to run next, "answer" = the text or the chosen value). kind: 0 none, 1 text, 2 secret text, 3 list (`src` is the state that holds the rows, picklist.h).
    struct {
        uint8_t kind;
        int phase;
        int maxlen;
        bool any;                       // kind 1, 2: the text is free (every printable character); false: a name, without / \ : * ? " < > | (T262 D4: the opt-in of ops_ask_text)
        char op[40];
        char prompt[80];
        char src[40];
    } want_prompt;
    uint8_t menu_op;                    // > 0 while an operation the menu called runs (menuctl.cc): only then may an operation ask the person (ops_ask_list through the service)
    const struct MenuMerge *merge;       // what libraries, applications and the description put into the menu (contrib.h); null: nothing
    struct Engines *eng;                  // the media and ROM engines' state (engines.h); null until a core that declares one asks
    OpRegistry *ops;                    // the service layer (ops.h); null until something asks for it
    Executor *exec;                       // the one task that runs operations; null: they run on the caller (tests, before the start)
    CoreLock *lock;                       // the core lock (exec.h), set with exec; null: none (tests, before the start)
    bool identity_refused;                // P1-4: the bitstream that runs is not the one TOML A names: no release path lets the core go, no poll starts (run.cc, boot.cc)
    char identity_why[240];               // the reason, as the start notice told it
    bool program_loaded;                  // a program the core needs (NES) is in; a hooks core's: what its program slot holds (program_sync, boot.h)
    void (*after_op)(CoreCtx *c);         // T298: called by OpRegistry::run after every operation that answers done (T312 final review A1: not while it answers `more`); program_sync (set by boot_start) does nothing on a task that does not hold the core lock (an operation a direct key row calls on the menu task)
    int (*op_gate)(CoreCtx *c, const char *op, char *msg, int msglen);   // T312 (final review A5): asked by OpRegistry::run before every handler; non-zero (an OPE_* code, the reason in msg) refuses the call. boot_start sets the media block's op_gate (mediaapi.h MediaApi), none without the block
    bool program_slot_told;               // T298: the console said that no [mount] slot takes the program type (once)
    char notice[200];                     // one line for the screen from a service (a failed write-back), told once
    bool notice_pending;
    void *drive;                          // the cbm1541 library's drive (cbm1541.h); null until the first drive operation
    // D4 of T162: the paths a successful operation took as a file argument (path = AT_PATH), newest overwrites the oldest. No slot keeps its path, only
    // its file name; the bug report finds the path of a mounted image here by that name (ops_find_path). Only names with an extension are noted.
    char noted[16][FS_PATH_MAX];
    int noted_next;
    char media_dir[200];                  // the folder the menu is on when a task asks for a name (menuctl.cc): where a new image goes; empty: the first medium
    // A long write in steps (T122 §5): the menu sets job_step and calls the operation again for as long as it answers `more`; without it
    // the operation runs every chunk itself. The operation reports where it is.
    bool job_step;                        // the caller steps: do one chunk per call and answer more
    bool job_cancel;                      // the caller wants the running job dropped (the partial file is removed)
    int job_pct;                          // 0-100, written by the operation
    char job_path[260];                   // the file being written, written by the operation once it is placed
    char job_note[96];                    // T143 D10: what a job that writes no file is doing now (the menu shows it instead of the task's generic text); emptied by the menu at each start
    // The files the core's bundle installs on the card (record 8, instfiles.h): the application sets it, null in builds that link no bundle; -1 = cannot write.
    int (*install_files)(CoreCtx *c);
    // One file of the running core's bundle (record 8) by its path; the length, -1 when there is none (no bundle, no record, or an application built without the install block), -2 damaged or longer than cap. Set by the install block.
    int (*cor_file)(CoreCtx *c, const char *rel, uint8_t *buf, uint32_t cap);
    // T260 P7: the application host's dialogs for a core whose code asks the person (coredlg.h); null in builds that have none (tests, before the start).
    CoreDialogs *dialogs;
    // T104.3: the operation `app.open` asks the application host (apphost.h) to open an application; null: this build has none. The answer is the operation's.
    int (*app_open)(CoreCtx *c, const char *app, const char *action, const char *file, char *msg, int msglen);
    // T324 D4: the operation `app.close` asks the same host to close the application that is open; set with app_open.
    int (*app_close)(CoreCtx *c, char *msg, int msglen);
    // T228 R21: the action an application adds to one file when its actions are listed ("Run with App", FW user_file_interaction.cc:55-76), null: none. The application sets it.
    const FileAction *(*file_app_action)(CoreCtx *c, const char *name, uint64_t size, bool dir);
    // T180 D4: the picture while a write-back runs ("Saving media..."); the application sets it, null: nothing to show (the media code calls it
    // through MediaSaving, engines.h; saving_depth makes nested write-backs one display).
    void (*saving)(CoreCtx *c, bool on);
    // T389 W5, at the end of the struct: what an operation asks of the board's screen, done by the UI service on the menu's task (uiapp.cc).
    bool (*to_host)(char *msg, int n);    // the way back to the host menu (does not come back when it works); null: this build has none
    bool want_host;                       // machine.to_host: the board leaves once the caller has had its answer
    bool want_tour;                       // tour.start: the menu opens and plays the core's tour
    int saving_depth;
    // T226 S1: the picture while a cartridge / ROM image is read in ("Loading cartridge..."); the application sets it, null: nothing to show (MediaLoading, engines.h).
    void (*loading)(CoreCtx *c, bool on);
    int loading_depth;
    // T180 D2: a slot of the core's own media engine (CoreDesc::mount_slots) changed; the engine calls it through mount_notify. The application sets it
    // (mediamounts.cc); null: nothing to store (tests of an engine alone).
    void (*mount_changed)(CoreCtx *c, int slot);
    bool mounts_ready;                    // the start has mounted what the .cfg stores; from here on a mount or unmount is stored
    // SvcCtx::mount_notify (libsvc.cc) marks, any task: byte i = slot i of CoreDesc::mount_slots (the RISC-V build has no atomic instructions: one byte each, set by the
    // notifier, cleared by mounts_pass before it reads the spec, so a mark that comes in meanwhile is stored again at the next pass).
    volatile uint8_t mounts_dirty[32];
    // The machine is held and its caller releases it: the stored media are being mounted at the start, or a media set is being loaded. A mount then does not
    // reset or release the machine (boot_cold_reset applies the reset-time settings and returns, boot_finish does nothing), the caller does it once.
    bool media_restoring;
};

// T198: the file the settings live in - the config of this run, else the core's own .cfg.
static inline const char *ctx_settings_path(const CoreCtx *c) { return c->settings_path[0] ? c->settings_path : c->cfg_path; }

// base 3.3 (svc_ctx.h target_path, libsvc.cc): where a new file of the menu goes: media_dir, else the first medium of the root except /flash; `ext` is added when `name` has none.
// False when there is no medium (out is not written).
bool ctx_target_path(CoreCtx *c, const char *name, const char *ext, char *out, int n);

// A setting's value index by key (cheap after the first call: the key literal's address is the cache's key), `def` when the core has no such setting; and a text setting's
// text with the leading blanks cut ("" when empty or unknown). settings.cc. The shorthand of svc_settings.h cfg_value and cfg_text for the application's own code.
int cfg_value(CoreCtx *c, const char *key, int def);
// A range setting's number (desc.h Setting::base + the chosen index: what its `apply` operation receives); `def` when the core has no such setting.
int cfg_number(CoreCtx *c, const char *key, int def);
const char *cfg_text(CoreCtx *c, const char *key);

static inline void mount_notify(CoreCtx *c, int slot)
{
    if (c->mount_changed) {
        c->mount_changed(c, slot);
    }
}

// The index of the slot `name` in the core's [mount] list (MountSlots::names, compared without regard to case), -1 when the core has no such slot.
static inline int mount_slot_index(const CoreCtx *c, const char *name)
{
    const MountSlots *ms = c && c->desc && name ? c->desc->mount_slots : 0;
    for (int i = 0; ms && i < ms->n; i++) {
        if (!strcasecmp(ms->names[i], name)) {
            return i;
        }
    }
    return -1;
}

// What the shared engines call (the cartridge port: "Cartridge", the drive library: "Drive A"): the slot is looked up by its name in the running core's list, so the core's order
// does not matter. A name the core does not list: nothing is told.
static inline void mount_notify_name(CoreCtx *c, const char *name)
{
    int i = mount_slot_index(c, name);
    if (i >= 0) {
        mount_notify(c, i);
    }
}

#endif
