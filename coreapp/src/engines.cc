#include "engines.h"
#include "video.h"
#include "mouse_api.h"
#include "pad_api.h"
#include "libtab.h"
#include "mediaapi.h"
#include <stdio.h>
#include <string.h>

// The tables of the mouse and pad libraries (libtab.h): none in an app linked without them, and then there is no mouse and no pad.
static const MouseApi *mouse_lib(void)
{
    const MouseApi *a = (const MouseApi *)libtab_export(MOUSE_API_NAME, 1);
    return a && a->size >= sizeof(MouseApi) ? a : 0;
}

static const PadApi *pad_lib(void)
{
    const PadApi *a = (const PadApi *)libtab_export(PAD_API_NAME, 1);
    return a && a->size >= sizeof(PadApi) ? a : 0;
}

Engines *engines_of(CoreCtx *c)
{
    if (!c->eng) {
        c->eng = new Engines();                   // value-initialised: every slot empty, no list
        mx_clear(c);                              // the media block's slots the same (their state was in Engines)
        if (const MouseApi *m = mouse_lib()) {
            m->configure(c->desc ? c->desc->mouse : 0);
            m->reset();
        }
        rkx_configure(c->desc ? c->desc->rawkeys : 0);
    }
    return c->eng;
}

int media_writeback(CoreCtx *c, WbWhy why, char *msg, int msglen)
{
    msg[0] = 0;
    char m[200];
    int bad = 0;
    const CoreDesc *d = c->desc;
    MediaSaving saving(c, libtab_save_pending() || mx_pending(c) || (d && d->media_pending && d->media_pending(c)));
    if (libtab_save_flush(c, why, m, sizeof(m))) {
        snprintf(msg, msglen, "%s", m);
        bad++;
    }
    m[0] = 0;
    if (!mx_flush_windows(c, m, sizeof(m)) && !bad++) {
        snprintf(msg, msglen, "%s", m);
    }
    m[0] = 0;
    if (!mx_sync_sectors(c, m, sizeof(m)) && !bad++) {
        snprintf(msg, msglen, "%s", m);
    }
    m[0] = 0;
    if (d && d->media_flush && d->media_flush(c, m, sizeof(m)) && !bad++) {         // the core's own media engine (apple2, atari, cpc, drive, saves)
        snprintf(msg, msglen, "%s", m);
    }
    return bad ? 1 : 0;
}

void engines_before_hold(CoreCtx *c)
{
    if (!c->eng) {
        return;
    }
    mx_flush_windows(c, 0, 0);                    // a disk is consistent in its file before the machine starts over
    mx_sync_sectors(c, 0, 0);
}

void engines_after_hold(CoreCtx *c)
{
    if (!c->eng) {
        return;
    }
    mx_reannounce(c);
    rkx_reset();                              // the machine starts with no key down
}

// ---- the operations ----
// window.* and sectors.* are the media block's (media_block.cc, at BS_MEDIA)

// The service: the sector mailbox first (a disk is read sector after sector, so a pass that served any asks to be called again at once), then
// the dirty log and its flush policy, then the idle sync, then the mouse, then the USB keyboard's key events (rawkeys.h), then the picture window (fbwin.h).
bool engines_poll(CoreCtx *c)
{
    engines_of(c);
    bool more = mx_poll(c);                       // the media block's share: the sector mailbox, the dirty log, the idle sync
    if (const MouseApi *m = mouse_lib()) {
        m->pace(c);
    }
    rkx_pace(c);
    if (const PadApi *p = pad_lib()) {
        p->pace(c);
    }
    fbwin_poll(c);
    return more;
}

static int op_led_load(CoreCtx *c, const OpArgs &a, OpOut &) { ledload_set(c, a.i(0) == 0); return OPE_OK; }

static int op_mouse_sens(CoreCtx *, const OpArgs &a, OpOut &)
{
    if (const MouseApi *m = mouse_lib()) {
        m->set_sensitivity(a.i(0));
    }
    return OPE_OK;
}
static int op_mouse_accel(CoreCtx *, const OpArgs &a, OpOut &)
{
    if (const MouseApi *m = mouse_lib()) {
        m->set_acceleration(a.i(0));
    }
    return OPE_OK;
}

static int op_mouse_mode(CoreCtx *, const OpArgs &a, OpOut &)
{
    if (const MouseApi *m = mouse_lib()) {
        m->set_enabled(a.i(0));
    }
    return OPE_OK;
}

static int op_poll(CoreCtx *c, const OpArgs &, OpOut &o)
{
    o.more = engines_poll(c);
    return OPE_OK;
}

static const char *const led_values[] = { "On", "Off" };
static const ArgSpec led_args[] = { ARG_ENUM("value", led_values, 2) };
static const ArgSpec mouse_sens_args[] = { ARG_INT("value", 1, 16) };
static const char *const mouse_accel_values[] = { "Off", "Adaptive" };
static const ArgSpec mouse_accel_args[] = { ARG_ENUM("value", mouse_accel_values, 2) };
static const char *const mouse_mode_values[] = { "Port 1", "Port 2", "Off" };
static const ArgSpec mouse_mode_args[] = { ARG_ENUM("value", mouse_mode_values, 3) };

// T192.3 (the controller's "Return to host menu", menutree.cc FixedDef::pre_op): the media are written back first; one that cannot be written back keeps the core.
static int op_flush_for_core(CoreCtx *c, const OpArgs &, OpOut &o)
{
    if (media_writeback(c, WB_WHY_CORE, o.msg, o.msglen)) {
        return OPE_FAILED;
    }
    return OPE_OK;
}

void engines_register(OpRegistry &r)
{
    libtab_base_ops(r, BS_MEDIA);                 // window.*, sectors.* and the state sectors.folder.offer: the window drives and the sector units (the media block)
    libtab_base_ops(r, BS_ROMSET);                // romset.put: the chosen member of the ROM set into the window (the ROM block)
    r.add_op("led.load", led_args, 1, op_led_load);
    r.add_op("mouse.sens", mouse_sens_args, 1, op_mouse_sens);
    r.add_op("mouse.accel", mouse_accel_args, 1, op_mouse_accel);
    r.add_op("mouse.mode", mouse_mode_args, 1, op_mouse_mode);
    r.add_op("media.poll", 0, 0, op_poll);
    r.add_op("media.flush_for_core", 0, 0, op_flush_for_core);
}
