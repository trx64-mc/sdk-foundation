// Base 3.3, group `ctx` (T239.3 section 5; boundary rows 4.5, 8.1, 11.3): the state and the fields of the running core that a handler, a hook or a job reads
// or writes. It replaces the members of CoreCtx that the moving code reached (started, paused, frozen, menu_open, notice, media_dir, cor_path, job_*) and the
// definitions that moved from the former trx64u_ops.cc (TRX64-Ultimate's since T239.3 D44) into the core application (trx_target_path). It joins LibApi as `const SvcCtx *ctx`.
//
// Contracts of the whole group:
//   - No call takes a CoreCtx; each acts on the running core.
//   - Task classes: "any" = any task; "lock" = a task that holds the core lock (an operation or state handler, a core hook, a poll); "job" = the function of a
//     job started with SvcJob::start (the job runs without the core lock; the menu's stepped operation is the exception, see job_step).
//   - Strings the base returns are owned by the base and valid until the call that changes them; copy them at once.
#ifndef COREAPP_SVC_CTX_H
#define COREAPP_SVC_CTX_H

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

// ctx.state bits (CoreCtx::started, paused, frozen, menu_open).
#define CTX_STARTED   0x01u         // the core has been released once
#define CTX_PAUSED    0x02u         // Pause: the machine stays held after the menu closes, until Resume
#define CTX_FROZEN    0x04u         // the machine is stopped for the menu (Freeze)
#define CTX_MENU_OPEN 0x08u         // the menu is on screen, frozen or not
#define CTX_MEDIA_RESTORING 0x10u   // the base mounts what a start or a media set stores (CoreCtx::media_restoring): the machine is held and the base releases it later

typedef struct SvcCtx {
    uint32_t size;
    // The four flags as bits CTX_*. Task: any (a snapshot; the flags change on other tasks).
    uint32_t (*state)(void);
    // Pause (on) or resume (off): the machine stays stopped (io.stop) after the menu closes while paused (CoreCtx::paused). It sets the flag only; the stop itself is the
    // menu's close. The caller tests CTX_STARTED first (op_pause_toggle answers "not running yet" when it is clear). Task: lock.
    void (*set_paused)(bool on);
    // A line the screen shows when the menu next opens, told once (CoreCtx::notice, notice_pending). `only_if_free` true: written only when no notice waits
    // (the rule of the former u64cfg); false: it replaces a waiting one (the former trx64u_ops' rule). The text is cut to 199 characters. Result: true when it was stored. Replaces
    // ui_notice and ui_notice_pending. Task: any.
    bool (*notice)(const char *text, bool only_if_free);
    // The folder the menu was on when a task asks for a name (CoreCtx::media_dir): where a new file goes. "" when none. Never null. Task: any.
    const char *(*media_dir)(void);
    // The full path of a new file `name` on the medium the menu saves to (trx_target_path): media_dir, or the first medium of the root except /flash; `ext`
    // (".bin") is added when `name` has no extension. Result: false when there is no medium (nothing written to out). A path that does not fit n is cut.
    // Task: any.
    bool (*target_path)(const char *name, const char *ext, char *out, int n);
    // The folder the core's .cor installed its data into: "<folder of the .cor>/<name of the .cor>", no trailing slash; with `sub` ("roms", "saves", "configs",
    // any name) that sub folder; `sub` null is the core folder itself (corefolder_dir, corefolder_sub). Result: false when the core was not started from a
    // .cor (JTAG, developer) or the path does not fit n; out is then "". The core folder and roms, saves, configs are made by the base at the start when the medium can be written; another sub folder is the library's to make. Task: any.
    bool (*core_folder)(const char *sub, char *out, int n);
    // The progress protocol of a write in steps (CoreCtx::job_step, job_cancel, job_pct, job_path; the menu's start_job, newdisk.cc is the pattern).
    // Base 4.2 (T312): the same three serve a load in steps too: a file action's job and a stepped slot_mount, api.md 6.8.7 and 9.7.11.
    // job_step: true when the menu steps this operation: do one chunk per call and answer `more` in the OpResult until done; false: run every chunk in this
    // call. Task: lock, inside the operation's handler.
    bool (*job_step)(void);
    // True when the person asked to drop the running write; the flag is read and cleared by this call, so a second call answers false. The operation then
    // removes its partial file and answers done. Task: lock, inside the operation's handler.
    bool (*job_cancelled)(void);
    // Reports where the write is: pct 0-100, and the file being written once it is placed (null keeps the one reported before). The menu's progress display
    // reads it the next time it draws. Task: lock, inside the operation's handler.
    void (*job_progress)(int pct, const char *path);
    // What is in the media slot named `slot` of the descriptor, as the engine's own spec: the path of the medium, with a word in front when the engine needs
    // one ("ro /usb0/x.d64", "unlinked /usb0/x.d64", "folder /usb0/set"; a path starts with '/'). `slot` is, case insensitive and without a colon, the name of
    //   - a window drive of the core: the prefix of its window media and the number ("DF0" .. "DF3": the spec its engine keeps, the path of the image),
    //   - a sector unit: the prefix of its sector media and the number ("HD0", "HD1": the image's path, or "folder <path>, <GB> GB"),
    //   - a mount slot of the core's own engine (MountSlots::names: "D1", "Drive A", "Cartridge"), or
    //   - a media slot of the descriptor (MediaSlot::name, "D1:" with the colon dropped) that is none of these, when its state answers a spec.
    // These are the names of the slots the base stores for "Persist medium mounts" and the media sets. Result: true with the spec in buf (cut to len - 1); false for no such slot
    // or an empty one (buf is ""). Task: any (for a slot of the core's own engine the base reads the spec under the core lock and copies it before it lets go).
    bool (*media_source)(const char *slot, char *buf, int len);
    // A slot changed by its engine's own doing; `slot` is its name in the core's [mount] list ("Drive A", "Cartridge"), as ctx.media_source takes it. The call only
    // marks the slot: the base reads its spec on its next pass, under the core lock, and stores it for "Persist medium mounts" and the media sets once the start has
    // mounted what the .cfg stores. A second call before that pass stores once; a name the core does not list does nothing. Who calls (advisor 2026-11-23): the
    // engine that makes the change. A shared library notifies every change it makes to its own slot (c64cart_api.h, cbm1541_api.h), so a core's code that calls
    // one of its members does not. Task: any.
    void (*mount_notify)(const char *slot);
    // Base 3.5 (T262 P2): the base's list of choices. `src` is the name of a state whose text holds the rows, one a line: value TAB label TAB right (the label and the right column may be left
    // out; a line that starts with '!' is a note that is shown and never taken; api.md 6.19.2). When the operation `op` that calls this has returned, the menu shows the rows as a list that scrolls
    // (as many rows as the memory budget allows, no fixed number), the person takes one with RETURN or leaves with <-. The base then calls `op` again with the arguments it declares: `phase`
    // (AT_INT, the number given here) and `answer` (AT_STR, the value of the row). `prompt` is the title of the list. The rows are read again while the list is up, so a list that fills
    // while a job runs grows under the cursor. Only the last call before the operation returns counts; a call with an empty `op` or `src` does nothing. Task: lock, inside an operation's
    // handler called by the menu (an operation called by another door shows no list).
    void (*ask_list)(const char *op, int phase, const char *prompt, const char *src);
    // Base 3.6 (T262 D4 finding 12): the file browser (F3, tab "browse") opens on the folder of `path` with the cursor on the file it names (not on ".."): the menu goes there when the operation
    // that called this has returned. Result: false when the call was refused (not inside an operation the menu called, a path that is no "/medium/.../name", or a path too long for the
    // browser); true when the request was stored (a file that is not in the folder then leaves the cursor at the top and the status line says so). Task: lock, inside an operation's handler.
    bool (*browse_at)(const char *path);
    // The same, and then the action sheet of that file opens, as RETURN on it in the browser (the list of what can be done with it). A path that names a folder only places the cursor.
    // Result and task as browse_at.
    bool (*browse_sheet)(const char *path);
} SvcCtx;

#ifdef __cplusplus
}
#endif

#endif
