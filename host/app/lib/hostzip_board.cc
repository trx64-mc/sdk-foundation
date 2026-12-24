#include "hostzip_board.h"
#include "fm_fs.h"
#include "fastseek_api.h"
#include "libapi.h"
#include "FreeRTOS.h"
#include "task.h"

// The NEORV32 instruction cache has no fence.i on this core: the 2 KB run of NOPs of libboard.cc (lib_icache_sweep) refills every block with something that is not the heap.
// The heap block an image lands in may have held other code before. One sled in the program: the network library's loader (netlib_board.cc) takes it too.
extern "C" void lib_icache_sweep(void);

namespace {

class HostLibHost : public LibHost {
public:
    void *alloc(uint32_t n) { return pvPortMalloc(n); }
    void release(void *p) { vPortFree(p); }
    uint32_t addr_of(const void *p) { return (uint32_t)(uintptr_t)p; }
    void sync_code(void *, uint32_t) { lib_icache_sweep(); }
    bool has_capability(const char *) { return false; }                      // the host is no core: an image that needs one is refused
    const char *core_name() { return "host"; }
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

}  // namespace

LibHost *hostzip_libhost(void)
{
    return new HostLibHost;
}

HcZipEnv *hostzip_env(const HcFlowEnv *base)
{
    static HostLibHost lh;
    static HcZipEnv env;
    if (!env.base) {
        env.base = base;
#if FF_USE_FASTSEEK
        fm_fs_set_fastseek(fastseek_table());          // the host application links the fast seek library itself: it has no TOML B (T239.3 P3-1)
#endif
        env.fs = fm_fs();
        env.libhost = &lh;
        env.rig = 0;
    }
    return &env;
}
