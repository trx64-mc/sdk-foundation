// The mounted media kept across a restart (T180 D2), and the named configs that hold them with the settings (T198, which replaced the media sets of T180 D5).
//
// The slots are the ones the base mounts itself: the window drives (winslot.h, the Amiga's DF0..DF3) and the sector units (sectors.h: HD0, HD1, HD2, the Next's SD),
// folder disks included, and then the slots of the core's own media engine (desc.h MountSlots: the Apple's D1/D2/S7.1/S7.2, the Atari's D1..D4 and Cartridge,
// the CPC's A/B/Tape, the drive library's Drive A, the cartridge ports, a game cartridge). Every slot has a name (the descriptor's prefix and the number: DF0, HD1,
// or the engine's word) and a "spec", the words the .cfg and a set file use for what is in it: the file's path, or "folder <path>, <GB> GB" for a folder disk (the
// size as it was typed), or the engine's own words (a word in front of the path: "ro /usb0/x.d64").
//
//   D2  "Persist medium mounts" (Yes/No, F8, default No; the application adds the item like Picture and Volume, for a core that has such slots). With Yes every mount
//       and every unmount is written into the core's .cfg at once, one key per slot ("Mount DF0=/usb0/WB32/Install.adf"); boot_start mounts them after the ROMs
//       and the settings and before the core is released. A stored medium that is not there leaves its slot empty with a note; the core starts, and the key stays
//       for the next start until the slot is mounted or ejected by hand. With No nothing stored is mounted; switching to No removes the keys.
//   D5  (T198 D3: replaced) A named set of mounts is a config: "<core folder>/configs/<name>.cfg" holds the mounts and the settings. Saving writes what is mounted now;
//       loading writes everything back first (D4), mounts what the config holds, unmounts the slots it leaves empty and resets the core once. A start with a config
//       (hand-over page) keeps the settings and the mounts of the run in that file and leaves the core's .cfg alone (T198 D4, D5).
//
// The engines that keep their own mount state hand their slots over through CoreDesc::mount_slots and tell the application when one changes (mount_notify).
// While the stored media are mounted at the start, and while a set is loaded, CoreCtx::media_restoring is set: the machine is held, no mount resets or releases
// it (boot_cold_reset applies the reset-time settings and returns, boot_finish does nothing), and the caller does that once.
#ifndef COREAPP_MEDIAMOUNTS_H
#define COREAPP_MEDIAMOUNTS_H

#include <string.h>
#include "ctx.h"
#include "configlist.h"

class BootUi;

#define PERSIST_KEY "Persist medium mounts"
#define PERSIST_OP "media.persist_apply"
#define MOUNT_SLOTS_MAX 8                 // the most slots a descriptor's MountSlots has

// out = *d with the Persist item after d's own settings, for a core that has media slots (mounts_have_slots); `store` holds the merged array (as volume_extend's) and has to
// outlive `out`. Null, or the reason when there is no room.
const char *persist_extend(const CoreDesc *d, CoreDesc *out, Setting *store);
// True for the item persist_extend adds.
static inline bool persist_is_generic(const Setting &s) { return s.apply && !strcmp(s.apply, PERSIST_OP); }
// The core has slots that a mount can be stored for (the configs hold their mounts).
static inline bool mounts_have_slots(const CoreDesc *d) { return d->window_media || d->sector_media || d->mount_slots; }
// The item says Yes.
bool persist_on(CoreCtx *c);

// The slots: the windows first, then the sector units.
int mounts_slots(CoreCtx *c);
void mounts_slot_name(CoreCtx *c, int idx, char *out, int n);
// What is mounted in the slot, in the words of the file; null: empty (or a path too long to store).
const char *mounts_slot_spec(CoreCtx *c, int idx);

// ctx.media_source (svc_ctx.h) for the window drives and the sector units: `slot` is the name of the slot (the descriptor's prefix and the number: "DF0", "HD1"; case
// insensitive, a colon at the end dropped). 1 with the spec its engine keeps in buf (cut to n - 1); 0 for such a slot with nothing mounted (buf is ""); -1 when `slot` names none
// of them (the engine's own slots, a media slot of the descriptor).
int mounts_unit_source(CoreCtx *c, const char *slot, char *buf, int n);

// winslot.cc / sectors.cc: a slot was mounted or let go. With the item on (and the start done) the .cfg gets the new state of that slot.
void mounts_changed(CoreCtx *c, bool sector, int n);
// CoreCtx::mount_changed (the application sets it): slot n of the core's own engine (desc.h MountSlots) changed.
void mounts_engine_changed(CoreCtx *c, int n);
// Stores the slots that SvcCtx::mount_notify marked (CoreCtx::mounts_dirty). A task that holds the core lock; writeback.poll calls it. T312: first it drops a stepped
// config load whose menu job will not call again (the menu closed, config_load_abandon), through the load's cancel path, and ends a file action's job whose menu
// closed (action_job_begin; the operation is called with the cancel when its load is half in); then it does the store_all of "Persist medium mounts" that an apply
// left for the end of a load (op_persist_apply, final review A3).
void mounts_pass(CoreCtx *c);
// T312 (review 13; final review A2): the bound of a stepped load that makes no progress or ignores the cancel: STEP_STALL_MAX calls (mediamounts.cc StepWatch, MenuCtl::tick).
enum { STEP_STALL_MAX = 256 };
// T312 (final review A5; coordinator 2026-12-16: a write that would store a half-loaded slot is refused): CoreCtx::op_gate, set by boot_start. While the menu's config job
// waits (config_load_job answered `more`), an operation that changes a slot is refused with OPE_FAILED and the reason in msg: window.mount, window.eject, sectors.mount,
// sectors.eject, sectors.mount_folder, the operation of every file action of the descriptor (a library's declared ones included) and of every media slot's eject. 0: go on.
int mounts_op_gate(CoreCtx *c, const char *op, char *msg, int msglen);
// boot_start: the stored mounts go in (item on), then later changes are stored. `ui` shows "Mounting the folder..." for a folder disk; may be null.
// T312 S3: with a `ui`, a slot whose mount steps (MountSlots::steps) is loaded in chunks: "Loading" with "<file>: <pct>%" and "<- cancels" on the message, the board's
// tick between two chunks, and <- (BootUi::keys) cancels: the slot stays empty (its mounts_dirty mark too) and the note says "not mounted (cancelled)" ("<spec>
// (cancelled)" in a start with a config); a mount whose reported progress (the percentage and the path of ctx.job_progress) does not change for STEP_STALL_MAX answers
// is cancelled the same way ("not mounted (stopped: no progress)", "<spec> (stopped: no progress)").
void mounts_restore(CoreCtx *c, BootUi *ui);

// ---- configs (T198, replaces the media sets of D5)
// "<core folder>/configs" (the core folder is the .cfg's folder); false when the core has no folder (it did not start from a .cor).
bool configs_dir(CoreCtx *c, char *out, int n);
// The configs of the core: configs/*.cfg and the media sets of before T198 (media/*.mnt), sorted, at most CONFIGS_MAX. -1 when there is no folder, else the count.
int configs_list(CoreCtx *c, ConfigList *l);
// The same list, read once and kept until a save, a load or a start changes the folder (the menu and the state read this one: S15). *out stays valid until the next call.
int configs_cached(CoreCtx *c, const ConfigList **out);
int configs_list_reads(void);                          // directory reads configs_list made so far (the bench counts them)
// 0, or a reason in msg. Writes configs/<name>.cfg: every setting at the value in force and one Mount key per mounted slot. Never a half file.
// T312: refused while the menu's job loads (a config whose load waits, a file action's job from its start to its end, final review A3): its slot is half in.
int config_save(CoreCtx *c, const char *name, char *msg, int msglen);
// Writes everything back (D4 of T180), mounts what the config holds and unmounts the rest, puts its settings in force, and from here on keeps the settings and the mounts in
// the config's file (T198 D4, D5); resets the core once. 0 (msg tells what was left out), or a reason when nothing was done.
// One call, never stepped (T312: c->job_step is cleared for its slots). Refused while the menu's job loads, as config_save is.
int config_load(CoreCtx *c, const char *name, char *msg, int msglen);
// T312 S3a, D6: Load config as the menu's job, the operation CONFIG_JOB_OP (MenuCtl's JOB_CONFIG; nothing else steps a config). The operation refuses a call that is not
// the menu's (the menu closed, no call of the menu under way: CoreCtx::menu_open, CoreCtx::menu_op; or its `token` is not the one config_job_token gave the menu's job,
// third review 3); this function does not ask. `next` false is the job's first call, true every call after a `more`. While a slot's mount answers SLOT_MORE the call
// returns 0 with *more and the load waits for the next call (the same name); the settings and the reset follow the last chunk. A call with c->job_cancel set while it
// waits cancels (*cancelled, 0): the slot being loaded is empty, the slots after it are not touched, the settings stay the run's, nothing is reset and nothing is
// stored (D7); msg is the reason only ("" after <-, "no progress", "the menu closed", "the job ended", "stopped"), the details go to the console. A first call while an
// old load waits cancels that one first; a next call whose load waits no more (dropped: the menu closed, config_load_abandon) answers *cancelled. Done, the
// operation's result carries one byte: CONFIG_JOB_LOADED or CONFIG_JOB_CANCELLED.
#define CONFIG_JOB_OP "config.load_job"
enum { CONFIG_JOB_LOADED = 0, CONFIG_JOB_CANCELLED = 1 };
int config_load_job(CoreCtx *c, const char *name, bool next, char *msg, int msglen, bool *more, bool *cancelled);
// T312 (third review 3): the token of a new config job, for MenuCtl::start_load (the menu's task; no lock needed). CONFIG_JOB_OP accepts only the newest token, never 0,
// so a call queued on the executor right behind the menu's own (which runs while CoreCtx::menu_op is still up) is refused unless it carries the job's token.
int32_t config_job_token(CoreCtx *c);
// The menu's job of a config ended without its last call (a failed tick): the load that waits is dropped through its cancel path at the next pass under the core lock
// (mounts_pass, any config call). Only a flag: callable without the lock; the start of the next load clears one that found nothing left to drop.
void config_load_abandon(CoreCtx *c);
// T312 (self-review S4, final review A3): the menu's job of a file action with `job` (MenuCtl JOB_ACTION), noted from its start (MenuCtl::start_load, before its first
// call) to its end, on the menu's task. While it is noted config_save and config_load are refused and the store_all of "Persist medium mounts" waits for its end.
// action_job_loading: its first call answered `more`, the load is half in. Should the menu close while it is noted, the next caller under the core lock with the menu
// closed (mounts_pass, config_save, config_load) ends it: a load half in is cancelled first (`op` is called with the same bindings, c->job_step and c->job_cancel until it
// answers done or fails, at most STEP_STALL_MAX times), a job whose first call has not run is not called. action_job_dropped is then true and the menu's next tick
// ends the job as cancelled without a call. op and bind are the descriptor's (they outlive the job); file is copied.
void action_job_begin(const char *op, const OpBind *bind, int nbind, const char *file, int32_t ask);
void action_job_loading(void);
bool action_job_dropped(void);
void action_job_end(void);
// The start (D7): the host's hand-over page names a config (handover_config(), "" = none). Sets c->config and c->settings_path before the settings are read, or leaves the start plain with a notice.
// Call after start_paths and with c->fs set.
void config_start(CoreCtx *c, const char *name);

// The operations: media.persist_apply (the item's apply), config.save(name), config.load(name), config.load_job(name, next, token) (T312, the menu's job); the states config.count and config.active.
void mounts_register(OpRegistry &r);

#endif
