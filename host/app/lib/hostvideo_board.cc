// T164 WP17: the board side of hostvideo.h - the hot-plug line, the DDC read, the mode request register (overlay window 0x4F00..0x4F09) and the
// host's stored picture choice (/Flash/trx/host.cfg [Video], the T163 store). The policy is hostvideo.cc's and is benched with fake hooks.
#include "hostvideo.h"
#include "hostcfg.h"
#include "config.h"
#include "init_function.h"
#include "FreeRTOS.h"
#include "task.h"
#include "u64.h"

#define CFG_HOST_VIDEO_MODE   0x01
#define CFG_HOST_VIDEO_SYSTEM 0x02
#define CFG_HOST_VIDEO_PAUSE  0x03
#define CFG_HOST_VIDEO_CONFIRM 0x04

// Index 0 is "from the screen"; index 1 + VID_HDMI_* the resolutions (the labels are what the file shows).
static const char *mode_items[] = { "From the screen", "576p / 480p", "1280 x 720", "1920 x 1080", "800 x 600", "1024 x 768", "1280 x 1024" };
// T294 D7: the index is VID_SYS_*. The host picture runs the 50 Hz or the 60 Hz family of it (hv_load_default); the cores take it as their System Mode
// (hostshare.h), so the setup wizard can store PAL 60 Hz here.
static const char *sys_items[] = { "PAL 50 Hz", "NTSC 60 Hz", "PAL 60 Hz", "NTSC 50 Hz" };

static const char *pause_items[VID_SYNC_PAUSE_COUNT] = { VID_SYNC_PAUSE[0].name, VID_SYNC_PAUSE[1].name, VID_SYNC_PAUSE[2].name, VID_SYNC_PAUSE[3].name, VID_SYNC_PAUSE[4].name };
static const char *confirm_items[VID_CONFIRM_COUNT] = { VID_CONFIRM_TIME[0].name, VID_CONFIRM_TIME[1].name, VID_CONFIRM_TIME[2].name, VID_CONFIRM_TIME[3].name };

static struct t_cfg_definition video_config[] = {
    { CFG_HOST_VIDEO_MODE,   CFG_TYPE_ENUM, "Mode",   "%s", mode_items, 0, 6, 0 },
    { CFG_HOST_VIDEO_SYSTEM, CFG_TYPE_ENUM, "System", "%s", sys_items,  0, 3, 0 },
    { CFG_HOST_VIDEO_PAUSE,  CFG_TYPE_ENUM, "Sync pause",   "%s", pause_items, 0, VID_SYNC_PAUSE_COUNT - 1, VID_SYNC_PAUSE_DEFAULT },
    { CFG_HOST_VIDEO_CONFIRM, CFG_TYPE_ENUM, "Confirm time", "%s", confirm_items, 0, VID_CONFIRM_COUNT - 1, VID_CONFIRM_DEFAULT },
    { CFG_TYPE_END,          CFG_TYPE_END,  "",       "",   NULL,       0, 0, 0 }
};

class HostVideoConfig : ConfigurableObject {
public:
    void init()
    {
        cfg = ConfigManager :: getConfigManager()->register_store(0x48535401, "Video", video_config, this);
        cfg->set_effectuated();
    }
    void load(int *hdmi, int *sys)
    {
        if (cfg) {
            *hdmi = cfg->get_value(CFG_HOST_VIDEO_MODE) - 1;
            *sys = cfg->get_value(CFG_HOST_VIDEO_SYSTEM);
        }
    }
    int choice(int id, int count, int dflt)                        // T395
    {
        int i = cfg ? cfg->get_value(id) : dflt;
        return i >= 0 && i < count ? i : dflt;
    }
    bool choice_set(int id, int count, int i)
    {
        if (!cfg || i < 0 || i >= count) {
            return false;
        }
        int old = cfg->get_value(id);
        cfg->set_value(id, i);
        bool ok = hostcfg_save(cfg);
        if (ok) {
            cfg->set_need_flash_write(false);
        } else {
            cfg->set_value(id, old);
        }
        return ok;
    }
    void store(int hdmi, int sys)
    {
        if (cfg) {
            cfg->set_value(CFG_HOST_VIDEO_MODE, hdmi + 1);
            int cur = cfg->get_value(CFG_HOST_VIDEO_SYSTEM);
            bool cur60 = cur == VID_SYS_NTSC60 || cur == VID_SYS_PAL60, sys60 = sys == VID_SYS_NTSC60 || sys == VID_SYS_PAL60;
            if (cur60 != sys60) {                                    // T294 D7: a stored value of the family the picture runs stays (PAL 60 Hz under the 60 Hz family)
                cfg->set_value(CFG_HOST_VIDEO_SYSTEM, sys);
            }
            cfg->write();
        }
    }
};

static HostVideoConfig hostVideoConfig;
InitFunction init_hostvideocfg("Host picture setting", [](void *, void *) { hostVideoConfig.init(); }, NULL, NULL, 21);

void hv_saved_load(int *hdmi, int *sys) { hostVideoConfig.load(hdmi, sys); }
void hv_saved_store(int hdmi, int sys) { hostVideoConfig.store(hdmi, sys); }

int hv_sync_pause(void) { return hostVideoConfig.choice(CFG_HOST_VIDEO_PAUSE, VID_SYNC_PAUSE_COUNT, VID_SYNC_PAUSE_DEFAULT); }
bool hv_sync_pause_set(int i) { return hostVideoConfig.choice_set(CFG_HOST_VIDEO_PAUSE, VID_SYNC_PAUSE_COUNT, i); }
int hv_confirm_time(void) { return hostVideoConfig.choice(CFG_HOST_VIDEO_CONFIRM, VID_CONFIRM_COUNT, VID_CONFIRM_DEFAULT); }
bool hv_confirm_time_set(int i) { return hostVideoConfig.choice_set(CFG_HOST_VIDEO_CONFIRM, VID_CONFIRM_COUNT, i); }

#define GW(off) (*(volatile uint8_t *)(VID_IO_BASE + (off)))

static bool b_hpd(void) { return (U64_HDMI_REG & U64_HDMI_HPD_CURRENT) != 0; }
static bool b_gw_present(void) { return GW(0x4F04) == 0x48 && GW(0x4F05) >= 1; }
static void b_gw_write(int row) { GW(0x4F00) = (uint8_t)row; }
static bool b_gw_status(HvGwStatus *s)
{
    s->flags = GW(0x4F06);
    s->mode = GW(0x4F07);
    s->written = GW(0x4F08);
    s->processed = GW(0x4F09);
    return GW(0x4F04) == 0x48;
}
static void b_gw_av_write(int mode, int std, int col)
{
    if (GW(0x4F04) == 0x48 && (GW(0x4F06) & 0x40)) {             // status bit 6: this mode_req has the A/V register (the version does not say)
        int c = (GW(0x4F06) & 0x20) ? (col & 3) : 0;             // status bit 5 (T259 D32): b6:5 of the register is the colour system; a mode_req without it keeps the old byte
        GW(0x4F0A) = (uint8_t)((mode & 3) | ((std & 3) << 2) | (c << 5));
    }
}
static void b_enable(void) { U64_HDMI_ENABLE = 1; }
static uint32_t b_ms(void) { return xTaskGetTickCount() * portTICK_PERIOD_MS; }
static void b_pause(int ms) { TickType_t t = pdMS_TO_TICKS(ms); vTaskDelay(t ? t : 1); }

static int b_gap_ms(void) { return VID_SYNC_PAUSE[hv_sync_pause()].ms; }
static int b_confirm_ms(void) { return VID_CONFIRM_TIME[hv_confirm_time()].ms; }

static const HostVideoIo board_io = { b_hpd, video_read_edid, b_gw_present, b_gw_write, b_gw_status, video_apply, b_enable, b_ms, b_pause, b_gw_av_write, b_gap_ms, b_confirm_ms };

const HostVideoIo *hostvideo_board_io(void) { return &board_io; }
