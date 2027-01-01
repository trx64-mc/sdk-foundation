// The host application's declaration (hostdecl.h): pages, items and actions, as constant tables (the key map is host_core.cc's). Nothing here draws; the screen is hostui.cc's.
#include "hostdecl.h"
#include "contrib.h"                       // APPS_PAGE_TITLE
#include <string.h>
#include <stdio.h>

namespace {

// HA_KEYS: an intent of host_core with the action's name (host_core.h; the keys of the board take the same intents through the one key map in host_core.cc).
// HA_FIELD: a step of a settings or WiFi field.
#define ACT(name, title, kind, view, src, field, dir, flags, ask, mode, when) { name, title, kind, view, src, field, dir, flags, ask, mode, when }
#define KEYS(name, title, view, src, flags, ask, mode, when) ACT(name, title, HA_KEYS, view, src, 0, 0, flags, ask, mode, when)
#define KEYSF(name, title, view, field, flags, ask, when) ACT(name, title, HA_KEYS, view, 0, field, 0, flags, ask, -1, when)
#define FIELD(name, title, view, field, dir, flags, when) ACT(name, title, HA_FIELD, view, 0, field, dir, flags, 0, -1, when)

const HAction ACTIONS[] = {
    // ---- the shell: the five rail areas (F1, F3, F5, F7, F8; T328 D1) and the picture --------------------------------------------------------------------------------------
    KEYS("nav.menu", "Boot menu", -1, 0, HAF_GLOBAL, 0, -1, "any screen"),
    KEYS("nav.browse", "File Browser", -1, 0, HAF_GLOBAL, 0, -1, "any screen"),
    KEYS("nav.download", "Download", -1, 0, HAF_GLOBAL, 0, -1, "any screen (F5: the cores of the registries, T328 D15-D22)"),
    KEYS("nav.apps", "Apps", -1, 0, HAF_GLOBAL, 0, -1, "any screen (F6: the applications that ask to be shown, T324 D15)"),
    KEYS("nav.edit", "Edit menu", -1, 0, HAF_GLOBAL, 0, -1, "any screen (F7)"),
    KEYS("nav.net", "Network", -1, 0, HAF_GLOBAL, 0, -1, "any screen: opens F8 tab 2 Network (no key; the old F7 page)"),
    KEYS("nav.settings", "System", -1, 0, HAF_GLOBAL, 0, -1, "any screen (F8; the digits 1-4 pick the tab)"),
    KEYS("picture.step", "Next picture mode", -1, 0, HAF_GLOBAL, 0, -1, "any screen: V opens the Picture page, the modes the screen names; nothing is applied while browsing"),
    KEYS("picture.keep", "Keep the picture", -1, 0, HAF_GLOBAL, 0, -1, "while the picture question is up: RETURN or any key but LEFT / <-"),
    KEYS("picture.revert", "Go back to the previous picture", -1, 0, HAF_GLOBAL, 0, -1, "while the picture question is up: LEFT or <-"),
    KEYS("picture.apply", "Use the picture mode under the cursor", -1, 0, 0, 0, -1, "the Picture page: asks for a key within the Confirm time"),
    KEYS("cursor.up", "Up", -1, 0, 0, 0, -1, "the row above"),
    KEYS("cursor.down", "Down", -1, 0, 0, 0, -1, "the row below"),
    KEYS("back", "Back", -1, 0, 0, 0, -1, "<- of the page"),
    // ---- the boot menu (F1) and the editor (F7): the same entries ------------------------------------------------------------------------
    KEYS("apps.open", "Open", HVW_APPS, "app", HAF_ROW, 0, -1, "F6: starts the application"),
    KEYS("entry.start", "Start", HVW_MENU, "entry", HAF_ROW | HAF_FLOW, 0, -1, "a startable entry; foreign firmware asks first"),
    KEYS("config.list", "Configs", HVW_MENU, "entry", HAF_ROW, 0, -1, "a core with configs: opens the list, the cursor on its auto config; none: nothing happens"),
    KEYS("config.start", "Start with the config", -1, 0, 0, 0, -1, "while the config list is open: the config under the cursor (the first row, No config, is the start with no config)"),
    KEYS("config.rename", "Rename the config", -1, 0, HAF_FLOW, 0, -1, "while the config list is open: opens the name field"),
    KEYS("config.delete", "Delete the config", -1, 0, HAF_DESTRUCTIVE | HAF_FLOW, "Delete this config?", -1, "while the config list is open: the screen arms with DEL and deletes with the second DEL"),
    KEYS("config.default", "Make the auto config", -1, 0, 0, 0, -1, "while the config list is open: marks the config under the cursor as the entry's auto config, again clears it"),
    KEYS("config.create", "New config", -1, 0, HAF_FLOW, 0, -1, "while the config list is open: opens the name field; the config is made from the saved settings"),
    KEYS("config.settings", "Settings", -1, 0, HAF_FLOW, 0, -1, "while the config list is open, on the first row or a config: the settings of the core"),
    KEYS("setloc.pick1", "First medium", HVW_MENU, 0, 0, 0, -1, "two media have the serial number of the settings: the first one is the medium (nothing happens when no question is up)"),
    KEYS("setloc.pick2", "Second medium", HVW_MENU, 0, 0, 0, -1, "two media have the serial number of the settings: the second one is the medium"),
    KEYS("entry.recheck", "Check again", HVW_MENU, "entry", HAF_ROW, 0, -1, "the full check of the entry, stored anew"),
    KEYS("entry.check_all", "Check all that are not ready", HVW_MENU, 0, HAF_FLOW, 0, -1, "the full check of every entry that is not green (SHIFT with R on the keyboard); Cancel stops it"),
    KEYS("entry.move_up", "Move up", HVW_EDIT, "entry", HAF_ROW, 0, -1, "the editor"),
    KEYS("entry.move_down", "Move down", HVW_EDIT, "entry", HAF_ROW, 0, -1, "the editor"),
    KEYS("entry.default", "Make auto", HVW_EDIT, "entry", HAF_ROW, 0, -1, "the editor"),
    KEYS("entry.remove", "Remove from the menu", HVW_EDIT, "entry", HAF_ROW | HAF_DESTRUCTIVE, "Remove this entry from the boot menu?", -1, "the editor: the screen arms with DEL and removes with the second DEL"),
    KEYS("entry.rename", "Rename", HVW_EDIT, "entry", HAF_ROW | HAF_FLOW | HAF_TEXT, 0, -1, "the editor: opens the name field; `value` is the new name"),
    // ---- the File Browser (F3) ---------------------------------------------------------------------------------------------------------
    KEYS("browse.open", "Open", HVW_BROWSE, "file", HAF_ROW | HAF_FLOW, 0, -1, "a folder opens; in the pick modes RETURN is the pick"),
    KEYS("browse.up", "Parent folder", HVW_BROWSE, 0, 0, 0, -1, "not at the media level"),
    KEYS("list.page_down", "Page down", -1, 0, 0, 0, -1, "one page of rows of the list on the page"),
    KEYS("list.page_up", "Page up", -1, 0, 0, 0, -1, "one page of rows of the list on the page"),
    KEYS("list.jump_down", "Jump down", -1, 0, 0, 0, -1, "four pages of rows of the list on the page (SHIFT with + on the keyboard)"),
    KEYS("list.first", "First entry", HVW_MENU, 0, 0, 0, -1, "the cursor goes to the first entry of the boot menu (CLR/HOME, on a USB keyboard Home)"),
    KEYS("list.jump_up", "Jump up", -1, 0, 0, 0, -1, "four pages of rows of the list on the page (SHIFT with - on the keyboard)"),
    // T296: the published names of the old per-view page actions stay; hc_act_by_name resolves them to list.page_down / list.page_up
    KEYS("menu.page_down", "Page down", HVW_MENU, 0, 0, 0, -1, "one page of rows (alias of list.page_down)"),
    KEYS("menu.page_up", "Page up", HVW_MENU, 0, 0, 0, -1, "one page of rows (alias of list.page_up)"),
    KEYS("browse.page_down", "Page down", HVW_BROWSE, 0, 0, 0, -1, "one page of rows (alias of list.page_down)"),
    KEYS("browse.page_up", "Page up", HVW_BROWSE, 0, 0, 0, -1, "one page of rows (alias of list.page_up)"),
    KEYS("browse.add", "Add to the boot menu", HVW_BROWSE, "file", HAF_ROW, 0, HMODE_NORMAL, "a .cor bundle or a .cfw firmware"),
    KEYS("browse.start", "Start once", HVW_BROWSE, "file", HAF_ROW | HAF_FLOW, 0, HMODE_NORMAL, "a .cor bundle or a .cfw firmware"),
    KEYS("browse.copy", "Copy to ...", HVW_BROWSE, "file", HAF_ROW | HAF_FLOW, 0, HMODE_NORMAL, "then pick the folder with the browser itself"),
    KEYS("browse.move", "Move to ...", HVW_BROWSE, "file", HAF_ROW | HAF_FLOW, 0, HMODE_NORMAL, "then pick the folder with the browser itself"),
    KEYS("browse.rename", "Rename", HVW_BROWSE, "file", HAF_ROW | HAF_FLOW, 0, HMODE_NORMAL, "a file or folder: opens the name field"),
    KEYS("browse.mkdir", "New folder", HVW_BROWSE, 0, HAF_FLOW, 0, HMODE_NORMAL, "in the folder that is open: opens the name field"),
    KEYS("browse.home", "Home folder", HVW_BROWSE, 0, 0, 0, HMODE_NORMAL, "the folder that is open becomes the home folder, which F3 opens in; at the media level: no home folder"),
    KEYS("browse.delete", "Delete", HVW_BROWSE, "file", HAF_ROW | HAF_DESTRUCTIVE, "Delete this file?", HMODE_NORMAL, "the screen arms with DEL and deletes with the second DEL"),
    KEYS("browse.mark", "Mark", HVW_BROWSE, "file", HAF_ROW, 0, HMODE_NORMAL, "marks the file or folder, or unmarks it; Copy, Move and Delete then act on the marked ones"),
    KEYS("browse.mark_all", "Mark all", HVW_BROWSE, 0, 0, 0, HMODE_NORMAL, "marks every row of the folder"),
    KEYS("browse.mark_none", "Mark none", HVW_BROWSE, 0, 0, 0, HMODE_NORMAL, "unmarks every row"),
    KEYS("browse.convert", "Convert a firmware", HVW_BROWSE, "file", HAF_ROW | HAF_FLOW, 0, HMODE_NORMAL, "a .cfw / .ue2 file"),
    KEYS("browse.restore", "Restore a firmware", HVW_BROWSE, "file", HAF_ROW | HAF_FLOW, 0, HMODE_NORMAL, "a .cfw file or a backup .cor; asks before any write"),
    KEYS("browse.update", "Install an update", HVW_BROWSE, "file", HAF_ROW | HAF_FLOW, 0, HMODE_NORMAL, "a .txu file; asks before any write"),
    KEYS("browse.mcfolder", "Use as MultiCore folder", HVW_BROWSE, "file", HAF_ROW | HAF_FLOW, 0, HMODE_NORMAL, "a folder that holds cores; asks first, the board restarts"),
    KEYS("browse.format", "Format the medium", HVW_BROWSE, "file", HAF_ROW | HAF_FLOW, 0, HMODE_NORMAL, "at the media level; its pages ask for the medium's name"),
    KEYS("browse.pick_cancel", "Cancel the pick", HVW_BROWSE, 0, 0, 0, -1, "copy / move target pick, firmware inspection pick"),
    ACT("browse.pick_here", "Use this folder", HA_FIELD, HVW_BROWSE, 0, "pick.here", 1, HAF_FLOW, 0, HMODE_PICK, "the folder the browser shows is the target of the copy or move"),
    // ---- the settings (F8) -----------------------------------------------------------------------------------------------------------
    FIELD("set.boot", "Boot behaviour: next", HVW_SET, "settings.boot", 1, 0, "Auto, Last, Menu; by name (auto, last, menu) with a set"),
    FIELD("set.boot_prev", "Boot behaviour: previous", HVW_SET, "settings.boot", -1, 0, "Menu, Last, Auto; the board's LEFT (T360: the web page's left arrow)"),
    FIELD("set.coreapp", "Core program: SD card / Flash", HVW_SET, "settings.coreapp", 1, 0, "toggles; by name (sd, flash) with a set (T297 D16)"),
    FIELD("set.joymenu", "Joystick in menus: Off / On", HVW_SET, "settings.joymenu", 1, 0, "toggles; by name (off, on) with a set (T287)"),
    FIELD("set.led1", "LED 1: next", HVW_SET, "settings.led1", 1, 0, "Auto, Off, Power, Drive, Drive idle, Hard disk, Audio filter; by name with a set (T385)"),
    FIELD("set.led1_prev", "LED 1: previous", HVW_SET, "settings.led1", -1, 0, "Audio filter back to Auto; the board's LEFT (T385)"),
    FIELD("set.led2", "LED 2: next", HVW_SET, "settings.led2", 1, 0, "Auto, Off, Power, Drive, Drive idle, Hard disk, Audio filter; by name with a set (T385)"),
    FIELD("set.led2_prev", "LED 2: previous", HVW_SET, "settings.led2", -1, 0, "Audio filter back to Auto; the board's LEFT (T385)"),
    FIELD("set.led3", "LED 3: next", HVW_SET, "settings.led3", 1, 0, "Auto, Off, Power, Drive, Drive idle, Hard disk, Audio filter; by name with a set (T385)"),
    FIELD("set.led3_prev", "LED 3: previous", HVW_SET, "settings.led3", -1, 0, "Audio filter back to Auto; the board's LEFT (T385)"),
    FIELD("set.hdmi_next", "Picture: next mode", HVW_SET, "settings.hdmi", 1, 0, "only what the screen names; asks for a key within the Confirm time"),
    FIELD("set.hdmi_prev", "Picture: previous mode", HVW_SET, "settings.hdmi", -1, 0, "only what the screen names; asks for a key within the Confirm time"),
    FIELD("set.syncpause", "Sync pause: next", HVW_SET, "settings.syncpause", 1, 0, "Short, 0.3 s, 0.6 s, 1 s, 2 s; how long HDMI stays off at a change of the picture; by name with a set (T395)"),
    FIELD("set.syncpause_prev", "Sync pause: previous", HVW_SET, "settings.syncpause", -1, 0, "2 s back to Short; the board's LEFT (T395)"),
    FIELD("set.confirmtime", "Confirm time: next", HVW_SET, "settings.confirmtime", 1, 0, "8 s, 12 s, 20 s, 30 s; how long the picture question waits; by name with a set (T395)"),
    FIELD("set.confirmtime_prev", "Confirm time: previous", HVW_SET, "settings.confirmtime", -1, 0, "30 s back to 8 s; the board's LEFT (T395)"),
    FIELD("set.av", "Analogue out: next", HVW_SET, "settings.av", 1, 0, "Off, RGB, S-Video; the A/V port"),
    FIELD("set.av_prev", "Analogue out: previous", HVW_SET, "settings.av", -1, 0, "Off, RGB, S-Video; the A/V port"),
    FIELD("set.avcol", "A/V colour: next", HVW_SET, "settings.avcol", 1, 0, "Auto, NTSC, PAL; the colour system of the A/V port"),
    FIELD("set.avcol_prev", "A/V colour: previous", HVW_SET, "settings.avcol", -1, 0, "Auto, NTSC, PAL; the colour system of the A/V port"),
    FIELD("set.protect", "Protect the flash from updates", HVW_SET, "settings.protect", 1, 0, "toggles; only in a build with the flash lock"),
    FIELD("set.ftp", "FTP service", HVW_SET, "settings.ftp", 1, 0, "toggles"),
    FIELD("set.ntp", "NTP", HVW_SET, "settings.ntp", 1, 0, "toggles; CFG_NETWORK_NTP_EN of the Network Settings, stored in host.cfg (T331 P5)"),
    FIELD("set.wifi_open", "WiFi page", HVW_SET, "settings.wifi", 1, 0, "opens the WiFi page"),
    FIELD("set.eth_open", "Ethernet page", HVW_SET, "settings.eth", 1, 0, "opens the Ethernet page (T328 D13)"),
    FIELD("set.esp_inspect", "Inspect a .cfw / .ue2 for the ESP32", HVW_SET, "settings.esp", 1, HAF_FLOW, "opens the File Browser to pick the file"),
    FIELD("set.mcfolder", "MultiCore folder", HVW_SET, "settings.mcfolder", 1, HAF_FLOW, "puts everything into the MultiCore folder, or moves all to another medium or folder; asks first"),
    FIELD("set.cores_open", "Cores and ROMs page", HVW_SET, "settings.cores", 1, 0, "opens the page"),
    FIELD("set.setup_open", "Setup wizard", HVW_SET, "settings.setup", 1, 0, "starts the setup wizard at page 1 (T294)"),
    FIELD("set.report", "Write the bug report", HVW_SET, "settings.report", 1, HAF_FLOW, "report/<date-time>.txt in the MultiCore folder, else on the SD card or a USB stick"),
    FIELD("set.format", "Format the flash drive", HVW_SET, "settings.format", 2, HAF_FLOW, "asks first (RETURN = yes, <- = no); erases every file on /Flash (T327 D10)"),
    FIELD("set.appslot", "Application slot: 64 clusters more", HVW_SET, "settings.appslot", 1, 0, "256 to 1024 clusters, stored in host.cfg (T327 D6)"),
    FIELD("set.appslot_prev", "Application slot: 64 clusters less", HVW_SET, "settings.appslot", -1, 0, "256 to 1024 clusters, stored in host.cfg (T327 D6)"),
    FIELD("set.corecheck", "Check the core copy: Off / On", HVW_SET, "settings.corecheck", 1, 0, "toggles; by name (off, on) with a set (T297 D17)"),
    FIELD("set.fhbackup", "Backup while compacting: DDR2 / medium", HVW_SET, "settings.fhbackup", 1, 0, "toggles (T327 D7)"),
    FIELD("set.freelost", "Free lost clusters", HVW_SET, "settings.freelost", 2, HAF_FLOW, "gives back what no file holds (T327 D4)"),
    FIELD("set.compact", "Compact the flash drive", HVW_SET, "settings.compact", 2, HAF_FLOW, "asks first (RETURN = yes, <- = no); names the backup place (T327 D4, D7)"),
    FIELD("set.delcopy", "Delete the core copy", HVW_SET, "settings.delcopy", 2, HAF_FLOW, "asks first (RETURN = yes, <- = no); /Flash/legacy (T327 D4)"),
    FIELD("set.showtest", "Show test entries: Off / On", HVW_SET, "settings.showtest", 1, 0, "toggles; stored in host.cfg [Registry] (T239.4.2 D6)"),
    FIELD("set.regadd", "Add a registry by URL", HVW_SET, "settings.regadd", 1, HAF_FLOW, "opens the entry field for the URL (T328 D14)"),
    FIELD("set.ndadd", "Add a network drive", HVW_SET, "settings.ndadd", 1, HAF_FLOW, "adds a network drive (T352)"),
    FIELD("set.power_cycle", "Power cycle the board", HVW_SET, "settings.power_cycle", 1, HAF_FLOW, "asks first (RETURN = yes, <- = no); the ESP32 control module switches the board off and on (T305)"),
    FIELD("set.webpin", "Web PIN", HVW_SET, "settings.webpin", 1, HAF_FLOW, "opens the entry field for the four digits the web page asks for (T360 D21)"),
    FIELD("set.webkey", "New access key", HVW_SET, "settings.webkey", 1, HAF_FLOW, "asks first (RETURN = yes, <- = no); the old key ends at once, every script needs the new one and browsers ask for the PIN again (T360 D17)"),
    FIELD("set.power_off", "Power off the board", HVW_SET, "settings.power_off", 1, HAF_FLOW, "asks first (RETURN = yes, <- = no); the ESP32 control module switches the board off (T305)"),
    // ---- the WiFi page (over the settings) -----------------------------------------------------------------------------------------------
    FIELD("wifi.radio", "WiFi radio on / off", HVW_SET, "wifi.radio", 1, 0, "the WiFi page"),
    FIELD("wifi.dhcp", "Use DHCP", HVW_SET, "wifi.dhcp", 1, 0, "the WiFi page"),
    KEYSF("wifi.scan", "Select an access point from the list", HVW_SET, "wifi.radio", HAF_FLOW | HAF_FIND, 0, "the WiFi page: scans, then the list is the pick"),
    KEYSF("wifi.manual", "Enter an access point", HVW_SET, "wifi.radio", HAF_FLOW | HAF_FIND, 0, "the WiFi page: the name, then the authentication, then the key"),
    KEYSF("wifi.last", "Connect to the last access point", HVW_SET, "wifi.radio", HAF_FLOW | HAF_FIND, 0, "the WiFi page"),
    KEYSF("wifi.disconnect", "Disconnect", HVW_SET, "wifi.radio", HAF_FLOW | HAF_FIND, 0, "the WiFi page"),
    KEYSF("wifi.forget", "Forget the stored access points", HVW_SET, "wifi.radio", HAF_FLOW | HAF_DESTRUCTIVE | HAF_FIND, "Forget all stored access points?", "the WiFi page: F, F"),
    // ---- the Ethernet page (over the settings, T328 D13): the WiFi page's rows on the store "Ethernet Settings" ---------------------------------------------------------
    FIELD("eth.dhcp", "Use DHCP (Ethernet)", HVW_SET, "eth.dhcp", 1, 0, "the Ethernet page"),
    // ---- Cores and ROMs (over the settings): the question is the page's own, its answer is Y --------------------------------------------------
    KEYSF("cores.folder", "Set the ROM folder", HVW_SET, 0, HAF_FLOW, 0, "the Cores and ROMs page: pick the folder that is imported from and searched when a core starts without a ROM"),
    KEYSF("cores.import", "Import ROMs from a folder", HVW_SET, 0, HAF_FLOW, 0, "the Cores and ROMs page: a list of what each core gets from the ROM folder, then RETURN copies; without one it picks the folder first"),
    KEYSF("cores.delete", "Delete what belongs to no core", HVW_SET, 0, HAF_FLOW | HAF_DESTRUCTIVE | HAF_FIND, "Delete the files that belong to no core?", "the Cores and ROMs page: the page asks twice"),
    // ---- the colour test (tab 1 of F8, the C key; it was the key of the F7 page) ----------------------------------------------------------------
    KEYS("net.colors", "Colour test", HVW_SET, 0, HAF_FIND, 0, -1, "F8 tab 1: the layer proof screen; <- returns"),
};

// ---- the rows of the pages that are always the same ---------------------------------------------------------------------------------
const HItem ITEMS[] = {
    { "settings", "boot", HI_CHOICE, "Boot behaviour", "settings.boot", "set.boot", 0 },
    { "settings", "coreapp", HI_CHOICE, "Core program", "settings.coreapp", "set.coreapp", 0 },
    { "settings", "joymenu", HI_CHOICE, "Joystick in menus", "settings.joymenu", "set.joymenu", 0 },
    { "settings", "led1", HI_CHOICE, "LED 1", "settings.led1", "set.led1", 0 },
    { "settings", "led2", HI_CHOICE, "LED 2", "settings.led2", "set.led2", 0 },
    { "settings", "led3", HI_CHOICE, "LED 3", "settings.led3", "set.led3", 0 },
    { "settings", "hdmi", HI_CHOICE, "Picture", "settings.hdmi", "set.hdmi_next", 0 },
    { "settings", "syncpause", HI_CHOICE, "Sync pause", "settings.syncpause", "set.syncpause", 0 },
    { "settings", "confirmtime", HI_CHOICE, "Confirm time", "settings.confirmtime", "set.confirmtime", 0 },
    { "settings", "av", HI_CHOICE, "Analogue out", "settings.av", "set.av", 0 },
    { "settings", "avcol", HI_CHOICE, "A/V colour", "settings.avcol", "set.avcol", 0 },
    { "settings", "protect", HI_TOGGLE, "Protect Flash from updates", "settings.protect", "set.protect", 0 },
    { "settings", "eth", HI_BUTTON, "Ethernet", "settings.eth", "set.eth_open", 0 },
    { "settings", "wifi", HI_BUTTON, "WiFi", "settings.wifi", "set.wifi_open", 0 },
    { "settings", "ftp", HI_TOGGLE, "FTP service", "settings.ftp", "set.ftp", 0 },
    { "settings", "ntp", HI_TOGGLE, "NTP", "settings.ntp", "set.ntp", 0 },
    { "settings", "webpin", HI_BUTTON, "Web PIN", "settings.webpin", "set.webpin", 0 },
    { "settings", "webkey", HI_BUTTON, "Access key", "settings.webkey", "set.webkey", 0 },
    { "settings", "esp", HI_BUTTON, "Inspect .cfw/.ue2 for ESP32", "settings.esp", "set.esp_inspect", 0 },
    { "settings", "cores", HI_BUTTON, "Cores and ROMs", "settings.cores", "set.cores_open", 0 },
    { "settings", "mcfolder", HI_BUTTON, "MultiCore folder", "settings.mcfolder", "set.mcfolder", 0 },
    { "settings", "setup", HI_BUTTON, "Setup", "settings.setup", "set.setup_open", 0 },
    { "settings", "report", HI_BUTTON, "Bug report", "settings.report", "set.report", 0 },
    { "settings", "format", HI_BUTTON, "Format flash drive", "settings.format", "set.format", 0 },
    { "settings", "appslot", HI_VALUE, "Application slot", "settings.appslot", "set.appslot", 0 },
    { "settings", "corecheck", HI_CHOICE, "Check the core copy", "settings.corecheck", "set.corecheck", 0 },
    { "settings", "fhbackup", HI_CHOICE, "Backup while compacting", "settings.fhbackup", "set.fhbackup", 0 },
    { "settings", "freelost", HI_BUTTON, "Free lost clusters", "settings.freelost", "set.freelost", 0 },
    { "settings", "compact", HI_BUTTON, "Compact", "settings.compact", "set.compact", 0 },
    { "settings", "delcopy", HI_BUTTON, "Delete the core copy", "settings.delcopy", "set.delcopy", 0 },
    { "settings", "showtest", HI_TOGGLE, "Show test entries", "settings.showtest", "set.showtest", 0 },
    { "settings", "source", HI_INFO, "Registry", "settings.source", 0, 0 },
    { "settings", "regadd", HI_BUTTON, "Add registry by URL", "settings.regadd", "set.regadd", 0 },
    { "settings", "drive", HI_INFO, "Network drive", "settings.drive", 0, 0 },
    { "settings", "ndadd", HI_BUTTON, "Add network drive", "settings.ndadd", "set.ndadd", 0 },
    { "settings", "power_cycle", HI_BUTTON, "Power cycle", "settings.power_cycle", "set.power_cycle", 0 },
    { "settings", "power_off", HI_BUTTON, "Power off", "settings.power_off", "set.power_off", 0 },
    { "settings/wifi", "state", HI_INFO, "State", "wifi.state", 0, 0 },
    { "settings/wifi", "net", HI_INFO, "Connected to", "wifi.net", 0, 0 },
    { "settings/wifi", "addr", HI_INFO, "IP address", "wifi.addr", 0, 0 },
    { "settings/wifi", "radio", HI_TOGGLE, "WiFi", "wifi.radio", "wifi.radio", 0 },
    { "settings/wifi", "dhcp", HI_TOGGLE, "Use DHCP", "wifi.dhcp", "wifi.dhcp", 0 },
    { "settings/wifi", "ip", HI_TEXT, "Static IP", "wifi.ip", 0, 0 },
    { "settings/wifi", "mask", HI_TEXT, "Static Netmask", "wifi.mask", 0, 0 },
    { "settings/wifi", "gw", HI_TEXT, "Static Gateway", "wifi.gw", 0, 0 },
    { "settings/wifi", "dns", HI_TEXT, "Static DNS", "wifi.dns", 0, 0 },
    { "settings/eth", "state", HI_INFO, "Status", "eth.state", 0, 0 },
    { "settings/eth", "addr", HI_INFO, "Active IP address", "eth.addr", 0, 0 },
    { "settings/eth", "mac", HI_INFO, "Interface MAC", "eth.mac", 0, 0 },
    { "settings/eth", "dhcp", HI_TOGGLE, "Use DHCP", "eth.dhcp", "eth.dhcp", 0 },
    { "settings/eth", "ip", HI_TEXT, "Static IP", "eth.ip", 0, 0 },
    { "settings/eth", "mask", HI_TEXT, "Static Netmask", "eth.mask", 0, 0 },
    { "settings/eth", "gw", HI_TEXT, "Static Gateway", "eth.gw", 0, 0 },
    { "settings/eth", "dns", HI_TEXT, "Static DNS", "eth.dns", 0, 0 },
    { "settings/cores", "head", HI_INFO, "Cores and ROMs", "cores.head", "cores.delete", 0 },
    { "net", "ethernet", HI_INFO, "Ethernet", "net.eth", 0, 0 },
    { "net", "ftp", HI_INFO, "FTP", "net.ftp", 0, 0 },
    { "net", "wifi_state", HI_INFO, "State", "net.wifi_state", 0, 0 },
    { "net", "wifi_net", HI_INFO, "Connected to", "net.wifi_net", 0, 0 },
    { "net", "wifi_addr", HI_INFO, "IP address", "net.wifi_addr", 0, 0 },
    { "net", "wifi_mac", HI_INFO, "MAC", "net.wifi_mac", 0, 0 },
    { "net", "note", HI_INFO, "Note", "net.note", 0, 0 },
};

const HPage PAGES[] = {
    { "menu", "Boot menu", HVW_MENU, "f1", "entry", "entry:", "entry.start" },
    { "browse", "File Browser", HVW_BROWSE, "f3", "file", "fs:", "browse.open" },
    { "download", "Download", HVW_DOWNLOAD, "f5", 0, 0, 0 },
    { "edit", "Edit menu", HVW_EDIT, "f7", "entry", "entry:", 0 },
    { "net", "Network", HVW_SET, 0, 0, 0, 0 },
    { "settings", "System", HVW_SET, "f8", 0, 0, 0 },
    { "settings/wifi", "WiFi", HVW_SET, 0, 0, 0, 0 },
    { "settings/eth", "Ethernet", HVW_SET, 0, 0, 0, 0 },
    { "settings/cores", "Cores and ROMs", HVW_SET, 0, 0, 0, 0 },
    { "colors", "Colour test", HVW_COLORS, 0, 0, 0, 0 },
    { "apps", APPS_PAGE_TITLE, HVW_APPS, 0, "app", "app:", "apps.open" },      // T324 D17: its place in the areas is the snapshot's (there only while an application asks)
};

const char *const ROW_ENTRY[] = { "entry.start", "config.list", "entry.recheck", 0 };
const char *const ROW_EDIT[] = { "entry.move_up", "entry.move_down", "entry.default", "entry.rename", "entry.remove", 0 };
const char *const ROW_FILE[] = { "browse.open", "browse.add", "browse.start", "browse.copy", "browse.move", "browse.rename", "browse.delete", "browse.mark", "browse.convert", "browse.restore",
                                 "browse.update", "browse.mcfolder", "browse.format", 0 };
const char *const ROW_APPS[] = { "apps.open", 0 };

const HostDecl DECL = {
    PAGES, (int)(sizeof(PAGES) / sizeof(PAGES[0])), ITEMS, (int)(sizeof(ITEMS) / sizeof(ITEMS[0])), ACTIONS, (int)(sizeof(ACTIONS) / sizeof(ACTIONS[0])),
    ROW_ENTRY, ROW_EDIT, ROW_FILE, ROW_APPS
};

}  // namespace

const HostDecl &host_decl() { return DECL; }

const HAction *hd_action(const HostDecl &d, const char *name)
{
    for (int i = 0; i < d.nactions; i++) {
        if (!strcmp(d.actions[i].name, name)) {
            return &d.actions[i];
        }
    }
    return 0;
}

const HPage *hd_page(const HostDecl &d, const char *id)
{
    for (int i = 0; i < d.npages; i++) {
        if (!strcmp(d.pages[i].id, id)) {
            return &d.pages[i];
        }
    }
    return 0;
}

const HPage *hd_page_of_view(const HostDecl &d, int view)
{
    for (int i = 0; i < d.npages; i++) {
        if (d.pages[i].view == view && d.pages[i].nav) {
            return &d.pages[i];
        }
    }
    return 0;
}

void hd_item_id(const HItem &it, char *out, int cap)
{
    int o = 0;
    for (const char *p = it.page; *p && o < cap - 1; p++) {
        out[o++] = *p == '/' ? '.' : *p;
    }
    if (o < cap - 1) {
        out[o++] = '.';
    }
    for (const char *p = it.id; *p && o < cap - 1; p++) {
        out[o++] = *p;
    }
    out[o] = 0;
}

const HPage &hd_current_page(const HostDecl &d, HostModel &m)
{
    int v = m.view();
    if (v == HVW_SET) {
        if (m.eth_page()) {
            return *hd_page(d, "settings/eth");
        }
        if (m.cores_page()) {
            return *hd_page(d, "settings/cores");
        }
        if (m.wifi_page()) {
            return *hd_page(d, "settings/wifi");
        }
    }
    const HPage *p = v == HVW_COLORS ? hd_page(d, "colors") : v == HVW_APPS ? hd_page(d, "apps") : hd_page_of_view(d, v);
    return p ? *p : d.pages[0];
}
