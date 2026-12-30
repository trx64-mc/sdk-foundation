#include "webcore.h"
#include "rest.h"
#include "webpath.h"
#include "netalloc.h"
#include <stdio.h>
#include <string.h>

namespace {

// FoFs over the core's CoreFs: what webfile.cc needs of it. A file is read and written from its start on.
class CoreFoFs : public FoFs {
public:
    CoreFs *fs;
    CoreFoFs() : fs(0) { }
    struct File {
        CoreFile *f;
        uint64_t at;
        bool write;
    };
    bool stat(const char *path, FoStat *st) override
    {
        uint64_t sz = 0;
        bool dir = false;
        if (!fs->stat(path, &sz, &dir)) {
            return false;
        }
        st->dir = dir;
        st->size = sz;
        st->mtime = 0;
        return true;
    }
    int dir_entries(const char *) override { return -1; }               // not asked by a transfer
    bool free_bytes(const char *path, uint64_t *bytes) override { return fs->free_bytes(path, bytes); }
    bool same_volume(const char *, const char *) override { return true; }   // a transfer stays in one folder
    void *open(CoreFile *f, bool write)
    {
        File *h = f ? net_new<File>() : 0;
        if (!h) {
            if (f) {
                fs->close(f);
            }
            return 0;
        }
        h->f = f;
        h->at = 0;
        h->write = write;
        return h;
    }
    void *open_read(const char *path) override { return open(fs->open(path, false), false); }
    void *open_write(const char *path) override
    {
        if (!fs->save(path, "", 0)) {
            return 0;
        }
        CoreFile *f = fs->open(path, true);
        if (f && !f->writable()) {
            fs->close(f);
            f = 0;
        }
        return open(f, true);
    }
    int read(void *p, void *buf, uint32_t n) override
    {
        File *h = (File *)p;
        const uint64_t size = h->f->size();
        if (h->at >= size) {
            return 0;
        }
        const uint32_t take = size - h->at < n ? (uint32_t)(size - h->at) : n;
        if (!h->f->read(h->at, buf, take)) {
            return -1;
        }
        h->at += take;
        return (int)take;
    }
    bool write(void *p, const void *buf, uint32_t n) override
    {
        File *h = (File *)p;
        if (!h->f->write(h->at, buf, n)) {
            return false;
        }
        h->at += n;
        return true;
    }
    bool close(void *p) override
    {
        File *h = (File *)p;
        const bool ok = !h->write || h->f->sync();
        fs->close(h->f);
        net_delete(h);
        return ok;
    }
    bool remove(const char *path) override { return fs->remove(path); }
    bool rename(const char *from, const char *to) override { return fs->rename(from, to); }
};

CoreFoFs *g_fo;                        // on the heap: a block has no global constructor (tools/libtab.py symcheck)
WebFileEnv g_env;

int answer(char *out, int cap, const char *status, const char *body, int blen)
{
    const int h = snprintf(out, cap, "HTTP/1.1 %s\r\nServer: TRX64\r\nContent-Type: application/json\r\nContent-Length: %d\r\nCache-Control: no-store\r\nConnection: close\r\n\r\n", status, blen);
    if (h < 0 || h + blen >= cap) {
        return -1;
    }
    memcpy(out + h, body, blen);
    out[h + blen] = 0;
    return h + blen;
}

int refused(char *out, int cap, int code, const char *why)
{
    const char *s = code == 400 ? "400 Bad Request" : code == 403 ? "403 Forbidden" : code == 404 ? "404 Not Found" : code == 409 ? "409 Conflict" : code == 411 ? "411 Length Required" :
                    code == 413 ? "413 Payload Too Large" : code == 423 ? "423 Locked" : code == 507 ? "507 Insufficient Storage" : "503 Service Unavailable";
    char b[320];
    int p = 0;
    if (!(json_put(b, sizeof(b), &p, "{\"error\":%d,\"why\":", code) && json_put_string(b, sizeof(b), &p, why) && json_put(b, sizeof(b), &p, "}"))) {
        return -1;
    }
    return answer(out, cap, s, b, p);
}

}

void webcore_start(CoreCtx *c, bool (*is_private)(const char *), bool (*is_busy)(const char *), void (*crit_enter)(void), void (*crit_exit)(void))
{
    if (!g_fo) {
        g_fo = net_new<CoreFoFs>();
    }
    if (g_fo) {
        g_fo->fs = c->fs;
    }
    g_env.fs = g_fo;                            // null: the routes answer "No files"
    g_env.is_private = is_private;
    g_env.crit_enter = crit_enter;
    g_env.crit_exit = crit_exit;
    g_env.is_busy = is_busy;
    g_env.changed = 0;
    webfile_set_env(&g_env);
}

int webcore_body_plan(HttpReq *q)
{
    if (strcmp(q->method, "PUT") || strcmp(q->path, "/v1/web/fs/file")) {
        return -1;
    }
    if (rest_gate_http(*q)) {                       // refused: the answer needs no body (rest_serve gives it)
        q->skip_body = true;
        return 0;
    }
    return webfile_plan(q, 0);
}

int webcore_serve(const HttpReq &q, char *out, int cap)
{
    const bool put = !strcmp(q.method, "PUT") && !strcmp(q.path, "/v1/web/fs/file");
    const bool check = !strcmp(q.method, "GET") && !strcmp(q.path, "/v1/web/fs/check");
    if ((!put && !check) || rest_gate_http(q)) {
        return -2;
    }
    const char *why = "";
    if (check) {
        const int st = webfile_precheck(q.query, 0, &why);
        return st ? refused(out, cap, st, why) : answer(out, cap, "200 OK", "{\"ok\":true}", 11);
    }
    const char *path = "";
    uint64_t size = 0;
    char made[220];
    if (!webfile_upload_result(q, &path, &size)) {  // an empty body never reaches the sink: the file is made here
        const int st = webfile_put_empty(q, 0, &why, made, sizeof(made));
        if (st) {
            return refused(out, cap, st, why);
        }
        path = made;
    }
    char b[700], sz[24];
    int p = 0;
    webapi_u64(sz, size);
    if (!(json_put(b, sizeof(b), &p, "{\"ok\":true,\"size\":%s,\"path\":", sz) && json_put_string(b, sizeof(b), &p, path) && json_put(b, sizeof(b), &p, "}"))) {
        return -1;
    }
    return answer(out, cap, "201 Created", b, p);
}

NetStream *webcore_stream(const HttpReq &q)
{
    return webfile_open_download(q, strcmp(q.path, "/v1/web/fs/file") ? 0 : rest_gate_http(q));
}
