#include "nfs3.h"
#include "ns_sock.h"
#include <string.h>
#include <stdlib.h>
#include <stdio.h>

namespace netshare {
namespace {

#define PMAP_PROG 100000
#define MOUNT_PROG 100005
#define NFS_PROG 100003
#define FH_MAX 64
#define PATH_MAX_NS 520

struct Fh {
    uint8_t d[FH_MAX];
    uint32_t n;
};

// ---- XDR -------------------------------------------------------------------------------------------------------------------------------
struct Out {
    uint8_t *b;
    size_t n, cap;
    bool bad;
    Out() : b(0), n(0), cap(0), bad(false) { }
    ~Out() { free(b); }
    void need(size_t k)
    {
        if (k > ((size_t)1 << 24) || n + k > ((size_t)1 << 24)) {         // no message of ours is near 16 MiB; the sum also cannot wrap on a 32-bit machine
            bad = true;
            return;
        }
        if (n + k > cap) {
            size_t nc = cap ? cap * 2 : 512;
            while (nc < n + k) {
                nc *= 2;
            }
            uint8_t *nb = (uint8_t *)realloc(b, nc);
            if (!nb) {
                bad = true;
                return;
            }
            b = nb;
            cap = nc;
        }
    }
    void u32(uint32_t v)
    {
        need(4);
        if (bad) return;
        b[n++] = v >> 24; b[n++] = v >> 16; b[n++] = v >> 8; b[n++] = (uint8_t)v;
    }
    void u64(uint64_t v) { u32((uint32_t)(v >> 32)); u32((uint32_t)v); }
    void opaque(const void *d, size_t len, bool with_len)
    {
        if (with_len) u32((uint32_t)len);
        size_t pad = (4 - (len & 3)) & 3;
        need(len + pad);            // a len near 2^32 is refused in need() (bad)
        if (bad) return;
        memcpy(b + n, d, len);
        n += len;
        memset(b + n, 0, pad);
        n += pad;
    }
    void str(const char *s) { opaque(s, strlen(s), true); }
    void fh(const Fh &f) { opaque(f.d, f.n, true); }
};
struct In {
    const uint8_t *b;
    size_t n, p;
    bool bad;
    In(const uint8_t *buf, size_t len) : b(buf), n(len), p(0), bad(false) { }
    uint32_t u32()
    {
        if (p + 4 > n) { bad = true; return 0; }
        uint32_t v = ((uint32_t)b[p] << 24) | (b[p + 1] << 16) | (b[p + 2] << 8) | b[p + 3];
        p += 4;
        return v;
    }
    uint64_t u64() { uint64_t h = u32(); return (h << 32) | u32(); }
    const uint8_t *opaque(uint32_t *len)
    {
        uint32_t l = u32();
        size_t pad = (4 - (l & 3)) & 3;
        if (bad || l > n - p || pad > n - p - l) { bad = true; *len = 0; return 0; }       // no sum of the wire's length: it wraps on 32 bits
        const uint8_t *r = b + p;
        p += l + pad;
        *len = l;
        return r;
    }
    void skip(size_t k) { if (k > n - p) bad = true; else p += k; }
    bool fh(Fh *f)
    {
        uint32_t l;
        const uint8_t *d = opaque(&l);
        if (bad || l > FH_MAX) { bad = true; return false; }
        memcpy(f->d, d, l);
        f->n = l;
        return true;
    }
};

struct Fattr {
    uint32_t type;
    uint64_t size;
    uint32_t mtime;
};
void get_fattr(In &in, Fattr *a)
{
    a->type = in.u32();
    in.u32(); in.u32(); in.u32(); in.u32();      // mode nlink uid gid
    a->size = in.u64();
    in.u64();                                     // used
    in.u64(); in.u64(); in.u64();                 // rdev fsid fileid
    in.u32(); in.u32();                           // atime
    a->mtime = in.u32(); in.u32();                // mtime
    in.u32(); in.u32();                           // ctime
}
// post_op_attr: bool + fattr3
bool get_post_attr(In &in, Fattr *a)
{
    if (in.u32()) {
        get_fattr(in, a);
        return true;
    }
    return false;
}
void skip_wcc(In &in)
{
    if (in.u32()) in.skip(24);          // pre_op_attr: size, mtime, ctime
    if (in.u32()) in.skip(84);          // post_op_attr
}

Status nfs_err(uint32_t s)
{
    switch (s) {
    case 0: return ST_OK;
    case 1: case 13: case 21: return ST_DENIED;
    case 2: case 20: return ST_NOT_FOUND;
    case 5: case 70: case 10001: case 10006: return ST_IO;
    case 17: return ST_EXISTS;
    case 27: case 28: case 69: return ST_FULL;
    case 30: return ST_READ_ONLY;
    case 63: return ST_NAME;
    case 66: return ST_NOT_EMPTY;
    case 10008: return ST_TIMEOUT;
    default: return ST_PROTO;
    }
}

class Nfs3 : public Backend {
public:
    Config cfg;
    int mfd, nfd;
    uint32_t xid;
    Fh root;
    uint32_t io;
    uint32_t deadline;          // of the current call
    uint32_t net_ms;
    uint8_t *rbuf;
    size_t rcap;
#define RPC_REPLY_MAX (160u * 1024)      // the biggest reply of this client: a read of io bytes, a page of 32 KB of directory; the table of the server's own is not more
#define RPC_KEEP (32u * 1024)            // a buffer bigger than this goes back after the call that needed it, not with the connection

    explicit Nfs3(const Config &c) : cfg(c), mfd(-1), nfd(-1), xid(0x54520000u ^ ns_now_ms()), io(32768), deadline(0), rbuf(0), rcap(0)
    {
        net_ms = c.net_ms ? c.net_ms : 5000;
        memset(&root, 0, sizeof(root));
    }
    ~Nfs3() { disconnect(); free(rbuf); }
    void shrink() { if (rcap > RPC_KEEP) { free(rbuf); rbuf = 0; rcap = 0; } }

    // One RPC on fd: args (already XDR) -> reply body in rbuf (rn bytes, after the accepted header).
    Status rpc(int fd, uint32_t prog, uint32_t vers, uint32_t proc, bool unix_auth, const Out &args, In *res)
    {
        shrink();                       // the reply of the last call is done with
        Out m;
        uint32_t x = ++xid;
        m.u32(0);                       // record mark, patched
        m.u32(x); m.u32(0); m.u32(2); m.u32(prog); m.u32(vers); m.u32(proc);
        if (unix_auth) {
            m.u32(1);                   // AUTH_UNIX
            Out cred;
            cred.u32(ns_now_ms() / 1000); cred.str("trx64"); cred.u32(cfg.uid); cred.u32(cfg.gid); cred.u32(0);
            m.u32((uint32_t)cred.n);
            m.opaque(cred.b, cred.n, false);
        } else {
            m.u32(0); m.u32(0);
        }
        m.u32(0); m.u32(0);             // verifier AUTH_NONE
        m.need(args.n);
        if (m.bad || args.bad) return ST_NOMEM;
        memcpy(m.b + m.n, args.b, args.n);
        m.n += args.n;
        uint32_t mark = 0x80000000u | (uint32_t)(m.n - 4);
        m.b[0] = mark >> 24; m.b[1] = mark >> 16; m.b[2] = mark >> 8; m.b[3] = (uint8_t)mark;
        Status st = ns_send_all(fd, m.b, m.n, deadline);
        if (st != ST_OK) return st;
        // reply: fragments until the last
        size_t total = 0;
        for (;;) {
            uint8_t h[4];
            st = ns_recv_all(fd, h, 4, deadline);
            if (st != ST_OK) return st;
            uint32_t mk = ((uint32_t)h[0] << 24) | (h[1] << 16) | (h[2] << 8) | h[3];
            uint32_t len = mk & 0x7fffffffu;
            if (len > RPC_REPLY_MAX || total + len > RPC_REPLY_MAX) return ST_PROTO;
            if (total + len > rcap) {
                size_t nc = total + len + 4096;
                uint8_t *nb = (uint8_t *)realloc(rbuf, nc);
                if (!nb) return ST_NOMEM;
                rbuf = nb;
                rcap = nc;
            }
            st = ns_recv_all(fd, rbuf + total, len, deadline);
            if (st != ST_OK) return st;
            total += len;
            if (mk & 0x80000000u) break;
        }
        In in(rbuf, total);
        if (in.u32() != x) return ST_PROTO;
        if (in.u32() != 1 || in.u32() != 0) return ST_PROTO;       // REPLY, MSG_ACCEPTED
        in.u32(); uint32_t vl; in.opaque(&vl);                     // verifier
        uint32_t acc = in.u32();
        if (in.bad) return ST_PROTO;
        if (acc != 0) return acc == 1 || acc == 2 ? ST_NO_SHARE : ST_PROTO;   // PROG_UNAVAIL, PROG_MISMATCH
        *res = In(rbuf + in.p, total - in.p);
        return ST_OK;
    }

    Status getport(uint32_t prog, uint32_t vers, uint16_t *port)
    {
        int fd = -1;
        Status st = ns_dial(cfg.server, 111, net_ms, false, &fd);
        if (st != ST_OK) return st;
        Out a;
        a.u32(prog); a.u32(vers); a.u32(6); a.u32(0);
        In r(0, 0);
        deadline = ns_now_ms() + net_ms;
        st = rpc(fd, PMAP_PROG, 2, 3, false, a, &r);
        ns_close(fd);
        if (st != ST_OK) return st;
        uint32_t p = r.u32();
        if (r.bad) return ST_NO_SHARE;
        if (p == 0 || p > 65535) return ST_NO_SERVER;                 // the portmapper answers, the program is not registered: NFS is not running there
        *port = (uint16_t)p;
        return ST_OK;
    }

    Status connect()
    {
        disconnect();
        uint16_t mport = 0, nport = 0;
        Status st = getport(MOUNT_PROG, 3, &mport);
        if (st == ST_NO_SERVER || st == ST_NO_NETWORK) {
            // the portmapper may be closed by a firewall while 2049 is open: try the usual port of NFS, mountd is behind the same port on servers that serve v3 on one port
            uint16_t dummy;
            int fd = -1;
            Status t = ns_dial(cfg.server, 2049, net_ms, false, &fd);
            if (t != ST_OK) return st == ST_NO_NETWORK ? st : t == ST_TIMEOUT ? ST_TIMEOUT : ST_NO_SERVER;
            ns_close(fd);
            (void)dummy;
            mport = 2049;
            st = ST_OK;
        }
        if (st != ST_OK) return st == ST_TIMEOUT || st == ST_IO ? ST_NO_SERVER : st;
        if (getport(NFS_PROG, 3, &nport) != ST_OK) nport = 2049;
        // MOUNT: the root file handle of the export
        st = ns_dial(cfg.server, mport, net_ms, true, &mfd);
        if (st != ST_OK) return st == ST_TIMEOUT ? ST_TIMEOUT : ST_NO_SERVER;
        Out a;
        a.str(cfg.path);
        In r(0, 0);
        deadline = ns_now_ms() + net_ms;
        st = rpc(mfd, MOUNT_PROG, 3, 1, true, a, &r);
        ns_close(mfd);
        mfd = -1;
        if (st != ST_OK) return st;
        uint32_t ms = r.u32();
        if (ms != 0) return ST_NO_SHARE;              // 2 no such export, 13 not allowed for this address
        if (!r.fh(&root)) return ST_PROTO;
        st = ns_dial(cfg.server, nport, net_ms, true, &nfd);
        if (st != ST_OK) return ST_NO_SERVER;
        // FSINFO: the sizes of one read and one write
        Out f;
        f.fh(root);
        deadline = ns_now_ms() + net_ms;
        st = rpc(nfd, NFS_PROG, 3, 19, true, f, &r);
        if (st != ST_OK) { disconnect(); return st; }
        uint32_t ns = r.u32();
        if (ns == 0) {
            Fattr fa;
            get_post_attr(r, &fa);
            uint32_t rtmax = r.u32(), rtpref = r.u32(); r.u32();
            uint32_t wtmax = r.u32(), wtpref = r.u32();
            (void)rtmax; (void)wtmax;
            uint32_t v = rtpref < wtpref ? rtpref : wtpref;
            if (v < 4096) v = 4096;
            if (v > 32768) v = 32768;
            io = v & ~1023u;
        }
        return ST_OK;
    }
    void disconnect()
    {
        ns_close(mfd); mfd = -1;
        ns_close(nfd); nfd = -1;
        free(rbuf); rbuf = 0; rcap = 0;
    }
    uint32_t max_io() { return io; }

    Status call(uint32_t proc, const Out &a, In *r, uint32_t *nstat)
    {
        if (nfd < 0) return ST_IO;
        deadline = ns_now_ms() + net_ms;
        Status st = rpc(nfd, NFS_PROG, 3, proc, true, a, r);
        if (st != ST_OK) return st;
        *nstat = r->u32();
        return r->bad ? ST_PROTO : ST_OK;
    }

    // path -> (file handle of the directory, name of the last element); name "" for the root itself
    Status walk(const char *path, Fh *dir, char *name, size_t nn, bool *is_root)
    {
        Fh cur = root;
        const char *p = path;
        while (*p == '/') p++;
        *is_root = !*p;
        name[0] = 0;
        while (*p) {
            const char *e = strchr(p, '/');
            size_t l = e ? (size_t)(e - p) : strlen(p);
            if (l == 0) { p++; continue; }
            if (l >= nn) return ST_NAME;
            char comp[NS_NAME_MAX + 1];
            memcpy(comp, p, l);
            comp[l] = 0;
            const char *q = e ? e : p + l;
            while (*q == '/') q++;
            if (!*q) {
                *dir = cur;
                memcpy(name, comp, l + 1);
                return ST_OK;
            }
            Fh nf;
            Status st = lookup(cur, comp, &nf, 0);
            if (st != ST_OK) return st;
            cur = nf;
            p = q;
        }
        *dir = cur;
        return ST_OK;
    }
    Status lookup(const Fh &dir, const char *name, Fh *out, Fattr *attr)
    {
        Out a;
        a.fh(dir); a.str(name);
        In r(0, 0);
        uint32_t ns;
        Status st = call(3, a, &r, &ns);
        if (st != ST_OK) return st;
        if (ns != 0) return nfs_err(ns);
        if (!r.fh(out)) return ST_PROTO;
        Fattr fa;
        bool got = get_post_attr(r, &fa);
        if (attr) {
            if (!got) return getattr(*out, attr);
            *attr = fa;
        }
        return ST_OK;
    }
    Status getattr(const Fh &f, Fattr *a)
    {
        Out o;
        o.fh(f);
        In r(0, 0);
        uint32_t ns;
        Status st = call(1, o, &r, &ns);
        if (st != ST_OK) return st;
        if (ns != 0) return nfs_err(ns);
        get_fattr(r, a);
        return r.bad ? ST_PROTO : ST_OK;
    }
    Status resolve(const char *path, Fh *out, Fattr *a)
    {
        Fh dir;
        char name[NS_NAME_MAX + 1];
        bool isroot;
        Status st = walk(path, &dir, name, sizeof(name), &isroot);
        if (st != ST_OK) return st;
        if (isroot) {
            *out = root;
            return a ? getattr(root, a) : ST_OK;
        }
        return lookup(dir, name, out, a);
    }

    Status stat(const char *path, Attr *at)
    {
        Fh f;
        Fattr a;
        Status st = resolve(path, &f, &a);
        if (st != ST_OK) return st;
        at->dir = a.type == 2;
        at->size = a.size;
        at->mtime = a.mtime;
        return ST_OK;
    }

    Status list(const char *path, bool (*cb)(void *, const Entry &), void *ctx)
    {
        Fh d;
        Fattr da;
        Status st = resolve(path, &d, &da);
        if (st != ST_OK) return st;
        if (da.type != 2) return ST_NOT_FOUND;
        uint64_t cookie = 0, verf = 0;
        uint32_t seen = 0;
        for (;;) {
            Out a;
            a.fh(d); a.u64(cookie); a.u64(verf); a.u32(4096); a.u32(io < 8192 ? 8192 : io);
            In r(0, 0);
            uint32_t ns;
            st = call(17, a, &r, &ns);
            if (st != ST_OK) return st;
            if (ns != 0) return nfs_err(ns);
            Fattr x;
            get_post_attr(r, &x);
            verf = r.u64();
            const uint64_t cookie_in = cookie;
            uint32_t page = 0;
            while (r.u32()) {
                page++;
                if (++seen > 4 * NS_LIST_MAX) return ST_LIST_LIMIT;     // a server that goes on for ever, whatever it sends
                r.u64();                                  // fileid
                uint32_t nl;
                const uint8_t *nm = r.opaque(&nl);
                cookie = r.u64();
                Fattr fa;
                bool have = get_post_attr(r, &fa);
                if (r.u32()) { Fh t; r.fh(&t); }
                if (r.bad) return ST_PROTO;
                if (nl == 0 || nl > NS_NAME_MAX) continue;
                if ((nl == 1 && nm[0] == '.') || (nl == 2 && nm[0] == '.' && nm[1] == '.')) continue;
                Entry e;
                memset(&e, 0, sizeof(e));
                memcpy(e.name, nm, nl);
                e.dir = have && fa.type == 2;
                e.size = have ? fa.size : 0;
                e.mtime = have ? fa.mtime : 0;
                if (!cb(ctx, e)) return ST_OK;
            }
            uint32_t eof = r.u32();
            if (r.bad) return ST_PROTO;
            if (eof) return ST_OK;
            if (page == 0 || cookie == cookie_in) return ST_PROTO;     // not at the end, and no step forward: the same page would come again for ever
        }
    }

    struct H { Fh fh; uint64_t verf; bool have_verf, lost, dirty; };
    Status open(const char *path, bool write, bool create, bool trunc, Handle *h)
    {
        Fh dir, f;
        char name[NS_NAME_MAX + 1];
        bool isroot;
        Status st = walk(path, &dir, name, sizeof(name), &isroot);
        if (st != ST_OK) return st;
        if (isroot) return ST_DENIED;
        Fattr a;
        st = lookup(dir, name, &f, &a);
        if (st == ST_NOT_FOUND && create) {
            Out o;
            o.fh(dir); o.str(name); o.u32(0);              // UNCHECKED
            o.u32(1); o.u32(0644); o.u32(0); o.u32(0); o.u32(0); o.u32(0); o.u32(0);   // sattr3: mode only
            In r(0, 0);
            uint32_t ns;
            st = call(8, o, &r, &ns);
            if (st != ST_OK) return st;
            if (ns != 0) return nfs_err(ns);
            if (r.u32()) { if (!r.fh(&f)) return ST_PROTO; } else { st = lookup(dir, name, &f, &a); if (st != ST_OK) return st; }
        } else if (st != ST_OK) {
            return st;
        } else if (a.type == 2) {
            return ST_DENIED;
        } else if (trunc && write) {
            Out o;
            o.fh(f);
            o.u32(0); o.u32(0); o.u32(0); o.u32(1); o.u64(0); o.u32(0); o.u32(0);      // sattr3: size 0
            o.u32(0);                                      // guard: none
            In r(0, 0);
            uint32_t ns;
            st = call(2, o, &r, &ns);
            if (st != ST_OK) return st;
            if (ns != 0) return nfs_err(ns);
        }
        void *hm = malloc(sizeof(H));
        if (!hm) return ST_NOMEM;
        H *hh = new (NsPlace{ hm }) H();
        hh->fh = f;
        hh->verf = 0;
        hh->have_verf = hh->lost = hh->dirty = false;
        *h = hh;
        return ST_OK;
    }
    void close(Handle h) { free(h); }

    Status read(Handle h, uint64_t off, void *buf, uint32_t len, uint32_t *got)
    {
        H *hh = (H *)h;
        *got = 0;
        Out a;
        a.fh(hh->fh); a.u64(off); a.u32(len);
        In r(0, 0);
        uint32_t ns;
        Status st = call(6, a, &r, &ns);
        if (st != ST_OK) return st;
        Fattr x;
        get_post_attr(r, &x);
        if (ns != 0) return nfs_err(ns);
        r.u32();                                           // count
        uint32_t eof = r.u32();
        (void)eof;
        uint32_t dl;
        const uint8_t *d = r.opaque(&dl);
        if (r.bad || dl > len) return ST_PROTO;
        memcpy(buf, d, dl);
        *got = dl;
        return ST_OK;
    }
    Status write(Handle h, uint64_t off, const void *buf, uint32_t len)
    {
        H *hh = (H *)h;
        Out a;
        a.fh(hh->fh); a.u64(off); a.u32(len); a.u32(0);   // UNSTABLE: the server may keep it in memory; sync() COMMITs and checks the write verifier
        a.opaque(buf, len, true);
        In r(0, 0);
        uint32_t ns;
        Status st = call(7, a, &r, &ns);
        if (st != ST_OK) return st;
        skip_wcc(r);
        if (ns != 0) return nfs_err(ns);
        uint32_t cnt = r.u32();
        uint32_t committed = r.u32();
        uint64_t verf = r.u64();
        if (r.bad || cnt != len) return cnt < len ? ST_FULL : ST_PROTO;
        if (hh->have_verf && hh->verf != verf) {
            hh->lost = true;                     // the server restarted between two writes: what it had in memory is gone
        }
        hh->verf = verf;
        hh->have_verf = true;
        if (committed == 0) {
            hh->dirty = true;
        }
        return ST_OK;
    }
    Status sync(Handle h)
    {
        H *hh = (H *)h;
        if (!hh->dirty && !hh->lost) {
            return ST_OK;
        }
        Out a;
        a.fh(hh->fh); a.u64(0); a.u32(0);
        In r(0, 0);
        uint32_t ns;
        Status st = call(21, a, &r, &ns);
        if (st != ST_OK) return st;
        skip_wcc(r);
        if (ns != 0) return nfs_err(ns);
        uint64_t verf = r.u64();
        if (r.bad) return ST_PROTO;
        bool lost = hh->lost || (hh->have_verf && verf != hh->verf);
        hh->dirty = false;
        hh->lost = false;
        hh->verf = verf;
        return lost ? ST_IO : ST_OK;
    }
    Status dirop(uint32_t proc, const char *path, bool mk)
    {
        Fh dir;
        char name[NS_NAME_MAX + 1];
        bool isroot;
        Status st = walk(path, &dir, name, sizeof(name), &isroot);
        if (st != ST_OK) return st;
        if (isroot) return ST_DENIED;
        Out o;
        o.fh(dir); o.str(name);
        if (mk) { o.u32(1); o.u32(0755); o.u32(0); o.u32(0); o.u32(0); o.u32(0); o.u32(0); }
        In r(0, 0);
        uint32_t ns;
        st = call(proc, o, &r, &ns);
        return st != ST_OK ? st : nfs_err(ns);
    }
    Status mkdir(const char *path) { return dirop(9, path, true); }
    Status remove(const char *path, bool dir) { return dirop(dir ? 13 : 12, path, false); }
    Status rename(const char *from, const char *to)
    {
        Fh d1, d2;
        char n1[NS_NAME_MAX + 1], n2[NS_NAME_MAX + 1];
        bool r1, r2;
        Status st = walk(from, &d1, n1, sizeof(n1), &r1);
        if (st != ST_OK) return st;
        st = walk(to, &d2, n2, sizeof(n2), &r2);
        if (st != ST_OK) return st;
        if (r1 || r2) return ST_DENIED;
        Out o;
        o.fh(d1); o.str(n1); o.fh(d2); o.str(n2);
        In r(0, 0);
        uint32_t ns;
        st = call(14, o, &r, &ns);
        return st != ST_OK ? st : nfs_err(ns);
    }
    Status statfs(uint64_t *total, uint64_t *avail)
    {
        Out o;
        o.fh(root);
        In r(0, 0);
        uint32_t ns;
        Status st = call(18, o, &r, &ns);
        if (st != ST_OK) return st;
        Fattr x;
        get_post_attr(r, &x);
        if (ns != 0) return nfs_err(ns);
        *total = r.u64();
        r.u64();
        *avail = r.u64();
        return r.bad ? ST_PROTO : ST_OK;
    }
};

}   // namespace

Backend *nfs3_new(const Config &cfg)
{
    void *m = malloc(sizeof(Nfs3));
    return m ? new (NsPlace{ m }) Nfs3(cfg) : 0;
}
void nfs3_delete(Backend *b) { delete (Nfs3 *)b; }

}   // namespace netshare
