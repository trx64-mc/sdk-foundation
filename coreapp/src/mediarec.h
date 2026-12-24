// The kernel's side of the media block (T354 step 2): the names a record and the menu use for the mounts and the configs, and where the configs live. The block (mediamounts.cc, winslot.cc,
// sectors.cc, media_block.cc) is what mounts, stores and loads; its table is mediaapi.h. The configs' folder, their list and the start with a config are the kernel's (configstart.cc): a host
// that names a config starts any core with it, with or without media.
#ifndef COREAPP_MEDIAREC_H
#define COREAPP_MEDIAREC_H

#include <string.h>
#include "ctx.h"
#include "configlist.h"

#define PERSIST_KEY "Persist medium mounts"
#define PERSIST_OP "media.persist_apply"
#define MOUNT_SLOTS_MAX 8                 // the most slots a descriptor's MountSlots has

// True for the item persist_extend adds.
static inline bool persist_is_generic(const Setting &s) { return s.apply && !strcmp(s.apply, PERSIST_OP); }
// The core has slots that a mount can be stored for (the configs hold their mounts).
static inline bool mounts_have_slots(const CoreDesc *d) { return d->window_media || d->sector_media || d->mount_slots; }

// T312 (review 13; final review A2): the bound of a stepped load that makes no progress or ignores the cancel: STEP_STALL_MAX calls (mediamounts.cc StepWatch, MenuCtl::tick).
enum { STEP_STALL_MAX = 256 };

// ---- configs (T198, replaces the media sets of D5): where they are, the list, the start with one
// "<core folder>/configs" (the core folder is the .cfg's folder); false when the core has no folder (it did not start from a .cor).
bool configs_dir(CoreCtx *c, char *out, int n);
// The configs of the core: configs/*.cfg and the media sets of before T198 (media/*.mnt), sorted, at most CONFIGS_MAX. -1 when there is no folder, else the count.
int configs_list(CoreCtx *c, ConfigList *l);
// The same list, read once and kept until a save, a load or a start changes the folder (the menu and the state read this one: S15). *out stays valid until the next call.
int configs_cached(CoreCtx *c, const ConfigList **out);
int configs_list_reads(void);                          // directory reads configs_list made so far (the bench counts them)
// T312 S3a, D6: Load config as the menu's job, the operation CONFIG_JOB_OP (MenuCtl's JOB_CONFIG; nothing else steps a config). Its answer carries one byte.
#define CONFIG_JOB_OP "config.load_job"
enum { CONFIG_JOB_LOADED = 0, CONFIG_JOB_CANCELLED = 1 };
// The start (D7): the host's hand-over page names a config (handover_config(), "" = none). Sets c->config and c->settings_path before the settings are read, or leaves the start plain with a notice.
// Call after start_paths and with c->fs set.
void config_start(CoreCtx *c, const char *name);

// The file of a config (configs/<name>.cfg; a media set of before T198 is copied there first) and where the core's folder is: what the block's save and load use (configstart.cc).
bool config_core_folder(CoreCtx *c, char *out, int n);
bool config_file_of(CoreCtx *c, const char *name, bool legacy, char *out, int n);
bool config_resolve_file(CoreCtx *c, const char *name, char *path, int n);
// The list of configs is read once and kept (configs_cached): a save, a load or a start puts it away.
void config_cache_drop(void);

#endif
