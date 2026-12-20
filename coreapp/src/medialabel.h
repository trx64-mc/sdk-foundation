// The name a media slot shows. A name with {Setting key} in it takes that setting's current value text ("Drive {Drive Bus ID}" shows "Drive 8"); a name
// without braces, a brace without its closing one, a key no setting has and a text setting stay as written (T292 D1). The slot's internal name
// (MountSlots::names, the state and REST keys) is never this one.
#ifndef COREAPP_MEDIALABEL_H
#define COREAPP_MEDIALABEL_H
#include <stdio.h>
#include <string.h>
#include "ctx.h"
#include "settings.h"

static inline void media_label(const CoreCtx *c, const MediaSlot &m, char *out, size_t n)
{
    size_t o = 0;
    for (const char *p = m.name ? m.name : ""; *p && o + 1 < n;) {
        const char *close = *p == '{' ? strchr(p, '}') : 0;
        int i = -1;
        if (close && c && c->settings && close - p - 1 < 63) {
            char key[64];
            memcpy(key, p + 1, (size_t)(close - p - 1));
            key[close - p - 1] = 0;
            i = c->settings->find(key);
        }
        if (i < 0 || c->settings->item(i).kind) {
            out[o++] = *p++;
            continue;
        }
        o += (size_t)snprintf(out + o, n - o, "%s", c->settings->label(i));
        if (o >= n) {
            o = n - 1;
        }
        p = close + 1;
    }
    out[o] = 0;
}

// T292 D3: the status after a file action names the slot it fills. The slot is the one whose `mount` or `replace` label is the action's label, or the
// action's label up to a space ("Mount Disk" for "Mount Disk Read Only"); exactly one slot, and its name follows a setting (D1), else none. Writes "<label> to <shown name>" (a trailing ':' of the
// name dropped); a label that already holds the shown name ("Mount D1:", "Mount DF0") or no such slot leaves "<label>" as it is.
static inline void media_action_label(const CoreCtx *c, const char *label, char *out, size_t n)
{
    snprintf(out, n, "%s", label ? label : "");
    if (!c || !c->desc || !label) {
        return;
    }
    const MediaSlot *hit = 0;
    int nhit = 0;
    for (int i = 0; i < c->desc->nmedia; i++) {
        const MediaSlot &m = c->desc->media[i];
        bool is = false;
        for (int k = 0; k < 2; k++) {
            const char *t = k ? m.replace : m.mount;
            size_t tl = t ? strlen(t) : 0;
            if (tl && !strncmp(label, t, tl) && (label[tl] == 0 || label[tl] == ' ')) {
                is = true;
            }
        }
        if (is) {
            hit = &m;
            nhit++;
        }
    }
    if (nhit != 1 || !hit->name || !strchr(hit->name, '{')) {
        return;                                          // only a name that follows a setting ("Drive {Drive Bus ID}"): "Insert tape", "Run" stay as they are
    }
    char nm[80];
    media_label(c, *hit, nm, sizeof(nm));
    size_t l = strlen(nm);
    if (l && nm[l - 1] == ':') {
        nm[--l] = 0;
    }
    if (!l || strstr(label, nm)) {
        return;
    }
    snprintf(out, n, "%s to %s", label, nm);
}

#endif
