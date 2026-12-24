#include "smb2_backend.h"
#include "ns_sock.h"
#include <stdint.h>
#include <stddef.h>
#include <time.h>
#include <smb2/smb2.h>
#include <smb2/libsmb2.h>
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <strings.h>

#ifdef NS_LIB
extern "C" void nd_log(const char *line);
#else
static void nd_log(const char *) { }
#endif

namespace netshare {
namespace {


class Smb2 : public Backend {
public:
    Config cfg;
    struct smb2_context *ctx;
    char share[64];
    char base[128];         // a folder below the share ("" or "dir/sub")
    uint32_t rd, wr;

    explicit Smb2(const Config &c) : cfg(c), ctx(0), rd(32768), wr(32768)
    {
        // "share" or "share/folder/sub"
        const char *p = c.path;
        while (*p == '/' || *p == '\\') p++;
        const char *e = strpbrk(p, "/\\");
        size_t l = e ? (size_t)(e - p) : strlen(p);
        if (l >= sizeof(share)) l = sizeof(share) - 1;
        memcpy(share, p, l);
        share[l] = 0;
        base[0] = 0;
        if (e) {
            p = e + 1;
            while (*p == '/' || *p == '\\') p++;
            snprintf(base, sizeof(base), "%s", p);
            for (char *q = base; *q; q++) if (*q == '\\') *q = '/';
            size_t bl = strlen(base);
            while (bl && base[bl - 1] == '/') base[--bl] = 0;
        }
    }
    ~Smb2() { disconnect(); memset(&cfg, 0, sizeof(cfg)); }          // the password does not stay in a freed block

    // "/a/b" -> "base/a/b" without the leading slash
    void rel(const char *path, char *out, size_t n)
    {
        while (*path == '/') path++;
        if (base[0] && *path) snprintf(out, n, "%s/%s", base, path);
        else if (base[0]) snprintf(out, n, "%s", base);
        else snprintf(out, n, "%s", path);
    }

    Status err(int rc, bool connecting)
    {
        const char *t = ctx ? smb2_get_error(ctx) : "";
        if (!t) t = "";
        if (strstr(t, "socket error") || strstr(t, "smb2_service failed") || strstr(t, "Broken pipe") || strstr(t, "reset by peer")) return ST_IO;
        if (strstr(t, "Can not resolve") || strstr(t, "Socket connect failed")) return ST_NO_SERVER;
        if (strstr(t, "Timeout expired")) return connecting ? ST_NO_SERVER : ST_TIMEOUT;
        if (strstr(t, "LOGON_FAILURE") || strstr(t, "WRONG_PASSWORD") || strstr(t, "ACCOUNT_") || strstr(t, "NO_SUCH_USER") || strstr(t, "PASSWORD_") || (connecting && strstr(t, "ACCESS_DENIED"))) return ST_LOGIN;
        if (strstr(t, "BAD_NETWORK_NAME")) return ST_NO_SHARE;
        if (strstr(t, "MEDIA_WRITE_PROTECTED") || strstr(t, "ACCESS_DENIED") || strstr(t, "NETWORK_ACCESS_DENIED")) return rc == -EROFS ? ST_READ_ONLY : ST_DENIED;
        int e = rc < 0 ? -rc : rc;
        switch (e) {
        case ENOENT: return connecting ? ST_NO_SHARE : ST_NOT_FOUND;
        case EEXIST: return ST_EXISTS;
        case ENOTEMPTY: return ST_NOT_EMPTY;
        case EACCES: case EPERM: return connecting ? ST_LOGIN : ST_DENIED;
        case EROFS: return ST_READ_ONLY;
        case ENOSPC: case EDQUOT: return ST_FULL;
        case ENAMETOOLONG: case EINVAL: return connecting ? ST_NO_SERVER : ST_NAME;
        case ETIMEDOUT: case EAGAIN: return ST_TIMEOUT;
        case ENOMEM: return ST_NOMEM;
        case ECONNREFUSED: case ENETUNREACH: case EHOSTUNREACH: case ENODEV: return connecting ? ST_NO_SERVER : ST_IO;
        case ECONNRESET: case EPIPE: case ECONNABORTED: case EIO: return ST_IO;
        default: return connecting ? ST_NO_SERVER : ST_IO;
        }
    }

    Status connect()
    {
        // A server that still holds the connection of a board that restarted (its application was replaced without a goodbye) answers the first SYN from the same port with a reset:
        // one more try, at once, from the next port (only when the first failed within a second: an unreachable server is not asked twice)
        if (!ns_wait_up(cfg.net_ms ? cfg.net_ms : 5000)) return ST_NO_NETWORK;
        const uint32_t t0 = ns_now_ms();
        Status st = connect_once();
        if (st == ST_NO_SERVER && ns_now_ms() - t0 < 1000 && !failed_resolve) {
            st = connect_once();
        }
        return st;
    }
    bool failed_resolve = false;
    Status connect_once()
    {
        disconnect();
        failed_resolve = false;
        ctx = smb2_init_context();
        if (!ctx) return ST_NOMEM;
        smb2_set_security_mode(ctx, SMB2_NEGOTIATE_SIGNING_ENABLED);
        uint32_t ms = cfg.net_ms ? cfg.net_ms : 5000;
        smb2_set_timeout(ctx, (int)((ms + 999) / 1000));
        if (cfg.domain[0]) smb2_set_domain(ctx, cfg.domain);
        if (cfg.password[0]) smb2_set_password(ctx, cfg.password);
        int rc = smb2_connect_share(ctx, cfg.server, share, cfg.user[0] ? cfg.user : 0);
        if (rc < 0) {
            nd_log(smb2_get_error(ctx));
            failed_resolve = strstr(smb2_get_error(ctx), "resolve") != 0;
            Status st = err(rc, true);
            disconnect();
            return st;
        }
        rd = smb2_get_max_read_size(ctx);
        wr = smb2_get_max_write_size(ctx);
        if (rd > 65536) rd = 65536;
        if (wr > 65536) wr = 65536;
        if (rd < 4096) rd = 4096;
        if (wr < 4096) wr = 4096;
        if (base[0]) {                                    // the folder below the share must exist
            struct smb2_stat_64 st;
            if (smb2_stat(ctx, base, &st) < 0 || st.smb2_type != SMB2_TYPE_DIRECTORY) { disconnect(); return ST_NO_SHARE; }
        }
        return ST_OK;
    }
    void disconnect()
    {
        if (ctx) {
            smb2_destroy_context(ctx);          // closes the socket without a goodbye round trip when it is dead
            ctx = 0;
        }
    }
    uint32_t max_io() { return rd < wr ? rd : wr; }

    Status stat(const char *path, Attr *a)
    {
        char p[640];
        rel(path, p, sizeof(p));
        struct smb2_stat_64 st;
        int rc = smb2_stat(ctx, p, &st);
        if (rc < 0) return err(rc, false);
        a->dir = st.smb2_type == SMB2_TYPE_DIRECTORY;
        a->size = st.smb2_size;
        a->mtime = (uint32_t)st.smb2_mtime;
        return ST_OK;
    }
    Status list(const char *path, bool (*cb)(void *, const Entry &), void *c)
    {
        char p[640];
        rel(path, p, sizeof(p));
        struct smb2dir *d = smb2_opendir(ctx, p);
        if (!d) {
            nd_log(smb2_get_error(ctx));
            if (strstr(smb2_get_error(ctx), "Too many entries")) return ST_LIST_LIMIT;
            return err(-ENOENT, false);
        }
        struct smb2dirent *e;
        uint32_t seen = 0;
        while ((e = smb2_readdir(ctx, d))) {
            if (++seen > 4 * NS_LIST_MAX) { smb2_closedir(ctx, d); return ST_LIST_LIMIT; }
            if (!strcmp(e->name, ".") || !strcmp(e->name, "..")) continue;
            size_t l = strlen(e->name);
            if (l > NS_NAME_MAX) continue;
            Entry en;
            memset(&en, 0, sizeof(en));
            memcpy(en.name, e->name, l);
            en.dir = e->st.smb2_type == SMB2_TYPE_DIRECTORY;
            en.size = e->st.smb2_size;
            en.mtime = (uint32_t)e->st.smb2_mtime;
            if (!cb(c, en)) break;
        }
        smb2_closedir(ctx, d);
        return ST_OK;
    }
    Status open(const char *path, bool write, bool create, bool trunc, Handle *h)
    {
        char p[640];
        rel(path, p, sizeof(p));
        int fl = write ? O_RDWR : O_RDONLY;
        if (create) fl |= O_CREAT;
        if (trunc) fl |= O_TRUNC;
        struct smb2fh *f = smb2_open(ctx, p, fl);
        if (!f) {
            Status s = err(-EACCES, false);
            const char *t = smb2_get_error(ctx);
            if (t && strstr(t, "NOT_FOUND")) return ST_NOT_FOUND;
            if (t && strstr(t, "IS_A_DIRECTORY")) return ST_DENIED;
            return s == ST_IO ? ST_NOT_FOUND : s;
        }
        *h = f;
        return ST_OK;
    }
    Status read(Handle h, uint64_t off, void *buf, uint32_t len, uint32_t *got)
    {
        int rc = smb2_pread(ctx, (struct smb2fh *)h, (uint8_t *)buf, len, off);
        if (rc < 0) return err(rc, false);
        *got = (uint32_t)rc;
        return ST_OK;
    }
    Status write(Handle h, uint64_t off, const void *buf, uint32_t len)
    {
        int rc = smb2_pwrite(ctx, (struct smb2fh *)h, (const uint8_t *)buf, len, off);
        if (rc < 0) return err(rc, false);
        return (uint32_t)rc == len ? ST_OK : ST_FULL;
    }
    Status sync(Handle h)
    {
        int rc = smb2_fsync(ctx, (struct smb2fh *)h);
        return rc < 0 ? err(rc, false) : ST_OK;
    }
    void close(Handle h) { if (ctx) smb2_close(ctx, (struct smb2fh *)h); }
    Status mkdir(const char *path)
    {
        char p[640];
        rel(path, p, sizeof(p));
        int rc = smb2_mkdir(ctx, p);
        return rc < 0 ? err(rc, false) : ST_OK;
    }
    Status remove(const char *path, bool dir)
    {
        char p[640];
        rel(path, p, sizeof(p));
        int rc = dir ? smb2_rmdir(ctx, p) : smb2_unlink(ctx, p);
        if (rc < 0) {
            const char *t = smb2_get_error(ctx);
            if (t && strstr(t, "DIRECTORY_NOT_EMPTY")) return ST_NOT_EMPTY;
            return err(rc, false);
        }
        return ST_OK;
    }
    Status rename(const char *from, const char *to)
    {
        char a[640], b[640];
        rel(from, a, sizeof(a));
        rel(to, b, sizeof(b));
        int rc = smb2_rename(ctx, a, b);
        return rc < 0 ? err(rc, false) : ST_OK;
    }
    Status statfs(uint64_t *total, uint64_t *avail)
    {
        struct smb2_statvfs v;
        int rc = smb2_statvfs(ctx, base, &v);
        if (rc < 0) return err(rc, false);
        *total = (uint64_t)v.f_blocks * v.f_frsize;
        *avail = (uint64_t)v.f_bavail * v.f_frsize;
        return ST_OK;
    }
};

}   // namespace
Backend *smb2_new(const Config &cfg)
{
    void *m = malloc(sizeof(Smb2));
    return m ? new (NsPlace{ m }) Smb2(cfg) : 0;
}
}   // namespace netshare
