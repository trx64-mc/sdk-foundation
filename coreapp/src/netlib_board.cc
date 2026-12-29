// T352 D1: netlib_board.h. The loader is the base's own (libload.h), made once and kept like the registry's; the library's image is placed in the FreeRTOS heap and its blocks
// are the heap's through the NdHost table, so a back end runs on the Share's worker task without any state of the loader. A lingering task gives the image back when
// no back end has held it for LINGER_MS: a down server, whose Share asks again every two seconds, loads it once.
#include "netlib_board.h"
#include "setloc.h"
#include "netlib.h"
#include "netlib_host.h"
#include "appindex.h"
#include "fm_fs.h"
#include "libload.h"
#include "FreeRTOS.h"
#include "task.h"
#include "semphr.h"
#include <stdio.h>
#include <string.h>

// The instruction cache has no fence.i on this core: the 2 KB run of NOPs of libboard.cc (lib_icache_sweep) refills every block. This file has no sled of its own, and the
// host application's zip loader (hostzip_board.cc) none either: every sled is 2,052 bytes of the host application's flash slot.
extern "C" void lib_icache_sweep(void);
#define NETLIB_SWEEP lib_icache_sweep

namespace netshare {

const NdApp *g_attached;                 // netlib_host.cc: the table app_main handed over
void netlib_attach(const NdApp *a) { g_attached = a; }

namespace {

uint32_t tick_ms(void) { return (uint32_t)xTaskGetTickCount() * portTICK_PERIOD_MS; }

#define LINGER_MS 30000u
#define REPAIR_GAP_MS 60000u

class NlHost : public LibHost {
public:
    void *alloc(uint32_t n) { return pvPortMalloc(n); }
    void release(void *p) { vPortFree(p); }
    uint32_t addr_of(const void *p) { return (uint32_t)(uintptr_t)p; }
    void sync_code(void *, uint32_t) { NETLIB_SWEEP(); }
    bool has_capability(const char *) { return false; }
    const char *core_name() { return "netlib"; }
    int call_register(const Entry &e, const LibApi *api, LibRecord *rec)
    {
        lib_register_fn fn = (lib_register_fn)(uintptr_t)e.entry_addr;
        return fn(api, rec);
    }
    int call_main(const Entry &e, const LibApi *api, AppCtx *ctx)
    {
        app_main_fn fn = (app_main_fn)(uintptr_t)e.entry_addr;
        return fn(api, ctx);
    }
    uint32_t room() { return (uint32_t)xPortGetFreeHeapSize(); }
    uint32_t now_ms() { return (uint32_t)(xTaskGetTickCount() * portTICK_PERIOD_MS); }
    void delay_ms(uint32_t ms) { vTaskDelay(ms >= 5 ? pdMS_TO_TICKS(ms) + 1 : 1); }
    void enter() { portENTER_CRITICAL(); }
    void leave() { portEXIT_CRITICAL(); }
};

// ---- the state
SemaphoreHandle_t g_mu;
OpRegistry *g_reg;
LibLoader *g_ld;
int g_handle = -1;
const NdApp *g_app;
int g_uses;
uint32_t g_released_at;
bool g_task;
bool (*g_repair)(void);
Status g_fail = ST_OK;           // the last load's answer, kept for REPAIR_GAP_MS so that a missing file is asked for once a minute, not at every retry
uint32_t g_fail_at;
uint32_t g_repair_at;
bool g_repaired_once;

void lock() { xSemaphoreTake(g_mu, portMAX_DELAY); }
void unlock() { xSemaphoreGive(g_mu); }

void unload_locked()                  // g_mu held, no use
{
    if (g_handle < 0) {
        return;
    }
    LibLoader::Use use(g_ld);
    char err[LIB_ERR_MAX];
    g_ld->release(g_handle, err, sizeof(err));
    g_handle = -1;
    g_app = 0;
    g_attached = 0;
    printf("[NET] netdrives.u2a given back, heap free %u KB\n", (unsigned)(xPortGetFreeHeapSize() / 1024));
}

void linger_task(void *)
{
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(5000));
        lock();
        if (g_handle < 0) {
            g_task = false;
            unlock();
            break;
        }
        if (g_uses == 0 && tick_ms() - g_released_at >= LINGER_MS) {
            unload_locked();
            g_task = false;
            unlock();
            break;
        }
        unlock();
    }
    vTaskDelete(NULL);
}

// one try at loading one file; g_mu held
Status load_file(const char *path, const char **line)
{
    CoreFs *fs = fm_fs();
    CoreFile *f = fs ? fs->open(path, false) : 0;
    if (!f) {
        *line = "netdrives.u2a is not there";
        return ST_LIB_MISSING;
    }
    char err[LIB_ERR_MAX] = "";
    int h = -1;
    int r;
    {
        CoreFileSource src(f);
        LibLoader::Use use(g_ld);
        r = g_ld->load(&src, &h, err, sizeof(err));
    }
    fs->close(f);
    static char buf[LIB_ERR_MAX + SETLOC_PATH_MAX + 40];
    if (r != LIB_OK) {
        snprintf(buf, sizeof(buf), "%s is refused: %s", path, err);
        *line = buf;
        return r == LIB_NO_ROOM ? ST_LIB_NOMEM : ST_LIB_BAD;
    }
    char arg[16], reply[96] = "";
    snprintf(arg, sizeof(arg), "%08x", (unsigned)(uintptr_t)netlib_host_table());
    int app_rc = -1;
    g_attached = 0;
    {
        LibLoader::Use use(g_ld);
        r = g_ld->run(h, "open", arg, reply, sizeof(reply), &app_rc, err, sizeof(err), true);
    }
    const char *bad = 0;
    if (r != LIB_OK) {
        bad = err;
    } else if (app_rc != 0) {
        bad = reply[0] ? reply : "its app_main refused";
    } else if (!g_attached) {
        bad = "its app_main handed no table over";
    } else if (g_attached->major != NDAPP_MAJOR || g_attached->size < sizeof(NdApp)) {
        bad = "its table is of another major";
    } else if (g_attached->abi != NDAPP_ABI) {
        bad = "it was built for another host (its stamp differs)";
    } else if (g_attached->config_size != sizeof(Config)) {
        bad = "its configuration is of another size";
    }
    if (bad) {
        snprintf(buf, sizeof(buf), "%s does not match: %s", path, bad);
        *line = buf;
        LibLoader::Use use(g_ld);
        g_ld->release(h, err, sizeof(err));
        g_attached = 0;
        return ST_LIB_BAD;
    }
    g_handle = h;
    g_app = g_attached;
    *line = "";
    return ST_OK;
}

// T383: the MultiCore folder's file (cores/apps), then the flash's; g_mu held
Status load_once(const char **line)
{
    Status st = ST_LIB_MISSING;
    for (int k = 0; k < 2; k++) {
        char dir[SETLOC_PATH_MAX], path[SETLOC_PATH_MAX + 16];
        if (!setloc_app_dir(k, dir, sizeof(dir))) {
            continue;
        }
        snprintf(path, sizeof(path), "%s/netdrives.u2a", dir);
        const char *l = "";
        const Status r = load_file(path, &l);
        if (r != ST_LIB_MISSING || st == ST_LIB_MISSING) {
            st = r;
            *line = l;
        }
        if (r == ST_OK || r == ST_LIB_NOMEM) {
            break;
        }
    }
    return st;
}

// F14: the repair of netdrives.u2a (regfix: it reads a .txu, inflates a member and writes the file) is more than a worker's stack of 8,192 bytes (NFS) is sized for: it runs on a task of its own with
// 24 KB (three times the NFS worker's stack; the repair's own peak is not measured), and the worker waits for it, at most 60 s.
struct RepairRun {
    volatile bool done, fixed;
};
void repair_task(void *p)
{
    RepairRun *r = (RepairRun *)p;
    r->fixed = g_repair();
#if INCLUDE_uxTaskGetStackHighWaterMark
    printf("[NET] repair stack: %u of %u bytes used\n", (unsigned)(6144 * sizeof(StackType_t) - (uint32_t)uxTaskGetStackHighWaterMark(NULL) * sizeof(StackType_t)), (unsigned)(6144 * sizeof(StackType_t)));
#endif
    r->done = true;
    vTaskDelete(NULL);
}
bool repair_elsewhere()
{
    RepairRun *r = (RepairRun *)pvPortMalloc(sizeof(RepairRun));
    if (!r) {
        return false;
    }
    r->done = r->fixed = false;
    if (xTaskCreate(repair_task, "Net fix", 6144, r, tskIDLE_PRIORITY + 1, NULL) != pdPASS) {
        vPortFree(r);
        return false;
    }
    for (int i = 0; i < 3000 && !r->done; i++) {
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    const bool fixed = r->done && r->fixed;
    if (r->done) {
        vPortFree(r);                   // a task that is still in the repair owns it
    }
    return fixed;
}

// g_mu held; loads when it is not loaded
Status ensure_loaded()
{
    if (g_handle >= 0) {
        return ST_OK;
    }
    uint32_t now = tick_ms();
    if (g_fail != ST_OK && now - g_fail_at < 10000u) {
        return g_fail;
    }
    if (!g_ld) {
        LibLoader::Use keep(0);
        g_reg = new OpRegistry();
        g_ld = new LibLoader(new NlHost(), g_reg);
    }
    const char *line = "";
    Status st = load_once(&line);
    if (st != ST_OK && st != ST_LIB_NOMEM && g_repair && (now - g_repair_at >= REPAIR_GAP_MS || !g_repaired_once)) {
        g_repair_at = now;
        g_repaired_once = true;
        printf("[NET] %s: trying the host update on the media\n", line);
        unlock();
        bool fixed = repair_elsewhere();
        lock();
        if (g_handle >= 0) {
            return ST_OK;
        }
        if (fixed) {
            st = load_once(&line);
        }
    }
    if (st != ST_OK) {
        printf("[NET] network library: %s\n", line);
    } else {
        printf("[NET] netdrives.u2a loaded, %u bytes, heap free %u KB\n", (unsigned)g_ld->held_bytes(g_handle), (unsigned)(xPortGetFreeHeapSize() / 1024));
    }
    g_fail = st;
    g_fail_at = now;
    if (st == ST_OK && !g_task) {
        g_task = xTaskCreate(linger_task, "Net lib", 3 * configMINIMAL_STACK_SIZE, NULL, tskIDLE_PRIORITY + 1, NULL) == pdPASS;
    }
    return st;
}

Backend *take(const Config &cfg, Status *why)
{
    lock();
    Status st = ensure_loaded();
    Backend *b = 0;
    if (st == ST_OK) {
        b = g_app->make(&cfg);
        if (b) {
            g_uses++;
        } else {
            st = ST_LIB_NOMEM;
        }
    }
    unlock();
    *why = st;
    return b;
}

void give(Backend *b)
{
    lock();
    if (g_app) {
        g_app->drop(b);
    }
    if (g_uses > 0) {
        g_uses--;
    }
    g_released_at = tick_ms();
    unlock();
}

// A back end that has the library only while it is connected. Calls reach the real back end; with none (not connected) they say the connection is gone.
class Lazy : public Backend {
    Config cfg;
    Backend *in;
public:
    explicit Lazy(const Config &c) : cfg(c), in(0) { }
    ~Lazy() { disconnect(); memset(&cfg, 0, sizeof(cfg)); }
    Status connect()
    {
        disconnect();
        Status why;
        in = take(cfg, &why);
        if (!in) {
            return why;
        }
        Status st = in->connect();
        if (st != ST_OK) {
            disconnect();
        }
        return st;
    }
    void disconnect()
    {
        if (in) {
            in->disconnect();
            give(in);
            in = 0;
        }
    }
    Status stat(const char *p, Attr *a) { return in ? in->stat(p, a) : ST_IO; }
    Status list(const char *p, bool (*cb)(void *, const Entry &), void *c) { return in ? in->list(p, cb, c) : ST_IO; }
    Status open(const char *p, bool w, bool c, bool t, Handle *h) { return in ? in->open(p, w, c, t, h) : ST_IO; }
    Status read(Handle h, uint64_t o, void *b, uint32_t n, uint32_t *g) { return in ? in->read(h, o, b, n, g) : ST_IO; }
    Status write(Handle h, uint64_t o, const void *b, uint32_t n) { return in ? in->write(h, o, b, n) : ST_IO; }
    Status sync(Handle h) { return in ? in->sync(h) : ST_IO; }
    void close(Handle h) { if (in) in->close(h); }
    Status mkdir(const char *p) { return in ? in->mkdir(p) : ST_IO; }
    Status remove(const char *p, bool d) { return in ? in->remove(p, d) : ST_IO; }
    Status rename(const char *a, const char *b) { return in ? in->rename(a, b) : ST_IO; }
    Status statfs(uint64_t *t, uint64_t *a) { return in ? in->statfs(t, a) : ST_IO; }
    uint32_t max_io() { return in ? in->max_io() : 32768; }
    uint32_t stack_bytes() { return cfg.type == TYPE_SMB ? 20480 : 8192; }       // measured peaks (measuring build, every scenario): NFS 3,312, SMB 9,252 (encryption required) bytes
};

}   // namespace

Backend *netlib_backend(const Config &cfg)
{
    if (!g_mu) {
        taskENTER_CRITICAL();
        if (!g_mu) {
            g_mu = xSemaphoreCreateMutex();
        }
        taskEXIT_CRITICAL();
    }
    return new Lazy(cfg);
}

void netlib_delete(Backend *b) { delete b; }
void netlib_set_repair(bool (*fn)(void)) { g_repair = fn; }
uint32_t netlib_held() { return g_handle >= 0 && g_ld ? g_ld->held_bytes(g_handle) : 0; }
int netlib_uses() { return g_uses; }

}   // namespace netshare
