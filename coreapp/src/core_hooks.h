// The export "corehooks" (major 1): the hooks of a core that its own library provides (T239.3 D10, section 5; boundary 12.1). The code of a core is its library, so the hooks
// of its descriptor (CoreDesc::init, release, warm_reset, cold_start, media_flush, media_pending in desc.h) are named in the core's data (D8) and implemented here. The
// core's API TOML names the library whose export table they are: `hooks = "<library name>"` in its [core] section (advisor 2026-11-23); cor_pack refuses a core whose
// named library is not in the bundle or does not list the export corehooks=1, and the base takes the table of that library. A core that leaves a member null is as
// before: no hook. Base 4.0: the library exports the table by name, in LibRecord::export_list when it is a file, in the `exports` of its [[library]] of TOML B when it
// is linked (libslot.h: the base takes the slot whose `lib` is the [core] hooks name and whose name is "corehooks"). It is not a member of LibApi.
//
// The members after media_pending are new in base 3.3. The earlier draft of the boundary map called menu_closed "resume".
//
// Differences from core_hook_t of desc.h: no call takes a CoreCtx (the base knows its context) and the state a hook needs comes from the groups of the api (ctx, settings, io,
// ops). A hook returns 0 for done, or non-zero with the reason in msg (cut to msglen - 1; msg is never null here).
//
// Rules: `size` first; members only appended inside a major. Task of every hook: the one the base names in the member; all of them but menu_closed run in the context of a
// handler, so the calls a "lock" task may make are allowed; menu_closed does not hold the core lock (see it). No hook blocks for long: the menu and the start wait for it.
#ifndef COREAPP_CORE_HOOKS_H
#define COREAPP_CORE_HOOKS_H

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

// T312, base 4.2: slot_mount's answer "one chunk is loaded, call me again" (only while ctx.job_step() is true, and only from a library whose table sets slot_steps).
// The ASCII of "MORE": no error code of a library is this number by accident (a failure is 1, -1 or a negative OPE_* code), and the base takes it as a failure when it
// did not step the call (hookhost.cc s_mount).
#define SLOT_MORE 0x4D4F5245

typedef struct CoreHooks {
    uint32_t size;
    // ---- the hooks of the descriptor today, same meaning (desc.h) ------------------------------------------------------------------------------------------------
    // The meaning, the order of calls and the result of each are those of the descriptor member of the same name (CoreDesc in desc.h, called by boot.cc and run.cc); only the
    // argument list changes. cold_start: 0, or a reason (the restart then stops).
    int (*init)(char *msg, int msglen);
    int (*release)(char *msg, int msglen);
    int (*warm_reset)(char *msg, int msglen);
    int (*cold_start)(char *msg, int msglen);
    // media_flush: 0, or a reason (the medium stays mounted). media_pending: whether something waits to be written. media_writeback of the base calls both.
    int (*media_flush)(char *msg, int msglen);
    bool (*media_pending)(void);
    // ---- new in 3.3 ------------------------------------------------------------------------------------------------------------------------------------------------
    // start: called once, after the groups of the api are installed (ops, fs, job, net, sync, settings, ctx, io, board) and the shared libraries named in LIB_NEEDS are loaded, and
    // before the polls start. It is the place a library starts its engine (the ring's buffers and its init, the monitor's engine); lib_register is not, because
    // the groups do not exist when it runs (boundary 2.4). A library with no hook starts it in its first poll. Result: 0, or a reason; a non-zero answer is logged and told to the
    // person as a notice (ctx.notice), the core runs on without what failed. Task: the base's start task, before any poll or menu.
    int (*start)(char *msg, int msglen);
    // menu_closed: the menu closes, by any way (the close key, the menu hotkey, a remote `back`), and the machine is about to run. The hook gives back what the core's debugger
    // held and lands what the menu chose: the monitor's release (breakpoints and observers disarmed, the hold given back), the ring's pending frame and its unfreeze.
    // No result: it cannot refuse. The rules of the task, from close_menu in run.cc:
    //   - Which task: the application's main loop, the task that runs the menu; once per close, never from a poll, an operation handler or a job.
    //   - The core lock is NOT held. open_menu has set `frozen` and passed the lock once, so no ordinary poll is in the core and none starts until the close ends (when
    //     the core had started; before the first start there is no freeze and a poll may run). A poll declared `when_frozen` keeps running while the menu is open, so it
    //     may run at the same time, and so may an operation on the executor (a REST request). The hook protects state it shares with its own tasks, its when_frozen
    //     poll or the executor by its own mutex (sync).
    //   - State seen from the hook: ctx.state still has CTX_MENU_OPEN and CTX_FROZEN set (the base clears both after it) and the menu is already hidden; the machine is
    //     still stopped when it was frozen, the base releases it (io.stop off) after the hook returns, so a state loaded here is where the machine runs on.
    //   - Order: the base has no monitor release and no ring unfreeze of its own; the hook runs after the menu is hidden.
    //   - It does not block for long: the person waits for the machine to run.
    void (*menu_closed)(void);
    // The base applied one of its own settings (svc_settings.h: the generic application's settings), `key` its key. The core's hardware that follows the
    // setting is set here: the C64's paddle swap follows "Joystick Input", whose keyboard part the base sets itself. Called after every change, and after the start
    // hook once for each base-owned setting, in the order of svc_settings.h. Null: the core follows none. Task: lock, like a setting's apply operation.
    void (*base_setting_changed)(const char *key);
    // ---- the mount slots of the core's own engine (MountSlots in desc.h), new in 3.3 (advisor 2026-11-23) ------------------------------------------------------------
    // `slot` is the position of the name in the [mount] list of the core's API TOML; the base calls these for "Persist medium mounts", the media sets, ctx.media_source and
    // the menu's slot rows. The meaning is MountSlots': a spec is the words the file uses for what is in the slot ("ro /usb0/x.d64"), and a path in it starts with '/'.
    //   - slot_spec writes the spec of what is in the slot to buf, terminated, and returns its length; 0 when the slot is empty; -1 when it does not fit in n - 1 bytes.
    //     Base 4.2 (T312): a load in steps that is half in (slot_mount answered SLOT_MORE, or the operation of a file action's job answered `more`) is no medium yet:
    //     0 until its last chunk is in. The base stores what slot_spec answers (Persist medium mounts, config.save) and takes a filled program slot for a program to
    //     start (needs_program); it reads the slot after the last chunk, but a write from another door can come between two chunks.
    //   - slot_mount mounts `spec`, replacing what is there (the old medium is written back and let go first): 0, or non-zero and the reason; a slot that cannot take
    //     the medium keeps what it held. Base 4.2 (T312), for a table that sets slot_steps (below): while ctx.job_step() is true the base steps the load (the restore
    //     at the start with its boot screen, a config the menu loads as its job): the call may load one chunk, report ctx.job_progress(pct, path) and answer SLOT_MORE;
    //     the base then calls again with the same slot and spec. When ctx.job_cancelled() is true the call lets go of the partial load, leaves the slot empty and
    //     answers 0. The base also calls it with job_step() and job_cancelled() both true, where nothing is shown, to cancel a config load that waits for the menu's
    //     next call (the menu closed, the job ended, another load comes): from the write-back pass (writeback.poll), config.save, config.load and config.load_job.
    //     With job_step() false it loads in one call. A base 4.1 never sets job_step() here and takes every non-zero answer as a failure: a library that runs
    //     there answers SLOT_MORE only when api->abi_minor >= 2.
    //   - slot_eject empties the slot after the write-back: 0, or non-zero and the reason (the medium stays).
    // While ctx.state has CTX_MEDIA_RESTORING the base mounts what a start or a media set stores: the machine is held and the base releases it later, so slot_mount
    // neither resets nor releases it.
    // The same holds for a core with `needs_program` whose slot was empty: slot_mount neither resets nor releases (the base releases once, after the operation that mounted;
    // inside it "a program is loaded" is still false, so a machine.cold_reset asked there is refused). slot_spec may be called at the start before the library's start hook,
    // with "Persist medium mounts" on or off. The engine calls ctx.mount_notify(<slot name>) whenever one of its slots changes by its own doing; a change a shared library makes (cbm1541, c64cart) is
    // notified by that library. A record with a [mount] list needs all
    // three. Task: lock.
    int (*slot_spec)(int slot, char *buf, int n);
    int (*slot_mount)(int slot, const char *spec, char *msg, int msglen);
    int (*slot_eject)(int slot, char *msg, int msglen);
    // ---- the picture behind the menu, new in 3.3 (advisor 2026-11-23) -----------------------------------------------------------------------------------------------
    // menu_video: the base turned the picture behind its menu on (behind = 1) or off (0). On: a screen of the base shows the picture behind the menu, which is the still
    // element: the base's still, or the surface a library shows as "still" (api.md 4.17.8.3). Off: the menu covers it again. A library that changes the machine's frame
    // while the machine stands (a scrub) paints the new frame with api->overlay->frame and calls update: the base does not call menu_video again for it. Called once for
    // each change, never twice with the same value; the first call is an "on". No result: it cannot refuse. The base draws no UI on such a page (the layout "timeline" is transparent over the still,
    // the key colour without one): a library paints its own bar as elements.
    // Task: the application's main loop, which draws the menu; the core lock is not held (see menu_closed). It does not block for long: the screen waits for it.
    void (*menu_video)(int behind);
    // ---- new in 4.2 (T312) -----------------------------------------------------------------------------------------------------------------------------------------
    // slot_steps: non-zero says that slot_mount loads in steps (SLOT_MORE above). The base sets ctx.job_step() inside slot_mount only for a table that reaches this member
    // and sets it: a library built against base 4.1 or earlier (its table ends before it) or one that leaves it 0 never sees job_step() true there and loads in one call.
    uint32_t slot_steps;
    // ---- new in 4.4 (T335) -----------------------------------------------------------------------------------------------------------------------------------------
    // freeze_start: a freeze has begun, by any way (the menu key, a library's api->screen->freeze(), a hotkey): the machine is stopped (PAUSED seen, or the descriptor's timeout run out) and the base
    // is about to mute the core's Volume (the register, never the stored setting) and show the menu, or the picture of the library that asked for the freeze with SCR_FREEZE_TAKE. The counterpart
    // of menu_closed: once per freeze, and a machine that is held already is not frozen again. The hook arms what the core's debugger needs while the machine stands (the monitor's observers watch for
    // the next stop of the machine; the ring takes its frame). No result: it cannot refuse. Task, locks and the rules of blocking: those of menu_closed (the application's main loop; the core lock is NOT held, no poll is in the core
    // and none starts until the freeze ends). The menu is not shown yet when the hook runs.
    void (*freeze_start)(void);
} CoreHooks;

#ifdef __cplusplus
}
#endif

#endif
