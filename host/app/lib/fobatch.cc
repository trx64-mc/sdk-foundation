// The list of a copy, move or delete (fobatch.h).
#include "fobatch.h"
#include "bootcfg.h"
#include "hostown.h"
#include "setloc_secrets.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define FB_HOST_INSIDE "It holds a file of the host (boot menu, recovery copy or passwords) and is not moved or deleted."

namespace {

bool is_boot_cfg(const char *p) { return !strcasecmp(p, BOOTCFG_PATH); }
bool is_menu_cfg(const char *p) { return !strcasecmp(p, MENUCFG_PATH) || !strcasecmp(p, MENUNEW_PATH); }          // T347 D1: the list of the boot menu, and the copy it is written to first
bool under(const char *p, const char *dir)                              // p is `dir` or lies below it
{
    const size_t n = strlen(dir);
    return !strncasecmp(p, dir, n) && (p[n] == '/' || !p[n]);
}
const char *last_of(const char *p)
{
    const char *s = strrchr(p, '/');
    return s ? s + 1 : p;
}


// A name in a question: at most 24 bytes, cut in the middle, so that what stands behind it (the count) is never lost. No UTF-8 sequence is split.
void cut_mid(char *out, const char *s)
{
    const size_t l = strlen(s);
    if (l <= 24) {
        strcpy(out, s);
        return;
    }
    size_t h = 11, t = l - 10;
    while (h && (s[h] & 0xC0) == 0x80) {
        h--;
    }
    while (t < l && (s[t] & 0xC0) == 0x80) {
        t++;
    }
    memcpy(out, s, h);
    memcpy(out + h, "...", 3);
    strcpy(out + h + 3, s + t);
}

}  // namespace

const char *fb_refuse(const char *path, int kind)
{
    if (kind == FB_DELETE) {
        return is_boot_cfg(path) ? "Flash:/boot.cfg is the boot menu itself and is not deleted here" :
               is_menu_cfg(path) ? "menu.cfg is the boot menu's list and is not deleted here" : hostown(path, true) ? HOSTOWN_WHY : 0;
    }
    return is_boot_cfg(path) ? "Flash:/boot.cfg is the boot menu itself and is not copied or moved here" :
           is_menu_cfg(path) ? "menu.cfg is the boot menu's list and is not copied or moved here" : kind == FB_MOVE && hostown(path, true) ? HOSTOWN_WHY : 0;
}

void fb_refs(const BootCfg &cfg, const char *path, bool folder, bool *hit)
{
    for (int i = 0; i < cfg.n && i < BOOT_MAX; i++) {
        if (folder ? under(cfg.e[i].path, path) : !strcasecmp(cfg.e[i].path, path)) {
            hit[i] = true;
        }
    }
}

struct FoBatch::Item {
    int first, end;                  // its entries
    bool dir, ran, lost;             // ran: something of it was written or removed; lost: something of it was left out
    const char *why;                 // refused: why (0 with r != FO_OK: fo_text(r))
    FoResult r;
    uint64_t bytes;
    int nfiles;
};
struct FoBatch::Entry {
    uint32_t rel;
    uint64_t size;
    bool dir, keep;                  // keep: a folder that stays at the source
};

FoBatch::FoBatch() : item(0), ent(0), ni(0), ne(0), cent(0), pool(0), pn(0), cpool(0) { begin(FB_COPY, "", ""); }
FoBatch::~FoBatch()
{
    free(item);
    free(ent);
    free(pool);
}

void FoBatch::begin(int k, const char *f, const char *t, const char *a)
{
    op = k;
    snprintf(from, sizeof(from), "%s", f);
    snprintf(to, sizeof(to), "%s", t ? t : "");
    snprintf(as, sizeof(as), "%s", a ? a : "");
    names.clear();
    failed.clear();
    ni = ne = nfiles = fileno_ = it = ei = 0;
    pn = 0;
    started = all = yes = no = oom = false;
    done = left = 0;
    cancelled = stopped = false;
    first = FO_OK;
    first_text = 0;
    first_name[0] = 0;
    memset(&first_plan, 0, sizeof(first_plan));
    skip[0] = ask_dst[0] = 0;
}

bool FoBatch::add(const char *name) { return names.add(name); }

bool FoBatch::push(const char *rel, bool dir, uint64_t size)
{
    if (ne == cent) {
        const int c = cent ? cent * 2 : 64;
        Entry *e = (Entry *)realloc(ent, (size_t)c * sizeof(Entry));
        if (!e) {
            return false;
        }
        ent = e;
        cent = c;
    }
    const uint32_t l = (uint32_t)strlen(rel) + 1;
    if (pn + l > cpool) {
        const uint32_t c = (cpool ? cpool * 2 : 2048) + l;
        char *p = (char *)realloc(pool, c);
        if (!p) {
            return false;
        }
        pool = p;
        cpool = c;
    }
    memcpy(pool + pn, rel, l);
    Entry &e = ent[ne++];
    e.rel = pn;
    e.size = size;
    e.dir = dir;
    e.keep = false;
    pn += l;
    return true;
}

void FoBatch::join_src(const char *rel, char *out, int n) const { snprintf(out, (size_t)n, "%s%s%s", from, strcmp(from, "/") ? "/" : "", rel); }

bool FoBatch::join_dst(const char *rel, char *out, int n) const
{
    // a list of one under another name: the first part of `rel` is that name
    const char *rest = as[0] ? strchr(rel, '/') : 0;
    const int l = as[0] ? snprintf(out, (size_t)n, "%s%s%s%s", to, strcmp(to, "/") ? "/" : "", as, rest ? rest : "")
                        : snprintf(out, (size_t)n, "%s%s%s", to, strcmp(to, "/") ? "/" : "", rel);
    return l >= 0 && l < n && l < FO_PATH_MAX - 8;                       // room for ".part"
}

bool FoBatch::walked(void *c, const char *path, bool dir, uint64_t size)
{
    FoBatch &b = *(FoBatch *)c;
    const char *rel = path + strlen(b.from) + (strcmp(b.from, "/") ? 1 : 0);
    const bool secret = !dir && setloc_secret_name(path, strlen(path));      // the host's private files: the walk sees them, no list does
    if (b.op != FB_COPY && (secret || hostown(path, false) || is_boot_cfg(path) || is_menu_cfg(path))) {
        b.host_inside = true;
    }
    if (secret) {
        return true;                                                         // never copied
    }
    char dst[FO_PATH_MAX];
    if (b.op != FB_DELETE && !b.join_dst(rel, dst, sizeof(dst))) {
        b.deep = true;
    }
    if (!b.push(rel, dir, dir ? 0 : size)) {
        b.oom = true;
        return false;
    }
    if (!dir) {
        b.item[b.walking].bytes += size;
        b.item[b.walking].nfiles++;
    }
    return true;
}

bool FoBatch::scan(FoFs &fs, FoPageFn page)
{
    free(item);
    item = (Item *)calloc((size_t)(names.count() ? names.count() : 1), sizeof(Item));
    ne = nfiles = 0;
    pn = 0;
    ni = item ? names.count() : 0;
    if (!item) {
        return false;
    }
    for (int i = 0; i < ni; i++) {
        Item &I = item[i];
        I.first = I.end = ne;
        char src[FO_PATH_MAX], dst[FO_PATH_MAX];
        join_src(names.at(i), src, sizeof(src));
        FoStat st;
        if (strlen(from) + strlen(names.at(i)) + 2 > sizeof(src) || !fs.stat(src, &st)) {
            I.r = FO_ERR_NOSRC;
            continue;
        }
        I.dir = st.dir;
        I.why = fb_refuse(src, op);
        if (!I.why && op != FB_DELETE) {
            if (!join_dst(names.at(i), dst, sizeof(dst))) {
                I.why = "The target's path is too long.";
            } else if (hostown(dst, false)) {
                I.why = HOSTOWN_WHY;
            } else if (I.dir && !strcasecmp(src, dst)) {
                I.r = FO_ERR_SAME;
            } else if (I.dir && under(to, src)) {
                I.why = "A folder is not copied or moved into itself.";
            }
        }
        if (I.why || I.r != FO_OK) {
            continue;
        }
        if (!I.dir) {
            if (!push(names.at(i), false, st.size)) {
                return false;
            }
            I.bytes = st.size;
            I.nfiles = 1;
        } else {
            walking = i;
            host_inside = deep = false;
            const uint32_t pool_was = pn;
            FoWalk w(page, false, walked, this);
            const bool whole = w.run(src);
            if (oom) {
                return false;
            }
            I.why = w.unread ? "The folder cannot be read to its end." : w.toolong || deep || !whole ? "A folder in it is too deep or its path too long." :
                    host_inside ? FB_HOST_INSIDE : 0;
            if (I.why) {
                ne = I.first;
                pn = pool_was;
                I.bytes = 0;
                I.nfiles = 0;
                continue;
            }
        }
        I.end = ne;
        nfiles += I.nfiles;
    }
    return true;
}

void FoBatch::refuse(int i, const char *why)
{
    Item &I = item[i];
    if (I.why || I.r != FO_OK) {
        return;
    }
    I.why = why;
    nfiles -= I.nfiles;
    I.nfiles = 0;
    I.bytes = 0;
}

int FoBatch::doable(void) const
{
    int n = 0;
    for (int i = 0; i < ni; i++) {
        n += !item[i].why && item[i].r == FO_OK;
    }
    return n;
}
void FoBatch::refusal(char *out, int n) const
{
    out[0] = 0;
    for (int i = 0; i < ni; i++) {
        if (item[i].why || item[i].r != FO_OK) {
            snprintf(out, (size_t)n, "%s", item[i].why ? item[i].why : fo_text(item[i].r));
            return;
        }
    }
}
bool FoBatch::one_file(void) const { return ni == 1 && !item[0].dir; }
bool FoBatch::item_dir(int i) const { return item[i].dir; }
void FoBatch::item_path(int i, char *out, int n) const { join_src(names.at(i), out, n); }

void FoBatch::leave(int i, int count, const char *name, FoResult r, const char *text, const FoPlan *plan)
{
    left += count;
    item[i].lost = true;
    failed.add(names.at(i));
    if (first == FO_OK && !first_text) {
        first = r;
        first_text = text;
        snprintf(first_name, sizeof(first_name), "%s", name);
        if (plan) {
            first_plan = *plan;
        }
    }
}

void FoBatch::next(void)
{
    it++;
    started = false;
    skip[0] = 0;
    if (it < ni) {
        ei = item[it].first;
    }
}

// The person stops: nothing when there is no work left (a folder's end still runs).
void FoBatch::stop(void)
{
    int todo = 0;
    for (int i = it; i < ni; i++) {
        if (i == it && started) {
            for (int k = ei; k < item[i].end; k++) {
                todo += !ent[k].dir;
            }
        } else {
            todo++;
        }
    }
    if (todo && !stopped) {
        cancelled = true;
        halt();
    }
}

// Everything that is not done yet is left out.
void FoBatch::halt(void)
{
    if (stopped) {
        return;
    }
    stopped = true;
    for (int i = it; i < ni; i++) {
        const Item &I = item[i];
        int n = I.nfiles ? I.nfiles : 1;
        if (i == it && started) {
            n = 0;
            for (int k = ei; k < I.end; k++) {
                n += !ent[k].dir;
            }
        }
        if (n) {
            leave(i, n, names.at(i), cancelled ? FO_CANCELLED : I.r, I.why, 0);
        }
    }
}

void FoBatch::answer(int a)
{
    all = all || a == FB_ALL;
    yes = a == FB_YES || a == FB_ALL;
    no = a == FB_NO;
}

// The begin of an item. False: it is over (refused, renamed, or no room), nothing of it is walked.
bool FoBatch::start(FoFs &fs, const FbHooks &h)
{
    Item &I = item[it];
    const char *name = names.at(it);
    if (I.why || I.r != FO_OK) {
        leave(it, 1, name, I.r, I.why, 0);
        next();
        return false;
    }
    ei = I.first;
    if (!I.dir || op == FB_DELETE) {
        return true;
    }
    char src[FO_PATH_MAX], dst[FO_PATH_MAX];
    join_src(name, src, sizeof(src));
    join_dst(name, dst, sizeof(dst));
    FoStat st;
    const bool there = fs.stat(dst, &st);
    if (there && !st.dir) {
        leave(it, I.nfiles ? I.nfiles : 1, name, FO_OK, "A file of that name is at the target.", 0);
        next();
        return false;
    }
    const bool same = fs.same_volume(src, to);
    if (op == FB_MOVE && same && !there && fs.rename(src, dst)) {       // D9: on the same medium a move is one rename
        h.did(h.ctx, src, dst, true, true);
        done += I.nfiles ? I.nfiles : 1;
        fileno_ += I.nfiles;
        next();
        return false;
    }
    if (!(op == FB_MOVE && same)) {                                      // D9: the room for everything before the first byte
        uint64_t fr = 0;
        if (!fs.free_bytes(to, &fr) || I.bytes > fr) {
            FoPlan p;
            memset(&p, 0, sizeof(p));
            snprintf(p.src, sizeof(p.src), "%s", src);
            p.size = I.bytes;
            p.free = fr;
            leave(it, I.nfiles ? I.nfiles : 1, name, FO_ERR_NOROOM, 0, &p);
            started = true;
            ei = I.end;
            halt();
            return false;
        }
    }
    if (!there && !fs.make_dir(dst)) {
        leave(it, I.nfiles ? I.nfiles : 1, name, FO_ERR_WRITE, 0, 0);
        started = true;
        ei = I.end;
        halt();
        return false;
    }
    I.ran = true;
    return true;
}

// The end of an item: a folder that was moved or deleted goes from the source, the inner folders first. A folder that still holds something stays.
void FoBatch::finish(FoFs &fs, const FbHooks &h)
{
    Item &I = item[it];
    if (!I.dir) {
        next();
        return;
    }
    char src[FO_PATH_MAX], dst[FO_PATH_MAX];
    join_src(names.at(it), src, sizeof(src));
    if (op != FB_DELETE) {
        join_dst(names.at(it), dst, sizeof(dst));
    }
    if (op != FB_COPY) {
        for (int k = I.end - 1; k >= I.first; k--) {
            if (ent[k].dir && !ent[k].keep) {
                char p[FO_PATH_MAX];
                join_src(pool + ent[k].rel, p, sizeof(p));
                fo_delete(fs, p);
            }
        }
        const FoResult r = fo_delete(fs, src);
        if (r != FO_OK && !I.lost) {
            leave(it, 1, names.at(it), r, 0, 0);
        }
    }
    h.did(h.ctx, src, op == FB_DELETE ? 0 : dst, true, !I.lost);
    if (!I.lost && !I.nfiles) {
        done++;
    }
    next();
}

// The entry `ei` of the item: a folder is made at the target, a file is copied, moved or deleted.
FbStep FoBatch::file(FoFs &fs, uint8_t *buf, uint32_t buflen, const FbHooks &h)
{
    Item &I = item[it];
    Entry &E = ent[ei];
    const char *rel = pool + E.rel, *name = last_of(rel);
    char src[FO_PATH_MAX], dst[FO_PATH_MAX];
    join_src(rel, src, sizeof(src));
    dst[0] = 0;
    if (op != FB_DELETE) {
        join_dst(rel, dst, sizeof(dst));
    }
    if (skip[0] && under(rel, skip)) {
        if (E.dir) {
            E.keep = true;
        } else {
            leave(it, 1, name, FO_OK, "A file is where its folder belongs.", 0);
        }
        ei++;
        return FB_MORE;
    }
    if (E.dir) {
        if (op != FB_DELETE) {
            FoStat st;
            const bool there = fs.stat(dst, &st);
            if (there ? !st.dir : !fs.make_dir(dst)) {
                E.keep = true;
                snprintf(skip, sizeof(skip), "%s", rel);
                if (!there) {
                    leave(it, 1, name, FO_ERR_WRITE, 0, 0);
                }
            }
        }
        ei++;
        return FB_MORE;
    }
    h.file(h.ctx, fileno_ + 1, nfiles, name);
    FoResult r = FO_OK;
    FoPlan plan;
    memset(&plan, 0, sizeof(plan));
    const char *why = 0;
    bool ran = false;
    if (op == FB_DELETE) {
        r = fo_delete(fs, src);
        ran = true;
    } else if ((why = fb_refuse(src, op)) || (hostown(dst, false) && (why = HOSTOWN_WHY))) {
        r = FO_OK;
    } else {
        char dir[FO_PATH_MAX];
        snprintf(dir, sizeof(dir), "%s", dst);
        char *sl = strrchr(dir, '/');
        *sl = 0;
        r = fo_plan(fs, src, dir, op == FB_MOVE, &plan, sl + 1);
        if (r == FO_EXISTS && !all && !yes) {
            if (!no) {
                snprintf(ask_dst, sizeof(ask_dst), "%s", plan.dst);
                return FB_ASK;
            }
            why = "It is there already.";
            r = FO_OK;
        } else if (r == FO_OK || r == FO_EXISTS) {
            const bool replace = r == FO_EXISTS;
            r = op == FB_MOVE ? fo_move(fs, plan, replace, buf, buflen, h.progress, h.ctx) : fo_copy(fs, plan, replace, buf, buflen, h.progress, h.ctx);
            ran = true;
        }
    }
    yes = no = false;
    ei++;
    fileno_++;
    if (ran) {
        I.ran = true;
        h.did(h.ctx, src, op == FB_DELETE ? 0 : dst, false, r == FO_OK);
    }
    if (!why && r == FO_OK) {
        done++;
        return FB_MORE;
    }
    cancelled = cancelled || r == FO_CANCELLED;
    leave(it, 1, name, r, why, plan.src[0] ? &plan : 0);
    FoStat st;
    // a full or a missing medium stops the rest; a refused file does not
    if (r == FO_CANCELLED || r == FO_ERR_NOROOM || r == FO_ERR_WRITE || (r != FO_OK && (!fs.stat(from, &st) || (op != FB_DELETE && !fs.stat(to, &st))))) {
        halt();
    }
    return FB_MORE;
}

FbStep FoBatch::step(FoFs &fs, uint8_t *buf, uint32_t buflen, const FbHooks &h)
{
    if (stopped || it >= ni) {
        return FB_DONE;
    }
    if (!started) {
        if (!start(fs, h)) {
            return FB_MORE;
        }
        started = true;
    }
    if (ei < item[it].end) {
        return file(fs, buf, buflen, h);
    }
    finish(fs, h);
    return FB_MORE;
}

void fb_tail(const char *name, int room, char *out, int n)
{
    const int l = (int)strlen(name);
    if (l <= room) {
        snprintf(out, (size_t)n, "%s", name);
    } else {
        snprintf(out, (size_t)n, "...%s", name + l - (room > 3 ? room - 3 : 0));
    }
}

void fb_entry_name(const char *name, char *out, int n)
{
    const size_t l = strlen(name) > 27 ? 24 : strlen(name);             // cut by hand: the board's printf takes no precision for a string
    snprintf(out, (size_t)n, "%s", name);
    if (l < strlen(name) && (int)l + 4 <= n) {
        strcpy(out + l, "...");
    }
}

void fb_delete_question(const FoBatch &b, const BootCfg &cfg, bool again, char *out, int n)
{
    bool hit[BOOT_MAX];
    memset(hit, 0, sizeof(hit));
    for (int i = 0; i < b.items(); i++) {
        char p[FO_PATH_MAX];
        b.item_path(i, p, sizeof(p));
        fb_refs(cfg, p, b.item_dir(i), hit);
    }
    int nref = 0, one = 0;
    for (int i = 0; i < cfg.n && i < BOOT_MAX; i++) {
        if (hit[i] && !nref++) {
            one = i;
        }
    }
    bool dirs = false;
    for (int i = 0; i < b.items(); i++) {
        dirs = dirs || b.item_dir(i);
    }
    char uses[96] = "", nm[32];
    if (nref) {
        cut_mid(nm, cfg.e[one].name);
        if (nref == 1) {
            snprintf(uses, sizeof(uses), " Menu entry %s points at %s.", nm, b.items() == 1 && !dirs ? "this file" : "one of them");
        } else {
            snprintf(uses, sizeof(uses), " %d menu entries point at them (%s, ...).", nref, nm);
        }
    }
    char what[96], rest[48] = "";
    if (b.items() == 1 && again) {                                   // the board's question is one line: its names are cut in the middle
        cut_mid(what, b.name_of_item(0));
        if (b.item_dir(0)) {
            snprintf(rest, sizeof(rest), " (%d file%s)", b.files(), b.files() == 1 ? "" : "s");
        }
        strcat(what, rest);                                          // cut_mid: at most 24 bytes
    } else if (b.items() == 1) {
        if (b.item_dir(0)) {
            snprintf(rest, sizeof(rest), " and the %d file%s in it", b.files(), b.files() == 1 ? "" : "s");
        }
        // what is left for the name beside the rest of the sentence
        int room = n - 1 - (int)strlen("Delete ?") - (int)strlen(rest) - (int)strlen(uses);
        const int most = b.item_dir(0) ? 43 : 63;
        room = room > most ? most : room < 8 ? 8 : room;
        fb_tail(b.name_of_item(0), room, what, sizeof(what));
        const size_t l = strlen(what);
        snprintf(what + l, sizeof(what) - l, "%s", rest);
    } else if (dirs) {
        snprintf(what, sizeof(what), "the %d marked (%d file%s)", b.items(), b.files(), b.files() == 1 ? "" : "s");
    } else {
        snprintf(what, sizeof(what), "the %d marked files", b.items());
    }
    snprintf(out, (size_t)n, again ? "DEL again deletes %s.%s Other keys cancel." : "Delete %s?%s", what, uses);
}
