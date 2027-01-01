// What each page of the host's screen shows, as data (T192.2 P4, T192 D23, T192.2-S9): the rows, lines and cells of every page with their tones, produced from the core's state
// (boot.cfg, the entries' states, the navigation, the board's readings, the modules). The screen DRAWS these (it lays them out, colours them by tone, hides what is not due); it
// formats no text of its own, and the service lists the same rows. One table names the pages (HC_PAGES) and `hc_rows_dump` prints every page's rows headless: a bench compares
// the dump with the page list of the declaration and with what the screen drew. No LVGL, no FreeRTOS.
#ifndef HOST_HOSTCORE_ROWS_H
#define HOST_HOSTCORE_ROWS_H

#include <stdint.h>
#include "host_core.h"
#include "host_core_nav.h"
#include "host_core_flow.h"
#include "host_core_flow_wifi.h"
#include "host_core_nd.h"
#include "wifinet.h"

// ---- what the board reads (the header chips, the network page, the WiFi page) ---------------------------------------------------------------------
// Read by the screen's loop (a listing of the mount points and the interface list cost real time) and handed over; the WiFi flows refresh the WiFi part themselves.
struct HcStatus {
    bool usb, sd, net, enet, lan;                 // net: any interface has an address (the header chip); enet: the cable's; lan: the chip names the cable (T184)
    char ip[24], eip[24], media[96], chip_txt[48];
    WifiNetStatus wifi;
    WifiNetCfg wcfg;
    bool wcfg_ok;
    WifiNetCfg ecfg;                              // T328 D13: the cable's store ("Ethernet Settings")
    bool ecfg_ok;
    bool elink, ehave;                            // the wired interface: its link is up, there is one
    char emac[20];                                // its MAC, "AA:BB:CC:00:11:22", empty when there is none
};
HcStatus &hc_status(void);
// T324 D11: what the applications offer on a file, the labels with " / " between them, "" none (hostapps.cc sets it; null: no applications).
bool hc_u2a_name(const char *name);                          // ".u2a" in any case
extern void (*hc_file_labels)(const char *path, char *out, int n);
// T324 D16: the page Apps: 0 there is none (no application asks for it), 1 there is one, 3 an application is open (hostapps_state); null: none here. F6, the rail and the
// snapshot's areas follow it.
extern int (*hc_apps_state)(void);
// The scan of the apps folders the applications are from (hostapps_rev): a client reads the list again when it changes; null with hc_apps_state.
extern uint32_t (*hc_apps_rev)(void);
// T324 D17: the rows of the page Apps, a host page like the others (hostapps.cc sets it; null with hc_apps_state): the applications that ask to be listed, by name and
// version. The cursor is hostapps': it stays on its application when the folder changes. open(): RETURN on the cursor's row.
struct HcAppsList {
    int (*count)(void);
    bool (*row)(int i, char *name, int nn, char *ver, int vn);
    int (*sel)(void);
    void (*select)(int i);
    void (*open)(void);
};
extern const HcAppsList *hc_apps_list;
// What the rows need from the board's side: the REST route's line on the network page (the service's hostapi_rest_text), the WiFi page's note (the screen prints it to the
// console and tells the service) and the app's version for its chip.
struct HcRowsPlatform {
    void (*rest_text)(bool net, char *out, int n);
    void (*net_note)(const char *text, int tone);
    const char *app_version;
    const char *host_version;       // T221: the host gateware SemVer (the "host" chip); a test build ends in -dev+<sha8>
    bool (*key_text)(char *key);    // T360 D17: the access key of the board (the service's hostapi_key_text); null: no service
    bool (*key_unread)(void);       // ... whether there is one is not known now: its file cannot be read (hostapi_key_unread); null: known
    bool (*pin_text)(char *pin);    // T360 D21: the PIN of the web page (hostapi_pin_text); null: no service
};
void hc_rows_init(const HcRowsPlatform *p);
const char *hc_item_title(const char *page, const char *id);     // the declaration's label of a fixed row
const char *hc_page_title(const char *id);                        // ... and of a page
const char *hc_nav_title(int view);                               // the name of a view in the navigation (the rail's order, V_MENU .. V_SET as 0..4)
// The canvas that is up is the compact one (the settings value of the picture is shorter there).
void hc_rows_set_compact(bool compact);

// ---- a cell: a text the screen may write, and the tone to colour it with ----------------------------------------------------------------------------
struct HcCell {
    bool set;                                     // the text is to be written (false: the label keeps what it had)
    uint8_t tone;                                 // HcTone; HCT_NONE: the colour is not to be written
    char text[160];
};

// ---- the boot menu entries (menu and editor) -----------------------------------------------------------------------------------------------------
enum { HCP_OK, HCP_CHECK, HCP_BAD };
struct HcEntryRow {
    char name[96];
    char tile[8];                                 // what the icon tile says while the row has no picture: the core's short name, "FW", or the first four letters and digits of the name
    char ver[24];                                 // the menu row's right-aligned version: "v1.0", "full firmware", "" while unknown
    char sub[140];                                // the path
    char badge[32];
    uint8_t badge_tone;
    uint8_t pic;                                  // T209 D10: the boot menu pictogram: HCP_OK (usable), HCP_CHECK (check with R), HCP_BAD (not usable)
    bool def;
    bool full;
    bool ok_state;                                // the entry's state is OK or CHANGED (an icon may be read)
    int configs;                                  // T198: the core's configs (menu rows of a .cor; 0 = no badge, D9)
    char cfgmark[8];                              // T223 D6: the boot menu's config column: "C" (or "config" with HC_CFG_MARKER_LONG) on a row that has configs, "" for none
    char cfgbadge[16];                            // "3 configs", "" for none
};
bool hc_row_entry(int i, bool menu_style, HcEntryRow *r);
void hc_entry_auto_text(int i, char *out, size_t n);    // T290 D10: "RETURN starts with: <config>" for the auto config of entry i, "" for a plain start
void hc_entry_ver(int i, char *out, size_t n);          // the displayed version of entry i (T209 D16), empty for none

// The menu page: the line under the title, the hint while there are no entries, the position.
#define HC_NO_CORES_HINT "No cores yet. Press F5 to download one, or F3 to add\na .cor or .cfw from a card or stick."   // T239.4.2 (Alex 2026-12-18: "1")
struct HcMenuTexts {
    char sub[96];
    bool hint_on;
    char hint[160];
    char pos[24];
};
void hc_menu_texts(int first, int total, HcMenuTexts *t);
// The editor page's info box (T209 D19: two lines) and the position. The boot behaviour is an F8 setting, not here.
struct HcEditTexts {
    char autol[200];                              // "Auto: <auto core> (<its auto config>)"; "Auto: (none)" with no auto core; no parenthesis without a config
    char menu[160];                               // setloc_menu_where(): "Menu: on the flash disk", or the MultiCore folder's path
    char pos[24];
};
void hc_edit_texts(int first, HcEditTexts *t);
void hc_pos_text(char *out, int n, int first, int total, int rows);   // "a-b of n" for a list that does not fit its window, empty otherwise

// ---- the File Browser --------------------------------------------------------------------------------------------------------------------------------
struct HcBrowseRow {
    char mark[2];
    char name[56];
    char size[24];
    bool marked;                  // drawn in the accent colour, "*" in the icon column
};
void hc_browse_title(char *out, int n);           // the folder, or "Copy to: <folder>" while a target is picked
void hc_browse_empty_text(char *out, int n);      // "", "(empty)" or "No media found"
bool hc_browse_row(int k, HcBrowseRow *r);
const char *hc_edit_foot(void);                   // the editor footer for its selected row: "RIGHT configs" on every row but a foreign firmware (#534)
const char *hc_menu_foot(void);                   // the boot menu's footer for its selected row (T198 D9); hc_foot_of_view(0) is the general one
const char *hc_browse_foot(void);                 // the footer for what is selected (T111)
bool hc_browse_sel_file(char *path, int n);       // the selected row is a file: its path
bool hc_browse_sel_bundle(char *path, int n);     // ... and the boot menu takes it (.cor, .cfw)
bool hc_is_backup_cor(const char *path);
bool hc_esp_pickable(const char *name);
int hc_boot_rows_on(const char *name);           // boot menu rows whose file lives on the medium `name` (T111)
// The right panel: the manifest of the selected bundle or firmware, the medium under the selection, the update, the note. Probes the file at most once per selection
// (the cache is dropped when the folder is read anew); what it did not decide is not written (set false), as before the cut.
struct HcPanel {
    int keys_mode;                                // 0: the manifest's key column, 1: the medium's, 2: a full firmware's (Map where the manifest has SHA-256)
    bool kv_vis[7];
    bool msg_vis, err_vis;
    HcCell title, val[7], msg, err;
};
void hc_browse_panel(HcPanel *p);
const char *hc_panel_key(int mode, int i);
// What the browser's selection is as a bundle (the panel's probe): for the start and the add, and for the API's detail line.
struct HcBrowseProbe {
    bool full;                                    // a .cfw or a large .cor
    int res;                                      // cfw_result_t / cor_result_t
    const CorInfo *ci;
    const CfwInfo *cw;
    bool probed;                                  // the panel has probed this row
};
void hc_browse_probe(HcBrowseProbe *p);           // probes now when it has not (an action's own read)
bool hc_browse_settle(void);                      // T348 D2: the next read of the selected file, called when the keys have rested; true when it read something (the panel and the foot change)
const CorInfo &hc_browse_ci(void);
int hc_browse_ci_res(void);
const CfwInfo &hc_browse_cw(void);
int hc_browse_cw_res(void);

// ---- the network page and the WiFi page ---------------------------------------------------------------------------------------------------------
struct HcNetTexts {                               // T328 D9, D10: the data box of F8 tab 2 (no "Media": D9)
    HcCell eth, ftp, rest, wst, wnet, wip, wmac, note;
};
void hc_net_texts(HcNetTexts *t);                 // also ends the WiFi action that was under way (its result is the note)
// T53 8.1 D4: the "Board" box of F8 tab 1 (Host menu): the FPGA part, the device DNA, the flash chip, the flash's unique ID. The two IDs are on this screen and in the page's copy of the box (boardinfo.h): no report text takes this struct.
struct HcBoardTexts {
    HcCell fpga, fpga_id, flash, flash_id;
};
void hc_board_texts(HcBoardTexts *t);
// T328 D13: the Ethernet page: the state (Status, Active IP address, MAC) and the five rows Use DHCP, Static IP, Netmask, Gateway, DNS (EN_*; the page's rows are the WiFi page's NS_DHCP .. NS_DNS)
enum { EN_DHCP, EN_IP, EN_MASK, EN_GW, EN_DNS, EN_N };
struct HcEthTexts {
    HcCell a, b, c;                               // Status, Active IP address, Interface MAC
    HcCell val[EN_N];                             // the rows' values; tone MUTED when the row is greyed
    bool name_dim[EN_N];
    HcCell note;
};
void hc_eth_texts(HcEthTexts *t);
const char *hc_eth_set_name(int i);               // the label of a row of the Ethernet page (the declaration's)
const char *hc_eth_field_name(int row);           // "eth.dhcp" ..
int hc_eth_row_of(const char *key);
struct HcWifiTexts {
    HcCell a, b, c;                               // the three state lines
    HcCell val[NS_N];                             // the rows' values; tone MUTED when the row is greyed
    bool name_dim[NS_N];
    HcCell note;
};
void hc_wifi_texts(HcWifiTexts *t);
void hc_wifi_texts3(char (&st)[160], const char *&net, const char *&ip);
const char *hc_wifi_net_set_name(int i);          // the label of a row of the WiFi page (the declaration's)
void hc_wifi_op_poll(void);                       // the action that was under way has ended: its result is the page's note

// ---- the settings page ---------------------------------------------------------------------------------------------------------------------------
enum { SK_BOOT, SK_HDMI, SK_PROTECT, SK_WIFI, SK_FTP, SK_ESP, SK_CORES, SK_REPORT, SK_AV, SK_AVCOL, SK_SETUP, SK_COREAPP, SK_POWER_CYCLE, SK_POWER_OFF, SK_JOYMENU, SK_FORMAT, SK_ETH,
       SK_APPSLOT, SK_FHBACKUP, SK_FREELOST, SK_COMPACT, SK_DELCOPY, SK_SHOWTEST, SK_REGADD, SK_NTP, SK_WEBKEY, SK_MCFOLDER, SK_WEBPIN, SK_CORECHECK, SK_LED1, SK_LED2, SK_LED3, SK_SYNCPAUSE, SK_CONFIRM, SK_SRC0, SK_SRCEND = SK_SRC0 + 8, SK_NDADD = SK_SRCEND, SK_ND0, SK_COUNT = SK_ND0 + 8 };   // T352 (tab 5: SK_NDADD adds a network drive, SK_ND0 + i is drive i, HC_ND_MAX of them)
//   // SK_NTP: T331 P5 (#436, tab 2, after the FTP service); T327 D4, D6, D7 (tab 3); T328 D14 (tab 4: SK_SRC0 + i is source i, HC_REG_SRC_MAX of them)   // SK_JOYMENU: T287 D1 (its place on the page is hc_set_kinds, its slot here the last, as the id arrays go by this order); SK_COREAPP: T297 D16; SK_POWER_CYCLE / SK_POWER_OFF: T305 D1, the last two rows of the page; SK_FORMAT: T327 D10   // SK_BOOT (T290 D8) is the one row that replaced Direct boot, Autostart from the menu and its delay; the order on the page is hc_set_kinds
#define HC_SET_KINDS_CAP SK_COUNT                    // the room a list of setting kinds needs: every kind there is (a tab holds some of them)
#define HC_SET_TAB_ROWS_MAX 16                                // T328: the most rows of any F8 tab (tab 1 Host menu), what the screen lays out
#define HC_SET_OTHER_ROWS 12                                   // the rows the tabs without a data box are laid out for (they keep their height; tab 1 takes its own)
int hc_set_kinds(int *k);                         // the kinds on the tab that is up (hc_nav().stab), in order
bool hc_set_is_action(int kind);                  // T327 Q7: an action row of tab 3 (Free lost clusters, Compact, Delete the core copy, Format flash drive): only RETURN runs it
int hc_set_kinds_of_tab(int tab, int *k);         // T328 D4: the kinds of tab 0..HC_SET_TABS-1: 1 Host menu, 2 Network, 3 Flash, 4 Registries, 5 Network drives
int hc_set_tab_of(int kind);                      // the tab a row is on (-1: not on the page in this build, e.g. Protect without the flash lock)
int hc_set_divider(int tab);                      // D11: the index of the first row after the divider on `tab` (-1: no divider)
char hc_set_letter(int kind);                     // D5: the letter of an action row ('B', 'P', 'O'), 0 for every other row
const char *hc_set_tab_title(int tab);            // "Host menu", "Network", "Flash", "Registries"
int hc_set_foot(void);                             // the foot of the settings tabs (the question's, tab 1's, tab 4's, the others')
bool hc_set_tab_has_data(int tab);                // tab 1 (the board, T53 D4), tab 2 (the network) and tab 3 (the drive, T327 D4) have the data box above their rows
const char *hc_set_name(int kind);                // the label of a row (the declaration's)
const char *hc_set_id(int kind);                  // T299: its declared id ("boot": the row settings.boot)
// The text of one row: its name, its value and its help (the line under the rows when it is selected). One function for the screen and for the service. with_help: the help of the flash
// lock asks the chip, so the screen asks for it only for the selected row.
// T383 D9: the settings of F8 for the logs, "name: value" a line: every row that holds a value, WiFi and the ESP32 module. The web PIN and the access key read "set" or "not set" only, a registry
// is named without its URL, network drives are counted. Returns the length; only whole lines.
int hc_settings_text(char *out, int cap);
void hc_set_row_text(int kind, const char *&name, char (&v)[64], const char *&help, bool with_help);
bool hc_set_toggle_state(int kind);
const char *hc_set_key_name(int kind);            // "settings.boot" ...
const char *hc_set_key_at(int kind, char *buf, int n);   // the key with the row's place for a field that stands for several ("settings.source#2")
int hc_set_kind_of(const char *key);                 // the kind of a key, also with a place ("settings.drive#1")
int hc_wifi_row_of(const char *key);
const char *hc_wifi_field_name(int row);
bool hc_key_text(char *key);                      // T360 D17: the board's access key (UIC_TOKEN_LEN + 1 bytes), false when there is none; never for a log or a report
bool hc_key_unread(void);                         // ... none in memory and its file cannot be read now: whether there is one is not known
bool hc_pin_text(char *pin);                      // T360 D21: the PIN of the web page (UIC_PIN_LEN + 1 bytes), false when there is none; never for a log or a report
void hc_set_report_name(const char *name);        // the file the last bug report wrote, shown on the row

// ---- the header chips ----------------------------------------------------------------------------------------------------------------------------
struct HcChip {
    char text[48];
    bool ok;
};
int hc_chips(HcChip *out, int cap);               // network, USB, SD, host SemVer (and key on a test build), app: left to right as the screen lays them from the right
void hc_chips_sig(char *out, int n);              // changes when the chips do
const char *hc_chip_net_text(void);

// ---- the colour test ----------------------------------------------------------------------------------------------------------------------------
#define HC_COLORS_TEXT "Colour test (RGB565 from LVGL). r g b k solid, v h stripes, p buffers, x/X 1/2 buffers, <- returns."

// ---- the pages and the dump ----------------------------------------------------------------------------------------------------------------------
// Every page of the screen, by the declaration's id; `dump` prints its rows as text. hc_rows_dump prints them all, in table order.
struct HcPageDef {
    const char *id;                               // hostdecl.cc's page id ("menu", "settings/wifi", ...)
    int (*dump)(char *out, int cap);
};
extern const HcPageDef HC_PAGES[];
extern const int HC_NPAGES;
int hc_rows_dump(char *out, int cap);

#endif
