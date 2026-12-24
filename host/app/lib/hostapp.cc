// TRX64 Ultimate host boot app (T84): the program that always starts on the C64U, shows the boot menu and
// starts a core from a .cor bundle on SD or USB. FreeRTOS, USB, SD, FatFS, the file system layer, lwIP and
// FTP are Gideon's GPL firmware (PROVENANCE.md); there is no C64 part in here.
#include "netdrive_store.h"
#include "netdrive.h"
#include "regaccess.h"
#include "hostfs.h"
#include "host_core_nd.h"
#include "hostreport_live.h"
#include "sd_card.h"
#include <stdio.h>
#include "FreeRTOS.h"
#include "task.h"
#include "init_function.h"
#include "itu.h"
#include "u64.h"
#include "product.h"
#include "usb_base.h"
#include "hdmi_scan.h"
#include "trx_io.h"
#include "hostui.h"
#include "cor.h"
#include "cfw.h"
#include "gitinfo.h"
#include "startlog.h"
#include "i2c_drv.h"
#include "menukeys.h"
#include "hostcfg.h"
#include "fm_setio.h"
#include "guard.h"

#include "videomode.h"
#include "ovtext.h"
#include "hostvideo.h"
extern "C" void ResetHdmiPll(void);

// trx_io.cc asks which TCP port the monitor app serves; the host app has none.
extern "C" uint16_t app_trx_rpc_port(void) { return 0; }

// Video timing: the host's scaler, overlay, pixel layer and HDMI encoder need a scan mode before the
// pixel layer shows anything (the host has no core running at boot, so no picture of its own, T79.1 decision 2a). Which mode is
// videomode.cc's answer - a choice out of boot.cfg, else what the screen says it can do. It used to be
// PAL 50 Hz on 1920 x 1080 with no way out, and a screen that does not take that leaves a board that
// looks dead (T105).
//
// The flash disk is not mounted this early, so the stored choice arrives later: hostui_run() applies it
// once it has read boot.cfg. This first call is the one that gets a picture up at all.
static void video_init(void)
{
    static bool up;                     // T358 D13: a wait for the settings stick brings the picture up before the init functions; the start order below asks again and finds it up
    if (!up) {
        up = true;
        hv_start(false, 0, 0);
    }
}

// The USB hardware comes up once, at the latest after the init functions; sooner when the settings pointer names a stick (fm_setio.h).
static void usb_up_once(void)
{
    static bool up;
    if (!up) {
        up = true;
        usb2.initHardware();
    }
}

// T358 D13, S9: the settings are on a USB stick that is not there yet (it enumerates in the background, seconds after power-on). The host does not sit in front of a dark screen: the first look is free;
// when the stick is not there, the picture goes up (the scan mode the first call of video_init picks, as for every start) and two rows count down in the hardware text layer (the seconds, and the keys that end it). C= or fire (the two keys the
// host can read before its screen exists, menukeys.h) end the wait: the menu comes, with the notice that the stick is missing. After the limit the same. A start never goes on with half its settings.
namespace {
class StickWaitUi : public SetWaitUi {
    uint32_t shown_ = 0xFFFFFFFFu;
    void line(uint32_t s)
    {
        char l[96];                                       // two rows of 40 columns (ovtext_line): the keys that work are the two the host can read before its screen exists
        snprintf(l, sizeof(l), "Waiting for the USB stick: %u s\nC= or fire: go to the menu", (unsigned)s);
        ovtext_line(l);
    }
public:
    void begin(uint32_t limit_ms) override
    {
        STARTLOG("phase waiting for the settings stick (limit %u ms): the picture first", (unsigned)limit_ms);
        video_init();
        STARTLOG("phase video mode up before the wait: the picture and the countdown line are on screen");
        menukeys_sample();
        shown_ = (limit_ms + 999) / 1000;
        line(shown_);
    }
    bool tick(uint32_t left_ms) override
    {
        menukeys_sample();
        const uint32_t s = (left_ms + 999) / 1000;
        if (s != shown_) {
            shown_ = s;
            line(s);
            STARTLOG("waiting for the settings stick: %u s left", (unsigned)s);
        }
        return menukeys_cbm() || menukeys_fire();
    }
    void end() override { ovtext_off(); }
};
StickWaitUi g_stick_wait;
}

// The boot task's stack is 1600 words; LVGL and the bundle check need more, so the menu gets its own task.
static void ui_task(void *)
{
    hostui_run();
}

extern "C" void ultimate_main(void *a)
{
    guard_capture();                    // T265: how this application was started (the boot ROM's guard block, the recovery program's block); read once, first thing
    printf("\n*** TRX64 Ultimate host boot app %s (%s) ***\n", APP_VERSION_STRING, APP_BUILD_DATE);
    printf("*** FPGA Capabilities: %8x ***\n\n", getFpgaCapabilities());
    cfw_set_caps_source(getFpgaCapabilities);     // T239.4.4 P3: the host's part comes from capability bits 29:28, read for every probe
    {
        uint32_t part_id = cfw_host_idcode();
        if (part_id) {
            printf("*** FPGA part: %s (IDCODE %08x) ***\n\n", cfw_part_name(part_id), (unsigned)part_id);
        } else {
            printf("*** FPGA part: none supported (capability type %u): every bitstream is refused ***\n\n", (unsigned)((getFpgaCapabilities() & CFW_CAPS_FPGA_TYPE) >> CFW_CAPS_TYPE_SHIFT));
        }
    }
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
    menukeys_sample();                  // T135 D2: C= / port-1 fire are latched from the first moment; hostui.cc decides later

    hostreport_set_sd_stats(sd_stats_text);   // T322: the bug report shows the SD counters
    fm_setloc_set_wait_ui(&g_stick_wait);   // T358 D13: the wait for a settings stick shows a picture and a countdown
    fm_setloc_set_usb_up(usb_up_once);   // T358 D8: a pointer that names a stick brings the USB hardware up before the wait for it (the first settings file is read in the init functions)
    hostcfg_install_board();            // T163: our own settings file, before any store registers
    hostfs_install_flash_gate();        // T327 review 2: its write takes the flash drive's lock like every other writer of /Flash
    puts("Executing init functions.");
    InitFunction :: executeAll();
    STARTLOG("phase init functions done (network config, lwIP, RMII, FTP daemon object)");
    hostfs_set_why(netdrive_list_error);
    ndaccess_install();                 // T352: F8 tab 5 reaches the list and the drives
    fm_setloc_ensure();                 // T358: the settings pointer is read before the first settings file, whatever read one first
    netdrive_start();                   // T352: the network drives of /Flash/trx/netdrives.cfg become drives of the file manager (nothing is contacted yet)
    netdrives_repair_install();         // T352 D1: a library that is missing or does not match is written again from a .txu of the media (regfix.h)
    menukeys_sample();

    usb_up_once();
    STARTLOG("phase USB hardware initialised (the USB task enumerates in the background)");
    video_init();
    STARTLOG("phase video mode up (EDID read when boot.cfg names none; the first call)");
    menukeys_sample();
    printf("TRX IO block caps %02x\n", trx_io_caps());
    printf("All linked modules have been initialized and are now running.\n");
    STARTLOG("phase handing over to the UI task");

    xTaskCreate(ui_task, "Host UI", 8 * configMINIMAL_STACK_SIZE, NULL, tskIDLE_PRIORITY + 1, NULL);
    vTaskSuspend(NULL);
}
