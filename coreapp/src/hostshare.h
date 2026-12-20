// T294 D7: the settings the host shares with the cores. A core setting named here takes the host's item as its default: the core application's host
// layer (HostCfgLayer, settings.h) reads it from host.cfg, below the core's own .cfg and above the record's default; the host's setup wizard sets the
// host's item. The two sides label the values differently, so each row maps them; a host value with no mapping gives the cores nothing.
// Header only: the host application (host_core_wiz.cc) and the core application (settings.cc) read the same table. No core names (D24).
#ifndef HOSTSHARE_H
#define HOSTSHARE_H

#include <strings.h>

#define HOSTSHARE_CFG_PATH "/Flash/trx/host.cfg"   // the host's settings (hostcfg.h HOSTCFG_DIR / HOSTCFG_FILE)
#define HOSTSHARE_CFG_MAX  8192                    // hostcfg.h HOSTCFG_MAX: the whole file
#define HOSTSHARE_VALUES   4

struct HostShareValue {
    const char *core;                              // the core's label ("PAL-60")
    const char *host;                              // the host item's label ("PAL 60 Hz", hostvideo_board.cc)
};
struct HostShare {
    const char *key;                               // the core setting
    const char *section, *item;                    // the host.cfg item
    HostShareValue v[HOSTSHARE_VALUES];
    int nv;
};

inline const HostShare *hostshare_table(int *n)
{
    static const HostShare t[] = {
        // the host's System (its picture's family, host.cfg [Video]) is the cores' System Mode
        { "System Mode", "Video", "System", { { "PAL", "PAL 50 Hz" }, { "NTSC", "NTSC 60 Hz" }, { "PAL-60", "PAL 60 Hz" }, { "NTSC-50", "NTSC 50 Hz" } }, 4 },
    };
    *n = (int)(sizeof(t) / sizeof(t[0]));
    return t;
}

// The row of the core setting `key`; null when the host shares no such setting.
inline const HostShare *hostshare_find(const char *key)
{
    int n;
    const HostShare *t = hostshare_table(&n);
    for (int i = 0; key && i < n; i++) {
        if (!strcasecmp(t[i].key, key)) {
            return &t[i];
        }
    }
    return 0;
}

// The core's label of the host's `host_label`; null when the row maps none.
inline const char *hostshare_core(const HostShare *s, const char *host_label)
{
    for (int i = 0; s && host_label && i < s->nv; i++) {
        if (!strcasecmp(s->v[i].host, host_label)) {
            return s->v[i].core;
        }
    }
    return 0;
}

// The host's label of the core's `core_value`; null when the row maps none.
inline const char *hostshare_host(const HostShare *s, const char *core_value)
{
    for (int i = 0; s && core_value && i < s->nv; i++) {
        if (!strcasecmp(s->v[i].core, core_value)) {
            return s->v[i].host;
        }
    }
    return 0;
}

#endif
