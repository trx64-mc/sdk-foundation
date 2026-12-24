// The core application's side of the player (coretour.h, T299).
#include "coretour.h"
#include "ctx.h"
#include "corefolder.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace {

bool is_fkey(const char *s, const char **rest)
{
    if (s[0] != 'F' || s[1] < '1' || s[1] > '8') {
        return false;
    }
    *rest = s + 2;
    return true;
}

bool intent_ok(const char *name, char *why, int whylen)
{
    static const char *const plain[] = { "area", "tab", "move", "page", "right" };
    for (unsigned i = 0; i < sizeof(plain) / sizeof(plain[0]); i++) {
        if (!strcmp(name, plain[i])) {
            return true;
        }
    }
    if ((!strncmp(name, "area:", 5) || !strncmp(name, "tab:", 4))) {
        const char *d = strchr(name, ':') + 1;
        if (d[0] >= '1' && d[0] <= '8' && !d[1]) {
            return true;
        }
    }
    snprintf(why, whylen, "is no tour key (area, tab, move, page, right)");
    return false;
}

bool go_ok(const char *name, char *why, int whylen)
{
    const char *rest;
    if (is_fkey(name, &rest) && (!rest[0] || (rest[0] == '/' && rest[1]))) {
        return true;
    }
    snprintf(why, whylen, "is not a place of the core's menu (F1 .. F8, F<n>/<tab id>)");
    return false;
}

bool anchor_ok(const char *kind, const char *name, char *why, int whylen)
{
    const char *rest;
    if ((!strcmp(kind, "item") || !strcmp(kind, "tab")) && name[0]) {
        return true;
    }
    if (!strcmp(kind, "nav") && is_fkey(name, &rest) && !rest[0]) {
        return true;
    }
    if (!strcmp(kind, "row") && (!strcmp(name, "sel") || (name[0] == '#' && atoi(name + 1) > 0))) {
        return true;
    }
    if ((!strcmp(kind, "title") || !strcmp(kind, "status")) && !name[0]) {
        return true;
    }
    snprintf(why, whylen, "is not an anchor of the core's menu");
    return false;
}

const TourApp g_app = { TOUR_TYPES_CORE, "info, mark, do", intent_ok, go_ok, anchor_ok };

struct Ld {
    CoreCtx *c;
    const char *from;
};

// The card's copy beside the .cor (the core's folder), else the .cor's record 8. -1 none, -2 there but not readable; a file longer than cap gives cap (tour_read: "longer")
int load(void *ctx, const char *name, char *buf, int cap)
{
    Ld *l = (Ld *)ctx;
    char dir[200], path[300];
    if (l->c->fs && corefolder_dir(l->c->cor_path, dir, sizeof(dir)) && snprintf(path, sizeof(path), "%s/%s", dir, name) < (int)sizeof(path)) {
        uint64_t sz = 0;
        bool d = false;
        if (l->c->fs->stat(path, &sz, &d) && !d) {
            l->from = "card";
            if (sz > (uint64_t)cap) {
                return cap;
            }
            const int n = l->c->fs->load(path, buf, (uint32_t)cap);
            return n < 0 ? -2 : n;
        }
    }
    const int n = l->c->cor_file ? l->c->cor_file(l->c, name, (uint8_t *)buf, (uint32_t)cap) : -1;
    if (n >= 0 || n == -2) {
        l->from = "cor";
    }
    return n == -2 ? cap : n;                                   // too long or a damaged record: refused as longer than a tour may be
}

}  // namespace

const TourApp &coretour_app(void) { return g_app; }

int coretour_read(CoreCtx *c, TourFlow *out, char *why, int whylen, const char **from)
{
    Ld l = { c, "" };
    const int r = tour_read(load, &l, CORETOUR_FILE, g_app, out, why, whylen);
    if (from) {
        *from = l.from;
    }
    return r;
}

bool coretour_exists(CoreCtx *c)
{
    char dir[200], path[300];
    uint64_t sz = 0;
    bool d = false;
    if (c->fs && corefolder_dir(c->cor_path, dir, sizeof(dir)) && snprintf(path, sizeof(path), "%s/%s", dir, CORETOUR_FILE) < (int)sizeof(path) && c->fs->stat(path, &sz, &d) && !d) {
        return true;
    }
    char *b = (char *)malloc(TOUR_FILE_MAX + 1);
    const int n = b && c->cor_file ? c->cor_file(c, CORETOUR_FILE, (uint8_t *)b, TOUR_FILE_MAX + 1) : -1;
    free(b);
    return n >= 0;
}

bool coretour_first_start(CoreCtx *c)
{
    const char *sp = c && c->fs ? ctx_settings_path(c) : 0;
    uint64_t sz = 0;
    bool d = false;
    if (!sp || !sp[0] || c->fs->stat(sp, &sz, &d)) {
        return false;
    }
    char par[HANDOVER_PATH_MAX];                                // CoreFs has no error codes: a folder of the path that can be listed says the medium answered
    snprintf(par, sizeof(par), "%s", sp);
    for (char *sl = strrchr(par, '/'); sl && sl != par; sl = strrchr(par, '/')) {
        *sl = 0;
        FsEntry e[1];
        if (c->fs->list(par, e, 1) >= 0) {
            return true;                                        // the file, or a folder above it, is not there: no settings were ever written
        }
        if (c->fs->stat(par, &sz, &d)) {
            return false;                                       // the folder is there but cannot be listed: no answer, no first start
        }
    }
    return false;                                               // only an absent folder sends the walk one folder up
}
