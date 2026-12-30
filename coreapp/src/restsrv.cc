// T377: the block `web`: the server with the core's web page. A core whose record has `no_network` is built without the block and opens no port.
#include "restsrv.h"
#include "webapi.h"
#include "webpage.h"
#include "nettransport.h"
#include "rest.h"
#include "corereport.h"
#include "rpc.h"
#include "webcore.h"
#include "uic.h"
#include "FreeRTOS.h"
#include "task.h"
#include "netalloc.h"
#include "filemanager.h"
#include <stdio.h>
#include <string.h>

namespace {

CoreCtx *g_ctx;

class CriticalLock : public RpcLock {
public:
    void lock() { portENTER_CRITICAL(); }
    void unlock() { portEXIT_CRITICAL(); }
};
CriticalLock g_crit;

class AppWs : public NetWs {                 // no RTTI in the image: the kind is a field
public:
    bool ui;
    AppWs(bool u) : ui(u) { }
};

class CoreWs : public AppWs {
public:
    CoreWs() : AppWs(false), key_gen(rest_uic ? rest_uic->key_gen : 0) { }
    RpcSession s;
    uint32_t key_gen;                        // T360 D17: a key that ended takes its sockets with it (the UI socket: uic_client_next)
    bool done() { return rest_uic && rest_uic->key_gen != key_gen; }
    int handle(const char *msg, int n, char *out, int cap) { return rpc_handle(&s, msg, n, out, cap); }
    int next(char *out, int cap) { return rpc_next(&s, out, cap); }
};

// The UI contract's socket (T192.1 D-H): hello, snapshot, events, intents over the service's client session; closes after `resync` (S11).
class UiWs : public AppWs {
public:
    UiWs() : AppWs(true) { }
    UicClient c;
    WebPageClaim page;                       // one page and one terminal at a time (T360 D14, T386 D12): the newest session has the place, the one before is told and closed
    int handle(const char *msg, int n, char *out, int cap) { return page.told ? 0 : uic_client_in(rest_uic, &c, msg, n, out, cap); }
    int next(char *out, int cap)
    {
        const int n = webpage_next(&page, out, cap);
        return n || page.told ? n : uic_client_next(rest_uic, &c, out, cap);
    }
    bool done() { return c.closing || page.told; }
};

// The page as it goes out: from the image, in blocks, so no buffer holds it.
class PageStream : public NetStream {
public:
    PageStream() : at(0) { }
    int at;
    int head(char *out, int cap) { return webpage_head(out, cap); }
    int read(char *out, int cap) { return webpage_read(&at, out, cap); }
    void free_self() { net_delete(this); }
};

// The core application's side of the shared transport: REST and WS JSON-RPC over its registry and executor.
class CoreNet : public NetApp {
public:
    int serve(const HttpReq &q, char *out, int cap, bool *ws)
    {
        const int n = webcore_serve(q, out, cap);     // T389 S13: files up and down
        if (n != -2) {
            *ws = false;
            return n;
        }
        return rest_serve(g_ctx, q, out, cap, ws);
    }
    int serve_bad(const HttpReq &q, char *out, int cap) { return rest_serve_bad(q, out, cap); }
    bool starting() { return rest_start_gate(); }
    NetStream *open_stream(const HttpReq &q)
    {
        if (NetStream *d = webcore_stream(q)) {
            return d;
        }
        if (strcmp(q.path, "/") || strcmp(q.method, "GET") || !rest_uic || !rest_open(q)) {
            return 0;                        // while the core starts, or with its services switched off, the base answers as before
        }
        PageStream *s = net_new<PageStream>();
        return s;
    }
    int body_plan(HttpReq *q)
    {
        const int n = webcore_body_plan(q);
        return n != -1 ? n : rest_body_plan(g_ctx, q);
    }
    NetWs *ws_open_path(const char *path, bool terminal)
    {
        if (rest_uic && !strcmp(path, "/v1/ui/ws")) {
            UiWs *w = net_new<UiWs>();
            if (w) {
                portENTER_CRITICAL();
                webpage_claim(&w->page, terminal);
                portEXIT_CRITICAL();
                uic_client_open(rest_uic, &w->c);
            }
            return w;
        }
        return ws_open();
    }
    NetWs *ws_open()
    {
        CoreWs *w = net_new<CoreWs>();
        if (w) {
            rpc_open(&w->s, g_ctx, &g_crit);
        }
        return w;
    }
    void ws_close(NetWs *w)
    {
        if (static_cast<AppWs *>(w)->ui) {
            UiWs *u = static_cast<UiWs *>(w);
            uic_client_close(rest_uic, &u->c);
            net_delete(u);
            return;
        }
        CoreWs *c = static_cast<CoreWs *>(w);
        rpc_close(&c->s);
        net_delete(c);
    }
};
CoreNet g_net;

bool fm_private(const char *path) { return FileManager::getFileManager()->is_private_path(path); }
bool fm_busy(const char *path) { return FileManager::getFileManager()->is_open_for_writing(path); }
void crit_enter() { portENTER_CRITICAL(); }
void crit_exit() { portEXIT_CRITICAL(); }

// T268 B1: the uploads' temp files are the file manager's managed temp files (create_temp_file, category "upload", as trx64g's attachment_writer.h), on the volume
// "Temp" the tempdisk library mounts on the monolith; a board without it has no volume and an upload route answers 507.
void *temp_create(const char *name, char *path, int len)
{
    File *f = 0;
    mstring p;
    if (FileManager::getFileManager()->create_temp_file("upload", name, FA_WRITE | FA_CREATE_ALWAYS, &f, &p) != FR_OK || !f) {
        return 0;
    }
    snprintf(path, len, "%s", p.c_str());
    return f;
}
bool temp_write(void *h, const void *d, int n)
{
    uint32_t tr = 0;
    return ((File *)h)->write(d, n, &tr) == FR_OK && (int)tr == n;
}
bool temp_close(void *h)
{
    return FileManager::getFileManager()->fclose((File *)h) == FR_OK;
}
void temp_remove(const char *path)
{
    FileManager::getFileManager()->delete_file(path);
}
// The free space of the volume the temp files go to: the first part of the temp path ("/Temp").
bool temp_free(uint64_t *out)
{
    mstring t;
    if (FileManager::getFileManager()->get_temp_path("upload", "x", &t) != FR_OK) {
        return false;
    }
    char vol[64];
    const char *s = t.c_str();
    const char *e = s[0] == '/' ? strchr(s + 1, '/') : 0;
    int l = e ? (int)(e - s) : (int)strlen(s);
    if (l <= 1 || l >= (int)sizeof(vol)) {
        return false;
    }
    memcpy(vol, s, l);
    vol[l] = 0;
    Path p;
    p.cd(vol);
    uint32_t clusters = 0, csize = 0;
    if (FileManager::getFileManager()->get_free(&p, clusters, csize) != FR_OK) {
        return false;
    }
    *out = (uint64_t)clusters * csize;
    return true;
}

}

void restsrv_start(CoreCtx *c, bool (*net_up)(char *, int))
{
    g_ctx = c;
    RestTemp t = { temp_create, temp_write, temp_close, temp_remove, temp_free };
    rest_set_temp(t);
    webcore_start(c, fm_private, fm_busy, crit_enter, crit_exit);      // T389 S13
    NetConfig cfg;
    cfg.port = RESTSRV_PORT;
    cfg.clients_max = RESTSRV_CLIENTS_MAX;
    cfg.ws_max = RESTSRV_CLIENTS_MAX;        // as before: a WS client may take any slot
    cfg.out_max = CORE_REPORT_MAX + 4096;    // T162: the bug report and its HTTP header go out in one piece
    cfg.share_out = false;                   // a request must not wait for another's operation
    cfg.stack_words = 8 * configMINIMAL_STACK_SIZE;
    cfg.ws_msg_max = 12288;                  // an answer of the contract's read_memory is base64 of up to 6 KB
    cfg.name = "rest";
    nettransport_start(&g_net, cfg, net_up);
}

// The block's table (webapi.h).
const void *web_table(void)
{
    static const WebApi t = { sizeof(WebApi), restsrv_start };
    return &t;
}
