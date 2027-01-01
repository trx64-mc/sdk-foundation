// TRX64 Ultimate host boot app (T84): the program that always starts on the C64U, shows the boot menu and
// starts a core from a .cor bundle on SD or USB. FreeRTOS, USB, SD, FatFS, the file system layer, lwIP and
// FTP are Gideon's GPL firmware (PROVENANCE.md); there is no C64 part in here.
#include "netdrive_store.h"
#include "netdrive.h"
#include "regaccess.h"
#include "hostfs.h"
#include "host_core_flow_move.h"
#include "mcmove.h"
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
#include "usb_scsi.h"
#include "hdmi_scan.h"
#include "trx_io.h"
#include "hostui.h"
#include "cor.h"
#include "cfw.h"
#include "gitinfo.h"
#include "startlog.h"
#include "i2c_drv.h"
#include "menukeys.h"
#include "directboot.h"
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

// T358 D9 (#423): what a move of the MultiCore folder has written down in the flash and not finished (mcmove.h). Mostly there is nothing: one look for a file. The media are waited for a few
// seconds; one that is not there changes nothing now, and the next start looks again.
static void move_wait(uint32_t ms) { vTaskDelay(pdMS_TO_TICKS(ms)); }
static volatile int move_rc;                      // 9: still at work. A variable, no notification: this task also waits for the WiFi module by one, and a late answer of it would look like the end
static void move_task(void *)                     // the walk through the cores folder does not fit the stack of ultimate_main: a task with the UI task's
{
    McEnv e;
    hc_move_env(&e);
    e.wait_ms = move_wait;
    move_rc = mc_resume(e);
    vTaskDelete(NULL);
}
static void move_resume(void)
{
    if (!hostfs_exists(SETLOC_FLASH_TRX "/" MC_JOURNAL)) {
        return;
    }
    usb_up_once();
    move_rc = 9;
    if (xTaskCreate(move_task, "Move", 8 * configMINIMAL_STACK_SIZE, NULL, tskIDLE_PRIORITY + 1, NULL) != pdPASS) {
        move_rc = -1;                             // no memory: the next start tries again
    }
    while (move_rc == 9) {                        // it ends by itself: its waits for a medium are counted
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    const int r = move_rc;
    printf("[host] an unfinished move of the MultiCore folder: %s\n", r == 1 ? "finished" : r == 2 ? "its copy was not complete, the old folder counts" : r == 0 ? "nothing had begun" : r == 3 ? "the new folder counts, some paths are not changed yet" : "not finished, a medium is missing");
    if (r == 1 || r == 3) {
        setloc_set_pointer(SETM_FLASH, false, 0);
        setloc_sd_forget();
        setloc_start(fm_setio());
        fm_setloc_protect_secrets();
    }
}

// T358 D13, S9: the settings are on a USB stick that is not there yet (it enumerates in the background, seconds after power-on). The host does not sit in front of a dark screen: the first look is free;
// when the stick is not there, the picture goes up (the scan mode the first call of video_init picks, as for every start) and two rows count down in the hardware text layer (the seconds, and what C= or fire does: the two
// keys the host can read before its screen exists, menukeys.h). What a press does is directboot.h's stickwait_* (T411): the menu instead of the auto core; with the settings on the stick only a second press ends the wait.
// A wait that ends without the stick brings the menu with the notice that it is missing. A start never goes on with half its settings.
namespace {
class StickWaitUi : public SetWaitUi {
    uint32_t shown_ = 0xFFFFFFFFu;
    bool shown_noted_ = false;
    uint32_t t0_ = 0;
    bool by_key_ = false;
    void line(uint32_t s)
    {
        char l[96];                                       // two rows of 40 columns (ovtext_line)
        shown_ = s;
        shown_noted_ = directboot_stick_wait().noted;
        stickwait_text(directboot_stick_wait(), s, l, sizeof(l));
        ovtext_line(l);
    }
    static void pressed(void)
    {
        STARTLOG("waiting for the settings stick: C= or fire pressed");
    }
public:
    void begin(uint32_t limit_ms) override
    {
        STARTLOG("phase waiting for the settings stick (limit %u ms): the picture first", (unsigned)limit_ms);
        t0_ = startlog_ms();
        by_key_ = false;
        video_init();
        STARTLOG("phase video mode up before the wait: the picture and the countdown line are on screen");
        menukeys_sample();
        if (stickwait_begin(directboot_stick_wait(), setloc_medium() != SETM_FLASH, menukeys_cbm() || menukeys_fire(), menukeys_down())) {
            pressed();
        }
        line((limit_ms + 999) / 1000);
    }
    bool tick(uint32_t left_ms) override
    {
        menukeys_sample();
        bool press;
        const bool stop = stickwait_tick(directboot_stick_wait(), menukeys_cbm() || menukeys_fire(), menukeys_down(), &press);
        if (press) {
            pressed();
        }
        const uint32_t s = (left_ms + 999) / 1000;
        if (s != shown_) {
            STARTLOG("waiting for the settings stick: %u s left", (unsigned)s);
        }
        if (s != shown_ || directboot_stick_wait().noted != shown_noted_) {
            line(s);
        }
        by_key_ = by_key_ || stop;
        return stop;
    }
    void end() override
    {
        StickWait &w = directboot_stick_wait();
        w.ms = startlog_ms() - t0_;
        w.end = setloc_state() == SETS_THERE || setloc_state() == SETS_AMBIGUOUS ? STICK_FOUND : by_key_ ? STICK_KEY : STICK_LIMIT;      // a key in the grace for a twin: the stick was there
        ovtext_off();
    }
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
    boottime_capture(getMsTimer());     // T355: the first line of the application, in ms of the ITU timer (the packed image's stub leaves its own readings, guard.h)
    cfw_set_caps_source(getFpgaCapabilities);     // T239.4.4 P3: the host's part comes from capability bits 29:28, read for every probe. T53 F4: with no source there is no part, so this comes before anything that could write
    guard_capture();                    // T265: how this application was started (the boot ROM's guard block, the recovery program's block); read once, first thing
    printf("\n*** TRX64 Ultimate host boot app %s (%s) ***\n", APP_VERSION_STRING, APP_BUILD_DATE);
    printf("*** FPGA Capabilities: %8x ***\n\n", getFpgaCapabilities());
    {
        uint32_t part_id = cfw_host_idcode();
        if (part_id) {
            printf("*** FPGA part: %s (IDCODE %08x) ***\n\n", cfw_part_name(part_id), (unsigned)part_id);
        } else {
            printf("*** FPGA part: none supported (capability type %u): every bitstream is refused ***\n\n", (unsigned)((getFpgaCapabilities() & CFW_CAPS_FPGA_TYPE) >> CFW_CAPS_TYPE_SHIFT));
        }
    }
    STARTLOG("phase main: the scheduler runs, the app starts");
    boottime_mark_sched(getMsTimer(), startlog_ms());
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
    hostreport_set_usb_stats(usb_stats_text); // T404 D7: and the USB errors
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
    move_resume();                      // T358 D9 (#423): a move of the MultiCore folder the power cut short is finished, before the menu is read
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
