// T352: the Share (see netshare.h). One worker thread owns the backend; callers wait with a time limit. Everything under `mu` except the backend calls.
#include "netshare.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

namespace netshare {

#define NS_PATH_MAX 520
#define RA_SLOTS 4
#define DIR_SLOTS 6
#define RETRY_MS 2000

const char *status_text(Status s)
{
    switch (s) {
    case ST_OK: return "Connected";
    case ST_NO_NETWORK: return "No network: check the cable or the WiFi";
    case ST_NO_SERVER: return "Server not found or not answering: check the name or address and that sharing is on";
    case ST_LOGIN: return "Login refused: check the user and the password";
    case ST_NO_SHARE: return "No such share or export: check the name, and that this board is allowed";
    case ST_READ_ONLY: return "Read only: switch the share to read and write here and on the server";
    case ST_NOT_FOUND: return "Not found";
    case ST_EXISTS: return "Already exists";
    case ST_NOT_EMPTY: return "Folder not empty";
    case ST_TIMEOUT: return "The server did not answer in time";
    case ST_IO: return "The connection broke";
    case ST_PROTO: return "The server speaks something this client does not know";
    case ST_NOMEM: return "Out of memory";
    case ST_FULL: return "The share is full";
    case ST_NAME: return "Name refused by the server";
    case ST_DENIED: return "No permission for this file";
    case ST_LIB_MISSING: return "Network library missing: put the host update (.txu) on the SD card and open F5 once";
    case ST_LIB_BAD: return "Network library does not fit this host: put the host update (.txu) on the SD card, open F5";
    case ST_LIB_NOMEM: return "Not enough memory for the network library: restart the board, then try again";
    case ST_LIST_LIMIT: return "Too many entries in this folder (5,000 at most): use a smaller folder";
    }
    return "Error";
}

void redact(const Config &c, char *out, size_t n)
{
    snprintf(out, n, "%s %s://%s/%s user=%s password=%s %s", c.name, c.type == TYPE_NFS ? "nfs" : "smb", c.server, c.path, c.user[0] ? c.user : "-",
             c.password[0] ? "***" : "-", c.read_only ? "ro" : "rw");
}

bool name_ok(const char *n)
{
    if (!n || !*n || !strcmp(n, ".") || !strcmp(n, "..")) {
        return false;
    }
    for (; *n; n++) {
        unsigned char c = (unsigned char)*n;
        if (c < 32 || c == 127 || c == '/' || c == '\\' || c == ':') {
            return false;
        }
    }
    return true;
}

namespace {

enum JobKind { J_CONNECT, J_LIST, J_STAT, J_OPEN, J_FETCH, J_FLUSH, J_SYNC, J_CLOSE, J_MKDIR, J_REMOVE, J_RENAME, J_STATFS };

struct Block {
    uint64_t idx;
    uint8_t *data;
    uint32_t len;
    int state;          // 0 pending, 1 ready, 2 failed
    Status st;
    uint32_t used;
};

}   // namespace

struct File::Impl {
    Share::Impl *s;
    char path[NS_PATH_MAX];
    Handle h;
    uint32_t gen;       // the connection generation h belongs to
    bool wr, open_ok;
    bool unc;           // data written and acknowledged but not yet synced to the server's disk
    uint64_t size;
    Block *blk[RA_SLOTS];
    uint8_t *wb;        // write-behind buffer
    uint64_t wb_off;
    uint32_t wb_len;
    int flush_inflight;
    Status werr;
    uint64_t last_end;
    int seq;
    int refs;
    uint32_t used;
};

namespace {

struct CEnt {
    uint64_t size;
    uint32_t mtime;
    uint32_t nameoff;
    uint8_t dir;
};
struct Listing {
    char path[NS_PATH_MAX];
    CEnt *e;
    int n, cap;
    char *pool;
    size_t pl, pcap;
    uint32_t t;
    bool valid;
};

struct Job {
    int kind, refs;
    bool done;
    Status st;
    Job *next;
    char path[NS_PATH_MAX], path2[NS_PATH_MAX];
    File::Impl *f;
    Block *blk;
    uint8_t *buf;       // FLUSH: the data (owned by the job)
    uint64_t off;
    uint32_t len;
    bool a, b, c;       // OPEN: write, create, trunc; REMOVE: dir
    Attr attr;
    uint64_t total, avail;
    Handle h;
    int lslot;
};

}   // namespace

struct Share::Impl {
    Backend *be;
    Os *os;
    Config cfg;
    void *mu, *cv;
    Job *qh, *qt;
    bool quit, worker_up, worker_exit;
    bool connected;
    Status last_err;
    uint32_t retry_at;
    uint32_t gen;
    Listing dirs[DIR_SLOTS];
    uint32_t tick;
    Stats st;
    uint32_t block, op_ms, net_ms, ttl;
    uint32_t idle_ms;       // connected, nothing open and nothing asked for this long: the backend disconnects (the library of the back ends goes back when no drive holds it)
    uint32_t activity;      // the last job's end
    int nfiles;             // File objects alive
    bool closing;           // shutdown(): the drive is being taken away; a caller does not wait for the worker's answer (the jobs it queued still fail there)
    bool hold;              // the server refused the login: no automatic try again until the user tests the drive (a NAS locks an account after a few wrong passwords)
    bool orphan;            // ~Share left while the worker was still in the back end: the worker frees everything when it comes back
    void (*del)(Backend *);

    uint32_t now() { return os->now_ms(); }
    void lockm() { os->lock(mu); }
    void unlockm() { os->unlock(mu); }
};

namespace {

void free_listing(Listing &l)
{
    free(l.e);
    free(l.pool);
    l.e = 0;
    l.pool = 0;
    l.n = l.cap = 0;
    l.pl = l.pcap = 0;
    l.valid = false;
}

void normpath(const char *in, char *out, size_t n)
{
    // collapse "//" and a trailing "/", always one leading "/"
    size_t o = 0;
    out[o++] = '/';
    for (const char *p = in; *p && o + 1 < n; p++) {
        if (*p == '/' && out[o - 1] == '/') {
            continue;
        }
        out[o++] = *p;
    }
    if (o > 1 && out[o - 1] == '/') {
        o--;
    }
    out[o] = 0;
}

void parent_of(const char *path, char *dir, size_t n, const char **name)
{
    const char *sl = strrchr(path, '/');
    size_t l = sl == path ? 1 : (size_t)(sl - path);
    if (l >= n) {
        l = n - 1;
    }
    memcpy(dir, path, l);
    dir[l] = 0;
    *name = sl + 1;
}

// every component of a normalised path is a name a drive can show: a path built from a listing entry never leaves its folder
bool path_ok(const char *np)
{
    const char *p = np;
    while (*p) {
        while (*p == '/') {
            p++;
        }
        const char *e = p;
        while (*e && *e != '/') {
            e++;
        }
        if (e > p) {
            char c[NS_NAME_MAX + 2];
            size_t l = (size_t)(e - p);
            if (l > NS_NAME_MAX) {
                return false;
            }
            memcpy(c, p, l);
            c[l] = 0;
            if (!name_ok(c)) {
                return false;
            }
        }
        p = e;
    }
    return true;
}

bool bad(Status s) { return s == ST_NO_SERVER || s == ST_TIMEOUT || s == ST_IO || s == ST_NO_NETWORK; }

struct ListCtx {
    Listing *l;
    Status st;
};
bool list_cb(void *ctx, const Entry &e)
{
    ListCtx *c = (ListCtx *)ctx;
    Listing *l = c->l;
    size_t nl = strlen(e.name) + 1;
    if (!name_ok(e.name)) {
        return true;                    // a name that could leave its folder is not listed
    }
    if (l->n >= NS_LIST_MAX || l->pl + nl > NS_LIST_POOL) {
        c->st = ST_LIST_LIMIT;
        return false;
    }
    if (l->n == l->cap) {
        int nc = l->cap ? l->cap * 2 : 64;
        CEnt *ne = (CEnt *)realloc(l->e, nc * sizeof(CEnt));
        if (!ne) {
            c->st = ST_NOMEM;
            return false;
        }
        l->e = ne;
        l->cap = nc;
    }
    if (l->pl + nl > l->pcap) {
        size_t nc = l->pcap ? l->pcap * 2 : 4096;
        while (nc < l->pl + nl) {
            nc *= 2;
        }
        char *np = (char *)realloc(l->pool, nc);
        if (!np) {
            c->st = ST_NOMEM;
            return false;
        }
        l->pool = np;
        l->pcap = nc;
    }
    memcpy(l->pool + l->pl, e.name, nl);
    CEnt &x = l->e[l->n++];
    x.size = e.size;
    x.mtime = e.mtime;
    x.dir = e.dir;
    x.nameoff = (uint32_t)l->pl;
    l->pl += nl;
    return true;
}

void job_release(Share::Impl *s, Job *j)      // mu held
{
    if (--j->refs == 0) {
        free(j->buf);
        delete j;
    }
    (void)s;
}

void file_release(Share::Impl *s, File::Impl *f);      // mu held

// the worker, mu held on entry and exit
void run_job(Share::Impl *s, Job *j)
{
    Backend *be = s->be;
    File::Impl *f = j->f;
    Status st = ST_OK;
    uint32_t t0 = s->now();
    s->unlockm();
    const bool gated = s->os->gate_enter();
    for (;;) {
        if (!s->connected) {
            if (j->kind != J_CONNECT && (s->hold || (s->retry_at && (int32_t)(s->retry_at - t0) > 0))) {
                st = s->last_err;           // down: fail at once, no waiting
                goto done;
            }
            st = be->connect();
            s->lockm();
            if (st == ST_OK) {
                s->connected = true;
                s->gen++;
                s->st.reconnects++;
                s->last_err = ST_OK;
                s->retry_at = 0;
                s->hold = false;
            } else {
                s->last_err = st;
                s->retry_at = s->now() + RETRY_MS;
                s->hold = st == ST_LOGIN;
            }
            s->unlockm();
            if (st != ST_OK) {
                goto done;
            }
        }
        break;
    }
    switch (j->kind) {
    case J_CONNECT:
        st = ST_OK;
        break;
    case J_STAT:
        st = be->stat(j->path, &j->attr);
        break;
    case J_LIST: {
        Listing tmp;
        memset(&tmp, 0, sizeof(tmp));
        ListCtx c = { &tmp, ST_OK };
        st = be->list(j->path, list_cb, &c);
        if (st == ST_OK && c.st != ST_OK) {
            st = c.st;
        }
        s->lockm();
        if (st == ST_OK) {
            Listing &d = s->dirs[j->lslot];
            free_listing(d);
            d = tmp;
            snprintf(d.path, sizeof(d.path), "%s", j->path);
            d.t = s->now();
            d.valid = true;
        } else {
            free_listing(tmp);
        }
        s->unlockm();
        break;
    }
    case J_OPEN: {
        Handle h = 0;
        st = be->open(j->path, j->a, j->b, j->c, &h);
        j->h = h;
        if (st == ST_OK) {
            Attr a;
            Status sst = be->stat(j->path, &a);
            if (sst == ST_OK) {
                j->attr = a;
            } else if (j->a && !j->c) {     // T367: a writer that keeps what is there needs the size: 0 would put its data over the start
                be->close(h);
                j->h = 0;
                st = sst == ST_NOT_FOUND ? ST_IO : sst;
            } else {
                j->attr.size = 0;
            }
        }
        break;
    }
    case J_FETCH:
    case J_FLUSH:
    case J_SYNC:
    case J_CLOSE: {
        if (j->kind == J_CLOSE) {
            if (f->h && f->gen == s->gen) {
                be->close(f->h);
            }
            f->h = 0;
            break;
        }
        bool lost = false;                          // T367: an earlier block of this file did not arrive: no later one is sent, it would leave a hole
        if (f->gen != s->gen || !f->h) {           // the connection was remade: open by path again, no create, no truncate
            if (f->h && f->gen == s->gen) {
                be->close(f->h);
            }
            Handle h = 0;
            st = be->open(f->path, f->wr, false, false, &h);
            if (st != ST_OK) {
                break;
            }
            f->h = h;
            f->gen = s->gen;
            if (f->unc) {                   // the connection broke after writes the server had not made safe: they may be gone, say so
                s->lockm();
                f->werr = ST_IO;
                f->unc = false;
                s->unlockm();
            }
        }
        s->lockm();
        lost = f->werr != ST_OK;
        s->unlockm();
        if (j->kind == J_SYNC) {
            st = be->sync(f->h);
            if (st == ST_OK) {
                f->unc = false;
            }
        } else if (j->kind == J_FLUSH) {
            uint32_t io = be->max_io(), done = 0;
            while (done < j->len && st == ST_OK && !lost) {
                uint32_t n = j->len - done < io ? j->len - done : io;
                st = be->write(f->h, j->off + done, j->buf + done, n);
                done += n;
            }
            if (st == ST_OK && !lost) {
                f->unc = true;
            }
        } else {
            Block *b = j->blk;
            uint32_t io = be->max_io(), got = 0;
            while (got < s->block && st == ST_OK) {
                uint32_t n = s->block - got < io ? s->block - got : io, g = 0;
                st = be->read(f->h, b->idx * s->block + got, b->data + got, n, &g);
                got += g;
                if (g == 0) {
                    break;                  // the end of the file (a short answer is not: the server may cut a read at its own size)
                }
            }
            b->len = got;
        }
        break;
    }
    case J_MKDIR: st = be->mkdir(j->path); break;
    case J_REMOVE: st = be->remove(j->path, j->a); break;
    case J_RENAME: st = be->rename(j->path, j->path2); break;
    case J_STATFS: st = be->statfs(&j->total, &j->avail); break;
    }
done:
    if (gated) {
        s->os->gate_leave();
    }
    s->lockm();
    if (bad(st) && j->kind != J_CONNECT && s->connected) {
        s->unlockm();
        be->disconnect();
        s->lockm();
        s->connected = false;
        s->last_err = st;
        s->retry_at = s->now() + RETRY_MS;
    }
    j->st = st;
    j->done = true;
    if (j->kind == J_FETCH) {
        j->blk->st = st;
        j->blk->state = st == ST_OK ? 1 : 2;
    }
    if (j->kind == J_FLUSH) {
        f->flush_inflight--;
        if (st != ST_OK) {
            f->werr = st;
        }
    }
    if (j->kind == J_OPEN && st == ST_OK && j->refs == 1) {       // the caller gave up: nobody will own the handle
        s->unlockm();
        be->close(j->h);
        s->lockm();
    }
    if (j->f && j->kind != J_OPEN) {
        file_release(s, j->f);
    }
    s->st.jobs++;
    s->activity = s->now();
    (void)t0;
    s->os->cond_broadcast(s->cv);
    job_release(s, j);
}

void free_all(Share::Impl *s)         // the worker has left the back end; nobody holds the Share
{
    for (int i = 0; i < DIR_SLOTS; i++) {
        free_listing(s->dirs[i]);
    }
    Os *os = s->os;
    void *mu = s->mu, *cv = s->cv;
    Backend *be = s->be;
    void (*del)(Backend *) = s->del;
    memset(&s->cfg, 0, sizeof(s->cfg));           // the password does not stay in a freed block
    delete s;
    os->mutex_free(mu);
    os->cond_free(cv);
    if (del) {
        del(be);
    }
}

void worker(void *arg)
{
    Share::Impl *s = (Share::Impl *)arg;
    s->lockm();
    while (!s->quit) {
        if (!s->qh) {
            if (s->connected && s->idle_ms && s->nfiles == 0 && (int32_t)(s->now() - s->activity - s->idle_ms) >= 0) {
                s->connected = false;               // the next call connects again (last_err stays OK: this is no failure)
                s->last_err = ST_OK;
                s->retry_at = 0;
                s->unlockm();
                s->be->disconnect();
                s->lockm();
                continue;
            }
            s->os->cond_wait(s->cv, s->mu, 1000);
            continue;
        }
        Job *j = s->qh;
        s->qh = j->next;
        if (!s->qh) {
            s->qt = 0;
        }
        run_job(s, j);
    }
    // fail what is queued
    while (s->qh) {
        Job *j = s->qh;
        s->qh = j->next;
        j->st = ST_IO;
        j->done = true;
        if (j->kind == J_FETCH) {
            j->blk->state = 2;
            j->blk->st = ST_IO;
        }
        if (j->kind == J_FLUSH) {
            j->f->flush_inflight--;
        }
        if (j->f && j->kind != J_OPEN) {
            file_release(s, j->f);
        }
        job_release(s, j);
    }
    s->worker_exit = true;
    s->os->cond_broadcast(s->cv);
    bool orphan = s->orphan;
    s->unlockm();
    if (orphan) {                   // ~Share gave up on this worker while it was in the back end; nobody else owns the state any more
        free_all(s);
    }
}

Job *job_new(int kind)
{
    Job *j = new Job();
    memset(j, 0, sizeof(*j));
    j->kind = kind;
    j->refs = 2;            // the caller and the worker
    return j;
}

void enqueue(Share::Impl *s, Job *j)      // mu held
{
    j->next = 0;
    if (s->qt) {
        s->qt->next = j;
    } else {
        s->qh = j;
    }
    s->qt = j;
    s->os->cond_broadcast(s->cv);
}

// Wait until done or until the deadline (mu held). Releases the caller's reference.
Status finish(Share::Impl *s, Job *j, uint32_t ms)
{
    uint32_t t0 = s->now();
    if (s->closing) {
        ms = 0;
    }
    while (!j->done) {
        uint32_t el = s->now() - t0;
        if (el >= ms) {
            break;
        }
        s->os->cond_wait(s->cv, s->mu, ms - el);
    }
    Status st = j->done ? j->st : ST_TIMEOUT;
    if (!j->done) {
        s->st.timeouts++;
    }
    return st;
}

// the answer comes at once while the server is known to be down
bool down_fast(Share::Impl *s, Status *st)      // mu held
{
    if (!s->connected && s->last_err != ST_OK && (s->hold || (s->retry_at && (int32_t)(s->retry_at - s->now()) > 0))) {      // retry_at 0: no attempt has failed yet (0 minus a clock past 24.8 days is positive as int32)
        *st = s->last_err;
        return true;
    }
    return false;
}

void file_release(Share::Impl *s, File::Impl *f)      // mu held
{
    if (--f->refs > 0) {
        return;
    }
    s->nfiles--;
    for (int i = 0; i < RA_SLOTS; i++) {
        if (f->blk[i]) {
            free(f->blk[i]->data);
            delete f->blk[i];
        }
    }
    free(f->wb);
    delete f;
    (void)s;
}

void drop_dirs(Share::Impl *s)      // mu held
{
    for (int i = 0; i < DIR_SLOTS; i++) {
        s->dirs[i].valid = false;
    }
}

}   // namespace

Share::Share(Backend *b, Os *os, const Config &cfg) : p(new Impl())
{
    memset(p, 0, sizeof(*p));
    p->be = b;
    p->os = os;
    p->cfg = cfg;
    p->block = cfg.block ? cfg.block : 65536;
    p->op_ms = cfg.op_ms ? cfg.op_ms : 6000;
    p->net_ms = cfg.net_ms ? cfg.net_ms : 5000;
    p->ttl = cfg.dir_ttl_ms ? cfg.dir_ttl_ms : 4000;
    p->idle_ms = cfg.idle_ms == 0xFFFFFFFFu ? 0 : (cfg.idle_ms ? cfg.idle_ms : 60000);
    p->mu = os->mutex_new();
    p->cv = os->cond_new();
    p->last_err = ST_NO_SERVER;
    p->worker_up = os->thread_start(worker, p, b->stack_bytes());
}

Share::~Share()
{
    Impl *s = p;
    s->lockm();
    s->quit = true;
    s->os->cond_broadcast(s->cv);
    uint32_t t0 = s->now();
    while (s->worker_up && !s->worker_exit && s->now() - t0 < s->net_ms + 2000) {
        s->os->cond_wait(s->cv, s->mu, 200);
    }
    bool gone = s->worker_exit || !s->worker_up;
    if (!gone) {
        s->orphan = true;   // the worker is stuck in the back end: it frees the state and the back end when it comes out (a back end and its library are never taken from under a running worker)
    }
    s->unlockm();
    if (gone) {
        free_all(s);
    }
}

void Share::shutdown()
{
    p->lockm();
    p->hold = true;
    p->closing = true;
    p->last_err = ST_IO;
    p->connected = false;       // the worker disconnects the back end when its call is over: it has the true state of the connection
    drop_dirs(p);
    p->os->cond_broadcast(p->cv);
    p->unlockm();
}

void Share::adopt(void (*del)(Backend *))
{
    p->lockm();
    p->del = del;
    p->unlockm();
}

const Config &Share::config() const { return p->cfg; }
Stats Share::stats() const { return p->st; }

Status Share::state() const
{
    p->lockm();
    Status r = p->connected ? ST_OK : p->last_err;
    p->unlockm();
    return r;
}

void Share::drop_cache()
{
    p->lockm();
    drop_dirs(p);
    p->unlockm();
}

Status Share::connect()
{
    Impl *s = p;
    s->lockm();
    s->retry_at = 0;            // an explicit request tries now, also after a refused login
    s->hold = false;
    Job *j = job_new(J_CONNECT);
    enqueue(s, j);
    Status st = finish(s, j, s->op_ms + s->net_ms);
    job_release(s, j);
    s->unlockm();
    return st;
}

// The listing of np: from the cache, else fetched (the worker, at most op_ms). mu held on entry and on exit; *out stays valid only while mu is held.
static Status get_listing(Share::Impl *s, const char *np, Listing **out)
{
    for (int pass = 0; pass < 2; pass++) {
        Listing *l = 0;
        for (int i = 0; i < DIR_SLOTS; i++) {
            if (s->dirs[i].valid && !strcmp(s->dirs[i].path, np) && s->now() - s->dirs[i].t < s->ttl) {
                l = &s->dirs[i];
            }
        }
        if (l) {
            s->st.dir_hits++;
            *out = l;
            return ST_OK;
        }
        if (pass == 1) {
            break;
        }
        s->st.dir_misses++;
        Status st;
        if (down_fast(s, &st)) {
            return st;
        }
        int slot = 0;
        uint32_t oldest = 0xFFFFFFFFu;
        for (int i = 0; i < DIR_SLOTS; i++) {
            if (!s->dirs[i].valid) {
                slot = i;
                break;
            }
            if (s->dirs[i].t < oldest) {
                oldest = s->dirs[i].t;
                slot = i;
            }
        }
        Job *j = job_new(J_LIST);
        snprintf(j->path, sizeof(j->path), "%s", np);
        j->lslot = slot;
        enqueue(s, j);
        st = finish(s, j, s->op_ms);
        job_release(s, j);
        if (st != ST_OK) {
            return st;
        }
    }
    return ST_IO;
}

Status Share::list(const char *path, Entry *out, int max, int *n)
{
    Impl *s = p;
    char np[NS_PATH_MAX];
    normpath(path, np, sizeof(np));
    *n = 0;
    if (!path_ok(np)) {
        return ST_NAME;
    }
    s->lockm();
    Listing *l = 0;
    Status st = get_listing(s, np, &l);
    if (st == ST_OK) {
        int k = l->n < max ? l->n : max;
        for (int i = 0; i < k; i++) {
            const CEnt &e = l->e[i];
            snprintf(out[i].name, sizeof(out[i].name), "%s", l->pool + e.nameoff);
            out[i].dir = e.dir;
            out[i].size = e.size;
            out[i].mtime = e.mtime;
        }
        *n = k;
    }
    s->unlockm();
    return st;
}

struct DirList::Impl {
    CEnt *e;
    char *pool;
    int n;
};

int DirList::count() const { return i->n; }
bool DirList::get(int k, Entry *out) const
{
    if (k < 0 || k >= i->n) {
        return false;
    }
    const CEnt &e = i->e[k];
    snprintf(out->name, sizeof(out->name), "%s", i->pool + e.nameoff);
    out->dir = e.dir;
    out->size = e.size;
    out->mtime = e.mtime;
    return true;
}
DirList::~DirList()
{
    free(i->e);
    free(i->pool);
    delete i;
}

Status Share::list_all(const char *path, DirList **out)
{
    Impl *s = p;
    char np[NS_PATH_MAX];
    normpath(path, np, sizeof(np));
    *out = 0;
    if (!path_ok(np)) {
        return ST_NAME;
    }
    s->lockm();
    Listing *l = 0;
    Status st = get_listing(s, np, &l);
    if (st == ST_OK) {
        DirList *d = new DirList();
        d->i = new DirList::Impl();
        d->i->n = l->n;
        d->i->e = (CEnt *)malloc((l->n ? l->n : 1) * sizeof(CEnt));
        d->i->pool = (char *)malloc(l->pl ? l->pl : 1);
        if (!d->i->e || !d->i->pool) {
            st = ST_NOMEM;
            free(d->i->e);
            free(d->i->pool);
            delete d->i;
            ::operator delete(d);
        } else {
            memcpy(d->i->e, l->e, l->n * sizeof(CEnt));
            memcpy(d->i->pool, l->pool, l->pl);
            *out = d;
        }
    }
    s->unlockm();
    return st;
}

Status Share::stat(const char *path, Attr *a)
{
    Impl *s = p;
    char np[NS_PATH_MAX], dir[NS_PATH_MAX];
    normpath(path, np, sizeof(np));
    if (!strcmp(np, "/")) {
        a->dir = true;
        a->size = 0;
        a->mtime = 0;
        return ST_OK;
    }
    const char *name;
    if (!path_ok(np)) {
        return ST_NAME;
    }
    parent_of(np, dir, sizeof(dir), &name);
    s->lockm();
    for (int i = 0; i < DIR_SLOTS; i++) {
        Listing &l = s->dirs[i];
        if (l.valid && !strcmp(l.path, dir) && s->now() - l.t < s->ttl) {
            for (int k = 0; k < l.n; k++) {
                if (!strcmp(l.pool + l.e[k].nameoff, name)) {
                    a->dir = l.e[k].dir;
                    a->size = l.e[k].size;
                    a->mtime = l.e[k].mtime;
                    s->st.dir_hits++;
                    s->unlockm();
                    return ST_OK;
                }
            }
            break;              // not in the listing: a listing of up to dir_ttl_ms ago may miss a file that came since, so the server is asked (a replace question depends on it)
        }
    }
    Status st;
    if (down_fast(s, &st)) {
        s->unlockm();
        return st;
    }
    Job *j = job_new(J_STAT);
    snprintf(j->path, sizeof(j->path), "%s", np);
    enqueue(s, j);
    st = finish(s, j, s->op_ms);
    if (st == ST_OK) {
        *a = j->attr;
    }
    job_release(s, j);
    s->unlockm();
    return st;
}

static Status simple(Share::Impl *s, int kind, const char *a, const char *b, bool flag)
{
    char na[NS_PATH_MAX], nb[NS_PATH_MAX];
    normpath(a, na, sizeof(na));
    if (b) {
        normpath(b, nb, sizeof(nb));
    }
    if (!path_ok(na) || (b && !path_ok(nb))) {
        return ST_NAME;
    }
    if (s->cfg.read_only && (kind == J_MKDIR || kind == J_REMOVE || kind == J_RENAME)) {
        return ST_READ_ONLY;
    }
    s->lockm();
    Status st;
    if (down_fast(s, &st)) {
        s->unlockm();
        return st;
    }
    Job *j = job_new(kind);
    snprintf(j->path, sizeof(j->path), "%s", na);
    if (b) {
        snprintf(j->path2, sizeof(j->path2), "%s", nb);
    }
    j->a = flag;
    enqueue(s, j);
    st = finish(s, j, s->op_ms);
    drop_dirs(s);
    job_release(s, j);
    s->unlockm();
    return st;
}

Status Share::mkdir(const char *path) { return simple(p, J_MKDIR, path, 0, false); }
Status Share::rename(const char *from, const char *to) { return simple(p, J_RENAME, from, to, false); }

Status Share::remove(const char *path)
{
    Attr a;
    Status st = stat(path, &a);
    if (st != ST_OK) {
        return st;
    }
    return simple(p, J_REMOVE, path, 0, a.dir);
}

Status Share::statfs(uint64_t *total, uint64_t *avail)
{
    Impl *s = p;
    s->lockm();
    Status st;
    if (down_fast(s, &st)) {
        s->unlockm();
        return st;
    }
    Job *j = job_new(J_STATFS);
    enqueue(s, j);
    st = finish(s, j, s->op_ms);
    if (st == ST_OK) {
        *total = j->total;
        *avail = j->avail;
    }
    job_release(s, j);
    s->unlockm();
    return st;
}

// ---- files -------------------------------------------------------------------------------------------------------------------------------

Status Share::open(const char *path, bool write, bool create, bool trunc, File **out)
{
    Impl *s = p;
    char np[NS_PATH_MAX];
    normpath(path, np, sizeof(np));
    if ((write || create || trunc) && s->cfg.read_only) {
        return ST_READ_ONLY;                // create and truncate change the share, with or without a write flag
    }
    if (!path_ok(np)) {
        return ST_NAME;
    }
    s->lockm();
    Status st;
    if (down_fast(s, &st)) {
        s->unlockm();
        return st;
    }
    Job *j = job_new(J_OPEN);
    snprintf(j->path, sizeof(j->path), "%s", np);
    j->a = write;
    j->b = create;
    j->c = trunc;
    enqueue(s, j);
    st = finish(s, j, s->op_ms);
    if (st == ST_OK) {
        File *f = new File();
        File::Impl *i = new File::Impl();
        memset(i, 0, sizeof(*i));
        i->s = s;
        snprintf(i->path, sizeof(i->path), "%s", np);
        i->h = j->h;
        i->gen = s->gen;
        i->wr = write;
        i->size = j->attr.size;
        i->refs = 1;
        s->nfiles++;
        f->i = i;
        *out = f;
        if (create || trunc) {
            drop_dirs(s);
        }
    }
    job_release(s, j);
    s->unlockm();
    return st;
}

uint64_t File::size() const { return i->size; }
bool File::writable() const { return i->wr; }

static void touch_blocks_drop(File::Impl *f)      // mu held: forget the read blocks (a write is coming through)
{
    for (int k = 0; k < RA_SLOTS; k++) {
        Block *b = f->blk[k];
        if (b && b->state != 0) {
            free(b->data);
            delete b;
            f->blk[k] = 0;
        }
    }
}

static Status start_fetch(Share::Impl *s, File::Impl *f, uint64_t idx, Block **out)     // mu held
{
    for (int k = 0; k < RA_SLOTS; k++) {
        if (f->blk[k] && f->blk[k]->idx == idx) {
            *out = f->blk[k];
            return ST_OK;
        }
    }
    int slot = -1;
    uint32_t oldest = 0xFFFFFFFFu;
    for (int k = 0; k < RA_SLOTS; k++) {
        if (!f->blk[k]) {
            slot = k;
            break;
        }
        if (f->blk[k]->state != 0 && f->blk[k]->used <= oldest) {
            oldest = f->blk[k]->used;
            slot = k;
        }
    }
    if (slot < 0) {
        return ST_NOMEM;
    }
    if (f->blk[slot]) {
        free(f->blk[slot]->data);
        delete f->blk[slot];
        f->blk[slot] = 0;
    }
    Block *b = new Block();
    b->data = (uint8_t *)malloc(s->block);
    if (!b->data) {
        delete b;
        return ST_NOMEM;
    }
    b->idx = idx;
    b->len = 0;
    b->state = 0;
    b->st = ST_OK;
    b->used = ++s->tick;
    f->blk[slot] = b;
    Job *j = job_new(J_FETCH);
    j->f = f;
    j->blk = b;
    f->refs++;
    enqueue(s, j);
    job_release(s, j);          // the caller does not wait on the job itself but on the block
    *out = b;
    return ST_OK;
}

// T367: the first write error of a file stays (werr is never cleared) and what waits to be written goes. A later block would leave a hole that nobody sees in
// the size, and an upload that continues would trust it.
static Status write_failed(File::Impl *f, Status st)      // mu held
{
    if (f->werr == ST_OK) {
        f->werr = st;
    }
    free(f->wb);
    f->wb = 0;
    f->wb_len = 0;
    return f->werr;
}

static Status flush_wb(Share::Impl *s, File::Impl *f, bool wait)      // mu held
{
    if (f->wb_len) {
        // one flush in flight at a time
        uint32_t t0 = s->now();
        while (f->flush_inflight > 0 && s->now() - t0 < s->op_ms) {
            s->os->cond_wait(s->cv, s->mu, s->op_ms - (s->now() - t0));
        }
        if (f->flush_inflight > 0) {
            return write_failed(f, ST_TIMEOUT);
        }
        if (f->werr != ST_OK) {
            return write_failed(f, f->werr);
        }
        Status st;
        if (down_fast(s, &st)) {
            return write_failed(f, st);
        }
        Job *j = job_new(J_FLUSH);
        j->f = f;
        j->buf = f->wb;
        j->off = f->wb_off;
        j->len = f->wb_len;
        f->wb = 0;
        f->wb_len = 0;
        f->flush_inflight++;
        f->refs++;
        s->st.flushes++;
        enqueue(s, j);
        if (wait) {
            st = finish(s, j, s->op_ms * 2);
        }
        job_release(s, j);
        if (wait && st != ST_OK) {
            return write_failed(f, st);
        }
    }
    if (wait) {
        uint32_t t0 = s->now();
        while (f->flush_inflight > 0 && s->now() - t0 < s->op_ms * 2) {
            s->os->cond_wait(s->cv, s->mu, s->op_ms * 2 - (s->now() - t0));
        }
        if (f->flush_inflight > 0) {
            return write_failed(f, ST_TIMEOUT);
        }
    }
    return f->werr;
}

Status File::read(uint64_t off, void *buf, uint32_t len, uint32_t *got)
{
    File::Impl *f = i;
    Share::Impl *s = f->s;
    uint8_t *dst = (uint8_t *)buf;
    uint32_t done = 0;
    *got = 0;
    s->lockm();
    s->st.reads++;
    if (f->wb_len || f->flush_inflight) {
        Status w = flush_wb(s, f, true);
        if (w != ST_OK) {
            s->unlockm();
            return w;
        }
    }
    uint32_t deadline = s->now() + s->op_ms;
    uint64_t start = off;
    while (len > 0 && off < f->size) {
        uint64_t idx = off / s->block;
        Block *b = 0;
        bool hit = false;
        for (int k = 0; k < RA_SLOTS; k++) {
            if (f->blk[k] && f->blk[k]->idx == idx) {
                b = f->blk[k];
                hit = b->state == 1;
            }
        }
        if (!b) {
            Status st = start_fetch(s, f, idx, &b);
            if (st != ST_OK) {
                s->unlockm();
                return st;
            }
        }
        if (hit) {
            s->st.cache_hits++;
        }
        while (b->state == 0) {
            int32_t left = (int32_t)(deadline - s->now());
            if (left <= 0) {
                s->st.timeouts++;
                s->unlockm();
                return ST_TIMEOUT;
            }
            s->os->cond_wait(s->cv, s->mu, (uint32_t)left);
        }
        if (b->state == 2) {
            Status st = b->st;
            for (int k = 0; k < RA_SLOTS; k++) {
                if (f->blk[k] == b) {
                    free(b->data);
                    delete b;
                    f->blk[k] = 0;
                }
            }
            s->unlockm();
            return st;
        }
        b->used = ++s->tick;
        uint64_t bo = off - idx * s->block;
        if (bo >= b->len) {
            break;              // the end of the file
        }
        uint32_t n = b->len - (uint32_t)bo;
        if (n > len) {
            n = len;
        }
        memcpy(dst + done, b->data + bo, n);
        done += n;
        off += n;
        len -= n;
    }
    // read-ahead: a second read that continues the first
    if (done) {
        if (start == f->last_end) {
            f->seq++;
        } else {
            f->seq = 0;
        }
        f->last_end = off;
        if (f->seq >= 1) {
            uint64_t next = off / s->block + 1;
            for (int a = 0; a < (f->seq >= 3 ? 2 : 1); a++) {
                if ((next + a) * s->block < f->size) {
                    Block *nb;
                    bool had = false;
                    for (int k = 0; k < RA_SLOTS; k++) {
                        if (f->blk[k] && f->blk[k]->idx == next + a) {
                            had = true;
                        }
                    }
                    if (!had && start_fetch(s, f, next + a, &nb) == ST_OK) {
                        s->st.prefetch++;
                    }
                }
            }
        }
    }
    *got = done;
    s->unlockm();
    return ST_OK;
}

Status File::write(uint64_t off, const void *buf, uint32_t len)
{
    File::Impl *f = i;
    Share::Impl *s = f->s;
    const uint8_t *src = (const uint8_t *)buf;
    if (!f->wr) {
        return ST_READ_ONLY;
    }
    s->lockm();
    touch_blocks_drop(f);
    if (f->werr != ST_OK) {
        Status w = write_failed(f, f->werr);
        s->unlockm();
        return w;
    }
    while (len > 0) {
        if (f->wb_len && off != f->wb_off + f->wb_len) {
            Status st = flush_wb(s, f, false);
            if (st != ST_OK) {
                s->unlockm();
                return st;
            }
        }
        if (!f->wb) {
            f->wb = (uint8_t *)malloc(s->block);
            if (!f->wb) {
                Status w = write_failed(f, ST_NOMEM);
                s->unlockm();
                return w;
            }
            f->wb_off = off;
            f->wb_len = 0;
        }
        uint32_t room = s->block - f->wb_len, n = len < room ? len : room;
        memcpy(f->wb + f->wb_len, src, n);
        f->wb_len += n;
        src += n;
        off += n;
        len -= n;
        if (off > f->size) {
            f->size = off;
        }
        if (f->wb_len == s->block) {
            Status st = flush_wb(s, f, false);
            if (st != ST_OK) {
                s->unlockm();
                return st;
            }
        }
    }
    s->unlockm();
    return ST_OK;
}

Status File::sync()
{
    File::Impl *f = i;
    Share::Impl *s = f->s;
    s->lockm();
    Status st = flush_wb(s, f, true);
    if (st == ST_OK && f->wr) {
        Job *j = job_new(J_SYNC);
        j->f = f;
        f->refs++;
        enqueue(s, j);
        st = finish(s, j, s->op_ms);
        job_release(s, j);
        if (st == ST_OK) {
            st = f->werr;               // the connection was made again on the way here and unsafe data went with the old one
        }
    }
    s->unlockm();
    return st;
}

Status File::close()
{
    File::Impl *f = i;
    Share::Impl *s = f->s;
    s->lockm();
    Status st = flush_wb(s, f, true);
    if (f->wr) {
        drop_dirs(s);
        if (st == ST_OK) {
            Job *sj = job_new(J_SYNC);
            sj->f = f;
            f->refs++;
            enqueue(s, sj);
            st = finish(s, sj, s->op_ms * 2);
            job_release(s, sj);
            if (st == ST_OK) {
                st = f->werr;
            }
        }
    }
    Job *j = job_new(J_CLOSE);
    j->f = f;
    f->refs++;
    enqueue(s, j);
    finish(s, j, s->op_ms);
    job_release(s, j);
    file_release(s, f);         // the caller's own reference; a job still holding one frees the file after it
    s->unlockm();
    delete this;
    return st;
}

}   // namespace netshare
