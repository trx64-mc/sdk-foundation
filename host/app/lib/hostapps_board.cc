#include "hostapps_board.h"
#include "fm_fs.h"
#include "fastseek_api.h"
#include "librtos.h"
#include "appsvc.h"
#include "io.h"
#include "webnet.h"
#include "itu.h"
#include <stdio.h>

// The NEORV32 instruction cache has no fence.i on this core: the 2 KB run of NOPs of libboard.cc (lib_icache_sweep) refills every block with something that is not the heap.
// The heap block an image lands in may have held other code before. One sled in the program: the network library's loader (netlib_board.cc) takes it too.
extern "C" void lib_icache_sweep(void);

namespace {

class HostLibHost : public RtosLibHost<LibHost> {
public:
    void sync_code(void *, uint32_t) { lib_icache_sweep(); }
    bool has_capability(const char *) { return false; }                      // the host is no core: an image that needs one is refused
    const char *core_name() { return "host"; }
};

// The host has no core: the windows are not there, the clock is.
class HostIo : public CoreIo {
public:
    uint8_t rd(uint32_t) { return 0; }
    void wr(uint32_t, uint8_t) { }
    void ddr_write(uint32_t, const void *, uint32_t) { }
    void ddr_read(uint32_t, void *p, uint32_t n) { memset(p, 0, n); }
    void rom_write(uint32_t, const void *, uint32_t) { }
    void rom_read(uint32_t, void *p, uint32_t n) { memset(p, 0, n); }
    void ram_write(uint32_t, const void *, uint32_t) { }
    void ram_read(uint32_t, void *p, uint32_t n) { memset(p, 0, n); }
    void stop(bool) { }
    void mode_reset(bool) { }
    uint32_t now_ms() { return (uint32_t)(xTaskGetTickCount() * portTICK_PERIOD_MS); }
    void delay_ms(uint32_t ms) { vTaskDelay(ms >= 5 ? pdMS_TO_TICKS(ms) + 1 : 1); }
    void delay_us(uint32_t us) { delay_ms((us + 999) / 1000); }
};

void app_log(const char *line) { printf("%s\n", line); }

// The board's menu button as a core reads it (coreapp/src/hw.cc hw_menu_button_pressed): true when it goes down.
bool menu_button(void)
{
    static uint8_t prev;
    const uint8_t b = ioRead8(ITU_BUTTON_REG) & ITU_BUTTONS;
    const bool hit = ((b & ~prev) & ITU_BUTTON1) != 0;
    prev = b;
    return hit;
}

}  // namespace

LibHost *hostapps_libhost(void) { return new HostLibHost; }

void hostapps_board_init(void (*note)(const char *, bool), void (*ended)(const char *), void (*host_action)(const char *, int),
                        void (*text_screen)(bool))
{
    static HostLibHost lh;
    static RtosOs os;
    static HostIo io;
#if FF_USE_FASTSEEK
    fm_fs_set_fastseek(fastseek_table());          // the host application links the fast seek library itself: it has no TOML B (T239.3 P3-1)
#endif
    HostAppsEnv env = { fm_fs(), &lh, &os, &io, appsvc_net(), appsvc_flash_read, appsvc_handover, note, ended, host_action, app_log, text_screen, webnet_local_svc(), menu_button };
    hostapps_init(env);
}
