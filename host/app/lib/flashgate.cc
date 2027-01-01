// T327 review 2, finding 2: the flash drive's lock round every write to /Flash. See flashgate.h.
#include "flashgate.h"
#include "guardnote.h"
#include <stdio.h>
#include <string.h>
#include <strings.h>

static char g_busy[120];

bool flashgate_on_flash(const char *p) { return !strncasecmp(p, "/Flash", 6) && (p[6] == 0 || p[6] == '/'); }

static bool is_cache(const char *path)
{
    static const char *const cache[] = { "menu.snap", "menu.rows", "registry.idx", "cores.tbl", "tls.sessions" };
    const char *b = strrchr(path, '/');
    b = b ? b + 1 : path;
    for (const char *c : cache) {
        if (!strcasecmp(b, c)) {
            return true;
        }
    }
    return false;
}

bool flashgate_enter(const char *path, bool *held)
{
    *held = false;
    g_busy[0] = 0;
    if (!flashgate_on_flash(path)) {
        return true;
    }
    if (fdrive_try("a write of the host")) {
        *held = true;
        return true;
    }
    const char *who = fdrive_holder();
    snprintf(g_busy, sizeof(g_busy), "the flash drive is busy (%s)", who ? who : "another job");
    printf("[host] flash drive: %s %s not written: %s\n", is_cache(path) ? "cache" : "file", path, g_busy);
    return false;
}

const char *flashgate_busy(void) { return g_busy; }

namespace {
struct GHandle {
    void *h;
    bool locked;
};

class GatedFo : public FoFs {
    FoFs *in;
    static void leave(bool held)
    {
        if (held) {
            fdrive_give();
        }
    }
    void *wrap(void *h, bool held)
    {
        if (!h) {
            leave(held);
            return 0;
        }
        GHandle *g = new GHandle;
        g->h = h;
        g->locked = held;
        return g;
    }
public:
    explicit GatedFo(FoFs *f) : in(f) { }
    bool stat(const char *p, FoStat *st) { return in->stat(p, st); }
    int dir_entries(const char *p) { return in->dir_entries(p); }
    bool free_bytes(const char *p, uint64_t *b) { return in->free_bytes(p, b); }
    uint64_t max_file(const char *p) { return in->max_file(p); }
    bool same_volume(const char *a, const char *b) { return in->same_volume(a, b); }
    void *open_read(const char *p) { return wrap(in->open_read(p), false); }
    void *open_write(const char *p)
    {
        bool held;
        if (!flashgate_enter(p, &held)) {
            return 0;
        }
        return wrap(in->open_write(p), held);
    }
    void *open_slot(const char *p, uint32_t len, uint32_t at)
    {
        bool held;
        if (!flashgate_enter(p, &held)) {
            return 0;
        }
        return wrap(in->open_slot(p, len, at), held);
    }
    int read(void *h, void *buf, uint32_t n) { return in->read(((GHandle *)h)->h, buf, n); }
    bool write(void *h, const void *buf, uint32_t n) { return in->write(((GHandle *)h)->h, buf, n); }
    bool close(void *h)
    {
        GHandle *g = (GHandle *)h;
        const bool ok = in->close(g->h);
        leave(g->locked);
        delete g;
        return ok;
    }
    bool remove(const char *p)
    {
        bool held;
        if (!flashgate_enter(p, &held)) {
            return false;
        }
        const bool ok = in->remove(p);
        leave(held);
        return ok;
    }
    bool rename(const char *from, const char *to)
    {
        bool held;
        if (!flashgate_enter(to, &held)) {                 // within one volume: the target's path says which
            return false;
        }
        const bool ok = in->rename(from, to);
        leave(held);
        return ok;
    }
    bool make_dir(const char *p)
    {
        bool held;
        if (!flashgate_enter(p, &held)) {
            return false;
        }
        const bool ok = in->make_dir(p);
        leave(held);
        return ok;
    }
    const char *busy_why() { return g_busy[0] ? g_busy : 0; }
    const char *refuse_why() { return in->refuse_why(); }
};
}

FoFs *flashgate_wrap(FoFs *inner) { return new GatedFo(inner); }
