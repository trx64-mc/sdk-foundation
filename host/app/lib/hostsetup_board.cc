// T294 D6, D7: the board side of hostsetup.h - the store [Setup] of /Flash/trx/host.cfg (the T163 store, as [Video] in hostvideo_board.cc) and the host's
// choice items by their labels, through the ConfigManager.
#include "hostsetup.h"
#include "config.h"
#include "hostcfg.h"
#include "init_function.h"
#include "gitinfo.h"
#include "ledshare.h"
#include "u64.h"
#include "setloc.h"
#include <stdio.h>
#include <string.h>
#include <strings.h>

#define CFG_SETUP_WIZARD 0x01
#define CFG_SETUP_VERSION 0x02
#define CFG_SETUP_MOVEQ 0x03

// T294 D20: the occasion whose wizard is pending. none (the default) - nothing is due; new - written by
// the boot that makes host.cfg, whatever kind of boot it is: the setup wizard is due; update - the occasion of an update: the update flow is due (T299 S2),
// written by the updater (T299 D15: the host's .txu install, mark_update below, and update_trx.cc) and by the host itself at a boot that finds another
// Version than its own (T299 D15.1, init below). F8 > Setup neither reads nor writes it.
enum { WIZ_NONE = 0, WIZ_NEW, WIZ_UPDATE };
static const char *wizard_items[] = { "none", "new", "update" };

// T358 D19: the question whether the settings move from the flash to the MultiCore folder. none - an installed host that never saw an update since; open - an update found the settings in the
// flash; answered - never again (a new installation, an answer, settings that were moved)
enum { MOVEQ_NONE = 0, MOVEQ_OPEN, MOVEQ_ANSWERED };
static const char *moveq_items[] = { "none", "open", "answered" };

static struct t_cfg_definition setup_config[] = {
    { CFG_SETUP_WIZARD,  CFG_TYPE_ENUM,   "Wizard",  "%s", wizard_items, WIZ_NONE, WIZ_UPDATE, WIZ_NONE },
    { CFG_SETUP_VERSION, CFG_TYPE_STRING, "Version", "%s", NULL,         0,        47,         (long)"" },   // T299 D15.1: the host application that ran last
    { CFG_SETUP_MOVEQ,   CFG_TYPE_ENUM,   "Settings question", "%s", moveq_items, MOVEQ_NONE, MOVEQ_ANSWERED, MOVEQ_NONE },
    { CFG_TYPE_END,      CFG_TYPE_END,    "",        "",   NULL,         0,        0,          0 }
};

class HostSetupConfig : ConfigurableObject {
public:
    void init()
    {
        // D20: the boot that makes host.cfg (the file was not there: hostcfg_is_new) writes new into it - the store's take-over saves its defaults into the new
        // file at the registration below, so new is its default in that boot only. Any kind of boot (the recovery program's start too, which takes no direct
        // phase): the wizard stays due until a direct phase writes none. An existing file without the section (an update) reads none here; the version check below then turns it into update.
        setup_config[0].def = hostcfg_available() && hostcfg_is_new() ? WIZ_NEW : WIZ_NONE;
        setup_config[2].def = hostcfg_available() && hostcfg_is_new() ? MOVEQ_ANSWERED : MOVEQ_NONE;
        cfg = ConfigManager :: getConfigManager()->register_store(0x48535402, "Setup", setup_config, this);
        cfg->set_effectuated();
        // T299 D15.1: a boot that finds host.cfg with another [Setup] Version than this host's (no Version at all: written by 0.3.2 or older; a build stamp
        // that differs counts) is the first start after an update, whatever way the files came: the update flow is due once. A new file is not an update, and
        // a pending new stays (the setup wizard is the larger flow). The version is stored in every case, so the next boot finds it equal. An unreadable
        // host.cfg: nothing to compare or write.
        if (hostcfg_available() && strcmp(cfg->get_string(CFG_SETUP_VERSION), APP_VERSION_STRING)) {
            if (!hostcfg_is_new() && cfg->get_value(CFG_SETUP_WIZARD) == WIZ_NONE) {
                cfg->set_value(CFG_SETUP_WIZARD, WIZ_UPDATE);
            }
            open_moveq();
            cfg->set_string(CFG_SETUP_VERSION, APP_VERSION_STRING);
            if (hostcfg_save(cfg)) {
                cfg->set_need_flash_write(false);
            }
        } else {
            open_moveq();                       // the updater marked it and the version is the same: in memory only, the mark of the update flow writes it
        }
    }
    void open_moveq()
    {
        if (occasion() == 2 && cfg->get_value(CFG_SETUP_MOVEQ) == MOVEQ_NONE) {
            cfg->set_value(CFG_SETUP_MOVEQ, setloc_medium() == SETM_FLASH ? MOVEQ_OPEN : MOVEQ_ANSWERED);
        }
    }
    bool moveq_due() { return cfg && hostcfg_available() && cfg->get_value(CFG_SETUP_MOVEQ) == MOVEQ_OPEN; }
    bool moveq_done()
    {
        if (!cfg) {
            return false;
        }
        const int old = cfg->get_value(CFG_SETUP_MOVEQ);
        if (old == MOVEQ_ANSWERED) {
            return true;
        }
        cfg->set_value(CFG_SETUP_MOVEQ, MOVEQ_ANSWERED);
        if (!hostcfg_save(cfg)) {
            cfg->set_value(CFG_SETUP_MOVEQ, old);
            return false;
        }
        cfg->set_need_flash_write(false);
        return true;
    }
    // D20: the file says new (T299 S2: or update); an unreadable host.cfg: nothing can be trusted or written, no wizard
    int occasion()
    {
        int v = cfg && hostcfg_available() ? cfg->get_value(CFG_SETUP_WIZARD) : WIZ_NONE;
        return v == WIZ_NEW ? 1 : v == WIZ_UPDATE ? 2 : 0;                   // tour.h TO_NEW, TO_UPDATE
    }
    bool due() { return occasion() != 0; }
    bool mark() { return put(WIZ_NONE); }
    bool mark_update() { return put(WIZ_UPDATE); }
    bool put(int v)
    {
        if (!cfg) {
            return false;
        }
        cfg->set_value(CFG_SETUP_WIZARD, v);
        bool ok = hostcfg_save(cfg);              // the backend's save with its answer (ConfigStore::write gives none); the board always has the host.cfg backend
        if (ok) {
            cfg->set_need_flash_write(false);
        }
        return ok;
    }
};

static HostSetupConfig hostSetupConfig;
InitFunction init_hostsetupcfg("Host setup state", [](void *, void *) { hostSetupConfig.init(); }, NULL, NULL, 21);

bool hs_wizard_due(void) { return hostSetupConfig.due(); }
int hs_wizard_occasion(void) { return hostSetupConfig.occasion(); }
bool hs_wizard_mark(void) { return hostSetupConfig.mark(); }
bool hs_wizard_mark_update(void) { return hostSetupConfig.mark_update(); }
bool hs_move_ask_due(void) { return hostSetupConfig.moveq_due(); }
bool hs_move_ask_done(void) { return hostSetupConfig.moveq_done(); }

// T297 D16: [Start] Core program (hostsetup.h hs_app_flash): "SD card" (the default, also a host.cfg without [Start]) or "Flash". These are the words of
// host.cfg, not of the screen (T415 D3: it shows "Core medium"); kept, so that an update and the way back both read the file.
#define CFG_START_APP 0x01
#define CFG_START_CHECK 0x02                                  // T297 D17: Check the core copy, "Off" (the default) or "On"
enum { APP_SD = 0, APP_FLASH };
static const char *app_items[] = { "SD card", "Flash" };
static const char *check_items[] = { "Off", "On" };

static struct t_cfg_definition start_config[] = {
    { CFG_START_APP, CFG_TYPE_ENUM, "Core program", "%s", app_items, APP_SD, APP_FLASH, APP_SD },
    { CFG_START_CHECK, CFG_TYPE_ENUM, "Check the core copy", "%s", check_items, 0, 1, 0 },
    { CFG_TYPE_END,  CFG_TYPE_END,  "",             "",   NULL,      0,      0,         0 }
};

class HostStartConfig : ConfigurableObject {
public:
    void init()
    {
        cfg = ConfigManager :: getConfigManager()->register_store(0x48535403, "Start", start_config, this);
        cfg->set_effectuated();
    }
    bool flash() { return cfg && cfg->get_value(CFG_START_APP) == APP_FLASH; }
    bool set(bool flash) { return put(CFG_START_APP, flash ? APP_FLASH : APP_SD); }
    bool check() { return cfg && cfg->get_value(CFG_START_CHECK) == 1; }
    bool set_check(bool on) { return put(CFG_START_CHECK, on ? 1 : 0); }
private:
    bool put(uint8_t item, int value)
    {
        if (!cfg) {
            return false;
        }
        int old = cfg->get_value(item);
        cfg->set_value(item, value);
        bool ok = hostcfg_save(cfg);
        if (ok) {
            cfg->set_need_flash_write(false);
        } else {
            cfg->set_value(item, old);                 // not saved: the start keeps what host.cfg says (the row and the note say it failed)
        }
        return ok;
    }
};

static HostStartConfig hostStartConfig;
InitFunction init_hoststartcfg("Host start setting", [](void *, void *) { hostStartConfig.init(); }, NULL, NULL, 21);

bool hs_app_flash(void) { return hostStartConfig.flash(); }
bool hs_app_flash_set(bool flash) { return hostStartConfig.set(flash); }
bool hs_core_check(void) { return hostStartConfig.check(); }
bool hs_core_check_set(bool on) { return hostStartConfig.set_check(on); }

// T287 D1, D2: [Input] Joystick in menus (hostsetup.h hs_joystick_menu): "Off" (the default) or "On". `mirror` is the stored value as a plain flag: the key reader asks it at every poll.
#define CFG_INPUT_JOYMENU 0x01
enum { JOY_OFF = 0, JOY_ON };
static const char *joy_items[] = { "Off", "On" };

static struct t_cfg_definition input_config[] = {
    { CFG_INPUT_JOYMENU, CFG_TYPE_ENUM, "Joystick in menus", "%s", joy_items, JOY_OFF, JOY_ON, JOY_OFF },
    { CFG_TYPE_END,      CFG_TYPE_END,  "",                  "",   NULL,      0,       0,      0 }
};

static volatile bool joy_mirror;

class HostInputConfig : ConfigurableObject {
public:
    void init()
    {
        cfg = ConfigManager :: getConfigManager()->register_store(0x48535404, "Input", input_config, this);
        cfg->set_effectuated();
        joy_mirror = cfg->get_value(CFG_INPUT_JOYMENU) == JOY_ON;
    }
    bool set(bool on)
    {
        if (!cfg) {
            return false;
        }
        int old = cfg->get_value(CFG_INPUT_JOYMENU);
        cfg->set_value(CFG_INPUT_JOYMENU, on ? JOY_ON : JOY_OFF);
        bool ok = hostcfg_save(cfg);
        if (ok) {
            cfg->set_need_flash_write(false);
            joy_mirror = on;
        } else {
            cfg->set_value(CFG_INPUT_JOYMENU, old);             // not saved: the menus keep what host.cfg says (the row and the note say it failed)
        }
        return ok;
    }
};

static HostInputConfig hostInputConfig;
InitFunction init_hostinputcfg("Host input setting", [](void *, void *) { hostInputConfig.init(); }, NULL, NULL, 21);

bool hs_joystick_menu(void) { return joy_mirror; }
bool hs_joystick_menu_set(bool on) { return hostInputConfig.set(on); }

// T403 D4: [File Browser] Home directory (hostsetup.h hs_home). "" = none.
#define CFG_BROWSER_HOME 0x01

static struct t_cfg_definition browser_config[] = {
    { CFG_BROWSER_HOME, CFG_TYPE_STRING, "Home directory", "%s", NULL, 0, HS_HOME_MAX, (long)"" },
    { CFG_TYPE_END,     CFG_TYPE_END,    "",               "",   NULL, 0, 0,           0 }
};

class HostBrowserConfig : ConfigurableObject {
public:
    void init()
    {
        cfg = ConfigManager :: getConfigManager()->register_store(0x48535407, "File Browser", browser_config, this);
        cfg->set_effectuated();
    }
    const char *home() { return cfg ? cfg->get_string(CFG_BROWSER_HOME) : ""; }
    bool set(const char *path)
    {
        if (!cfg || strlen(path) > HS_HOME_MAX) {             // ConfigItem::setString would cut a longer one silently
            return false;
        }
        char old[HS_HOME_MAX + 1];
        snprintf(old, sizeof(old), "%s", cfg->get_string(CFG_BROWSER_HOME));
        cfg->set_string(CFG_BROWSER_HOME, path);
        bool ok = hostcfg_save(cfg);
        if (ok) {
            cfg->set_need_flash_write(false);
        } else {
            cfg->set_string(CFG_BROWSER_HOME, old);           // not saved: the browser keeps what host.cfg says
        }
        return ok;
    }
};

static HostBrowserConfig hostBrowserConfig;
InitFunction init_hostbrowsercfg("Host browser setting", [](void *, void *) { hostBrowserConfig.init(); }, NULL, NULL, 21);

const char *hs_home(void) { return hostBrowserConfig.home(); }
bool hs_home_set(const char *path) { return hostBrowserConfig.set(path); }

// T414 D7: [ROMs] Folder (hostsetup.h hs_romdir). "" = none.
static struct t_cfg_definition roms_config[] = {
    { 0x01, CFG_TYPE_STRING, "Folder", "%s", NULL, 0, HS_HOME_MAX, (long)"" },
    { CFG_TYPE_END, CFG_TYPE_END, "", "", NULL, 0, 0, 0 }
};

class HostRomsConfig : public ConfigurableObject {
public:
    void init()
    {
        cfg = ConfigManager :: getConfigManager()->register_store(0x48535408, "ROMs", roms_config, this);
        cfg->set_effectuated();
    }
    const char *folder() { return cfg ? cfg->get_string(0x01) : ""; }
    bool set(const char *path)
    {
        if (!cfg || strlen(path) > HS_HOME_MAX) {
            return false;
        }
        char old[HS_HOME_MAX + 1];
        snprintf(old, sizeof(old), "%s", cfg->get_string(0x01));
        cfg->set_string(0x01, path);
        bool ok = hostcfg_save(cfg);
        if (ok) {
            cfg->set_need_flash_write(false);
        } else {
            cfg->set_string(0x01, old);                       // not saved: the host keeps what host.cfg says
        }
        return ok;
    }
};

static HostRomsConfig hostRomsConfig;
InitFunction init_hostromscfg("Host ROM folder setting", [](void *, void *) { hostRomsConfig.init(); }, NULL, NULL, 21);

const char *hs_romdir(void) { return hostRomsConfig.folder(); }
bool hs_romdir_set(const char *path) { return hostRomsConfig.set(path); }

// T385 D1, D6: [LED] LED 1 .. LED 3 (hostsetup.h hs_led): the seven values of ledshare.h, "Auto" by default. The store writes each LED's register byte when it registers
// (the host's start) and when a change has been saved.
static struct t_cfg_definition led_config[] = {
    { 0x01, CFG_TYPE_ENUM, "LED 1", "%s", NULL, 0, LEDSHARE_VALUES - 1, 0 },
    { 0x02, CFG_TYPE_ENUM, "LED 2", "%s", NULL, 0, LEDSHARE_VALUES - 1, 0 },
    { 0x03, CFG_TYPE_ENUM, "LED 3", "%s", NULL, 0, LEDSHARE_VALUES - 1, 0 },
    { CFG_TYPE_END, CFG_TYPE_END, "", "", NULL, 0, 0, 0 }
};

class HostLedConfig : ConfigurableObject {
public:
    void init()
    {
        for (int n = 0; n < LED_HOST_COUNT; n++) {
            led_config[n].items = ledshare_labels();
        }
        cfg = ConfigManager :: getConfigManager()->register_store(0x48535406, LEDSHARE_SECTION, led_config, this);
        cfg->set_effectuated();
        for (int n = 0; n < LED_HOST_COUNT; n++) {
            apply(n);
        }
    }
    int get(int n)
    {
        const int v = cfg && n >= 0 && n < LED_HOST_COUNT ? cfg->get_value(led_config[n].id) : 0;
        return v >= 0 && v < LEDSHARE_VALUES ? v : 0;
    }
    bool set(int n, int value)
    {
        if (!cfg || n < 0 || n >= LED_HOST_COUNT || value < 0 || value >= LEDSHARE_VALUES) {
            return false;
        }
        const int old = get(n);
        cfg->set_value(led_config[n].id, value);
        const bool ok = hostcfg_save(cfg);
        if (ok) {
            cfg->set_need_flash_write(false);
            apply(n);
        } else {
            cfg->set_value(led_config[n].id, old);             // not saved: the row and the LED stay
        }
        return ok;
    }
private:
    void apply(int n) { ((volatile uint8_t *)U64_IO_BASE)[LED_HOST_REG + n] = ledshare_byte(get(n)); }
};

static HostLedConfig hostLedConfig;
InitFunction init_hostledcfg("Host LED setting", [](void *, void *) { hostLedConfig.init(); }, NULL, NULL, 21);

int hs_led(int n) { return hostLedConfig.get(n); }
bool hs_led_set(int n, int value) { return hostLedConfig.set(n, value); }

// T327 D6, S7: [Flash] Application slot (hostsetup.h hs_app_slot): clusters, 256 .. 1024 in steps of 64, 512 by default.
#define CFG_FLASH_APPSLOT 0x01

static struct t_cfg_definition flash_config[] = {
    { CFG_FLASH_APPSLOT, CFG_TYPE_VALUE, "Application slot", "%d", NULL, 256, 1024, 512 },
    { CFG_TYPE_END,      CFG_TYPE_END,   "",                 "",   NULL, 0,   0,    0 }
};

class HostFlashSlotConfig : ConfigurableObject {
public:
    void init()
    {
        cfg = ConfigManager :: getConfigManager()->register_store(0x48535405, "Flash", flash_config, this);
        cfg->set_effectuated();
    }
    uint32_t slot()
    {
        const int v = cfg ? cfg->get_value(CFG_FLASH_APPSLOT) : 512;
        return v < 256 || v > 1024 ? 512 : (uint32_t)(v & ~63);
    }
    bool set(uint32_t c)
    {
        if (!cfg || c < 256 || c > 1024) {
            return false;
        }
        int old = cfg->get_value(CFG_FLASH_APPSLOT);
        cfg->set_value(CFG_FLASH_APPSLOT, (int)c);
        bool ok = hostcfg_save(cfg);
        if (ok) {
            cfg->set_need_flash_write(false);
        } else {
            cfg->set_value(CFG_FLASH_APPSLOT, old);
        }
        return ok;
    }
};

static HostFlashSlotConfig hostFlashSlotConfig;
InitFunction init_hostflashslotcfg("Host flash slot setting", [](void *, void *) { hostFlashSlotConfig.init(); }, NULL, NULL, 21);

uint32_t hs_app_slot(void) { return hostFlashSlotConfig.slot(); }
bool hs_app_slot_set(uint32_t clusters) { return hostFlashSlotConfig.set(clusters); }

static ConfigItem *choice(const char *section, const char *item, ConfigStore **store)
{
    ConfigStore *s = ConfigManager :: getConfigManager()->find_store(section);
    ConfigItem *it = s ? s->find_item(item) : 0;
    if (!it || it->definition->type != CFG_TYPE_ENUM || !it->definition->items) {
        return 0;
    }
    *store = s;
    return it;
}

bool hs_item_get(const char *section, const char *item, char *out, int cap)
{
    ConfigStore *s;
    ConfigItem *it = choice(section, item, &s);
    if (!it) {
        return false;
    }
    int v = it->getValue();
    if (v < it->definition->min || v > it->definition->max) {
        return false;
    }
    snprintf(out, cap, "%s", it->definition->items[v]);
    return true;
}

bool hs_item_set(const char *section, const char *item, const char *label)
{
    ConfigStore *s;
    ConfigItem *it = choice(section, item, &s);
    for (int v = it ? it->definition->min : 0; it && v <= it->definition->max; v++) {
        if (!strcasecmp(it->definition->items[v], label)) {
            s->set_value(it->definition->id, v);
            s->write();
            return true;
        }
    }
    return false;
}
