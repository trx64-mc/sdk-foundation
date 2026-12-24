#include "bootcfg.h"
#include <string.h>
#include <stdlib.h>
#include <stdio.h>

void bootcfg_init(BootCfg *c, int cap)
{
    if (cap < 1 || cap > BOOT_MAX) {
        cap = BOOT_MAX;
    }
    memset(c, 0, offsetof(BootCfg, e) + (size_t)cap * sizeof(BootEntry));      // a BootCfg of `cap` entries is that long: the rest of the array is not touched
    c->cap = cap;
    c->boot = BOOT_AUTO;
    c->vid_sys = -1;
    c->vid_hdmi = -1;
    c->vid_av = 1;
    c->def = -1;
}

static void copy(char *dst, int dl, const char *src, int n)
{
    if (n > dl - 1) {
        n = dl - 1;
    }
    memcpy(dst, src, n);
    dst[n] = 0;
}

// T358 review F4 (D16): a path that does not fit is refused or dropped whole, never cut: a path cut short names another file (or none) and the entry would start the wrong core
static bool fits(int n, int dl) { return n < dl; }
bool bootcfg_path_fits(const char *path) { return path && fits((int)strlen(path), (int)sizeof(((BootEntry *)0)->path)); }

// One `core=` line (p points at it, l bytes without the line end) into the list; a line that does not fit or is not whole is dropped.
static void core_line(BootCfg *c, const char *p, int l)
{
    if (c->n >= bootcfg_cap(c)) {
        return;
    }
    const char *a = p + 5, *end = p + l;
    const char *b1 = (const char *)memchr(a, '|', end - a);
    const char *b2 = b1 ? (const char *)memchr(b1 + 1, '|', end - b1 - 1) : 0;
    const char *b3 = b2 ? (const char *)memchr(b2 + 1, '|', end - b2 - 1) : 0;
    const char *b4 = b3 ? (const char *)memchr(b3 + 1, '|', end - b3 - 1) : 0;
    const char *b5 = b4 ? (const char *)memchr(b4 + 1, '|', end - b4 - 1) : 0;
    const char *b6 = b5 ? (const char *)memchr(b5 + 1, '|', end - b5 - 1) : 0;
    if (b1 && b2 && fits((int)(b1 - a), (int)sizeof(c->e[0].path))) {
        BootEntry *be = &c->e[c->n++];
        copy(be->path, sizeof(be->path), a, b1 - a);
        copy(be->name, sizeof(be->name), b1 + 1, b2 - b1 - 1);
        copy(be->hash, sizeof(be->hash), b2 + 1, (b3 ? b3 : end) - b2 - 1);
        be->size = b3 ? (unsigned)strtoul(b3 + 1, 0, 10) : 0;
        be->mtime = b4 ? (unsigned)strtoul(b4 + 1, 0, 10) : 0;      // absent = an entry from before the start check (T101 S10)
        be->hdr = b5 ? (unsigned)strtoul(b5 + 1, 0, 16) : 0;
        be->defcfg[0] = 0;
        if (b6) {
            char nm[CONFIG_NAME_MAX + 2];
            copy(nm, sizeof(nm), b6 + 1, end - b6 - 1);
            if (config_name_ok(nm)) {
                strcpy(be->defcfg, nm);
            }
        }
    }
}

void bootcfg_parse(BootCfg *c, const char *text, int cap)
{
    bootcfg_init(c, cap);
    int direct = 1;                                  // the old default of a file with no direct= line
    const char *p = text;
    while (*p) {
        const char *e = strchr(p, '\n');
        int len = e ? (int)(e - p) : (int)strlen(p);
        int l = len;
        while (l > 0 && (p[l - 1] == '\r' || p[l - 1] == ' ')) {
            l--;
        }
        if (l > 0 && p[0] != '#') {
            if (!strncmp(p, "direct=", 7)) {
                direct = atoi(p + 7) != 0;
            } else if (!strncmp(p, "video=", 6)) {
                const char *v = p + 6;
                int sys = atoi(v);
                const char *comma = strchr(v, ',');
                int hdmi = comma ? atoi(comma + 1) : -1;
                c->vid_sys = (sys < 0 || sys > 5) ? -1 : sys;
                c->vid_hdmi = (hdmi < 0 || hdmi >= 6) ? -1 : hdmi;
                const char *comma2 = comma ? strchr(comma + 1, ',') : 0;
                c->vid_av = bootcfg_av_field(comma2);
                const char *comma3 = comma2 ? strchr(comma2 + 1, ',') : 0;
                c->vid_avcol = bootcfg_avcol_field(comma3);
            } else if (!strncmp(p, "lib_attempt=", 12)) {
                // T358 D10: an older core application wrote the crash guard's mark here; it lives in the core's folder now. The line is read and dropped, so the host's next save leaves it out.
            } else if (!strncmp(p, "default=", 8)) {
                c->def = atoi(p + 8);
            } else if (!strncmp(p, "core=", 5)) {
                core_line(c, p, l);
            }
        }
        if (!e) {
            break;
        }
        p = e + 1;
    }
    if (c->def >= c->n) {
        c->def = -1;
    }
    c->boot = direct ? BOOT_AUTO : BOOT_MENU;        // T290 D8: boot.cfg knows only this; bootstate_apply adds Last and the record. countdown= and autostart_s= are not read any more
}

void bootcfg_parse_list(BootCfg *c, const char *text)
{
    c->n = 0;
    c->def = -1;
    const char *p = text;
    while (*p) {
        const char *e = strchr(p, '\n');
        int l = e ? (int)(e - p) : (int)strlen(p);
        while (l > 0 && (p[l - 1] == '\r' || p[l - 1] == ' ')) {
            l--;
        }
        if (l > 0 && p[0] != '#') {
            if (!strncmp(p, "default=", 8)) {
                c->def = atoi(p + 8);
            } else if (!strncmp(p, "core=", 5)) {
                core_line(c, p, l);
            }
        }
        if (!e) {
            break;
        }
        p = e + 1;
    }
    if (c->def >= c->n) {
        c->def = -1;
    }
}

// boot.cfg's settings; `def` is the default= line's value
static int format_settings(const BootCfg *c, int def, char *out, int max)
{
    // T265 D9: the A/V field is written only when it is not RGB (`,0` off, `,2` S-Video, T259 P5); RGB on is the default, so a file without it stays byte for byte the old one
    // T259 D32: the colour system is the field after it, written only when it is not Auto (and then the A/V field is written too, RGB as `,1`)
    char av[8] = "";
    int col = c->vid_avcol == 1 || c->vid_avcol == 2 ? c->vid_avcol : 0;
    if (c->vid_av != 1 || col) {
        snprintf(av, sizeof(av), ",%d", c->vid_av < 0 ? 0 : c->vid_av > 2 ? 0 : c->vid_av);
        if (col) {
            snprintf(av + 2, sizeof(av) - 2, ",%d", col);
        }
    }
    int n = snprintf(out, max, "# TRX64 boot menu\ncountdown=0\ndirect=%d\ndefault=%d\nvideo=%d,%d%s\n",
                     c->boot == BOOT_MENU ? 0 : 1, def, c->vid_sys, c->vid_hdmi, av);
    return n;
}

static int format_cores(const BootCfg *c, char *out, int max, int n)
{
    for (int i = 0; i < c->n && n >= 0 && n < max; i++) {
        n += snprintf(out + n, max - n, "core=%s|%s|%s|%u|%u|%08x", c->e[i].path, c->e[i].name, c->e[i].hash, c->e[i].size,
                       c->e[i].mtime, c->e[i].hdr);
        if (n >= 0 && n < max && c->e[i].defcfg[0]) {
            n += snprintf(out + n, max - n, "|%s", c->e[i].defcfg);
        }
        if (n >= 0 && n < max) {
            n += snprintf(out + n, max - n, "\n");
        }
    }
    return (n < 0 || n >= max) ? -1 : n;
}

int bootcfg_format(const BootCfg *c, char *out, int max)
{
    return format_cores(c, out, max, format_settings(c, c->def, out, max));
}

int bootcfg_format_settings(const BootCfg *c, char *out, int max)
{
    int n = format_settings(c, -1, out, max);
    return (n < 0 || n >= max) ? -1 : n;
}

int bootcfg_format_list(const BootCfg *c, char *out, int max)
{
    int n = snprintf(out, max, "# TRX64 boot menu list\ndefault=%d\n", c->def);
    n = format_cores(c, out, max, n);
    if (n < 0) {
        return -1;
    }
    n += snprintf(out + n, max - n, "end=%d\n", c->n);
    return n >= max ? -1 : n;
}

bool bootcfg_list_complete(const char *text, int *n)
{
    int cores = 0, end = -1;
    bool last_is_end = false;
    const char *p = text;
    while (*p) {
        const char *e = strchr(p, '\n');
        int l = e ? (int)(e - p) : (int)strlen(p);
        while (l > 0 && (p[l - 1] == '\r' || p[l - 1] == ' ')) {
            l--;
        }
        if (l > 0 && p[0] != '#') {
            last_is_end = !strncmp(p, "end=", 4);
            if (last_is_end) {
                end = atoi(p + 4);
            } else if (!strncmp(p, "core=", 5)) {
                cores++;
            }
        }
        if (!e) {
            break;
        }
        p = e + 1;
    }
    if (n) {
        *n = cores;
    }
    return last_is_end && end == cores;
}

int bootstate_format(const BootCfg *c, char *out, int max, bool with_last)
{
    int n = snprintf(out, max, "boot=%s\n", c->boot == BOOT_LAST ? "last" : c->boot == BOOT_MENU ? "menu" : "auto");
    if (with_last && c->last_path[0] && n >= 0 && n < max) {
        n += snprintf(out + n, max - n, "last=%s|%s\n", c->last_path, c->last_cfg);
    }
    return (n < 0 || n >= max) ? -1 : n;
}

void bootstate_apply(BootCfg *c, const char *text)
{
    int boot = -1;
    const char *p = text;
    while (*p) {
        const char *e = strchr(p, '\n');
        int len = e ? (int)(e - p) : (int)strlen(p);
        int l = len;
        while (l > 0 && (p[l - 1] == '\r' || p[l - 1] == ' ')) {
            l--;
        }
        if (!strncmp(p, "boot=", 5)) {
            boot = !strncmp(p + 5, "auto", 4) ? BOOT_AUTO : !strncmp(p + 5, "last", 4) ? BOOT_LAST : !strncmp(p + 5, "menu", 4) ? BOOT_MENU : -1;
        } else if (!strncmp(p, "last=", 5)) {
            const char *a = p + 5, *end = p + l;
            const char *bar = (const char *)memchr(a, '|', end - a);
            if (bar && fits((int)(bar - a), (int)sizeof(c->last_path))) {
                copy(c->last_path, sizeof(c->last_path), a, bar - a);
                char nm[CONFIG_NAME_MAX + 2];
                copy(nm, sizeof(nm), bar + 1, end - bar - 1);
                c->last_cfg[0] = 0;
                if (!nm[0] || config_name_ok(nm)) {
                    strcpy(c->last_cfg, nm);
                }
            }
        }
        if (!e) {
            break;
        }
        p = e + 1;
    }
    if (boot >= 0 && (boot == BOOT_MENU) == (c->boot == BOOT_MENU)) {
        c->boot = boot;
    }
}

bool bootcfg_add(BootCfg *c, const char *name, const char *path, const char *hash, unsigned size, unsigned mtime, unsigned hdr)
{
    for (int i = 0; i < c->n; i++) {
        if (!strcmp(c->e[i].path, path)) {           // the same bundle again: refresh its hash; the name stays (the person names entries, T198 D17)
            copy(c->e[i].hash, sizeof(c->e[i].hash), hash, strlen(hash));
            c->e[i].size = size;
            c->e[i].mtime = mtime;
            c->e[i].hdr = hdr;
            return true;
        }
    }
    if (c->n >= bootcfg_cap(c) || strchr(path, '|') || strchr(name, '|') || strchr(name, '\n') || !bootcfg_path_fits(path)) {
        return false;
    }
    BootEntry *b = &c->e[c->n++];
    copy(b->name, sizeof(b->name), name, strlen(name));
    copy(b->path, sizeof(b->path), path, strlen(path));
    copy(b->hash, sizeof(b->hash), hash, strlen(hash));
    b->size = size;
    b->mtime = mtime;
    b->hdr = hdr;
    b->defcfg[0] = 0;
    if (c->def < 0) {
        c->def = c->n - 1;
    }
    return true;
}

bool bootcfg_set_defcfg(BootCfg *c, int i, const char *name)
{
    if (i < 0 || i >= c->n || !name || (name[0] && !config_name_ok(name))) {
        return false;
    }
    strcpy(c->e[i].defcfg, name);
    return true;
}

void bootcfg_remove(BootCfg *c, int i)
{
    if (i < 0 || i >= c->n) {
        return;
    }
    for (int k = i; k + 1 < c->n; k++) {
        c->e[k] = c->e[k + 1];
    }
    c->n--;
    if (c->def == i) {
        c->def = c->n ? 0 : -1;
    } else if (c->def > i) {
        c->def--;
    }
}

void bootcfg_move(BootCfg *c, int i, int dir)
{
    int j = i + dir;
    if (i < 0 || i >= c->n || j < 0 || j >= c->n) {
        return;
    }
    BootEntry t = c->e[i];
    c->e[i] = c->e[j];
    c->e[j] = t;
    if (c->def == i) {
        c->def = j;
    } else if (c->def == j) {
        c->def = i;
    }
}

bool bootcfg_rename(BootCfg *c, int i, const char *name)
{
    if (i < 0 || i >= c->n || !name) {
        return false;
    }
    size_t l = strlen(name);
    bool blank = true;
    for (size_t k = 0; k < l; k++) {
        if (name[k] == '|' || name[k] == '\n' || name[k] == '\r') {
            return false;
        }
        if (name[k] != ' ') {
            blank = false;
        }
    }
    if (blank || l > BOOT_NAME_MAX) {
        return false;
    }
    copy(c->e[i].name, sizeof(c->e[i].name), name, l);
    return true;
}

bool bootcfg_set_boot(BootCfg *c, int boot)
{
    if (boot < 0 || boot >= BOOT_BEHAVIOURS) {
        return false;
    }
    c->boot = boot;
    return true;
}

bool bootcfg_set_last(BootCfg *c, const char *path, const char *cfgname)
{
    if (!path || !path[0] || strchr(path, '|') || strchr(path, '\n') || strlen(path) >= sizeof(c->last_path)) {
        return false;
    }
    if (!cfgname) {
        cfgname = "";
    }
    if (strlen(cfgname) > CONFIG_NAME_MAX || strchr(cfgname, '|') || strchr(cfgname, '\n')) {
        return false;
    }
    bool is_entry = false;
    for (int i = 0; i < c->n; i++) {
        if (!strcmp(c->e[i].path, path)) {
            is_entry = true;
            break;
        }
    }
    if (!is_entry || (!strcmp(c->last_path, path) && !strcmp(c->last_cfg, cfgname))) {
        return false;
    }
    strcpy(c->last_path, path);
    strncpy(c->last_cfg, cfgname, sizeof(c->last_cfg) - 1);
    c->last_cfg[sizeof(c->last_cfg) - 1] = 0;
    return true;
}

int bootcfg_last_index(const BootCfg *c)
{
    if (!c->last_path[0]) {
        return -1;
    }
    for (int i = 0; i < c->n; i++) {
        if (!strcmp(c->e[i].path, c->last_path)) {
            return i;
        }
    }
    return -1;
}
