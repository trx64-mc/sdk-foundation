// The core-application blueprint (T93): the program that runs after the host app has loaded a core from a .cor bundle.
// One image for every core with a descriptor (D14); the descriptor is chosen at run time from the core's ID block (D4).
// FreeRTOS, USB, SD, FatFS, the file system layer, lwIP and FTP are Gideon's GPL firmware (host-app/PROVENANCE.md).
#include "netdrive_store.h"
#include <stdio.h>
#include <string.h>
#include "FreeRTOS.h"
#include "task.h"
#include "init_function.h"
#include "itu.h"
#include "u64.h"
#include "product.h"
#include "usb_base.h"
#include "hdmi_scan.h"
#include "trx_io.h"
#include "gitinfo.h"
#include "startlog.h"
#include "i2c_drv.h"
#include "start.h"
#include "ui.h"
#include "hw.h"
#include "board.h"
#include "fsif.h"
#include "fm_fs.h"
#include "fm_setio.h"
#include "bundle.h"
#include "libtab.h"
#include "run.h"
#include "appsvc.h"

#include "videomode.h"
#include "handover.h"
#include "walltime.h"
#include "mouse_api.h"
#include "usb_hid.h"

// trx_io.cc asks which TCP port the core's runtime service listens on for the identity block: the one announced through SvcNet::announce (appsvc.h), 0 while none was.
extern "C" uint16_t app_trx_rpc_port(void) { return appsvc_rpc_port(); }

// The scan mode the host application put up, which it hands over (T105): the host's scaler, overlay, pixel layer and
// HDMI encoder need one to show the pixel layer, and a core that came up in a different one from the menu the user
// just used would go black on the same screen. Without a hand-over - a core started over JTAG - the screen is asked.
static BoardProfile board;

static void video_init(const Handover *h)
{
    int sys = -1, hdmi = -1;
    if (h && handover_valid(h)) {
        video_unpack(h->video, &sys, &hdmi);
    }
    video_start(sys, hdmi, 0, 0);
}

static char raw_id[4];

// T321 S11 (item 11 of the first outside core author's notes): the USB mouse reaches a core through the mouse library and nowhere else. An app linked
// without the library (a core made from core-example) has no table "mouse"; without a sink the USB driver would handle its reports itself (cursor keys
// in the default mouse mode, port 1, the menu), so this sink takes every report and drops it.
static bool mouse_drop_report(int, int, uint8_t)
{
    return true;
}

// LVGL and the file system need more stack than the boot task has.
static void app_task(void *)
{
    hw_read_id((uint8_t *)raw_id);
    trx_io_alt_id = raw_id;                       // the pixel layer is the host's, whichever core answers
    // The hand-over page is read only where the profile says there is one: on the monolith it lies inside the cartridge ROM area.
    Handover h;
    const Handover *hp = 0;
    if (board.has_handover) {
        memcpy(&h, (const void *)HANDOVER_ADDR, sizeof(h));
        hp = &h;
        walltime_adopt(hp);                       // T191: the host's time, before any core asks for it (the Amiga RTC loads it at reset)
    }
    coreapp_open_early(hp);                       // T239.3 P2-2 (M1): the picture, the splash and port 80 before anything waits for a medium
    const CoreDesc *desc = 0;
    static char msg[512];                         // the held page's sentence: the bundle's path and the record's reason (bundle.cc)
    // T239.3 D17: a core with no descriptor compiled in is described by its bundle's data record. Its code is the library the record names (`hooks`, core_hooks.h,
    // bound when the core runs); the base's own operation groups it gets by the record's data (ops_glue.h ops_record_groups). The bundle's medium is waited for
    // first, as the start does for the core's folder (mediumwait.h): a .cor on a stick that has not enumerated yet would hold the core.
    class BoardMediumEnv : public MediumEnv {
    public:
        uint32_t now_ms() { return hw_io()->now_ms(); }
        void delay_ms(uint32_t ms) { vTaskDelay(ms >= 5 ? pdMS_TO_TICKS(ms) + 1 : 1); }
    };
    static BoardMediumEnv medium_env;
    static BundleDescSource desc_src(fm_fs(), 0, &medium_env);
    coreapp_wait_named("Waiting for the core's medium");   // the medium wait (bundle.cc) shows no step of its own: the splash and port 80 say why the screen waits
    StartResult r = start_identify((const uint8_t *)raw_id, hp, &desc, msg, sizeof(msg), hw_io(), &desc_src);
    STARTLOG("phase core identified: %s", msg);
    if (r != START_OK) {
        coreapp_held(msg, &board);                // the core stays held (the host's power-up hold, nobody writes C64_MODE)
    }
    if (!board_set_core(&board, desc->core_id, desc->folder)) {
        STARTLOG("core id or folder not valid for the flash paths: the settings stay in memory");
    }     // T239.3 P1-5: the standalone paths come from the core's record, before the guard or the settings read them
    coreapp_run(desc, hp, &board);                // never returns
}

static void usb_up_once(void)
{
    static bool up;
    if (!up) {
        up = true;
        usb2.initHardware();
    }
}

extern "C" void ultimate_main(void *a)
{
    hw_read_id((uint8_t *)raw_id);                // before the init functions: the RTC asks trx_io_caps() there, which would cache "no block" for an ID other than TRX2
    trx_io_alt_id = raw_id;
    printf("\n*** TRX64 core application %s (%s) ***\n", APP_VERSION_STRING, APP_BUILD_DATE);
    printf("*** FPGA Capabilities: %8x ***\n\n", getFpgaCapabilities());
    STARTLOG("phase main: the scheduler runs, the app starts");
    // #111: the P7 keyboard matrix of the U64 Elite II is read by the gateware over the I2C expander 0x21
    // (host/c64u_keyboard.v). custom_hardware_init() has sent I2C commands by now, which parked the scanner;
    // it gets the buses back only once scan_enable is 1, and i2c_unlock() writes that only after this call
    // (Gideon's firmware makes it in u64_config.cc). Before that both expander ports go to input: init left
    // port 0 as output 0x00, and a scanner that resumes in the middle of a row would read a whole row as
    // pressed (in the host app that can be C=). Here and not in custom_hardware_init(): the lock waits with
    // vTaskDelay, so the scheduler has to run.
    i2c->i2c_lock("P7 keyboard");
    i2c->set_channel(I2C_CHANNEL_1V8);
    i2c->i2c_write_byte(0x42, 0x06, 0xFF);
    i2c->i2c_write_byte(0x42, 0x07, 0xFF);
    i2c->i2c_unlock();
    i2c->enable_scan(true, false);
    puts("Executing init functions.");
    InitFunction :: executeAll();
    STARTLOG("phase init functions done");
    fm_setloc_set_usb_up(usb_up_once);
    fm_setloc_ensure();                 // T358: the settings pointer is read before the first settings file; a pointer that names a stick brings the USB hardware up first
    netdrive_start();                   // T352: the network drives of /Flash/trx/netdrives.cfg become drives of the file manager (nothing is contacted yet)
    usb_up_once();
    STARTLOG("phase USB hardware initialised (the USB task enumerates in the background)");
    board = board_detect(hw_board_probe());
    printf("[core] board: %s (%s)\n", board_name(board), board.why);
    if (board.kind != BOARD_MONOLITH) {
        hw_led_chain_on();                        // the monolith's gateware is TRX64-Ultimate's: its LED window is not ours to write
    }
    libtab_init(board);                           // what the linked libraries do once the board is known (the temp RAM disk on the monolith, T228 R21)
    if (!libtab_export(MOUSE_API_NAME, 1)) {
        usb_hid_set_mouse_sink(mouse_drop_report);    // no mouse library: the USB mouse reaches nothing (T321 S11); with it, its init registered its own sink
    }
    fs_flash_rw() = board.kind == BOARD_MONOLITH;       // T228 R21: /flash writable as in TRX64-Ultimate's firmware, the MultiCore host keeps its protection (T93 S14)
    video_init(board.has_handover ? (const Handover *)HANDOVER_ADDR : 0);
    STARTLOG("phase video mode up (the host's, from the hand-over)");
    hw_rocker_init();                             // before anything polls the menu button (T93 5.13)
    printf("All linked modules have been initialized and are now running.\n");
    STARTLOG("phase handing over to the core app task");
    xTaskCreate(app_task, "Core app", 12 * configMINIMAL_STACK_SIZE, NULL, tskIDLE_PRIORITY + 1, NULL);
    vTaskSuspend(NULL);
}
