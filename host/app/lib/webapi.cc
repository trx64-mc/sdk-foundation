#include "webapi.h"
#include "svcjson.h"
#include <stdlib.h>
#include <string.h>
#include "netalloc.h"

static unsigned fnv(unsigned h, const char *s)
{
    for (; *s; s++) {
        h = (h ^ (unsigned char)*s) * 16777619u;
    }
    return (h ^ 0xFFu) * 16777619u;
}

static unsigned rev_head(int boot, int def, int n)
{
    unsigned h = 2166136261u;
    h = (h ^ (unsigned)boot) * 16777619u;
    h = (h ^ (unsigned)(def + 1)) * 16777619u;
    return (h ^ (unsigned)n) * 16777619u;
}

unsigned webapi_snap_rev(const WebSnapshot *s)
{
    unsigned h = rev_head(s->boot, s->def, s->n);
    for (int i = 0; i < s->n; i++) {
        h = fnv(fnv(fnv(h, s->name[i]), s->path[i]), s->state[i]);
        h = (h ^ ((unsigned)s->configs[i] * 2 + (s->startable[i] ? 1 : 0))) * 16777619u;
    }
    return h;
}

void webapi_make_id(int i, const char *path, char out[16])
{
    snprintf(out, 16, "e%d-%04x", i, fnv(2166136261u, path) & 0xFFFF);
}

void webapi_entry_id(const BootCfg *c, int i, char out[16]) { webapi_make_id(i, c->e[i].path, out); }

int webapi_find(const BootCfg *c, const char *id)
{
    if (!id || id[0] != 'e') {
        return -1;
    }
    int i = atoi(id + 1);
    if (i < 0 || i >= c->n) {
        return -1;
    }
    char want[16];
    webapi_entry_id(c, i, want);
    return strcmp(want, id) ? -1 : i;
}

bool webapi_path_ok(const char *path, char *out, int max)
{
    int n = (int)strlen(path);
    if (n < 1 || n > 200 || path[0] != '/' || n >= max) {
        return false;
    }
    for (int i = 0; i < n; i++) {
        if ((unsigned char)path[i] < 0x20 || path[i] == 0x7F || path[i] == '\\') {
            return false;
        }
        if (path[i] == '/' && i + 1 < n && path[i + 1] == '/') {
            return false;
        }
    }
    for (const char *p = path; *p; ) {                          // a segment of dots is no name
        const char *e = strchr(p + 1, '/');
        int len = (int)((e ? e : path + n) - p) - 1;
        if (len == 1 && p[1] == '.') return false;
        if (len == 2 && p[1] == '.' && p[2] == '.') return false;
        if (!e) break;
        p = e;
    }
    memcpy(out, path, n + 1);
    if (n > 1 && out[n - 1] == '/') {
        out[n - 1] = 0;
    }
    return true;
}

static const WebFs *g_fs;
void webapi_set_fs(const WebFs *fs) { g_fs = fs; }

static int fail(char *out, int cap, int *status, int code, const char *why)
{
    *status = code;
    int p = 0;
    return json_put(out, cap, &p, "{\"error\":%d,\"why\":", code) && json_put_string(out, cap, &p, why) && json_put(out, cap, &p, "}") ? p : -1;
}

const WebFs *webapi_fs(void) { return g_fs; }

bool webapi_put_entry(const WebSnapshot *s, int i, char *out, int cap, int *p)
{
    char id[16];
    webapi_make_id(i, s->path[i], id);
    const char *file = strrchr(s->path[i], '/');
    file = file ? file + 1 : s->path[i];
    return json_put(out, cap, p, "{\"id\":\"%s\",\"file\":", id) && json_put_string(out, cap, p, file) && json_put(out, cap, p, ",\"name\":") &&
           json_put_string(out, cap, p, s->name[i]) && json_put(out, cap, p, ",\"path\":") && json_put_string(out, cap, p, s->path[i]) &&
           json_put(out, cap, p, ",\"state\":") && json_put_string(out, cap, p, s->state[i][0] ? s->state[i] : "unknown") &&
           json_put(out, cap, p, ",\"startable\":%s,\"configs\":%d}", s->startable[i] ? "true" : "false", s->configs[i]);
}

bool webapi_put_volume(const char *name, char *out, int cap, int *p)
{
    char path[64];
    snprintf(path, sizeof(path), "/%s", name);
    return json_put(out, cap, p, "{\"name\":") && json_put_string(out, cap, p, name) && json_put(out, cap, p, ",\"path\":") && json_put_string(out, cap, p, path) && json_put(out, cap, p, "}");
}

bool webapi_put_file(const HostPageEntry &e, char *out, int cap, int *p)
{
    char sz[24];
    webapi_u64(sz, e.size);                                                            // the board's printf has no %llu
    return json_put(out, cap, p, "{\"n\":") && json_put_string(out, cap, p, e.name) && json_put(out, cap, p, ",\"dir\":%s,\"size\":%s}", e.dir ? "true" : "false", sz);
}

int webapi_menu(const WebSnapshot *s, char *out, int cap, int *status)
{
    int p = 0;
    char id[16];
    bool ok = json_put(out, cap, &p, "{\"rev\":%u,\"boot\":\"%s\",\"def\":", webapi_snap_rev(s), s->boot == BOOT_LAST ? "last" : s->boot == BOOT_MENU ? "menu" : "auto");
    if (s->def >= 0 && s->def < s->n) {
        webapi_make_id(s->def, s->path[s->def], id);
        ok = ok && json_put_string(out, cap, &p, id);
    } else {
        ok = ok && json_put(out, cap, &p, "\"\"");
    }
    ok = ok && json_put(out, cap, &p, ",\"entries\":[");
    for (int i = 0; ok && i < s->n; i++) {
        ok = json_put(out, cap, &p, "%s", i ? "," : "") && webapi_put_entry(s, i, out, cap, &p);
    }
    ok = ok && json_put(out, cap, &p, "]}");
    *status = 200;
    return ok ? p : -1;
}

int webapi_icon(const WebSnapshot *s, const char *query, uint8_t *out, uint32_t *tag)
{
    char id[16], want[16];
    if (!webapi_qfield(query, "id", id, sizeof(id)) || id[0] != 'e' || atoi(id + 1) < 0 || atoi(id + 1) >= s->n) {
        return -1;
    }
    const int i = atoi(id + 1);
    webapi_make_id(i, s->path[i], want);
    if (strcmp(id, want)) {
        return -1;
    }
    if (!g_fs || !g_fs->icon) {
        return -2;
    }
    return g_fs->icon(s->path[i], out, tag) ? 2048 : 0;
}

int webapi_model(const WebSnapshot *s, int kind, const char *query, char *out, int cap, int *status)
{
    char path[300];
    path[0] = 0;
    if (!g_fs || !g_fs->model) {
        return fail(out, cap, status, 503, "This host does not offer that.");
    }
    if (kind == 2) {                                              // a core file of the boot menu: the ROM needs are read from the file itself
        char id[16], want[16];
        const int i = webapi_qfield(query, "id", id, sizeof(id)) && id[0] == 'e' ? atoi(id + 1) : -1;
        if (i < 0 || i >= s->n) {
            return fail(out, cap, status, 404, "That entry is not in the list.");
        }
        webapi_make_id(i, s->path[i], want);
        if (strcmp(id, want)) {
            return fail(out, cap, status, 404, "That entry is not in the list any more.");
        }
        snprintf(path, sizeof(path), "%s", s->path[i]);
        query = path;
    }
    int n = 0;
    if (!g_fs->model(kind, query, out, cap, status, &n)) {
        return fail(out, cap, status, 503, "The board is busy; try again in a moment.");
    }
    return n;
}

int webapi_volumes(char *out, int cap, int *status)
{
    if (!g_fs) {
        return fail(out, cap, status, 503, "No files on this host.");
    }
    HostDirEntry *e = (HostDirEntry *)NET_ALLOC(32 * sizeof(HostDirEntry));
    if (!e) {
        return fail(out, cap, status, 503, "No memory.");
    }
    int n = g_fs->media(e, 32);
    int p = 0;
    bool ok = json_put(out, cap, &p, "{\"volumes\":[");
    for (int i = 0; ok && i < n; i++) {
        ok = json_put(out, cap, &p, "%s", i ? "," : "") && webapi_put_volume(e[i].name, out, cap, &p);
    }
    ok = ok && json_put(out, cap, &p, "]}");
    free(e);
    *status = 200;
    return ok ? p : -1;
}

bool webapi_qfield(const char *q, const char *key, char *out, int max)
{
    int kl = (int)strlen(key);
    for (const char *p = q; p && *p;) {
        const char *amp = strchr(p, '&');
        if (!strncmp(p, key, kl) && p[kl] == '=') {
            const char *v = p + kl + 1;
            int len = (int)((amp ? amp : v + strlen(v)) - v), o = 0;
            for (int i = 0; i < len && o < max - 1; i++) {
                if (v[i] == '%' && i + 2 < len) {
                    char h[3] = { v[i + 1], v[i + 2], 0 };
                    long c = strtol(h, 0, 16);
                    if (c == 0) {
                        return false;                       // %00 would cut the value short; no name or path holds a NUL
                    }
                    out[o++] = (char)c;
                    i += 2;
                } else {
                    out[o++] = v[i] == '+' ? ' ' : v[i];
                }
            }
            out[o] = 0;
            return true;
        }
        p = amp ? amp + 1 : 0;
    }
    return false;
}

#define WEBAPI_PAGE_MAX 100          // an entry of a page is a HostPageEntry (272 bytes): 27 KB at most for the request, freed with it

int webapi_read_folder(const char *path, const char *after, bool adir, HostPageEntry *e, int n, int *total, bool *cut)
{
    int got = hostpage_part(g_fs->page(path, after, adir, e, n, total), cut);
    bool again = false;
    for (int i = 0; g_fs->settle && i < got; i++) {
        char p[480];
        snprintf(p, sizeof(p), "%s/%s", path, e[i].name);
        again = (!e[i].dir && g_fs->settle(p)) || again;
    }
    return again ? hostpage_part(g_fs->page(path, after, adir, e, n, total), cut) : got;
}

int webapi_list(const char *query, char *out, int cap, int *status)
{
    char raw[220], path[220], v[16], after[260];
    if (!g_fs) {
        return fail(out, cap, status, 503, "No files on this host.");
    }
    if (!webapi_qfield(query, "path", raw, sizeof(raw)) || !webapi_path_ok(raw, path, sizeof(path))) {
        return fail(out, cap, status, 400, "That is not a path of a drive.");
    }
    int n = webapi_qfield(query, "n", v, sizeof(v)) ? atoi(v) : 100;
    after[0] = 0;
    if (n < 1) {
        return fail(out, cap, status, 400, "n is a count.");
    }
    if (webapi_qfield(query, "after", after, sizeof(after)) && !after[0]) {
        return fail(out, cap, status, 400, "after is the name of the last entry of the page before.");
    }
    const bool adir = webapi_qfield(query, "adir", v, sizeof(v)) && !strcmp(v, "1");
    if (n > WEBAPI_PAGE_MAX) {
        n = WEBAPI_PAGE_MAX;
    }
    HostPageEntry *e = (HostPageEntry *)NET_ALLOC((size_t)n * sizeof(HostPageEntry));
    if (!e) {
        return fail(out, cap, status, 503, "No memory.");
    }
    int total = 0;
    bool cut = false;
    const int got = webapi_read_folder(path, after, adir, e, n, &total, &cut);
    if (got < 0) {
        char why[160];
        g_fs->why(path, why, sizeof(why));
        free(e);
        return fail(out, cap, status, strcmp(path, "/") && !path[1] ? 404 : 503, why);
    }
    int p = 0;
    bool ok = json_put(out, cap, &p, "{\"path\":") && json_put_string(out, cap, &p, path) && json_put(out, cap, &p, ",\"total\":%d%s,\"items\":[", total, cut ? ",\"cut\":true" : "");
    for (int i = 0; ok && i < got; i++) {
        ok = json_put(out, cap, &p, "%s", i ? "," : "") && webapi_put_file(e[i], out, cap, &p);
    }
    ok = ok && json_put(out, cap, &p, "]}");
    free(e);
    *status = 200;
    return ok ? p : -1;
}
