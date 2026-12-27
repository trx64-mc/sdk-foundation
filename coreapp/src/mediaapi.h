// The kernel's side of the media block (T354 step 2): what the start, the menu, the service and the exits ask of the mounted media (the window drives, the sector units, the stored mounts, the configs' mounts).
// The block (mediamounts.cc, winslot.cc, sectors.cc, media_block.cc) exports ONE table, "media" (MediaApi), puts its row "Persist medium mounts" and its operations persist/config (BS_MOUNTS) and window.*, sectors.*
// (BS_MEDIA) at the places the base gave them (libtab.h). The kernel reaches it only through the functions below (names with mx_): an application built without it has no slot to mount, nothing stored or to write
// back for a medium, no config to save or load, and the F1 Home of such a core has the core's tasks and no media row (the record has none: the block is taken when it has).
// What stays the kernel's: the record types (winrec.h, secrec.h, mediarec.h), where the configs are and the start with one (configstart.cc), the home folder (home.cc).
#ifndef COREAPP_MEDIAAPI_H
#define COREAPP_MEDIAAPI_H

#include <stdint.h>
#include "ctx.h"
#include "libtab.h"

class BootUi;

#define MEDIA_API_NAME "media"

struct MediaApi {
    uint32_t size;                                                                       // sizeof(MediaApi), the table's first word (libslot.h)
    void (*clear)(CoreCtx *c);                                                           // the engines of a run are made (engines_of): no slot holds anything of an earlier run (it was Engines' value-initialisation)
    void (*restore)(CoreCtx *c, BootUi *ui);                                             // the start: the stored mounts go in (item on); mounts_ready
    int (*op_gate)(CoreCtx *c, const char *op, char *msg, int msglen);                   // CoreCtx::op_gate: a slot-changing operation is refused while the menu's config job waits
    void (*pass)(CoreCtx *c);                                                            // writeback.poll: the slots a library notified are stored; a dropped job is ended
    void (*engine_changed)(CoreCtx *c, int n);                                           // CoreCtx::mount_changed: slot n of the core's own engine changed
    int (*unit_source)(CoreCtx *c, const char *slot, char *buf, int n);                  // ctx.media_source for the window drives and the sector units
    bool (*poll)(CoreCtx *c);                                                            // media.poll's share: the sector mailbox, the dirty log, the idle sync; true: call again at once
    bool (*pending)(CoreCtx *c);                                                         // a window drive or a sector unit holds what its file does not have
    bool (*flush_windows)(CoreCtx *c, char *msg, int msglen);                            // every window drive's marked tracks to its file (T180 D4): false with the first reason in msg
    bool (*sync_sectors)(CoreCtx *c, char *msg, int msglen);                             // every sector unit on its medium (a folder disk completely)
    void (*reannounce)(CoreCtx *c);                                                      // every mounted image is announced to the core again (after a machine hold)
    int32_t (*config_token)(CoreCtx *c);                                                 // MenuCtl: the token of a new config job (config.load_job takes only the newest)
    void (*config_abandon)(CoreCtx *c);                                                  // MenuCtl: the job ended without its last call
    void (*job_begin)(const char *op, const OpBind *bind, int nbind, const char *file, int32_t ask);   // MenuCtl: a file action's job from its start ...
    void (*job_loading)(void);                                                           // ... its first call answered `more` ...
    bool (*job_dropped)(void);                                                           // ... the base cancelled it (the menu closed) ...
    void (*job_end)(void);                                                               // ... its end
    bool (*keep)(CoreCtx *c, bool on, char *msg, int msglen);                            // T366 D5: what is in the slots is noted for the start that follows (on), or the note is dropped
};

// The table of the block, null in an application without it (mediax.cc).
const MediaApi *media_api(void);

// What several places of the kernel ask; each is "nothing to do" in an application without the block (mediax.cc).
void mx_clear(CoreCtx *c);
void mx_restore(CoreCtx *c, BootUi *ui);
void mx_pass(CoreCtx *c);
bool mx_poll(CoreCtx *c);                                          // false
bool mx_pending(CoreCtx *c);                                       // false
bool mx_flush_windows(CoreCtx *c, char *msg, int msglen);          // true: nothing to write
bool mx_sync_sectors(CoreCtx *c, char *msg, int msglen);           // true
void mx_reannounce(CoreCtx *c);
int32_t mx_config_token(CoreCtx *c);                               // 0
void mx_config_abandon(CoreCtx *c);
void mx_job_begin(const char *op, const OpBind *bind, int nbind, const char *file, int32_t ask);
void mx_job_loading(void);
bool mx_job_dropped(void);                                         // false
void mx_job_end(void);
bool mx_keep(CoreCtx *c, bool on, char *msg, int msglen);          // true: nothing is mounted

#endif
