// T347 (review): see menulist.h.
#include "menulist.h"
#include "bootcfg.h"
#include <stdlib.h>
#include <string.h>

namespace {
const int CHUNK = 4096;

// The file into buf (cap bytes, then a terminator). -1: it is there and cannot be read whole, or the drive does not say; -2: certainly not there.
int read_file(FoFs *fs, const char *path, char *buf, int cap)
{
    FoStat st;
    if (!fs->stat(path, &st)) {
        return fs->dir_entries("/Flash") >= 0 ? -2 : -1;
    }
    if (st.dir || st.size > (uint64_t)cap) {
        return -1;
    }
    void *h = fs->open_read(path);
    if (!h) {
        return -1;
    }
    int got = 0, r = 1;
    while (got < cap && (r = fs->read(h, buf + got, (uint32_t)(cap - got))) > 0) {
        got += r;
    }
    fs->close(h);
    if (r < 0) {
        return -1;
    }
    buf[got] = 0;
    return got;
}

int cores_in(const char *t)
{
    int k = 0;
    for (const char *p = t; p && *p; p = strchr(p, '\n'), p = p ? p + 1 : p) {
        if (!strncmp(p, "core=", 5)) {
            k++;
        }
    }
    return k;
}

bool whole(int n, const char *t) { return n >= 0 && bootcfg_list_complete(t); }

bool write_file(FoFs *fs, const char *path, const char *text, int n)
{
    void *h = fs->open_write(path);
    if (!h) {
        return false;
    }
    bool ok = true;
    for (int off = 0; ok && off < n; off += CHUNK) {
        ok = fs->write(h, text + off, (uint32_t)(n - off < CHUNK ? n - off : CHUNK));
    }
    return fs->close(h) && ok;
}

// What the drive holds under `path` is exactly text.
bool reads_back(FoFs *fs, const char *path, const char *text, int n)
{
    void *h = fs->open_read(path);
    if (!h) {
        return false;
    }
    bool same = true;
    char chunk[256];
    for (int off = 0; same && off < n; off += (int)sizeof(chunk)) {
        int want = n - off < (int)sizeof(chunk) ? n - off : (int)sizeof(chunk), got = 0, r = 1;
        while (got < want && (r = fs->read(h, chunk + got, (uint32_t)(want - got))) > 0) {
            got += r;
        }
        same = got == want && !memcmp(chunk, text + off, (size_t)want);
    }
    if (same) {
        char one;
        same = fs->read(h, &one, 1) == 0;                       // and nothing after it
    }
    fs->close(h);
    return same;
}

// A menu.new that a cut or a failed save left. true: settled (the list that counts is menu.cfg); false: the drive cannot say, nothing may be written.
bool settle_leftover_with(FoFs *fs, char *buf)
{
    const int cap = BOOT_LIST_TEXT_MAX;
    int c = read_file(fs, MENUCFG_PATH, buf, cap);
    if (c == -1) {
        return false;
    }
    if (whole(c, buf)) {
        return true;                                            // menu.cfg is the list; the write below replaces menu.new
    }
    int nn = read_file(fs, MENUNEW_PATH, buf, cap);
    if (nn == -1) {
        return false;
    }
    if (!whole(nn, buf)) {
        return true;                                            // a cut copy: nothing in it to keep
    }
    if (c != -2 && !fs->remove(MENUCFG_PATH)) {                 // menu.cfg is missing or cut short, menu.new is whole: it becomes the list
        return false;
    }
    return fs->rename(MENUNEW_PATH, MENUCFG_PATH);
}

bool settle_leftover(FoFs *fs)
{
    FoStat st;
    if (!fs->stat(MENUNEW_PATH, &st)) {
        return true;
    }
    char *buf = (char *)malloc(BOOT_LIST_TEXT_MAX + 1);
    if (!buf) {
        return false;
    }
    const bool ok = settle_leftover_with(fs, buf);
    free(buf);
    return ok;
}
}  // namespace

int menulist_load(FoFs *fs, char *buf, int cap)
{
    int a = read_file(fs, MENUCFG_PATH, buf, cap);
    if (a == -1 || whole(a, buf)) {
        return a;
    }
    char *t = (char *)malloc((size_t)cap + 1);
    if (!t) {
        return -1;
    }
    int b = read_file(fs, MENUNEW_PATH, t, cap), r;
    if (b == -1) {
        r = -1;
    } else if (whole(b, t)) {
        memcpy(buf, t, (size_t)b + 1);
        r = b;
    } else if (a == -2 && b == -2) {
        r = -2;
    } else if (a == -2 || (b >= 0 && cores_in(t) > cores_in(buf))) {
        memcpy(buf, t, (size_t)b + 1);
        r = b;
    } else {
        r = a;
    }
    free(t);
    return r;
}

bool menulist_save(FoFs *fs, const char *text, int n)
{
    FoStat st;
    const SetPath where(SETF_MENU_CFG);
    if (!fs->stat(where.dir, &st) && !fs->make_dir(where.dir)) {
        return false;
    }
    if (!settle_leftover(fs)) {
        return false;
    }
    if (!write_file(fs, MENUNEW_PATH, text, n) || !reads_back(fs, MENUNEW_PATH, text, n)) {
        fs->remove(MENUNEW_PATH);                               // menu.cfg was not touched
        return false;
    }
    if (fs->stat(MENUCFG_PATH, &st) && !fs->remove(MENUCFG_PATH)) {
        fs->remove(MENUNEW_PATH);
        return false;
    }
    return fs->rename(MENUNEW_PATH, MENUCFG_PATH);              // false here: menu.cfg is gone and menu.new holds the whole list, which menulist_load takes
}

bool menulist_keep(FoFs *fs)
{
    FoStat st;
    const char *from = fs->stat(MENUCFG_PATH, &st) ? MENUCFG_PATH : fs->stat(MENUNEW_PATH, &st) ? MENUNEW_PATH : 0;
    if (!from) {
        return true;
    }
    char *buf = (char *)malloc(BOOT_LIST_TEXT_MAX + 1);
    if (!buf) {
        return false;
    }
    int n = read_file(fs, from, buf, BOOT_LIST_TEXT_MAX);
    bool ok = n >= 0 && write_file(fs, MENUBAK_PATH, buf, n);
    free(buf);
    return ok;
}
