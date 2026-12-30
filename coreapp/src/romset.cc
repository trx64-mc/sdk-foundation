#include "romset.h"
#include "romfind.h"
#include "corefolder.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define LIST_MAX 128

RomSetState &romset_state()
{
    static RomSetState rs;                // one core per run: zero until the first scan
    return rs;
}

static bool ext_is(const char *name, const char *ext)
{
    size_t n = strlen(name), e = strlen(ext);
    return n > e && !strcasecmp(name + n - e, ext);
}

static bool size_ok(const RomSetSpec &s, uint64_t size)
{
    for (int i = 0; i < ROMSET_SIZES && s.sizes[i]; i++) {
        if (s.sizes[i] == size) {
            return true;
        }
    }
    return false;
}

// The labels of the setting; true when one changed.
static bool write_labels(const RomSetSpec &s, const RomSetState &rs)
{
    RomSetLabels *l = s.labels;
    bool changed = false;
    for (int i = 0; i <= ROMSET_MAX; i++) {
        const char *t = i == 0 ? s.auto_label : (i <= rs.count ? rs.m[i - 1].name : "-");
        changed |= strncmp(l->text[i], t, ROMSET_NAME - 1) != 0;
        snprintf(l->text[i], ROMSET_NAME, "%s", t);
        l->item[i] = l->text[i];
    }
    return changed;
}

// T396 D2: the setting that chooses has Auto and one value per file, no unused places (as picture.cc does for its row).
static void set_nvalues(CoreCtx *c, const RomSetSpec &s, int files)
{
    for (int i = 0; i < c->desc->nsettings; i++) {
        if (c->desc->settings[i].values == s.labels->item) {
            const_cast<Setting &>(c->desc->settings[i]).nvalues = files + 1;
        }
    }
}

// T148 D2: files of the set's kind that lie in the old places (the board's folder, <root>/roms/<folder>) are copied into the core folder,
// verified, once. The roms folder beside the .cor is no source here: a set has no file name that says it belongs to this machine.
// `ls` is room for LIST_MAX entries.
static void romset_import(CoreCtx *c, const char *own, FsEntry *ls)
{
    const RomSetSpec &s = *c->desc->romset;
    uint32_t impmax;
    uint8_t *impbuf = rom_scratch(&impmax);
    int nown = c->fs->list(own, ls, LIST_MAX);            // -1: no core folder yet
    int total = 0;
    for (int i = 0; i < nown; i++) {
        total += !ls[i].dir && ext_is(ls[i].name, s.ext);
    }
    char srcs[8][96];
    int ns = 0;
    if (c->board && c->board->rom_dir && c->board->rom_dir[0]) {
        snprintf(srcs[ns++], sizeof(srcs[0]), "%s", c->board->rom_dir);
    }
    const char *const *rr = rom_roots_list();
    for (int r = 0; rr[r] && ns < 8; r++) {
        snprintf(srcs[ns++], sizeof(srcs[0]), "%s/roms/%s", rr[r], c->desc->folder);
    }
    for (int d = 0; d < ns && total < s.max; d++) {
        if (!strcasecmp(srcs[d], own)) {
            continue;
        }
        int n = c->fs->list(srcs[d], ls, LIST_MAX);
        for (int i = 0; i < n && total < s.max; i++) {
            const FsEntry &fe = ls[i];
            if (fe.dir || !ext_is(fe.name, s.ext) || !size_ok(s, fe.size) || fe.size > impmax || strlen(fe.name) >= ROMSET_NAME) {
                continue;
            }
            char sp[96 + ROMSET_NAME], dp[96 + ROMSET_NAME];
            snprintf(sp, sizeof(sp), "%s/%s", srcs[d], fe.name);
            snprintf(dp, sizeof(dp), "%s/%s", own, fe.name);
            uint64_t have = 0;
            bool isdir = false;
            if (c->fs->stat(dp, &have, &isdir)) {
                continue;
            }
            c->fs->mkdir(own);
            if (corefolder_copy_verified(c->fs, sp, dp, impbuf, impmax)) {
                total++;
            }
        }
    }
}

static RomStatus scan_dirs(CoreCtx *c, char *summary, int sumlen, FsEntry *ls)
{
    const RomSetSpec &s = *c->desc->romset;
    RomSetState &rs = romset_state();
    const int max = s.max > ROMSET_MAX ? ROMSET_MAX : s.max;
    // the directories, in the order of the ROM manager: the folder beside the .cor, the board's own, then <root>/roms/<folder>
    char dirs[8][96];
    int ndirs = 0;
    bool own_only = rom_own_dir(c->cor_path, dirs[0], sizeof(dirs[0]));
    if (own_only) {                                                      // T148 D2: the core folder alone; the old places are copied from
        ndirs++;
        romset_import(c, dirs[0], ls);
    } else {
        if (c->board && c->board->rom_dir && c->board->rom_dir[0]) {
            snprintf(dirs[ndirs++], sizeof(dirs[0]), "%s", c->board->rom_dir);
        }
        const char *const *rr = rom_roots_list();
        for (int r = 0; rr[r] && ndirs < 8; r++) {
            snprintf(dirs[ndirs++], sizeof(dirs[0]), "%s/roms/%s", rr[r], c->desc->folder);
        }
    }
    static RomSetMember list[ROMSET_MAX];
    char other[ROMSET_NAME] = "";
    for (int d = 0; d < ndirs; d++) {
        int n = c->fs->list(dirs[d], ls, LIST_MAX);
        if (n < 0) {
            continue;
        }
        int any = 0, cnt = 0, over = 0, long_name = 0;
        for (int i = 0; i < n; i++) {
            const FsEntry &fe = ls[i];
            if (fe.dir || !ext_is(fe.name, s.ext)) {
                continue;
            }
            any++;
            if (!other[0]) {
                snprintf(other, sizeof(other), "%.*s", ROMSET_NAME - 1, fe.name);
            }
            if (!size_ok(s, fe.size)) {
                continue;
            }
            if (strlen(fe.name) >= ROMSET_NAME) {
                long_name++;
                continue;
            }
            if (cnt == max) {                                            // the first `max` by name: the last one drops out, or this one does not get in
                over++;
                if (strcasecmp(list[max - 1].name, fe.name) <= 0) {
                    continue;
                }
                cnt--;
            }
            KsCandidate cand = { fs_size32(fe.size), 0, 0 };
            uint8_t head[32];
            if (s.version && s.head_bytes && s.head_bytes <= sizeof(head) && fe.size >= s.head_bytes) {
                char path[96 + ROMSET_NAME];
                snprintf(path, sizeof(path), "%s/%s", dirs[d], fe.name);
                CoreFile *f = c->fs->open(path, false);
                if (f) {
                    if (f->read(0, head, s.head_bytes)) {
                        s.version(head, s.head_bytes, &cand.ver, &cand.rev);
                    }
                    c->fs->close(f);
                }
            }
            int k = cnt++;
            while (k > 0 && strcasecmp(list[k - 1].name, fe.name) > 0) {         // insertion sort by name
                list[k] = list[k - 1];
                k--;
            }
            memset(&list[k], 0, sizeof(list[k]));
            snprintf(list[k].name, ROMSET_NAME, "%s", fe.name);
            list[k].c = cand;
        }
        if (!any) {
            continue;
        }
        if (cnt == 0) {
            if (long_name) {
                snprintf(summary, sumlen, "%s: the name of a file in %s is longer than %d characters. Give it a shorter one.", s.role, dirs[d], ROMSET_NAME - 1);
            } else {
                snprintf(summary, sumlen, "%s: %s in %s is neither %s. Put %s (%s) there.", s.role, other, dirs[d], s.size_text, s.example, s.size_text);
            }
            return ROM_WRONG_SIZE;
        }
        memcpy(rs.m, list, (size_t)cnt * sizeof(list[0]));
        rs.count = cnt;
        rs.over = over;
        rs.long_name = long_name;
        snprintf(rs.dir, sizeof(rs.dir), "%s", dirs[d]);
        rs.scanned = true;
        const bool changed = write_labels(s, rs);
        set_nvalues(c, s, cnt);                       // before the settings are read again: a stored name is looked for among these values
        if (changed && c->settings && !c->settings->safe() && !c->settings->fallback()) {
            c->settings->load();                      // the .cfg may name a file that was not in the list before (not in safe mode or the fallback start, T294 D8: it gives no value there)
        }
        summary[0] = 0;
        return ROM_FOUND;
    }
    if (own_only) {                                                      // D4: one path
        snprintf(summary, sumlen, "%s (a %s %s file, e.g. %s) is missing in %s/", s.role, s.size_text, s.ext, s.example, dirs[0]);
        return ROM_MISSING;
    }
    snprintf(summary, sumlen, "%s not found. Put a %s %s file (e.g. %s) in roms/%s on a USB stick or SD card.", s.role, s.size_text, s.ext,
             s.example, c->desc->folder);
    return ROM_MISSING;
}

RomStatus romset_scan(CoreCtx *c, char *summary, int sumlen)
{
    // long names need the whole entry (FsEntry): the listing is on the heap for the time of the scan only
    FsEntry *ls = (FsEntry *)malloc(LIST_MAX * sizeof(FsEntry));
    if (!ls) {
        snprintf(summary, sumlen, "%s: no memory to read the folder", c->desc->romset->role);
        return ROM_MISSING;
    }
    const RomStatus st = scan_dirs(c, summary, sumlen, ls);
    free(ls);
    return st;
}

// A name in at most `width` characters: a longer one keeps its beginning and its end, so the version and the extension stay readable.
static void cut_middle(char *out, int n, const char *name, int width)
{
    const int len = (int)strlen(name);
    if (len <= width) {
        snprintf(out, n, "%s", name);
        return;
    }
    const int head = (width - 3) / 2, tail = width - 3 - head;
    char h[ROMSET_NAME];                                             // the board's printf knows no string precision: the head is copied
    memcpy(h, name, (size_t)head);
    h[head] = 0;
    snprintf(out, n, "%s...%s", h, name + len - tail);
}

#define SHOWN_NAME 44

void romset_in_use(const CoreCtx *c, char *out, int n)
{
    const RomSetState &rs = romset_state();
    out[0] = 0;
    if (!c->desc->romset || !rs.loaded[0]) {
        return;
    }
    char name[SHOWN_NAME + 1], ver[24];
    cut_middle(name, sizeof(name), rs.loaded, SHOWN_NAME);
    if (c->desc->romset->version) {
        ks_version_text(rs.loaded_ver, rs.loaded_rev, ver, sizeof(ver));
        snprintf(out, n, "%s (%s)", name, ver);
    } else {
        snprintf(out, n, "%s", name);
    }
}

bool romset_row(const CoreCtx *c, const Setting &s, const char *value, char *right, int rn, char *sub, int sn)
{
    const RomSetSpec *spec = c->desc->romset;
    if (!spec || s.values != spec->labels->item) {
        return false;
    }
    const RomSetState &rs = romset_state();
    cut_middle(right, rn, value, SHOWN_NAME);
    if (!sub || sn <= 0) {
        return true;
    }
    char use[SHOWN_NAME + 32], left[64] = "";
    romset_in_use(c, use, sizeof(use));
    if (rs.over && rs.long_name) {
        snprintf(left, sizeof(left), "%d not listed (over %d, or long names)", rs.over + rs.long_name, ROMSET_MAX);
    } else if (rs.over) {
        snprintf(left, sizeof(left), "%d not listed: the list holds %d", rs.over, ROMSET_MAX);
    } else if (rs.long_name) {
        snprintf(left, sizeof(left), "%d not listed: name over %d characters", rs.long_name, ROMSET_NAME - 1);
    }
    if (use[0]) {
        snprintf(sub, sn, "In use: %s%s%s", use, left[0] ? ". " : "", left);
    } else if (left[0]) {
        snprintf(sub, sn, "%s", left);
    }
    return true;
}

int romset_choice(CoreCtx *c)
{
    const RomSetSpec &s = *c->desc->romset;
    RomSetState &rs = romset_state();
    if (rs.count <= 0) {
        return -1;
    }
    int sel = c->settings ? c->settings->find(s.choice_key) : -1;
    sel = sel >= 0 ? c->settings->value(sel) : 0;
    if (sel >= 1 && sel <= rs.count) {
        return sel - 1;
    }
    if (!s.pick) {
        return 0;
    }
    KsCandidate cand[ROMSET_MAX];
    for (int i = 0; i < rs.count; i++) {
        cand[i] = rs.m[i].c;
    }
    return s.pick(cand, rs.count, s.want);
}

bool romset_stale(CoreCtx *c)
{
    if (!c->desc->romset) {
        return false;
    }
    RomSetState &rs = romset_state();
    int i = romset_choice(c);
    return i >= 0 && strcmp(rs.loaded, rs.m[i].name) != 0;
}

void romset_clear(CoreCtx *c)
{
    const RomSetSpec &s = *c->desc->romset;
    static uint8_t zero[4096];
    for (uint32_t o = 0; o < s.clear_below; o += sizeof(zero)) {
        c->io->ddr_write(o, zero, s.clear_below - o < sizeof(zero) ? s.clear_below - o : (uint32_t)sizeof(zero));
    }
}

bool romset_hit(CoreCtx *c, RomHit *hit)
{
    RomSetState &rs = romset_state();
    int i = romset_choice(c);
    if (i < 0) {
        return false;
    }
    memset(hit, 0, sizeof(*hit));
    snprintf(hit->dir, sizeof(hit->dir), "%s", rs.dir);
    snprintf(hit->name, sizeof(hit->name), "%s", rs.m[i].name);
    hit->size = rs.m[i].c.size;
    rs.chosen = i;
    return true;
}

int romset_put(CoreCtx *c, const uint8_t *data, uint32_t size, char *msg, int msglen)
{
    const RomSetSpec &s = *c->desc->romset;
    RomSetState &rs = romset_state();
    int copies = (s.mirror_size && size == s.mirror_size) ? 2 : 1;
    static uint8_t back[4096];
    for (int k = 0; k < copies; k++) {
        uint32_t base = s.window_off + (uint32_t)k * s.mirror_stride;
        for (uint32_t o = 0; o < size; o += sizeof(back)) {
            uint32_t n = size - o < sizeof(back) ? size - o : (uint32_t)sizeof(back);
            c->io->ddr_write(base + o, data + o, n);
            c->io->ddr_read(base + o, back, n);
            if (memcmp(back, data + o, n) != 0) {
                snprintf(msg, msglen, "%s: the core's memory did not take the ROM (read-back differs)", s.role);
                return 2;
            }
        }
    }
    if (rs.chosen >= 0 && rs.chosen < rs.count) {
        snprintf(rs.loaded, sizeof(rs.loaded), "%s", rs.m[rs.chosen].name);
        rs.loaded_ver = rs.m[rs.chosen].c.ver;
        rs.loaded_rev = rs.m[rs.chosen].c.rev;
        printf("[core] %s %s/%s (%u bytes, version %u.%u)\n", s.role, rs.dir, rs.m[rs.chosen].name, (unsigned)size,
               (unsigned)rs.m[rs.chosen].c.ver, (unsigned)rs.m[rs.chosen].c.rev);
    }
    return 0;
}
