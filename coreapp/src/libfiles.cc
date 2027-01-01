// The Library's file management (T104.2 UI): copy, move and delete of the marked files or the one under the cursor, the clipboard's paste, rename, new folder, the
// home folder. Host-owned code over CoreFs (fsif.h); every write is refused for /flash by the interface, so "Delete (only writable paths)" is what CoreFs says.
//
// copy, move and delete are jobs in steps (the menu's progress display, T122 5): the operation is called again for as long as it answers `more`, one file chunk or
// one directory entry per call. The first call of a job (CoreCtx::job_pct 0 and no job_path) makes the work list from the selection.
#include "listgrow.h"
#include "libfiles.h"
#include "home.h"
#include "ops_glue.h"
#include "hostown.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define DEPTH 6
#define CHUNK 0x10000

enum { FJ_COPY = 0, FJ_MOVE = 1, FJ_DELETE = 2 };

struct Frame {
    char src[FS_PATH_MAX];
    char dst[FS_PATH_MAX];
    FsEntry *ents;                        // the folder's entries on the heap (ListGrow: as many as the folder has, bounded by a quarter of the free heap, counted when it cannot)
    int cap, n, i;
    bool listed;
    bool remove_after;                    // delete / a move done as copy: the directory goes when its content is done
};

struct Job {
    bool active;
    int kind;
    char (*srcs)[FS_PATH_MAX];            // heap: one path per item of the selection (GitHub #93: no fixed count)
    int nsrc, si, src_cut;                // src_cut: marked or clipboard items the memory budget did not take (the end message says it)
    char dest[200];
    Frame fr[DEPTH];
    int depth;
    // the file being copied
    CoreFile *in, *out;
    uint64_t pos, size;
    char in_path[FS_PATH_MAX], out_path[FS_PATH_MAX];
    char over[FS_PATH_MAX];               // the file that is replaced when the copy is complete (out_path is a part file beside it), "": none
    bool delete_in_after;
    int done_files, skipped, failed;
    bool top_dir;                         // an item of the selection was a folder: the end message counts, it names no file
    char first_err[120];
    // T239.3 D41 (review): the source is still being fetched (CoreFs::file_loading): the copy is tried again every 300 ms, the cancel stays at hand
    bool waiting;
    bool wait_del;
    uint32_t wait_t;
    char wait_src[FS_PATH_MAX], wait_dst[FS_PATH_MAX];
    // T389: files.copy, .move, .delete name their paths
    bool paths, many;                     // many: a folder, more than one file can be hit
    char to[FS_PATH_MAX];                 // the full target
    bool asking, ask_del;                 // the target is there: the answer decides (libfiles_answer)
    int answer;                           // 0 none yet, 1 yes for this file, 2 yes to all
    char ask_src[FS_PATH_MAX], ask_dst[FS_PATH_MAX];
};
static Job *g_job;
static volatile bool s_paths_run;         // a job with paths is complete and waits for its steps
const char *(*libfiles_busy)();

static const char *base_of(const char *p)
{
    const char *s = strrchr(p, '/');
    return s ? s + 1 : p;
}

static void join(char *out, int n, const char *dir, const char *name)
{
    int l = (int)strlen(dir);
    snprintf(out, n, "%s%s%s", dir, l && dir[l - 1] == '/' ? "" : "/", name);
}

// The sources of an operation: the marked names, else the row under the cursor. A buffer of exactly the items taken (the caller frees it or keeps it); *cut = the
// marked items that did not fit the memory budget (GitHub #93: counted, never dropped in silence). Null: no item (or no memory, then *cut says how many).
static char (*selection(CoreCtx *c, int *n_out, int *cut))[FS_PATH_MAX]
{
    LibSel &l = c->lib;
    int want = l.nmarked ? l.nmarked : (l.cur[0] ? 1 : 0);
    int take = want ? ListGrow::fit(want, FS_PATH_MAX) : 0;
    *cut = (l.nmarked ? l.marked_cut : 0) + (want - take);
    *n_out = 0;
    if (!take) {
        return 0;
    }
    char (*out)[FS_PATH_MAX] = (char (*)[FS_PATH_MAX])malloc((size_t)take * FS_PATH_MAX);
    if (!out) {
        *cut += take;
        return 0;
    }
    if (l.nmarked) {
        for (int i = 0; i < take; i++) {
            join(out[i], FS_PATH_MAX, l.dir, l.marked[i]);
        }
    } else {
        snprintf(out[0], FS_PATH_MAX, "%s", l.cur);
    }
    *n_out = take;
    return out;
}

static bool is_dir(CoreCtx *c, const char *p)
{
    uint64_t sz;
    bool d = false;
    return c->fs->stat(p, &sz, &d) && d;
}

static void note_error(Job *j, const char *what, const char *path)
{
    j->failed++;
    if (!j->first_err[0]) {
        snprintf(j->first_err, sizeof(j->first_err), "%s: %s", what, base_of(path));
    }
}

static void job_free(void)
{
    s_paths_run = false;
    if (!g_job) {
        return;
    }
    for (int i = 0; i < DEPTH; i++) {
        free(g_job->fr[i].ents);
    }
    free(g_job->srcs);
    delete g_job;
    g_job = 0;
}

static bool inside(const char *dir, const char *path)               // `path` is `dir` or below it
{
    size_t l = strlen(dir);
    return !strncasecmp(dir, path, l) && (path[l] == 0 || path[l] == '/');
}

static int job_begin(CoreCtx *c, int kind, bool from_clip, char *msg, int msglen)
{
    job_free();
    g_job = new Job();
    Job *j = g_job;
    j->kind = kind;
    if (from_clip) {
        int take = c->lib.nclip ? ListGrow::fit(c->lib.nclip, FS_PATH_MAX) : 0;
        j->srcs = take ? (char (*)[FS_PATH_MAX])malloc((size_t)take * FS_PATH_MAX) : 0;
        take = j->srcs ? take : 0;
        for (int i = 0; i < take; i++) {
            snprintf(j->srcs[j->nsrc++], FS_PATH_MAX, "%s", c->lib.clip[i]);
        }
        j->src_cut = c->lib.clip_cut + (c->lib.nclip - take);
        j->kind = c->lib.clip_move ? FJ_MOVE : FJ_COPY;
        snprintf(j->dest, sizeof(j->dest), "%s", c->lib.dir);
    } else {
        j->srcs = selection(c, &j->nsrc, &j->src_cut);
        snprintf(j->dest, sizeof(j->dest), "%s", c->media_dir);
    }
    if (!j->nsrc) {
        snprintf(msg, msglen, j->src_cut ? "No memory for the selection" : "Nothing is selected");
        job_free();
        return 1;
    }
    if (kind != FJ_DELETE || from_clip) {
        if (!j->dest[0] || !strcmp(j->dest, "/")) {
            snprintf(msg, msglen, "Pick a folder on a medium first");
            job_free();
            return 1;
        }
        for (int i = 0; i < j->nsrc; i++) {
            if (is_dir(c, j->srcs[i]) && inside(j->srcs[i], j->dest)) {
                snprintf(msg, msglen, "%s cannot go into itself", base_of(j->srcs[i]));
                job_free();
                return 1;
            }
        }
    }
    return 0;
}

// A copy never overwrites and never fails on a name that is taken (GitHub #42): "name.ext" becomes "name 1.ext", then "name 2.ext" ... A folder or a name
// without an extension gets the number at the end. `dst` is rewritten; false when nothing up to 999 is free.
static bool free_name(CoreCtx *c, char *dst, int n)
{
    uint64_t sz;
    bool d;
    if (!c->fs->stat(dst, &sz, &d)) {
        return true;
    }
    char stem[FS_PATH_MAX];
    snprintf(stem, sizeof(stem), "%s", dst);
    const char *b = base_of(stem);
    const char *dot = d ? 0 : strrchr(b, '.');
    char ext[48] = "";
    if (dot && dot != b) {
        snprintf(ext, sizeof(ext), "%s", dot);
        stem[dot - stem] = 0;
    }
    for (int k = 1; k < 1000; k++) {
        snprintf(dst, n, "%s %d%s", stem, k, ext);
        if (!c->fs->stat(dst, &sz, &d)) {
            return true;
        }
    }
    return false;
}

static bool there(CoreCtx *c, const char *p)
{
    uint64_t sz;
    bool d;
    return c->fs->stat(p, &sz, &d);
}

// A free name beside `path`: path + ext, then with a number
static bool beside(CoreCtx *c, const char *path, const char *ext, char *out)
{
    for (int k = 1; k < 10; k++) {
        char num[4] = "";
        if (k > 1) {
            snprintf(num, sizeof(num), "%d", k);
        }
        if (snprintf(out, FS_PATH_MAX, "%s%s%s", path, ext, num) >= FS_PATH_MAX) {
            return false;
        }
        if (!there(c, out)) {
            return true;
        }
    }
    return false;
}

// The complete copy takes the place of the file that is there. That one goes last: whatever fails, it is there under its name or as .old.
static bool replace_old(CoreCtx *c, Job *j)
{
    if (!j->over[0]) {
        return true;
    }
    char old[FS_PATH_MAX];
    const bool aside = beside(c, j->over, ".old", old) && c->fs->rename(j->over, old);
    if (!aside || !c->fs->rename(j->out_path, j->over)) {
        if (aside) {
            c->fs->rename(old, j->over);
        }
        c->fs->remove(j->out_path);
        note_error(j, "cannot replace", j->over);
        return false;
    }
    if (!c->fs->remove(old)) {
        note_error(j, "the old file could not be deleted", old);
    }
    return true;
}

// Opens the next file to copy: false when it cannot be (counted as failed), true when a copy is running
static bool start_copy(CoreCtx *c, Job *j, const char *src, const char *dst, bool delete_after)
{
    uint64_t sz = 0, dsz;
    bool d = false;
    const bool over = c->fs->stat(dst, &dsz, &d);
    if (over) {
        if (!j->paths) {
            j->skipped++;
            return false;
        }
        if (d) {
            note_error(j, "a folder has that name", dst);
            return false;
        }
        if (!j->answer) {
            j->asking = true;
            j->ask_del = delete_after;
            snprintf(j->ask_src, sizeof(j->ask_src), "%s", src);
            snprintf(j->ask_dst, sizeof(j->ask_dst), "%s", dst);
            return true;
        }
    }
    c->fs->stat(src, &sz, &d);
    c->fs->file_loading(true);
    j->in = c->fs->open(src, false);
    if (!j->in && c->fs->file_loading(true)) {
        j->waiting = true;
        j->wait_del = delete_after;
        j->wait_t = c->io->now_ms();
        if (src != j->wait_src) {                                // the retry passes wait_src and wait_dst themselves: snprintf from a buffer into
            snprintf(j->wait_src, sizeof(j->wait_src), "%s", src); // itself is undefined (glibc emptied it, test_menuctl on Linux, 2026-11-24)
        }
        if (dst != j->wait_dst) {
            snprintf(j->wait_dst, sizeof(j->wait_dst), "%s", dst);
        }
        snprintf(c->job_path, sizeof(c->job_path), "%s", c->fs->open_note());
        return true;
    }
    if (!j->in) {
        note_error(j, c->fs->stat(src, &sz, &d) ? "cannot read" : "gone (renamed, moved or deleted since)", src);
        return false;
    }
    snprintf(j->over, sizeof(j->over), "%s", over ? dst : "");
    if (!over) {
        snprintf(j->out_path, sizeof(j->out_path), "%s", dst);
    }
    if ((over && !beside(c, dst, ".part", j->out_path)) || !c->fs->save(j->out_path, "", 0)) {
        c->fs->close(j->in);
        j->in = 0;
        note_error(j, "cannot create (read only?)", dst);
        return false;
    }
    j->out = c->fs->open(j->out_path, true);
    if (!j->out || !j->out->writable()) {
        if (j->out) {
            c->fs->close(j->out);
        }
        j->out = 0;
        c->fs->close(j->in);
        j->in = 0;
        c->fs->remove(j->out_path);
        note_error(j, "cannot write", dst);
        return false;
    }
    j->pos = 0;
    j->size = j->in->size();
    snprintf(j->in_path, sizeof(j->in_path), "%s", src);
    j->delete_in_after = delete_after;
    snprintf(c->job_path, sizeof(c->job_path), "%s", base_of(src));
    return true;
}

static void push_frame(CoreCtx *c, Job *j, const char *src, const char *dst, bool remove_after)
{
    if (j->depth >= DEPTH) {
        note_error(j, "folders nested too deep", src);
        return;
    }
    Frame &f = j->fr[j->depth++];
    snprintf(f.src, sizeof(f.src), "%s", src);
    snprintf(f.dst, sizeof(f.dst), "%s", dst);
    f.n = f.i = 0;
    f.listed = false;
    f.remove_after = remove_after;
}

// A folder of the target: made, or (paths) there already and filled up
static bool make_dir(CoreCtx *c, Job *j, const char *dst)
{
    return (j->paths && is_dir(c, dst)) || c->fs->mkdir(dst);
}

// A file of the host in the way of a job by path: it is not moved, deleted or written over (hostown.h)
static bool hosts_file(int kind, const char *src, const char *dst)
{
    return kind == FJ_DELETE ? hostown(src, true) : hostown(dst, false) || (kind == FJ_MOVE && hostown(src, true));
}

// one item (a file or a folder, from the top list or from a folder): what its kind does with it
static void process_item(CoreCtx *c, Job *j, const char *src, const char *dst, bool dir)
{
    snprintf(c->job_path, sizeof(c->job_path), "%s", base_of(src));
    if (j->paths && hosts_file(j->kind, src, dst)) {
        note_error(j, "belongs to the host", src);
        return;
    }
    switch (j->kind) {
    case FJ_DELETE:
        if (dir) {
            push_frame(c, j, src, "", true);
        } else if (c->fs->remove(src)) {
            j->done_files++;
        } else {
            note_error(j, "cannot delete (read only?)", src);
        }
        break;
    case FJ_MOVE:
        if (!(j->paths && there(c, dst)) && c->fs->rename(src, dst)) {                      // the same medium: one rename, folder and all
            j->done_files++;
            break;
        }
        // another medium: copy, then delete
        if (dir) {
            if (!make_dir(c, j, dst)) {
                note_error(j, "cannot create folder", dst);
                break;
            }
            push_frame(c, j, src, dst, true);
        } else if (start_copy(c, j, src, dst, true)) {
            break;
        }
        break;
    default:
        if (dir) {
            if (!make_dir(c, j, dst)) {
                note_error(j, "cannot create folder", dst);
                break;
            }
            push_frame(c, j, src, dst, false);
        } else {
            start_copy(c, j, src, dst, false);
        }
        break;
    }
}

// Does one step. 0 more to do, 1 finished.
static int job_step(CoreCtx *c, Job *j, char *msg, int msglen)
{
    if (c->job_cancel) {
        if (j->in) {
            c->fs->close(j->in);
            c->fs->close(j->out);
            c->fs->remove(j->out_path);
            j->in = j->out = 0;
        }
        snprintf(msg, msglen, "Cancelled after %d file(s)", j->done_files);
        return 1;
    }
    if (j->asking) {
        return 0;
    }
    if (j->ask_src[0]) {                                    // answered: the file is copied over the one that is there, or left out (libfiles_answer)
        char s[FS_PATH_MAX], d[FS_PATH_MAX];
        snprintf(s, sizeof(s), "%s", j->ask_src);
        snprintf(d, sizeof(d), "%s", j->ask_dst);
        j->ask_src[0] = 0;
        if (j->answer) {
            start_copy(c, j, s, d, j->ask_del);
        }
        if (j->answer == 1 && !j->waiting) {
            j->answer = 0;
        }
        return 0;
    }
    if (j->waiting) {
        if (c->io->now_ms() - j->wait_t < 300) {
            c->io->delay_ms(20);
            return 0;
        }
        j->waiting = false;
        start_copy(c, j, j->wait_src, j->wait_dst, j->wait_del);     // still fetching: start_copy keeps the two paths as they are
        if (j->answer == 1 && !j->waiting) {
            j->answer = 0;
        }
        return 0;
    }
    if (j->in) {                                            // a chunk of the file being copied
        static uint8_t buf[CHUNK];
        uint32_t n = j->size - j->pos < CHUNK ? (uint32_t)(j->size - j->pos) : CHUNK;
        bool ok = n == 0 || (j->in->read(j->pos, buf, n) && j->out->write(j->pos, buf, n));
        j->pos += n;
        if (!ok) {
            note_error(j, "copy failed (full or gone)", j->in_path);
            c->fs->close(j->in);
            c->fs->close(j->out);
            c->fs->remove(j->out_path);
            j->in = j->out = 0;
        } else if (j->pos >= j->size) {
            const bool synced = j->out->sync();            // CoreFs::close has no result: the last block's fate is what sync says
            c->fs->close(j->in);
            c->fs->close(j->out);
            j->in = j->out = 0;
            if (!synced) {
                note_error(j, "copy failed (the last block was not written)", j->in_path);
                c->fs->remove(j->out_path);
            } else if (replace_old(c, j)) {
                j->done_files++;
                if (j->delete_in_after && !c->fs->remove(j->in_path)) {
                    note_error(j, "copied but not deleted", j->in_path);
                }
            }
        }
        int sub = j->size ? (int)(j->pos * 100 / j->size) : 100;
        c->job_pct = (j->si * 100 + (j->in ? sub : 100)) / (j->nsrc ? j->nsrc : 1);
        return 0;
    }
    if (j->depth) {                                         // an entry of the folder on top of the stack
        Frame &f = j->fr[j->depth - 1];
        if (!f.listed) {
            bool cut = false;
            int k = ListGrow::read(c->fs, f.src, &f.ents, &f.cap, 0, &cut);
            f.n = k < 0 ? 0 : k;
            f.i = 0;
            f.listed = true;
            if (k < 0) {
                note_error(j, "cannot read folder", f.src);
            } else if (cut) {
                note_error(j, "folder too large for the memory, the rest is not handled", f.src);
            }
            return 0;
        }
        if (f.i < f.n) {
            const FsEntry &e = f.ents[f.i++];
            char s[FS_PATH_MAX], d[FS_PATH_MAX];
            join(s, sizeof(s), f.src, e.name);
            join(d, sizeof(d), f.dst, e.name);
            process_item(c, j, s, d, e.dir);
            return 0;
        }
        if (f.remove_after && j->paths && j->kind == FJ_MOVE && j->skipped) {
            // a file was left out and is still in it: the folder stays
        } else if (f.remove_after && !c->fs->remove(f.src)) {
            note_error(j, "cannot remove folder", f.src);
        } else if (f.remove_after) {
            j->done_files++;
        }
        j->depth--;
        return 0;
    }
    if (j->si < j->nsrc) {                                  // the next item of the selection
        const char *s = j->srcs[j->si++];
        char d[FS_PATH_MAX];
        if (j->paths) {
            snprintf(d, sizeof(d), "%s", j->to);
        } else {
            join(d, sizeof(d), j->dest, base_of(s));
        }
        if (j->kind == FJ_COPY && !j->paths && !free_name(c, d, sizeof(d))) {
            note_error(j, "no free name for", d);
            c->job_pct = j->si * 100 / j->nsrc;
            return 0;
        }
        const bool dir = is_dir(c, s);
        j->top_dir |= dir;
        process_item(c, j, s, d, dir);
        c->job_pct = j->si * 100 / j->nsrc;
        return 0;
    }
    static const char *const verb[] = { "Copied", "Moved", "Deleted" };
    int w = j->nsrc == 1 && j->done_files == 1 && !j->top_dir ? snprintf(msg, msglen, "%s %s", verb[j->kind], base_of(j->srcs[0]))
                                                              : snprintf(msg, msglen, "%s %d item(s)", verb[j->kind], j->done_files);
    if (j->src_cut && w < msglen) {
        w += snprintf(msg + w, msglen - w, ", %d more not taken (memory)", j->src_cut);
    }
    if (j->skipped && w < msglen) {
        w += snprintf(msg + w, msglen - w, ", %d skipped (the name exists there)", j->skipped);
    }
    if (j->failed && w < msglen) {
        snprintf(msg + w, msglen - w, ", %d failed (%s)", j->failed, j->first_err);
    }
    return 1;
}

static int run_job(CoreCtx *c, int kind, bool from_clip, OpOut &o)
{
    if (s_paths_run) {
        snprintf(o.msg, o.msglen, "A file job is running already");
        return OPE_BUSY;
    }
    if (!c->job_step) {                                      // a caller that does not step: run it all
        if (job_begin(c, kind, from_clip, o.msg, o.msglen)) {
            return OPE_FAILED;
        }
        while (!job_step(c, g_job, o.msg, o.msglen)) {
        }
        job_free();
        return OPE_OK;
    }
    if (!g_job || (c->job_pct == 0 && !c->job_path[0] && !g_job->active)) {
        if (job_begin(c, kind, from_clip, o.msg, o.msglen)) {
            return OPE_FAILED;
        }
        g_job->active = true;
        o.more = true;
        return OPE_OK;
    }
    if (job_step(c, g_job, o.msg, o.msglen)) {
        job_free();
        o.more = false;
        return OPE_OK;
    }
    o.more = true;
    return OPE_OK;
}

static int op_copy_job(CoreCtx *c, const OpArgs &, OpOut &o) { return run_job(c, FJ_COPY, false, o); }
static int op_move_job(CoreCtx *c, const OpArgs &, OpOut &o) { return run_job(c, FJ_MOVE, false, o); }
static int op_delete_job(CoreCtx *c, const OpArgs &, OpOut &o) { return run_job(c, FJ_DELETE, false, o); }
static int op_paste_job(CoreCtx *c, const OpArgs &, OpOut &o) { return run_job(c, FJ_COPY, true, o); }

// ---- T389: the same three with their paths ----------------------------------------------------------------------------------------------------------
// `in` as every name of it is compared here: one slash between the names, none at the end, no dots or spaces at the end of a name (the medium drops them too). False: a name of dots
// alone ("..") or too long.
static bool plain_path(const char *in, char *out)
{
    int n = 0;
    while (*in) {
        while (*in == '/') in++;
        const int l = (int)strcspn(in, "/");
        int k = l;
        while (k && (in[k - 1] == '.' || in[k - 1] == ' ')) k--;
        if ((l && !k) || n + k + 2 > FS_PATH_MAX) {
            return false;
        }
        if (k) {
            out[n++] = '/';
            memcpy(out + n, in, (size_t)k);
            n += k;
        }
        in += l;
    }
    out[n] = 0;
    return n > 0;
}

static int refuse(Job *j, int code)
{
    free(j->srcs);
    delete j;
    return code;
}

static int job_paths(CoreCtx *c, int kind, const char *from_arg, const char *to_arg, OpOut &o)
{
    const char *why = g_job ? "A file job is running already" : libfiles_busy ? libfiles_busy() : 0;
    if (why) {
        snprintf(o.msg, o.msglen, "%s", why);
        return OPE_BUSY;
    }
    Job *j = new Job();
    j->srcs = (char (*)[FS_PATH_MAX])malloc(FS_PATH_MAX);
    if (!j->srcs) {
        snprintf(o.msg, o.msglen, "No memory for the job");
        return refuse(j, OPE_FAILED);
    }
    char *const from = j->srcs[0], *const dst = j->to, *const to = j->in_path;      // in_path: free until the first copy
    if (from_arg[0] != '/' || !plain_path(from_arg, from) || !strchr(from + 1, '/')) {
        snprintf(o.msg, o.msglen, "A file or folder on a medium is wanted, with its full path");
        return refuse(j, OPE_ARG);
    }
    if (!there(c, from)) {
        snprintf(o.msg, o.msglen, "%s is not there", base_of(from));
        return refuse(j, OPE_FAILED);
    }
    const bool dir = is_dir(c, from);
    if (kind != FJ_DELETE) {
        if (to_arg[0] != '/' || !plain_path(to_arg, to) || strlen(to) + strlen(base_of(from)) + 2 > sizeof(j->to)) {
            snprintf(o.msg, o.msglen, "The target is a full path on a medium");
            return refuse(j, OPE_ARG);
        }
        if (to_arg[strlen(to_arg) - 1] == '/' || is_dir(c, to)) {   // into that folder
            join(dst, sizeof(j->to), to, base_of(from));
        } else {
            snprintf(dst, sizeof(j->to), "%s", to);
        }
        // the short name of a FAT medium ("LONGNA~1.D64") names the same file as its long one: hostown_match
        if (!strcasecmp(from, dst) || (dir && inside(from, dst)) || (there(c, dst) && hostown_match(from, dst) == 1)) {
            snprintf(o.msg, o.msglen, "%s cannot go %s itself", base_of(from), dir ? "into" : "onto");
            return refuse(j, OPE_FAILED);
        }
    }
    if (hosts_file(kind, from, dst)) {
        snprintf(o.msg, o.msglen, "%s", HOSTOWN_WHY);
        return refuse(j, OPE_FAILED);
    }
    j->kind = kind;
    j->paths = true;
    j->many = dir;
    j->nsrc = 1;
    g_job = j;
    s_paths_run = true;
    snprintf(o.msg, o.msglen, "%s %s started", kind == FJ_COPY ? "Copy of" : kind == FJ_MOVE ? "Move of" : "Delete of", base_of(from));
    return OPE_OK;
}

static int op_copy(CoreCtx *c, const OpArgs &a, OpOut &o) { return job_paths(c, FJ_COPY, a.s(0), a.s(1), o); }
static int op_move(CoreCtx *c, const OpArgs &a, OpOut &o) { return job_paths(c, FJ_MOVE, a.s(0), a.s(1), o); }
static int op_delete(CoreCtx *c, const OpArgs &a, OpOut &o) { return job_paths(c, FJ_DELETE, a.s(0), "", o); }

static int op_step(CoreCtx *c, const OpArgs &, OpOut &o)
{
    if (!s_paths_run) {
        return OPE_OK;
    }
    if (!job_step(c, g_job, o.msg, o.msglen)) {
        o.more = true;
        return OPE_OK;
    }
    const bool bad = g_job->failed && !c->job_cancel;
    job_free();
    return bad ? OPE_FAILED : OPE_OK;
}

const char *libfiles_job()
{
    static const char *const n[] = { "Copying", "Moving", "Deleting" };
    return s_paths_run ? n[g_job->kind] : 0;
}

bool libfiles_question(char *text, int n, bool *all)
{
    if (!s_paths_run || !g_job->asking) {
        return false;
    }
    const char *p = g_job->ask_dst;
    const int l = (int)strlen(p);
    snprintf(text, n, "%s%s is there already. Write over it?", l > 130 ? "..." : "", l > 130 ? p + l - 130 : p);
    *all = g_job->many;
    return true;
}

void libfiles_answer(int a)
{
    if (!s_paths_run || !g_job->asking) {
        return;
    }
    g_job->asking = false;
    g_job->answer = a;
    if (!a) {
        g_job->ask_src[0] = 0;
        g_job->skipped++;
    }
}

// ---- the clipboard, marks, rename, new folder, home ------------------------------------------------------------------------------------------------
static int op_clip(CoreCtx *c, const OpArgs &a, OpOut &o)           // value 0 copy, 1 cut
{
    int n = 0, cut = 0;
    char (*sel)[FS_PATH_MAX] = selection(c, &n, &cut);
    if (!n) {
        free(sel);
        snprintf(o.msg, o.msglen, cut ? "No memory for the selection" : "Nothing is selected");
        return OPE_FAILED;
    }
    free(c->lib.clip);                                              // the clipboard takes the buffer over
    c->lib.clip = sel;
    c->lib.cap_clip = n;
    c->lib.nclip = n;
    c->lib.clip_cut = cut;
    c->lib.clip_move = a.i(0) != 0;
    int w = snprintf(o.msg, o.msglen, "%d item(s) on the clipboard (%s): open the target folder and paste", n, c->lib.clip_move ? "cut" : "copy");
    if (cut && w < o.msglen) {
        snprintf(o.msg + w, o.msglen - w, "; %d more marked were not taken (memory)", cut);
    }
    return OPE_OK;
}

static int op_nop(CoreCtx *, const OpArgs &, OpOut &) { return OPE_OK; }          // a node whose work is the menu's own (rename)

static int op_nop2(CoreCtx *, const OpArgs &, OpOut &) { return OPE_OK; }         // menu.t64: the menu itself opens the tape
static const ArgSpec path_arg[] = { ARG_PATH("path") };

static int op_mark_all(CoreCtx *c, const OpArgs &, OpOut &o)
{
    c->lib.mark_all = true;
    snprintf(o.msg, o.msglen, "Everything in this folder is marked");
    return OPE_OK;
}
static int op_mark_none(CoreCtx *c, const OpArgs &, OpOut &o)
{
    c->lib.mark_none = true;
    snprintf(o.msg, o.msglen, "Nothing is marked");
    return OPE_OK;
}

static bool name_ok(const char *n)
{
    if (!n[0] || !strcmp(n, ".") || !strcmp(n, "..")) {
        return false;
    }
    for (; *n; n++) {
        if (*n < 0x20 || strchr("/\\:*?\"<>|", *n)) {
            return false;
        }
    }
    return true;
}

static int op_rename(CoreCtx *c, const OpArgs &a, OpOut &o)
{
    const char *from = a.s(0), *name = a.s(1);
    if (!name_ok(name)) {
        snprintf(o.msg, o.msglen, "\"%s\" is not a name a file can have", name);
        return OPE_FAILED;
    }
    char to[FS_PATH_MAX];                                  // a folder path and a long name (255)
    snprintf(to, sizeof(to), "%s", from);
    char *sl = strrchr(to, '/');
    if (!sl) {
        return OPE_ARG;
    }
    snprintf(sl + 1, sizeof(to) - (sl + 1 - to), "%s", name);
    uint64_t sz;
    bool d;
    if (c->fs->stat(to, &sz, &d)) {
        snprintf(o.msg, o.msglen, "%s exists already", name);
        return OPE_FAILED;
    }
    if (!c->fs->rename(from, to)) {
        snprintf(o.msg, o.msglen, "Cannot rename %s (read only medium?)", base_of(from));
        return OPE_FAILED;
    }
    // The clipboard holds paths: the item renamed (or a folder above it) is the same item under its new name (GitHub #42: paste said "cannot read: <old name>")
    size_t fl = strlen(from);
    for (int i = 0; i < c->lib.nclip; i++) {
        char *cp = c->lib.clip[i];
        if (inside(from, cp) && (cp[fl] == 0 || cp[fl] == '/')) {
            char moved[FS_PATH_MAX];
            snprintf(moved, sizeof(moved), "%s%s", to, cp + fl);
            snprintf(cp, sizeof(c->lib.clip[i]), "%s", moved);
        }
    }
    snprintf(o.msg, o.msglen, "%s is now %s", base_of(from), name);
    return OPE_OK;
}

// T389 C23: a name with a '/' is a folder by its whole path; one without stands for a folder of the menu, as before.
static int mkdir_at(CoreCtx *c, const char *path, OpOut &o)
{
    char p[FS_PATH_MAX];
    if (path[0] != '/' || !plain_path(path, p) || !strchr(p + 1, '/') || !name_ok(base_of(p))) {
        snprintf(o.msg, o.msglen, "A new folder on a medium is wanted, with its full path");
        return OPE_ARG;
    }
    if (hostown(p, false)) {
        snprintf(o.msg, o.msglen, "%s", HOSTOWN_WHY);
        return OPE_FAILED;
    }
    if (!c->fs->mkdir(p)) {
        snprintf(o.msg, o.msglen, "Cannot create %s (exists as a file, or the medium is read only)", p);
        return OPE_FAILED;
    }
    snprintf(o.msg, o.msglen, "Folder %s made", p);
    return OPE_OK;
}

static int op_mkdir(CoreCtx *c, const OpArgs &a, OpOut &o)
{
    if (strchr(a.s(0), '/')) {
        return mkdir_at(c, a.s(0), o);
    }
    if (!name_ok(a.s(0))) {
        snprintf(o.msg, o.msglen, "\"%s\" is not a name a folder can have", a.s(0));
        return OPE_FAILED;
    }
    const char *dir = c->media_dir[0] ? c->media_dir : c->lib.dir;
    if (!dir[0] || !strcmp(dir, "/")) {
        snprintf(o.msg, o.msglen, "Pick a folder on a medium first");
        return OPE_FAILED;
    }
    char p[FS_PATH_MAX];                                  // a folder path and a long name (255)
    join(p, sizeof(p), dir, a.s(0));
    if (!c->fs->mkdir(p)) {
        snprintf(o.msg, o.msglen, "Cannot create %s (exists as a file, or the medium is read only)", p);
        return OPE_FAILED;
    }
    snprintf(o.msg, o.msglen, "Folder %s made", p);
    return OPE_OK;
}

// "lib.show": the Library opens on the folder of the file a state names (the disk in the drive, the cartridge, the last program); an empty state: the Library as it is
static int op_show(CoreCtx *c, const OpArgs &a, OpOut &o)
{
    const char *p = ops_state(c, a.s(0));
    if (p && *p) {
        snprintf(c->lib.want_dir, sizeof(c->lib.want_dir), "%s", p);
        char *sl = strrchr(c->lib.want_dir, '/');
        if (sl && sl != c->lib.want_dir) {
            *sl = 0;
        } else {
            c->lib.want_dir[0] = 0;
        }
    }
    snprintf(o.msg, o.msglen, "%s", c->lib.want_dir[0] ? c->lib.want_dir : "Library");
    return OPE_OK;
}

// T389 C25: with a path that folder, without one the folder of the menu.
static int op_set_home(CoreCtx *c, const OpArgs &a, OpOut &o)
{
    char p[FS_PATH_MAX];
    const char *dir = c->lib.dir;
    if (a.s(0)[0]) {
        if (a.s(0)[0] != '/' || !plain_path(a.s(0), p) || !is_dir(c, p) || strlen(p) >= sizeof(c->lib.home)) {
            snprintf(o.msg, o.msglen, "The home folder is a folder on a medium, with its full path");
            return OPE_ARG;
        }
        dir = p;
    } else if (!strcmp(dir, "/")) {
        snprintf(o.msg, o.msglen, "Open a folder first");
        return OPE_FAILED;
    }
    snprintf(c->lib.home, sizeof(c->lib.home), "%s", dir);
    OpIn in[2] = { in_str("key", HOME_DIR_KEY), in_str("value", dir) };
    OpResult r;
    ops_call(c, "settings.set", in, 2, &r);
    snprintf(o.msg, o.msglen, "Home folder is %s", dir);
    return OPE_OK;
}

// ---- states ------------------------------------------------------------------------------------------------------------------------------------------
static char sbuf[96];
static const char *state_folder(CoreCtx *c) { return c->lib.dir[0] ? c->lib.dir : "/"; }
static const char *state_marked(CoreCtx *c)
{
    snprintf(sbuf, sizeof(sbuf), "%d marked", c->lib.nmarked);
    return c->lib.nmarked ? sbuf : "none";
}
static const char *state_clip(CoreCtx *c)
{
    if (!c->lib.nclip) {
        return "empty";
    }
    snprintf(sbuf, sizeof(sbuf), "%d item(s), %s", c->lib.nclip, c->lib.clip_move ? "cut" : "copy");
    return sbuf;
}
static const char *state_cursor(CoreCtx *c) { return c->lib.cur[0] ? base_of(c->lib.cur) : "nothing"; }
static const char *state_home(CoreCtx *c) { return c->lib.home[0] ? c->lib.home : "not set"; }
static const char *state_has_clip(CoreCtx *c) { return c->lib.nclip ? "yes" : 0; }
static const char *state_has_sel(CoreCtx *c) { return c->lib.nmarked || c->lib.cur[0] ? "yes" : 0; }
static const char *state_in_media(CoreCtx *c) { return c->lib.dir[0] && strcmp(c->lib.dir, "/") ? "yes" : 0; }

static const ArgSpec value_arg[] = { ARG_INT("value", 0, 1) };
static const ArgSpec rename_args[] = { ARG_PATH("path"), ARG_STRING("name", 255) };
static const ArgSpec state_arg[] = { ARG_STRING("state", 60) };
static const ArgSpec name_arg[] = { ARG_STRING("name", FS_PATH_MAX - 1) };                  // a name, or a whole path (files.mkdir)
static const ArgSpec home_arg[] = { { "path", AT_STRING, 1, 0, 0, FS_PATH_MAX - 1 } };      // lo 1: may be left out (ops.cc)
static const ArgSpec from_to[] = { ARG_PATH("from"), ARG_PATH("to") };

void libfiles_register(OpRegistry &r)
{
    r.contributor("files");
    r.add_op("files.copy", from_to, 2, op_copy);
    r.add_op("files.move", from_to, 2, op_move);
    r.add_op("files.delete", path_arg, 1, op_delete);
    r.add_op("files.step", 0, 0, op_step);
    r.add_op("files.copy_job", 0, 0, op_copy_job);
    r.add_op("files.move_job", 0, 0, op_move_job);
    r.add_op("files.delete_job", 0, 0, op_delete_job);
    r.add_op("files.paste_job", 0, 0, op_paste_job);
    r.add_op("files.clip", value_arg, 1, op_clip);
    r.add_op("files.nop", 0, 0, op_nop);
    r.add_op("menu.t64", path_arg, 1, op_nop2);
    r.add_op("files.mark_all", 0, 0, op_mark_all);
    r.add_op("files.mark_none", 0, 0, op_mark_none);
    r.add_op("files.rename", rename_args, 2, op_rename);
    r.add_op("files.mkdir", name_arg, 1, op_mkdir);
    r.add_op("files.set_home", home_arg, 1, op_set_home);
    r.add_op("lib.show", state_arg, 1, op_show);
    r.add_state("files.folder", state_folder);
    r.add_state("files.marked", state_marked);
    r.add_state("files.clipboard", state_clip);
    r.add_state("files.cursor", state_cursor);
    r.add_state("files.home", state_home);
    r.add_state("files.has_clip", state_has_clip);
    r.add_state("files.has_selection", state_has_sel);
    r.add_state("files.in_media", state_in_media);
}
