#include "volume.h"
#include "menubuild.h"
#include "ops.h"
#include "ops_glue.h"
#include "settings.h"
#include "regset.h"
#include "drvtab.h"
#include <stdio.h>
#include <string.h>
#include <strings.h>

uint8_t volume_byte(int step)
{
    if (step < 0) step = 0;
    if (step > VOLUME_STEPS - 1) step = VOLUME_STEPS - 1;
    int v = (step * 5 * 128 + 50) / 100;                   // round(percent * 1.28)
    return (uint8_t)(v > 255 ? 255 : v);
}

const char *volume_extend(const CoreDesc *d, CoreDesc *out, Setting *store)
{
    *out = *d;
#ifndef DRV_HAS_audio_master
    return 0;                                              // T239.3 D36: the TOML A of this link has no master volume byte; the base offers no Volume row
#endif
    if (d->own_volume) {
        return 0;
    }
    for (int i = 0; i < d->nsettings; i++) {
        if (!strcasecmp(d->settings[i].key, VOLUME_KEY)) {
            return 0;                                      // the core declares its own Volume item (a register of its own)
        }
    }
    const BaseRow *row = menu_base_row(VOLUME_OP, VOLUME_KEY);        // the row (values, default) is the base UI TOML's
    if (!row || row->nvalues != VOLUME_STEPS || row->def != VOLUME_DEFAULT) {
        return "settings: the base UI TOML has no Volume row that fits the volume steps";
    }
    if (d->nsettings + 1 > SETTINGS_MAX) {
        return "settings: no room for the Volume item the application adds";
    }
    if (store != d->settings) {
        for (int i = 0; i < d->nsettings; i++) {
            store[i] = d->settings[i];
        }
    }
    menu_base_setting(store[d->nsettings], *row);
    out->settings = store;
    out->nsettings = d->nsettings + 1;
    return 0;
}

bool volume_is_generic(const Setting &s)
{
    return s.apply && !strcmp(s.apply, VOLUME_OP);
}

static int op_volume(CoreCtx *c, const OpArgs &a, OpOut &)
{
    c->io->master_volume(volume_byte(a.i(0)));
    return OPE_OK;
}
static const ArgSpec volume_args[] = { ARG_INT("value", 0, VOLUME_STEPS - 1) };

// T160 / T192.3 leak 7: one step of the core's "Volume" setting (VOLUME_KEY with a register binding, or the application's own item), clamped at both ends. The key table
// (menukeytab.cc: '{' '+' up, '}' '_' '-' down) calls it with the step; the answer's text is the line the menu shows ("Volume 105%"). A core that has no such setting answers
// "unsupported" and the key goes on to the next row (a node's own letter may have '+').
static int op_change(CoreCtx *c, const OpArgs &a, OpOut &o)
{
    if (!c->desc || !c->settings) {
        return OPE_UNSUPPORTED;
    }
    int i = c->settings->find(VOLUME_KEY);
    if (i < 0 || !(c->desc->settings[i].bind || volume_is_generic(c->desc->settings[i]))) {
        return OPE_UNSUPPORTED;
    }
    const Setting &s = c->desc->settings[i];
    int v = c->settings->value(i) + a.i(0);
    if (v < 0) v = 0;
    if (v > s.nvalues - 1) v = s.nvalues - 1;
    if (v != c->settings->value(i)) {
        OpIn in[2] = { in_str("key", s.key), in_str("value", s.values[v]) };
        OpResult r;
        if (ops_call(c, "settings.set", in, 2, &r) != 0) {
            snprintf(o.msg, o.msglen, "%s", r.msg);
            return OPE_FAILED;
        }
    }
    snprintf(o.msg, o.msglen, "Volume %s%s", s.values[v], v == 0 ? " (silent)" : v == s.nvalues - 1 ? " (maximum)" : "");
    return OPE_OK;
}
static const ArgSpec change_args[] = { ARG_INT("value", -2, 2) };

void volume_register(OpRegistry &r)
{
    r.add_op(VOLUME_OP, volume_args, 1, op_volume);
    r.add_op("volume.change", change_args, 1, op_change);
}

// T335 D3: a freeze mutes the core's Volume and the end of the freeze puts the stored value back. The register is written, the setting never: nothing is stored for the mute, so a crash during the
// freeze leaves the stored value as the person set it, and the next start applies that. Three kinds of Volume item, as above: the base's own (the host's master volume byte), a register
// the core binds (the byte of the register is the OR of every setting bound to it: the item's part is the one that goes to its lowest value), and a core's own operation (its first value).
static bool g_muted;

bool volume_muted()
{
    return g_muted;
}

void volume_freeze(CoreCtx *c, bool mute)
{
    if (mute == g_muted) {
        return;
    }
    g_muted = mute;
    const int i = c->settings && c->desc ? c->settings->find(VOLUME_KEY) : -1;
    if (i < 0 || !c->io) {
        return;
    }
    const Setting &s = c->desc->settings[i];
    if (volume_is_generic(s)) {
        c->io->master_volume(mute ? 0 : volume_byte(c->settings->value(i)));
    } else if (s.bind) {
        if (!mute) {
            regset_commit(c, s.bind->reg);
            return;
        }
        uint8_t v = 0;
        for (int k = 0; k < c->desc->nsettings; k++) {
            const Setting &o = c->desc->settings[k];
            if (k != i && o.bind && o.bind->reg == s.bind->reg) {
                v |= regset_part(c, k);
            }
        }
        const unsigned lowest = s.bind->bytes ? s.bind->bytes[0] : 0u;
        v |= (uint8_t)((lowest & s.bind->mask) << s.bind->shift);
        c->io->wr(s.bind->reg, v);
    } else if (s.apply) {
        if (mute) {
            ops_set(c, s.apply, s.base);
        } else {
            regset_apply_setting(c, i);
        }
    }
}
