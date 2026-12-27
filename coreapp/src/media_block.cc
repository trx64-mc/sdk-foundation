// The media block (T354 step 2): the window drives (DF0..DF3), the sector units (HD0..HD2, the Next's SD, folder disks), the mounts kept across a restart ("Persist medium mounts") and the configs that hold them
// with the settings. The kernel names none of it: it asks the table "media" (mediaapi.h) and the block puts its row and its operations at the places the base gave them (libtab.h BS_MEDIA, BS_MOUNTS).
// Taken by a core that USES it: its record has [mount], [[media]], [window_media] or [sector_media], names a window.*, sectors.* or config.* operation, or a source of the core includes mediamounts.h, winslot.h or sectors.h.
#include "mediaapi.h"
#include "mediamounts.h"
#include "engines.h"
#include "ops.h"
#include <stdio.h>
#include <string.h>

// ---- the table's functions that are not one of the block's own
static void media_clear(CoreCtx *)
{
    memset(&win_all(), 0, sizeof(WinState));                 // the engines of a run are made: the slots are empty, as the value-initialised Engines had them
    memset(&sec_all(), 0, sizeof(SecState));
}

static bool media_poll(CoreCtx *c)
{
    bool more = sec_service(c, 16) != 0;                     // the sector mailbox first (a disk is read sector after sector, so a pass that served any asks to be called again at once)
    win_service(c);                                          // then the dirty log and its flush policy
    sec_idle(c);                                             // then the idle sync
    return more;
}

static bool media_pending(CoreCtx *c) { return win_pending(c) || sec_pending(c); }
static bool media_flush_windows(CoreCtx *c, char *msg, int msglen) { return win_flush_all(c, msg, msglen); }
static bool media_sync_sectors(CoreCtx *c, char *msg, int msglen) { return sec_sync_all(c, msg, msglen); }

static void media_reannounce(CoreCtx *c)
{
    win_reannounce(c);
    sec_reannounce(c);
}

// ---- the operations of the window drives and the sector units (they were engines.cc's)
static int op_win_mount(CoreCtx *c, const OpArgs &a, OpOut &o) { return win_mount(c, a.i(1), a.s(0), o.msg, o.msglen) ? OPE_FAILED : OPE_OK; }
static int op_win_eject(CoreCtx *c, const OpArgs &a, OpOut &o) { return win_eject(c, a.i(0), o.msg, o.msglen) ? OPE_FAILED : OPE_OK; }
static int op_sec_mount(CoreCtx *c, const OpArgs &a, OpOut &o) { return sec_mount(c, a.i(1), a.s(0), o.msg, o.msglen) ? OPE_FAILED : OPE_OK; }
static int op_sec_eject(CoreCtx *c, const OpArgs &a, OpOut &o) { return sec_eject(c, a.i(0), o.msg, o.msglen) ? OPE_FAILED : OPE_OK; }
static int op_sec_mount_folder(CoreCtx *c, const OpArgs &a, OpOut &o) { return sec_mount_folder(c, a.i(1), a.s(0), o.msg, o.msglen) ? OPE_FAILED : OPE_OK; }

static const ArgSpec win_mount_args[] = { ARG_PATH("path"), ARG_INT("slot", 0, WIN_SLOTS_MAX - 1) };
static const ArgSpec win_eject_args[] = { ARG_INT("slot", 0, WIN_SLOTS_MAX - 1) };
static const ArgSpec sec_mount_args[] = { ARG_PATH("path"), ARG_INT("unit", 0, SEC_UNITS_MAX - 1) };
static const ArgSpec sec_folder_args[] = { ARG_STRING("path", 255), ARG_INT("unit", 0, SEC_UNITS_MAX - 1) };   // the menu's typed text: "<folder>/<GB>"
static const ArgSpec sec_eject_args[] = { ARG_INT("unit", 0, SEC_UNITS_MAX - 1) };

void media_base_ops(OpRegistry &r, int slot)
{
    if (slot == BS_MEDIA) {
        r.add_op("window.mount", win_mount_args, 2, op_win_mount);
        r.add_op("window.eject", win_eject_args, 1, op_win_eject);
        r.add_op("sectors.mount", sec_mount_args, 2, op_sec_mount);
        r.add_op("sectors.eject", sec_eject_args, 1, op_sec_eject);
        r.add_op("sectors.mount_folder", sec_folder_args, 2, op_sec_mount_folder);
        r.add_state("sectors.folder.offer", sec_folder_offer);
    } else if (slot == BS_MOUNTS) {
        mounts_register(r);                                   // media.persist_apply, config.save, config.load, config.load_job, the states config.count and config.active
    }
}

const char *media_extend(int slot, CoreDesc *d, Setting *store)
{
    return slot == BS_MOUNTS ? persist_extend(d, d, store) : 0;
}

static const MediaApi g_media = {
    sizeof(MediaApi),
    media_clear,
    mounts_restore,
    mounts_op_gate,
    mounts_pass,
    mounts_engine_changed,
    mounts_unit_source,
    media_poll,
    media_pending,
    media_flush_windows,
    media_sync_sectors,
    media_reannounce,
    config_job_token,
    config_load_abandon,
    action_job_begin,
    action_job_loading,
    action_job_dropped,
    action_job_end,
    mounts_keep,
};

const void *media_table(void)
{
    return &g_media;
}
