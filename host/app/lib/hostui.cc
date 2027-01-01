#include "hostui.h"
#include "webapi.h"       // the config list's extras (ids) and their JSON
#include "svcjson.h"
#include "boardinfo.h"
#include "drawgate.h"
#include "hostdomain.h"
#include "hostops.h"
#include "webfile.h"
#include "hostdecl.h"
#include "host_core.h"
#include "host_core_cfgov.h"
#include "find.h"
#include "host_core_flow.h"
#include "host_core_flow_restore.h"
#include "host_core_flow_format.h"
#include "host_core_flow_convert.h"
#include "host_core_flow_esp.h"
#include "host_core_flow_fileops.h"
#include "host_core_flow_check.h"
#include "host_core_flow_move.h"
#include "host_core_flow_roms.h"
#include "host_core_flow_wifi.h"
#include "hostapps_board.h"
#include "ui.h"          // T324 D7: the base renderer draws an application's screens
#include "coretouch.h"
#include "host_core_flow_guard.h"
#include "guard.h"
#include "guardnote.h"                              // the render bench too: the format holds the drive's lock (tests/hostapp/host_rig.h has the bench's fdrive_*)
#include "host_core_job.h"
#include "host_core_nav.h"
#include "host_core_cm.h"
#include "host_core_rows.h"
#include "menurows.h"
#include "menu_pictos.h"
#include "host_core_ui.h"
#include "host_core_wiz.h"
#include "wizard.h"
#include "tour.h"
#include "coach.h"
#include "wizpanel.h"
#include "hostsetup.h"
#include "host_core_dl.h"
#include "host_core_web.h"
#include "host_core_webcfg.h"
#include "host_core_fh.h"
#include "flashhealth_board.h"
#include "stageguard.h"
#include "host_core_model.h"
#include "bootcfg.h"
#include "fileops.h"
#include "coremaint.h"
#include "coretable.h"
#include "cachefile.h"
#include "lineedit.h"
#include "contrib.h"
#include "sha256.h"
#include "coreboot.h"
#include "hostfs.h"
#include "fm_setio.h"
#include "menulist.h"
#include "cor.h"
#include "startcheck.h"
#include "cfw.h"
#include "cfwicon.h"
#include "legacy.h"
#include "blingled.h"
#include "fwconvert.h"
#include "fwknown.h"
#include "fwrestore.h"
#include "fwconfirm.h"
#include "flashfw.h"
#include "txu.h"
#include "espinspect.h"
#include "espflash.h"
#include "espreboot.h"
#include "flashlock.h"
#include "flash.h"
#include "discover.h"
#include "fmt.h"
#include "fmtconfirm.h"
#include "cfgswap.h"
#include "mcmove.h"
#include "mediaglue.h"
#include "flashfmt.h"
#include "mediaui.h"
#include "listwin.h"
#include "wifinet.h"
#include "hosteth.h"
#include "ftpstate.h"
#include "trx_lv_port.h"
#include "trx_io.h"
#include "src/display/lv_display_private.h"
#include "src/core/lv_refr_private.h"
#include "lvgl.h"
#include "trxview.h"
#include "trxbrowse.h"
#ifndef HOSTUI_RENDER_TEST
#include "netdrive.h"
#endif
#include "trxlogorow.h"
#include "trxpick.h"
#include "trxcanvas.h"
#include "videomode.h"
#include "hostvideo.h"
#include "picmodes.h"
#include "directboot.h"
#include "corerepair.h"
#include "menukeys.h"
#include "startfile.h"
#include "ovtext.h"
#include "handover.h"
#include "webui.h"
#include "webnet.h"
#include "hostreport_live.h"
#include "hostreport.h"
#include "keyboard_usb.h"
#include "keyboard_c64.h"
#include "u64.h"
#include "network_interface.h"
#include "FreeRTOS.h"
#include "task.h"
#include <utility>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include "gitinfo.h"
#include "menusnap.h"
#include "hostsplash.h"
#include "startlog.h"

// ---- palette and fonts: the shared view layer's, so there is one of them (T104 D8) -------------------------------
// They were written twice, here and in the core application, from the same source (trex64-dev.github.io
// assets/site.css, which is also the prototype's globals.xml). app/view/trxview.cc holds them now; these names stay
// so the 1,900 lines below do not change meaning. Sixtyfour is not in the build (PROVENANCE/T84).
#define C_BG       (trx_theme().bg)
#define C_PANEL    (trx_theme().surface)
#define C_PANEL2   (trx_theme().surface2)
#define C_INK      (trx_theme().ink)
#define C_MUTED    (trx_theme().muted)
#define C_LINE     (trx_theme().line)
#define C_HOST     (trx_theme().accent)
#define C_HOSTSOFT (trx_theme().accent_soft)
#define C_OK       (trx_theme().ok)
#define C_WARN     (trx_theme().warn)
#define C_BAD      (trx_theme().bad)
#define F_TITLE   (&lv_font_montserrat_24)
#define F_TEXT    (&lv_font_montserrat_16)
#define F_SMALL   (&lv_font_montserrat_14)

// The canvas is the view's (T164 D10a): 960 x 540, or the mode's own size below 960 wide (the compact layout: a narrower navigation, thinner bars, a footer
// of two lines, fewer rows in the lists). Every page of it is laid out from these measures; nothing is cut.
#define SW trx_canvas_w()
#define SH trx_canvas_h()
#define COMPACT (trx_compact())
#define TOP_H (COMPACT ? 34 : 40)
#define NAV_W (COMPACT ? nav_w_compact() : 170)
#define FOOT_H (COMPACT ? 40 : 30)

// The views' names in the navigation. The compact navigation is as wide as its longest name needs (key box 42, the name, 6 spare) and at least 132: a name is
// never cut to dots, in 800 x 600 as in 480p (T164 D10q).
// The labels of the fixed rows are the declaration's (hostdecl.cc: pages and items): the screen and the API say the same words.
static const char *item_title(const char *page, const char *id)
{
    const HostDecl &d = host_decl();
    for (int i = 0; i < d.nitems; i++) {
        if (!strcmp(d.items[i].page, page) && !strcmp(d.items[i].id, id)) {
            return d.items[i].title;
        }
    }
    return "";
}
static const char *page_title(const char *id)
{
    const HPage *pg = hd_page(host_decl(), id);
    return pg ? pg->title : "";
}
static const char *nav_names_arr[5];
static const char *nav_title(int i)
{
    if (!nav_names_arr[i]) {
        const HPage *pg = hd_page_of_view(host_decl(), i);
        nav_names_arr[i] = pg ? pg->title : "";
    }
    return nav_names_arr[i];
}
static int nav_w_compact(void)
{
    static int w;
    if (!w) {
        int mx = 0;
        for (int ni = 0; ni < 5; ni++) {
            const char *nm = nav_title(ni);
            lv_point_t sz;
            lv_text_get_size(&sz, nm, F_SMALL, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
            mx = sz.x > mx ? sz.x : mx;
        }
        w = 42 + mx + 6 > 132 ? 42 + mx + 6 : 132;
    }
    return w;
}

enum View { V_MENU = HCV_MENU, V_BROWSE = HCV_BROWSE, V_DOWNLOAD = HCV_DOWNLOAD, V_EDIT = HCV_EDIT, V_SET = HCV_SET, V_COLORS = HCV_COLORS, V_APPS = HCV_APPS };
#define NAV_N 6          // the entries of the navigation: the views but V_COLORS; the page Apps (V_APPS, T324 D15, D17) between F5 and F7
#define NAV_APPS_AT 3
static bool rail_apps;   // D16: the rail shows the page Apps (apps_rail_sync)
static int rail_of_view(int v) { return v == V_APPS ? (rail_apps ? NAV_APPS_AT : 0) : rail_apps && v >= NAV_APPS_AT ? v + 1 : v; }

#define ICON_W 32
#define ICON_TILE_W 48          // the text tile shown while a row has no picture
#define ICON_PX 1024            // the bundle's icon: 32 x 32 RGB565, little endian
#define BOOT_WAIT_MS DB_MEDIUM_WAIT_MS    // how long a missing core's medium is waited for at power-on (issue #14)

// boot.cfg and the settings in it are the core's (host_core.h): the screen reads them here, read only, and changes them through hc_* only.
#define cfg (hc_cfg())
// Where the person is (view, cursors, the browser's folder and rows, the modes of the browser and of the settings pages, the notes) is the core's (host_core_nav.h): the
// screen reads it under these names, changes it through hc_nav_* / hc_browse_* / hc_note_* only (the compiler holds it: they are const; the gate N1 holds the rest).
#define nv (hc_nav())
static inline View cur_view(void) { return (View)nv.view; }
static uint32_t tone_col(int t);
static inline uint32_t note_color(void) { return tone_col(hc_nav().note_tone); }

// T101 D5: icons stay in per-entry buffers, drawn as RGB565 images
// T347 D6: 256 entries of 2 KB are too much for an array of the library: an icon buffer comes from the heap when the entry first has an icon, and stays (at most BOOT_MAX of them)
static uint16_t *icon_p[BOOT_MAX];
static void *icon_raw[BOOT_MAX];
static bool icon_c_ok[BOOT_MAX];
static uint16_t *icon_buf(int i)
{
    if (i < 0 || i >= BOOT_MAX) {
        return 0;
    }
    if (!icon_p[i]) {
        icon_raw[i] = malloc(ICON_PX * 2 + 64);
        icon_p[i] = icon_raw[i] ? (uint16_t *)(((uintptr_t)icon_raw[i] + 63) & ~(uintptr_t)63) : 0;   // LVGL draws it as an image: 64 byte aligned as the array was
    }
    return icon_p[i];
}
static int icons_gen;                     // bumped when icon buffers are rewritten, so a row redraws its image
#define MROWS_MAX 12
#define MENU_ROW0 (COMPACT ? 66 : 76)
#define MROWS (mrows_n)                         // rows that fit above the status line (T101 D4): from the height below it, 9 on the full canvas
static int mrows_n = 5, erows_n = 5;          // T209: the editor's panel above its list takes room: its list is shorter than the menu's
static int mrows_full = 5;                    // menu rows built
#define EROWS (erows_n)
static bool need_full = true;             // the render flag
// T192 D21: the arm of a destructive row action that takes its key twice (DEL DEL in the editor and the browser, F F on the WiFi page) is the core's (host_core_nav.h:
// hc_arm_*, HcKeyArm); the core says what the first key shows (the note) and runs what the second one confirms.
static void arm_drop(int how) { hc_arm_drop(how); }
static bool have_ui;
static bool snap_shown;       // T146: the saved menu picture (T331 D2: or the splash picture) is on the layer (no text splash; LVGL's one buffer is the second)
// T331 P6 (#441, D2): the MultiCore picture from the host app's start until its menu is ready, at least SPLASH_MS; a key ends the wait. It is a picture in the
// format of the saved menu (hostsplash.h), put on the layer as that one is. The bench and the menu simulator start without it (hostui_test_splash).
#define SPLASH_MS 2000
#ifdef HOSTUI_RENDER_TEST
static bool splash_on = false;
#else
static bool splash_on = true;
#endif
static bool splash_shown;     // the splash is up and has not been ended by a key
static bool splash_key;       // a key ended it
static uint32_t splash_t0;

// browser
static bool fmt_active;          // T111: a format page is open or a format runs: no start from anywhere
// T139: copy and move pick their target folder with the browser itself
enum BrMode { BM_NORMAL = HCB_NORMAL, BM_PICK = HCB_PICK, BM_INSPECT = HCB_INSPECT };      // BM_INSPECT (T152 D8): the browser picks a .cfw/.ue2 to look into
// the pick's state (the file, where the browser comes back to, the question "replace?") is the core's: hc_fo_pick_*, hc_fo_replace_*

// The C64U's own keyboard: scanned in the host, read through the matrix registers U64II_KEYB_ROW/COL/JOY by
// Gideon's Keyboard_C64 (the class the Ultimate app's menu uses; it needs a host object that says the matrix
// may be scanned, and nothing else of the C64 side). Its codes are the ones the USB keyboard gives.
class MatrixHost : public GenericHost {
public:
    bool is_accessible(void) { return true; }
};
static MatrixHost matrix_host;
static Keyboard_C64 *matrix_kb;

// Keys without any waiting: USB first, then what the matrix timer scan has queued. (Keyboard_C64::getch()
// sleeps up to 4 ticks per call; draining a queue through it costs 20 ms a key.)
// T211 D1: the host's keys are our own names, F1-F8 are the navigation. Nothing is folded: a real Page Up / Page Down arrives as KEY_PAGEUP / KEY_PAGEDOWN
// (no entry of the key map, so no action until T211 S3 is decided), F1/F3/F5/F7 arrive as KEY_F1/F3/F5/F7 from both keyboards.

// T211 D4: the C64 keyboard has no ESC key, its left arrow (top left, '`' in the matrix key map) is ESC; a USB keyboard has its own
static int matrix_key(int k) { return k == '`' ? KEY_ESCAPE : k; }

// T287 D1, D4: the F8 setting "Joystick in menus" decides whether the matrix scan reads a joystick line at all; Off (the default) is the keyboard-only scan the host has always had (T135 Q9).
// Asked at every poll, so a change of the row acts at once.
static void matrix_follow_setting(void)
{
    static int last = -1;
    const int want = hs_joystick_menu() ? 1 : 0;
    if (matrix_kb && want != last) {
        matrix_kb->set_keyboard_only(!want);
        last = want;
    }
}

// T192 D21: every key reaches the handlers through the service's key path (hostdomain.h): the board's own key enters as a `key` intent, a remote one is
// queued by its intent, and what comes out of the queue is what on_key and the modal waits read. Nothing here changes what a key does.
static bool g_key_usb;                                // the key the last host_getch* returned came from the USB keyboard's queue (T348 D1)
static unsigned g_local_keys;                            // how many keys of the board itself were given out: a question that ended without one ended by itself (question_gone)
static int got_key(int k)
{
    g_local_keys += k >= 0 && hostapi_key_local();
    return k;
}
static int host_getch_nowait(void)
{
    g_key_usb = false;
    int q = hostapi_pop_key();
    if (q >= 0) {
        return got_key(q);
    }
    int k = system_usb_keyboard.getch();
    const bool usb = k >= 0;
    matrix_follow_setting();
    if (k < 0 && matrix_kb) {
        k = matrix_key(matrix_kb->getch_nowait());
    }
    if (k >= 0) {
        hostapi_local_key(k);
        const int r = hostapi_pop_key();
        g_key_usb = usb && r == k;                      // the key that went in is the key that came out
        return got_key(r);
    }
    return -1;
}

static int host_getch(void)
{
    hostapi_waiting();                  // a modal wait: the service runs, so a remote answer or key arrives
    g_key_usb = false;
    int q = hostapi_pop_key();
    if (q >= 0) {
        return got_key(q);
    }
    int k = system_usb_keyboard.getch();
    const bool usb = k >= 0;
    matrix_follow_setting();
    if (k < 0 && matrix_kb) {
        k = matrix_key(matrix_kb->getch());
    }
    if (k >= 0) {
        hostapi_local_key(k);
        const int r = hostapi_pop_key();
        g_key_usb = usb && r == k;
        return got_key(r);
    }
    return -1;
}

static uint32_t now_ms(void) { return xTaskGetTickCount() * portTICK_PERIOD_MS; }

// A flow of the app as a job of the service (T192 D21): progress and cancel for a client, an end with its result. It adds no behaviour of its own; a flow inside
// a flow is not a second job.
struct FlowScope {
    bool own;
    FlowScope(const char *kind, const char *title, bool cancelable = false) { own = hostapi_flow_begin(kind, title, cancelable); }
    ~FlowScope()
    {
        if (own) {
            hostapi_flow_end(true, "");
        }
    }
};

// ---- small widget helpers ------------------------------------------------------------------------------------
static lv_obj_t *scr;

// ---- what the media look like ----------------------------------------------------------------------------------
// What the header chips and the network page show. Read once a second in the main loop (a directory listing of
// the mount points and the interface list cost real time: measured, they made every full redraw take about 1.5 s),
// never while a view is built.
// The readings live in the core (host_core_rows.h: HcStatus), where the rows are made from them; this loop is what reads the board.
#define c_usb (hc_status().usb)
#define c_sd (hc_status().sd)
#define c_net (hc_status().net)                       // any interface has an address (the header chip)
#define c_enet (hc_status().enet)                     // the cable's
#define c_lan (hc_status().lan)                       // the chip names the cable (T184)
#define c_ip (hc_status().ip)
#define c_eip (hc_status().eip)
#define c_media (hc_status().media)
#define c_wifi (hc_status().wifi)                     // T184: from refresh_status() (every 3 s) and after an action: the page never waits for the module
#define c_wcfg (hc_status().wcfg)
#define c_wcfg_ok (hc_status().wcfg_ok)
#define c_ecfg (hc_status().ecfg)                     // T328 D13: the cable's store
#define c_ecfg_ok (hc_status().ecfg_ok)

static bool has_root(const char *prefix)
{
    HostDirEntry r[16];
    int n = hostfs_list("/", r, 16, false);
    for (int i = 0; i < n; i++) {
        if (!strncasecmp(r[i].name, prefix, strlen(prefix))) {
            return true;
        }
    }
    return false;
}

// The address the header chip names (T184 D5): the cable's when it has a usable one, else the WiFi's (the driver's status says when that is usable, not a cached
// lease). The same order as net_chip_text(); `lan` tells which of the two it is.
static bool ip_string(char *buf, int len, bool *lan = 0)
{
    buf[0] = 0;
    for (int pass = 0; pass < 2; pass++) {                     // 0: wired interfaces, 1: wireless ones
        for (int i = 0; i < 4; i++) {
            NetworkInterface *ni = NetworkInterface::getInterface(i);
            if (!ni) {
                break;
            }
            if (ni->is_wireless() != (pass == 1) || !ni->is_link_up()) {
                continue;
            }
            if (pass == 1) {
                WifiNetStatus w;
                wifi_net_status(&w);
                if (w.ip[0]) {
                    snprintf(buf, len, "%s", w.ip);
                    if (lan) { *lan = false; }
                    return true;
                }
                continue;
            }
            ni->getIpAddrString(buf, len);
            if (net_address_usable(buf)) {
                if (lan) { *lan = true; }
                return true;
            }
        }
    }
    buf[0] = 0;
    return false;
}

// The wired interface's own address (the network page's Ethernet row); the WiFi interface has its row.
static bool eth_ip_string(char *buf, int len)
{
    for (int i = 0; i < 4; i++) {
        NetworkInterface *ni = NetworkInterface::getInterface(i);
        if (!ni) {
            break;
        }
        if (!ni->is_wireless() && ni->is_link_up()) {
            ni->getIpAddrString(buf, len);
            return buf[0] && strcmp(buf, "0.0.0.0");
        }
    }
    return false;
}

// T328 D13: the wired interface for the Ethernet page: whether there is one, its link and its MAC (Gideon's own "Interface MAC" and "Status" lines, network_interface.cc on_edit)
static void eth_state(bool *have, bool *link, char *mac, int len)
{
    *have = false;
    *link = false;
    mac[0] = 0;
    for (int i = 0; i < 4; i++) {
        NetworkInterface *ni = NetworkInterface::getInterface(i);
        if (!ni) {
            break;
        }
        if (!ni->is_wireless()) {
            uint8_t m[8];
            ni->getMacAddr(m);
            snprintf(mac, len, "%02X:%02X:%02X:%02X:%02X:%02X", m[0], m[1], m[2], m[3], m[4], m[5]);
            *have = true;
            *link = ni->is_link_up();
            return;
        }
    }
}

static bool status_media_changed;            // S4: a card or a medium came or went since the main loop last looked: the patch registry is read again
static bool refresh_status(void)
{
    uint32_t t0 = core_cycles();
    bool usb = has_root("usb"), sd = has_root("sd");
    uint32_t t1 = core_cycles();
    char ip[24] = "";
    bool lan = false;
    bool net = ip_string(ip, sizeof(ip), &lan);
    char eip[24] = "";
    bool enet = eth_ip_string(eip, sizeof(eip));
    uint32_t t2 = core_cycles();
    char media[96] = "";
    HostDirEntry r[12];
    int n = hostfs_list("/", r, 12, false);
    uint32_t t3 = core_cycles();
    if (t3 - t0 >= 20) {
        printf("[host] status: roots %u ms, network %u ms, media list %u ms\n", (unsigned)(t1 - t0), (unsigned)(t2 - t1), (unsigned)(t3 - t2));
    }
    for (int i = 0; i < n; i++) {
        strncat(media, "/", sizeof(media) - strlen(media) - 1);
        strncat(media, r[i].name, sizeof(media) - strlen(media) - 1);
        strncat(media, "  ", sizeof(media) - strlen(media) - 1);
    }
    bool changed = false;
    if (usb != c_usb) { printf("[host] status change: usb %d -> %d\n", c_usb, usb); changed = true; }
    if (sd != c_sd) { printf("[host] status change: sd %d -> %d\n", c_sd, sd); changed = true; status_media_changed = true; }
    if (net != c_net) { printf("[host] status change: link %d -> %d\n", c_net, net); changed = true; }
    if (strcmp(ip, c_ip)) { printf("[host] status change: ip '%s' -> '%s'\n", c_ip, ip); changed = true; }
    if (strcmp(media, c_media)) { printf("[host] status change: media '%s' -> '%s'\n", c_media, media); changed = true; status_media_changed = true; }
    if (enet != c_enet || strcmp(eip, c_eip)) { changed = true; }
    WifiNetStatus w;
    wifi_net_status(&w);                                // T184: the driver's own state, no call to the module
    if (w.state != c_wifi.state || w.busy != c_wifi.busy || w.last != c_wifi.last || w.scan != c_wifi.scan || strcmp(w.ssid, c_wifi.ssid) || strcmp(w.ip, c_wifi.ip) ||
        strcmp(w.mac, c_wifi.mac) || strcmp(w.module, c_wifi.module)) {
        changed = true;
    }
    c_wifi = w;
    WifiNetCfg wc;
    bool wok = wifi_net_cfg_get(&wc);
    if (wok != c_wcfg_ok || memcmp(&wc, &c_wcfg, sizeof(wc))) { changed = true; }
    c_wcfg = wc;
    c_wcfg_ok = wok;
    WifiNetCfg ec;                                      // T328 D13: the Ethernet page's store, its link and MAC
    bool eok = eth_net_cfg_get(&ec), ehave, elink;
    char emac[20];
    eth_state(&ehave, &elink, emac, sizeof(emac));
    if (eok != c_ecfg_ok || memcmp(&ec, &c_ecfg, sizeof(ec)) || ehave != hc_status().ehave || elink != hc_status().elink || strcmp(emac, hc_status().emac)) { changed = true; }
    c_ecfg = ec;
    c_ecfg_ok = eok;
    hc_status().ehave = ehave;
    hc_status().elink = elink;
    strcpy(hc_status().emac, emac);
    c_usb = usb; c_sd = sd; c_net = net; c_enet = enet; c_lan = lan;
    strcpy(c_eip, eip);
    strcpy(c_ip, ip);
    strcpy(c_media, media);
    return changed;
}

// ---- entry status ------------------------------------------------------------------------------------------------------
// The bundle's icon, when it has one of the right size and its SHA-256 matches the manifest (T101 D5).
static bool load_icon(CorSource &s, const CorInfo &ci, uint16_t *dst)
{
    if (ci.size[COR_PART_ICON] != ICON_PX * 2) {
        return false;
    }
    return cor_read_part(s, ci, COR_PART_ICON, (uint8_t *)dst, 0, 0) == COR_OK;
}

// T115: a row that is started as full firmware: a .cfw, or a .cor that is a LARGE core (manifest "kind":"large", T115 section 7).
static bool is_full(const char *path) { return hc_is_full(path); }

// T115 D7: the logo of a .cfw row, built in by the design name or a <name>.icon beside the file (exactly 2048 bytes).
// A large .cor carries its own icon record.
static void load_full_icon(const char *path, const char *name, uint16_t *dst, int *origin = 0)
{
    char ip[112];
    if (!cfw_is_name(path)) {
        static CorInfo lci;
        FileSource ls(path);
        if (ls.ok() && cor_probe(ls, lci) == COR_ERR_LARGE) {
            if (origin) {
                *origin = lci.origin;                        // T137 D1: the manifest is read here anyway: the row's badge says who made the file
            }
            if (load_icon(ls, lci, dst)) {
                return;
            }
        }
    }
    if (cfw_icon_sidecar_path(path, ip, sizeof(ip))) {
        FileSource side(ip);
        cfw_icon_load(name, side.ok() ? &side : 0, dst);
    } else {
        cfw_icon_load(name, 0, dst);
    }
}

// The file system as startcheck.h sees it: the FileManager.
class BoardFs : public StartFs {
public:
    bool stat(const char *path, FileStat *st) { return hostfs_stat(path, &st->size, &st->mtime); }
    CorSource *open(const char *path)
    {
        FileSource *f = new FileSource(path);
        if (!f->ok()) {
            delete f;
            return 0;
        }
        return f;
    }
    int list(const char *dir)
    {
        HostDirEntry r[1];
        return hostfs_list(dir, r, 1, false);
    }
};
static BoardFs board_fs;



// T101 S10: what is read per entry, and when. Not at the start: the menu comes up from boot.cfg alone and an entry is read afterwards,
// one phase per main-loop pass (lazy_pass). Phase 0 = (a) size and mtime of the directory entry, (b) the package header: the state.
// Phase 1 = the icon. No part is hashed, no medium is listed. An entry that differs from what was stored at adding is marked "changed"
// (it still starts, with the full check); F1 R checks it again and stores the new state.
static void probe_state(int i)
{
    icon_c_ok[i] = false;
    hc_probe_state(i);
}

static void probe_icon(int i)
{
    if (hc_efull(i)) {
        if (hc_est(i) == ES_OK || hc_est(i) == ES_CHANGED) {
            int origin = hc_einfo(i).origin;
            uint16_t *ib = icon_buf(i);
            if (ib) {
                load_full_icon(cfg.e[i].path, cfg.e[i].name, ib, &origin);
            }
            hc_entry_origin(i, origin);
            icon_c_ok[i] = ib != 0;
        }
    } else if (hc_est(i) == ES_OK || hc_est(i) == ES_CHANGED || hc_est(i) == ES_PARTIAL) {
        FileSource s(cfg.e[i].path);
        uint16_t *ib = s.ok() ? icon_buf(i) : 0;
        icon_c_ok[i] = ib && load_icon(s, hc_einfo(i), ib);
    }
    icons_gen++;
}

// Both phases at once: for the places where the person asked for exactly this entry (adding, R).
static void probe_entry(int i)
{
    probe_state(i);
    probe_icon(i);
}

// What a command of the core that wrote boot.cfg left: the screen redraws, and says so when the file could not be written.
static void cfg_after(int r);

// Every entry is unknown again (a move, a removal, a late boot.cfg: the arrays no longer line up with the entries).
static void lazy_reset(void)
{
    hc_lazy_reset();
    hc_cfgov_forget();                       // T198: the badges are counted again
    for (int i = 0; i < BOOT_MAX; i++) {
        icon_c_ok[i] = false;
    }
    icons_gen++;
}

// Entry i is read again, its old state stays on screen until the new one is in.
static void lazy_mark(int i) { hc_lazy_mark(i); }

static void lazy_window(void)
{
    if (nv.view == V_MENU || nv.view == V_EDIT) {
        hc_lazy_window(nv.view == V_MENU ? nv.mfirst : nv.efirst, nv.view == V_MENU ? MROWS : EROWS, hostapi_watched());
    } else {
        hc_lazy_window(0, 0);                // another view: nothing but the default and the selection
    }
}

static bool lazy_busy(void) { lazy_window(); return hc_lazy_next(nv.sel) >= 0; }

static bool row_visible(int i)
{
    if (nv.view != V_MENU && nv.view != V_EDIT) {
        return false;
    }
    int first = nv.view == V_MENU ? nv.mfirst : nv.efirst;
    return i >= first && i < first + (nv.view == V_MENU ? MROWS : EROWS);
}


// ---- T229 S1/D9: where the start's time goes. Marks of the start phases, one record per read unit, the longest main-loop pass; written once to
// /SD/report/menutime.txt (the start block of startlog.txt holds 1 KB, this holds the rows) when the reader first goes idle. ----------------------------
static void slog_flush(void);
#define MT_MARKS 56
struct MtRow { uint16_t state, icon, verify, redraw; uint8_t units; };
static struct {
    const char *mark_n[MT_MARKS];
    uint32_t mark_t[MT_MARKS];
    int nmark;
    MtRow row[BOOT_MAX];
    int order[BOOT_MAX], norder;
    int redraw_row1;                 // 1 + the row whose last unit asked for a redraw (0: none): the loop adds the time of that redraw
    uint32_t t_unit_end;
    uint32_t pass_max, pass_at, unit_max;
    uint32_t t_pic, t_built, t_frame, t_idle;
    int rows_loaded, rows_total;     // the cache: entries taken from it / entries in boot.cfg (rows_total < 0: no cache file)
    const char *rows_why;
    bool reported;
    int tries;
    uint32_t t_loop, t_key1;         // the first main-loop pass (keys are read from here), the first key handled
} g_mt;
static uint32_t mt_now(void) { return startlog_ms(); }
static bool direct_ask_pending;          // T271 D20: the core to start is a patch whose ESP32 question is due: the menu comes up and the loop starts it at once, so the question is asked
// T408 D2: C= and fire are taken while the menu comes up for that automatic start (menukeys latches them). The UI task only: it is the one that scans the keyboard.
static void direct_ask_keys(void)
{
#ifndef HOSTUI_RENDER_TEST
    if (direct_ask_pending) {
        menukeys_sample();
    }
#endif
}
static void mt_mark(const char *name)
{
    direct_ask_keys();
    if (g_mt.nmark < MT_MARKS) {
        g_mt.mark_n[g_mt.nmark] = name;
        g_mt.mark_t[g_mt.nmark++] = mt_now();
        printf("[mt] t+%u %s\n", g_mt.mark_t[g_mt.nmark - 1], name);
    }
}
static void mt_unit(int i, int kind, uint32_t ms)       // kind 0 state, 1 icon, 2 verify
{
    MtRow &r = g_mt.row[i];
    uint16_t v = ms > 65535 ? 65535 : (uint16_t)ms;
    if (!r.units) {
        g_mt.order[g_mt.norder++] = i;
    }
    if (r.units < 255) {
        r.units++;
    }
    (kind == 0 ? r.state : kind == 1 ? r.icon : r.verify) += v;
    if (ms > g_mt.unit_max) {
        g_mt.unit_max = ms;
    }
}
static void mt_report(void)
{
    static char b[4096];
    int n = snprintf(b, sizeof(b), "T229 menu timing, ms since the host began\npicture shown t+%u, menu built t+%u, first frame t+%u, reader idle t+%u\n",
                     g_mt.t_pic, g_mt.t_built, g_mt.t_frame, g_mt.t_idle);
    // T355: the start in milliseconds of the ITU timer (since the bitstream was configured; 16 bit): where the application began and where the menu was, whatever the image was
    const BootTime &bt = boottime_info();
    const uint32_t sb = bt.sched - bt.sched_tick;       // the ITU ms of startlog_ms() == 0
    if (bt.stub) {
        n += snprintf(b + n, sizeof(b) - n, "boot (ITU ms): packed image %u -> %u bytes; stub entry %u, unpacked +%u, checked +%u, cache +%u, application first line %u\n", (unsigned)bt.in_len,
                      (unsigned)bt.out_len, (unsigned)bt.entry, (unsigned)(bt.unpacked - bt.entry), (unsigned)(bt.checked - bt.unpacked), (unsigned)(bt.jump - bt.checked), (unsigned)bt.app_first);
    } else {
        n += snprintf(b + n, sizeof(b) - n, "boot (ITU ms): unpacked image; application first line %u\n", (unsigned)bt.app_first);
    }
    n += snprintf(b + n, sizeof(b) - n, "boot (ITU ms): scheduler %u, picture %u, menu built %u, first frame %u, reader idle %u\n", (unsigned)bt.sched, (unsigned)(sb + g_mt.t_pic),
                  (unsigned)(sb + g_mt.t_built), (unsigned)(sb + g_mt.t_frame), (unsigned)(sb + g_mt.t_idle));
    n += snprintf(b + n, sizeof(b) - n, "row cache: %s\n", g_mt.rows_total < 0 ? g_mt.rows_why : "");
    if (g_mt.rows_total >= 0) {
        n += snprintf(b + n - 1, sizeof(b) - n, "%d of %d entries from the cache file\n", g_mt.rows_loaded, g_mt.rows_total) - 1;
    }
    n += snprintf(b + n, sizeof(b) - n, "phases (+ms since the mark before):\n");
    for (int k = 0; k < g_mt.nmark && n < (int)sizeof(b) - 80; k++) {
        n += snprintf(b + n, sizeof(b) - n, "  t+%u +%u %s\n", g_mt.mark_t[k], k ? g_mt.mark_t[k] - g_mt.mark_t[k - 1] : 0u, g_mt.mark_n[k]);
    }
    for (int k = 0; k < g_mt.norder && n < (int)sizeof(b) - 80; k++) {
        const MtRow &r = g_mt.row[g_mt.order[k]];
        n += snprintf(b + n, sizeof(b) - n, "row %d state %u ms icon %u ms verify %u ms redraw %u ms (%u units)\n", g_mt.order[k], r.state, r.icon, r.verify, r.redraw, r.units);
    }
    n += snprintf(b + n, sizeof(b) - n, "longest main-loop pass %u ms (at t+%u), longest read unit %u ms\n", g_mt.pass_max, g_mt.pass_at, g_mt.unit_max);
    if (n > (int)sizeof(b) - 1) {
        n = (int)sizeof(b) - 1;                      // snprintf says what it would have written
    }
    printf("%s", b);
    FoFs *fo = hostfs_fo();
    slog_flush();                                    // it finds the medium that takes the logs
    if (fo) {
        fo->make_dir(hostreport_log_dir());
    }
    bool ok = hostfs_save(hostreport_log_dir(), "menutime.txt", b, n);
    if (ok) {
        g_mt.reported = true;
        if (bt.stub) {
            startrec_event("boot timing (ITU ms): packed %u -> %u bytes, stub entry %u, unpacked +%u, checked +%u, cache +%u, application first line %u, first frame %u", (unsigned)bt.in_len,
                           (unsigned)bt.out_len, (unsigned)bt.entry, (unsigned)(bt.unpacked - bt.entry), (unsigned)(bt.checked - bt.unpacked), (unsigned)(bt.jump - bt.checked),
                           (unsigned)bt.app_first, (unsigned)(sb + g_mt.t_frame));
        } else {
            startrec_event("boot timing (ITU ms): unpacked image, application first line %u, first frame %u", (unsigned)bt.app_first, (unsigned)(sb + g_mt.t_frame));
        }
        startrec_event("menu timing: picture t+%u, built t+%u, frame t+%u, idle t+%u, longest pass %u ms (menutime.txt)", g_mt.t_pic, g_mt.t_built, g_mt.t_frame, g_mt.t_idle, g_mt.pass_max);
        slog_flush();
    } else if (++g_mt.tries >= 5) {
        g_mt.reported = true;                      // no SD card: not tried again
    }
}

// ---- T229 D1-D7: the row cache (Flash:/menu.rows) -----------------------------------------------------------------------------------------------
static MsSettle rows_st;
static bool rows_file_known;
static uint32_t rows_file_crc;
// The key a row cache is good for: this build (a cached ES_OK / ES_PARTIAL is a verdict of its code; T284: no core is bound to a host any more).
static uint32_t rows_key(void)
{
    return ms_crc32(0, APP_VERSION_HASH, (uint32_t)strlen(APP_VERSION_HASH));
}

// At the start, after lazy_reset(): every entry whose path and boot.cfg line a record names takes the record's state, icon and config count. It waits for its stat.
static void rows_load(void)
{
    ms_settle_init(&rows_st);
    rows_file_known = false;
    g_mt.rows_total = -1;
    g_mt.rows_loaded = 0;
    g_mt.rows_why = "no cache file";
    if (!hc_cfg_loaded() || cfg.n == 0) {
        return;
    }
    uint32_t cap = mr_max_encoded(MR_MAX);
    uint8_t *buf = (uint8_t *)malloc(cap);
    MrRec *rec = (MrRec *)malloc(sizeof(MrRec) * MR_MAX);
    if (buf && rec) {
        int len = hostfs_load(MR_PATH, (char *)buf, (int)cap);
        if (len >= 0) {
            len = (int)mr_content_len(buf, (uint32_t)len);
            uint32_t crc;
            int cnt = 0;
            MrResult r = mr_decode(buf, (uint32_t)len, rows_key(), rec, MR_MAX, &cnt);
            if (r == MR_OK && mr_file_crc(buf, (uint32_t)len, &crc)) {      // only a file that was taken is "the file on the drive": a refused one is written over
                rows_file_known = true;
                rows_file_crc = crc;
            }
            if (r != MR_OK) {
                g_mt.rows_why = mr_result_text(r);
                STARTLOG("menu rows: refused (%s), today's path", mr_result_text(r));
            } else {
                g_mt.rows_total = cfg.n;
                for (int i = 0; i < cfg.n; i++) {
                    for (int j = 0; j < cnt; j++) {
                        if (strcmp(rec[j].path, cfg.e[i].path) || !hc_row_import(i, rec[j])) {
                            continue;
                        }
                        uint16_t *ib = rec[j].has_icon && rec[j].icon ? icon_buf(i) : 0;
                        if (ib) {
                            memcpy(ib, rec[j].icon, MR_ICON_BYTES);
                            icon_c_ok[i] = true;
                        }
                        if (rec[j].cfgn >= 0 && hc_ecfg_ok(i)) {
                            hc_cfgov_seed(cfg.e[i].path, rec[j].cfgn);
                        }
                        g_mt.rows_loaded++;
                        break;
                    }
                }
                icons_gen++;
                STARTLOG("menu rows: %d of %d entries from the cache (%d records)", g_mt.rows_loaded, cfg.n, cnt);
            }
        } else {
            STARTLOG("menu rows: none");
        }
    }
    free(buf);
    free(rec);
}

// The cache as it is now: the settled rows. Written only when the encoded file differs from the one on the drive (wear, D6).
static void rows_save(void)
{
    uint32_t cap = mr_max_encoded(MR_MAX);
    uint8_t *buf = (uint8_t *)malloc(cap);
    MrRec *rec = (MrRec *)malloc(sizeof(MrRec) * MR_MAX);
    if (buf && rec) {
        int n = 0;
        for (int i = 0; i < cfg.n && n < MR_MAX; i++) {
            if (!hc_row_export(i, &rec[n])) {
                continue;
            }
            MrRec &r = rec[n];
            int cn = 0;
            if (hc_ecfg_ok(i) && hc_cfgov_peek(cfg.e[i].path, &cn)) {
                r.cfgn = (int16_t)cn;
            }
            r.has_icon = icon_c_ok[i];
            r.icon = (const uint8_t *)icon_p[i];                 // little endian in memory, as the file holds it
            n++;
        }
        int len = mr_encode(rec, n, rows_key(), buf, cap);
        uint32_t crc;
        if (len > 0 && mr_file_crc(buf, (uint32_t)len, &crc)) {
            if (rows_file_known && rows_file_crc == crc) {
                printf("[host] menu rows: same as the file, not written (%d records, %d bytes)\n", n, len);
            } else {
                uint32_t t0 = now_ms();
                if (splash_on && hostfs_exists(MS_PATH)) {
                    hostfs_fo()->remove(MS_PATH);                    // the picture an older host kept: it is not shown any more (snap_tick), its room is the rows'
                }
                bool ok = hostfs_save_cache(MR_DIR, MR_FILE, buf, len, (int)cap);      // written in place: a power cut in it costs these rows, never another file
                if (ok) {
                    rows_file_known = true;
                    rows_file_crc = crc;
                }
                uint64_t fb = 0;
                FoFs *fo = hostfs_fo();
                bool have_free = fo && fo->free_bytes(MR_DIR, &fb);
                printf("[host] menu rows: %s, %d records, %d bytes, %u ms, flash free %u KiB%s\n", ok ? "saved" : "NOT saved", n, len, (unsigned)(now_ms() - t0),
                       (unsigned)(fb >> 10), have_free ? "" : " (unknown)");
            }
        }
    }
    free(buf);
    free(rec);
}

// The loop's side: every 250 ms the rows boil down to a signature; unchanged for MR_QUIET_MS with the reader idle, the file is made (D6).
static void rows_tick(uint32_t t, int nkeys)
{
    static uint32_t last;
    if (!have_ui) {
        return;
    }
    if (nkeys) {
        ms_settle_touch(&rows_st, t);
    }
    if (t - last < 250) {
        return;
    }
    last = t;
    uint32_t sig = ms_crc32(0, &icons_gen, sizeof(icons_gen));
    int32_t cc = 0;
    for (int i = 0; i < cfg.n; i++) {
        int32_t e = hc_est(i) | (icon_c_ok[i] ? 0x100 : 0);
        sig = ms_crc32(sig, &e, sizeof(e));
        sig = ms_crc32(sig, cfg.e[i].path, (uint32_t)strlen(cfg.e[i].path));
        sig = ms_crc32(sig, cfg.e[i].hash, (uint32_t)strlen(cfg.e[i].hash));
        int cn;
        cc += hc_cfgov_peek(cfg.e[i].path, &cn) ? cn + 1 : 0;
    }
    sig = ms_crc32(sig, &cc, sizeof(cc));
    bool ok = hc_cfg_loaded() && cfg.n > 0 && !nkeys && !lazy_busy();
    if (ms_settle(&rows_st, t, sig, ok, MR_QUIET_MS)) {
        rows_save();
        ms_settle_saved(&rows_st);
    }
}

// One unit of the lazy read: one phase of one entry, or (last, when quiet) one migration. Returns whether it did anything.
// A phase is a stat + a header read, or the icon read: the unit a key can have to wait for.
static bool lazy_step(bool quiet)
{
    HcLazy z;
    uint32_t t0 = now_ms();
    lazy_window();
    if (!hc_lazy_step(quiet, nv.sel, &z)) {
        int ri = 0;
        bool changed = false;
        if (!hc_cfgov_recount_step(&ri, &changed)) {     // T229 Q3: nothing else to read: one core's config folders are listed again
            return false;
        }
        mt_unit(ri, 2, now_ms() - t0);
        printf("[host] entry %d %s: configs %s %u ms\n", ri, cfg.e[ri].path, changed ? "changed" : "same", (unsigned)(now_ms() - t0));
        if (changed && (row_visible(ri) || ri == cfg.def || ri == nv.sel)) {
            need_full = true;                            // the C mark, the foot's F5/F3 and the REST value follow the new count
            g_mt.redraw_row1 = ri + 1;
        }
        g_mt.t_unit_end = now_ms();
        return true;
    }
    if (z.unit == HCL_MIGRATE) {
        if (z.save != HCR_REFUSED) {
            cfg_after(z.save);
        }
        return true;
    }
    int i = z.index;
    bool icon_next = false;
    if (z.unit == HCL_VERIFY) {                      // T229 D5: one stat said whether the cached row still stands; the config count is checked by its own unit (T229 Q3)
        uint32_t ms = now_ms() - t0;
        mt_unit(i, 2, ms);
        printf("[host] entry %d %s: verify %s %u ms\n", i, cfg.e[i].path, z.changed ? "changed" : "same", (unsigned)ms);
        g_mt.t_unit_end = now_ms();
        return true;
    }
    if (z.unit == HCL_STATE) {
        icon_c_ok[i] = false;
        icon_next = z.icon_next;
    } else {
        probe_icon(i);
        hc_lazy_icon_done(i);
    }
    uint32_t ums = now_ms() - t0;
    printf("[host] entry %d %s: %s read %u ms\n", i, cfg.e[i].path, z.unit == HCL_STATE ? "state" : "icon", (unsigned)ums);
    mt_unit(i, z.unit == HCL_STATE ? 0 : 1, ums);
    if (row_visible(i) || i == cfg.def) {
        need_full = true;
        g_mt.redraw_row1 = i + 1;
    }
    g_mt.t_unit_end = now_ms();
    return true;
}

// The main loop's call. A pass that handled a key, or follows one closely, reads nothing: the reader never takes the time of a key. The
// migration waits for a longer quiet.
#define LAZY_QUIET_MS 200
#define LAZY_MIG_QUIET_MS 1500
static bool lazy_pass(int nkeys, uint32_t now, uint32_t last_key)
{
    if (nkeys || now - last_key < LAZY_QUIET_MS) {
        return false;
    }
    return lazy_step(now - last_key >= LAZY_MIG_QUIET_MS);
}

// An entry the lazy reader has not reached yet starts too: the start verifies and refuses by itself (T101 S10).
static bool startable(int i) { return hc_startable(i); }

static void set_note(const char *s, int tone) { hc_ui_note(s, tone); }

// T358 S8: the medium of the settings that was missing at the start is looked for every two seconds; found, the person is told to restart (nothing read at the start is read again under them).
static bool setloc_said;               // the person was told that the medium is missing
static void setloc_ui_poll(void)
{
    static uint32_t last;
    if (setloc_mc_medium() == SETM_FLASH || setloc_state() == SETS_THERE || now_ms() - last < 2000) {
        return;
    }
    last = now_ms();
    const bool was_there = setloc_global().was_there;        // T404 D6: a medium that was read at the start and dropped out asks for no restart
    if (fm_setloc_poll()) {
        if (setloc_global().settings_in_mc) {
            if (!was_there) {
                set_note(setloc_late_notice(), HCT_WARN);
            }
        } else if (setloc_said) {                                // only the MultiCore folder is on it: nothing to restart for, and nothing to say when nobody was told that it is missing
            set_note(setloc_late_notice(), HCT_OK);
        }
        setloc_said = false;                                     // taken out again it is news again
        return;
    }
    if (!setloc_said && setloc_notice()[0] && !setloc_notice_early(now_ms())) {
        setloc_said = true;
        set_note(setloc_notice(), HCT_BAD);
    }
}

static void cfg_after(int r) { hc_ui_cfg_after(r); }

// The core's side of the board: where boot.cfg is, and what a change of the entries ends on the screen.
// -1: there or unknown (the flash disk is late, a read failed), -2: certainly absent (its folder was read to the end and has no such file): the same answers as the list's (T347 review)
#ifndef HOSTUI_RENDER_TEST
static int core_absent_or_unknown(const char *path) { return cfgswap_absent(hostfs_fo(), path) ? -2 : -1; }
#else
static int core_absent_or_unknown(const char *) { return -1; }        // the render bench's listings are counted: its boot.cfg that is not there stays "not read yet", as before
#endif
static int core_cfg_load(char *buf, int cap)
{
    int n = hostfs_load(BOOTCFG_PATH, buf, cap);
    return n >= 0 ? n : core_absent_or_unknown(BOOTCFG_PATH);
}
// #528: a save of the menu that failed while another task holds the flash drive (the check after the start, up to a minute): kept in memory only, so a power cut would lose it.
// save_held_pass writes it once the drive is free.
static bool g_save_held;
static bool save_kept(bool ok)
{
    if (!ok && fdrive_holder()) {
        g_save_held = true;
    }
    return ok;
}
static void save_held_pass(uint32_t t)
{
    static uint32_t look;
    if (!g_save_held || t - look < 1000 || fdrive_holder()) {
        return;
    }
    look = t;
    g_save_held = false;                                          // refused again: the hooks below set it again
    if (hc_cfg_save_all() == HCR_OK) {
        printf("[host] boot menu: saved now, the flash drive is free\n");
        hc_ui_note("Boot menu saved", HCT_OK);
    }
}
static bool core_cfg_save(const char *text, int n) { const SetPath p(SETF_BOOT_CFG); return save_kept(hostfs_save(p.dir, p.name, text, n)); }
#ifndef HOSTUI_RENDER_TEST
// T347 D1, D3: menu.cfg and its safe write (menulist.cc: menu.new written and read back, then it takes the name). Absent is certain only when the flash disk is mounted.
static int core_list_load(char *buf, int cap) { return menulist_load(hostfs_fo(), buf, cap); }
static bool core_list_save(const char *text, int n) { return save_kept(menulist_save(hostfs_fo(), text, n)); }
static bool core_list_keep(void) { return menulist_keep(hostfs_fo()); }
#endif
static int core_state_load(char *buf, int cap) { return hostfs_load_sure(BOOTSTATE_PATH, buf, cap); }
static bool core_state_save(const char *text, int n) { const SetPath p(SETF_BOOT_STATE); return save_kept(hostfs_save(p.dir, p.name, text, n)); }
static void core_cfg_changed(void) { arm_drop(HARM_END_GONE); hc_ui_list_changed(); }       // the entries changed: an arm on one of them does not hold
static void core_log(const char *line) { printf("%s\n", line); }
static uint32_t core_now(void) { return now_ms(); }
static bool core_start_file(const char *cor_path, const char *text, int n)      // T223 D4: "<medium>/trx64-start.txt" beside the large core's medium root
{
    char path[HANDOVER_PATH_MAX + 32];
    if (!startfile_path(cor_path, path, sizeof(path))) {
        return false;
    }
    char *slash = strrchr(path, '/');
    *slash = 0;
    return hostfs_save(path, slash + 1, text, n);
}
static bool core_folder_make(const char *cor_path, char *failed, int cap) { return wz_folder_make(*hostfs_fo(), cor_path, failed, cap); }      // #541
static void core_record(const char *line) { startrec_event("%s", line); }
static void core_record_flush(void);
#ifdef HOSTUI_RENDER_TEST
#define CORE_TAKE 0
#define CORE_SEESAW 0                                                 // the render bench and the menu simulator have no flash store to swap
#define CORE_LIST_LOAD 0                                              // T347: ... and keep the whole menu in their one boot.cfg (hostfs of the bench: one file for it)
#define CORE_LIST_SAVE 0
#define CORE_LIST_KEEP 0
#define CORE_SETTLE 0
#else
#include "cfgseesaw.h"
static const HcTakeIo core_take = { cs_board_last, cs_board_has, cs_board_take };    // T382
#define CORE_TAKE &core_take
#define CORE_SEESAW cs_board_switch                                   // T304 D1-D4: the settings seesaw of the stock firmwares
#define CORE_LIST_LOAD core_list_load
#define CORE_LIST_SAVE core_list_save
#define CORE_LIST_KEEP core_list_keep
#define CORE_SETTLE hc_web_cfg_settle
#endif
static int core_roms_start(const char *cor, const HcStartHooks &h, bool direct, const char **why);      // T414, below progress()
static const HcPlatform core_plat = { core_cfg_load, core_cfg_save, core_cfg_changed, &board_fs, core_log, core_now, core_start_file, core_state_load, core_state_save,
                                      core_record, core_record_flush, CORE_SEESAW, CORE_LIST_LOAD, CORE_LIST_SAVE, CORE_LIST_KEEP, hostfs_pointer_save, core_folder_make, CORE_SETTLE , core_roms_start };

// ... and of the navigation: the folder listing, and what the screen drops when the list is read anew.
static int nav_list(const char *path, HostDirEntry *out, int max, int *total)
{
    bool cut = false;
    int n = hostfs_list_n(path, out, max, false, total, &cut);
#ifndef HOSTUI_RENDER_TEST
    bool again = false;
    for (int i = 0; i < n; i++) {                               // T360: a file that an upload replaced when the power went is put right before the rows are shown
        char p[260];
        snprintf(p, sizeof(p), "%s/%s", path, out[i].name);
        again = (!out[i].dir && webfile_settle(p)) || again;
    }
    n = again ? hostfs_list_n(path, out, max, false, total, &cut) : n;
#endif
    return cut && n >= 0 ? -1 - n : n;                          // HcNavPlatform::list: read in part
}
static uint32_t nav_free_heap(void) { return media_free_heap(); }
static bool nav_exists(const char *path) { return hostfs_exists(path); }
static void nav_arm_end(uint32_t token, int how) { hostapi_arm_end(token, how); }
static bool nav_key_local(void) { return hostapi_key_local(); }
static void nav_ask_gone(void) { hostapi_ask("", 0, 0); }
static void nav_why(const char *path, char *out, int n) { hostfs_why(path, out, n); }
// T414: the folder is there. A dead network drive answers after one network timeout, then at once until it is tried again (netshare.h: fast failure while down).
static bool nav_dir_there(const char *path)
{
    FoStat st;
    return hostfs_fo()->stat(path, &st) && st.dir;
}
// T403 D2, D6: the home folder can be opened now. A network drive that was tried and does not answer is not asked again: F3 shows the media at once.
static bool nav_home_ok(const char *path)
{
#ifndef HOSTUI_RENDER_TEST
    char drive[24];
    const char *p = path + (path[0] == '/');
    const int len = (int)strcspn(p, "/");
    if (len < (int)sizeof(drive)) {
        memcpy(drive, p, (size_t)len);
        drive[len] = 0;
        NetDriveInfo ni;
        if (netdrive_find(drive, &ni) && ni.tried && ni.status != netshare::ST_OK) {
            return false;
        }
    }
#endif
    return nav_dir_there(path);
}
static const HcNavPlatform nav_plat = { nav_list, nav_exists, nav_arm_end, nav_key_local, 0, nav_ask_gone, nav_free_heap, nav_why, nav_home_ok, nav_dir_there };

static void browse_load(void) { hc_browse_load(); }


static bool at_media_level(void) { return hc_browse_at_media(); }

static int in_menu(const char *path) { return hc_in_menu(path); }

// ---- the rows of the menu (T101 D1-D4) ----------------------------------------------------------------------------------
// The manifest panel of the selected file; rebuilt alone when the selection moves.

// ---- resident widgets ------------------------------------------------------------------------------------------------------
// Everything is built once (build_ui) and kept; views are switched with the hidden flag and updated by changing
// only the labels, colours and flags whose value changed. No lv_obj_clean + recreate on the hot path: the host CPU
// has no data cache (a load from DDR2 is ~0.4 us), so object creation and layout cost hundreds of ms
// (T24-ui-project-review.md 2.3). No animations, no opacity, no shadows: solid colours only.
#define CX0 (COMPACT ? 12 : 20)                 // content-relative geometry
#define CW  (SW - NAV_W - 2 * CX0)
#define CH  (SH - TOP_H - FOOT_H)
#define BROWS_MAX 16
#define BROWS (brows_n)                         // browser rows: what the panel holds (12 on the full canvas), from the height below it
static int brows_n = 13;
// the pitch of the menu rows and the editor rows, and where the editor's panel ends (compact: its settings take a line each)
#define ED_PN_H 56                              // T209 D19: the editor's info box is two lines
#define ED_ROW0 (ED_PN_H + 86)
#define BADGE_H (COMPACT ? 20 : 22)                // the badges of the boot menu's row (T209 D6)

// The page's explanatory line under the title: its width is the column's in the compact layout (a line that does not fit ends in dots, never in the edge of the canvas).
static lv_obj_t *sub1(lv_obj_t *p, const char *text, const char *compact_text = 0)
{
    if (COMPACT && compact_text) {                             // a shorter sentence that fits the narrow column whole, not one ending in dots
        text = compact_text;
    }
    return trx_page_sub(p, CX0, COMPACT ? 38 : 46, CW, text, COMPACT);
}


typedef TrxLogoRow Row;                    // the boot menu's and the editor's entry row: the SDK's logo row (app/view/trxlogorow.h)

static lv_obj_t *vwin[HCV_N];                   // one container per view, VIEW order
static lv_obj_t *chips_box, *foot_label;       // the frame's parts (app/view trx_shell, host variant): kept for the life of the frame
static char chips_sig[64];
static Row mrow[MROWS_MAX], erow[MROWS_MAX];
static lv_obj_t *m_hint, *m_sub, *m_pos, *m_note, *m_note2;
static lv_obj_t *e_def, *e_menu, *e_note, *e_pos;
static TrxBrowse bw;                            // the file browser's list and panel (trxbrowse.h draws them)
static lv_obj_t *b_note, *b_sub;
static lv_obj_t *n_eth, *n_ftp, *n_rest;


// T209: the key legend. The compact foot has two lines; a line breaks between two keys, never inside a phrase (the SDK's writer).
// At 960 a legend wider than the line takes two as well: under the boot menu, the editor and the File Browser the bar grows from 30 to 40 px (it lies above
// the pages, build_ui; their status lines end 10 px above the 30 px bar); under the other pages it stays 30 px and the lines move closer (T389 D9).
static void set_foot(lv_obj_t *l, const char *s)
{
    bool two = COMPACT;
    if (!COMPACT && l) {
        lv_point_t sz;
        lv_text_get_size(&sz, s, F_SMALL, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
        two = sz.x > SW - 28 || strchr(s, '\n');
        const bool tall = two && (nv.view == V_MENU || nv.view == V_EDIT || nv.view == V_BROWSE);
        const int bh = tall ? FOOT_H + 10 : FOOT_H, y = tall ? 4 : two ? 0 : 6;
        const int lh = two ? bh - y : lv_font_get_line_height(F_SMALL);
        lv_obj_t *bar = lv_obj_get_parent(l);
        if (lv_obj_get_style_height(bar, LV_PART_MAIN) != bh) {
            lv_obj_set_y(bar, SH - bh);
            lv_obj_set_height(bar, bh);
        }
        if (lv_obj_get_style_y(l, LV_PART_MAIN) != y || lv_obj_get_style_height(l, LV_PART_MAIN) != lh) {
            lv_obj_set_y(l, y);
            lv_obj_set_style_text_line_space(l, two && !tall ? -2 : 0, 0);
            lv_obj_set_height(l, lh);
        }
    }
    trx_lbl_keys(l, s, two, COMPACT ? SW - 24 : SW - 28);
}



// T167: a panel over the screen sits in the overlay container (last child of the screen), where LVGL's search for the topmost covering
// object finds it: a changed label inside it never draws the screen below into the picture that is being shown. Every page change of such a
// panel (show, new page, hide) goes through TrxPage / trx_page_hide() (trxview.h, T167 5.9); tests/hostapp/pages_lint.sh keeps it so.

// The wizard's selection (WizStyle, trx_marks_build): four thin strips, a frame and a wider bar on the left; moving it redraws those strips
// and not the two rows, whose tinted background the first version restyled (84,000 px for one key press; T101 areas).
#define MARK_T 2                                // frame thickness
#define MARK_BAR 5                              // the bar on the left


static void row_style(Row &r, bool on)
{
    trx_logo_row_select(r, on);
}

#define DEF_W (COMPACT ? 70 : 78)
#ifdef HC_CFG_MARKER_LONG
#define CFGM_W (COMPACT ? 52 : 60)         // T223 D6: the boot menu's config column ("config")
#else
#define CFGM_W 26                          // T223 D6: the boot menu's config column ("C")
#endif
#define CFG_W (COMPACT ? 84 : 98)          // T198: the "N configs" badge, between the status and the default badge (mock-up order: default, N configs, status)

// T209 D6 (Alex 2026-11-12): the boot menu row is the mock-up's: the logo at its full size (32 x 32, as before T209) on the left, then the name, then the
// version right-aligned on the same line, then the badges. No path in the row (it is the detail line under the list). The row is as high as the logo needs.
// T239.6 D19: the row is the SDK's logo row (trxlogorow.h); what stays here is the host's geometry and the mapping from HcEntryRow.
#define LROW_H 38                                  // 32 px logo + 3 px above and below inside the 1 px frame
#define LROW_P (LROW_H + 2)
#define LROW_TX 70                                 // the name starts right of the 48 px logo tile (as before T209)
#define PIC_GREEN TRX_PIC_GREEN
#define PIC_RED TRX_PIC_RED
static uint32_t pic_col(int g) { return trx_state_pic_color(g); }
#define LROW_VER_W (COMPACT ? 96 : 150)           // the version's widest label ("0.3.0-dev+85acf2b0" of a test build, T221, cut to its SemVer at 480p so the name keeps its room; "full firmware"; "packaged firmware" of T254 D8 is cut with "..." at 480p); the label is as wide as its text (T209 D16)
#define RGRP_GAP 6                                // left of the version: to the config marker (boot row, T223 D7) or the pictogram (editor row)
// T209 D20: one version column for the whole list (the widest version of any entry, not of the visible page: it does not jump while scrolling); the pictograms stand left of it
static int ver_col_w(void)
{
    int m = 0;
    for (int i = 0; i < cfg.n; i++) {
        char b[24];
        hc_entry_ver(i, b, sizeof(b));
        const int w = trx_logo_ver_w(b, F_SMALL, LROW_VER_W);
        m = w > m ? w : m;
    }
    return m;
}
// The status pictogram stands at the far right end, after the version.
#define PIC_GAP 6
// T209 D8 (Alex 2026-11-12): the editor row is the boot menu's row as it was before T209 (fcd8abd9a^1), copied, without the logo: the name (F_TEXT), under it the
// path (F_SMALL), the version, the pictogram and the badges at the right (D16). Same row height (56) as that row; the pitch is 60 so five rows fit above the status line on the full canvas.
#define EROW_H 56
#define EROW_P 60
#define EROW_TX 12                            // the text starts at 12 (no logo)
static int vcol_w;                                  // set by update_menu / update_edit before the rows are filled
// The host's numbers for the SDK's logo row: the boot menu's (logo, table) or the editor's (no logo, flow).
static TrxLogoCfg logo_cfg(bool menu)
{
    TrxLogoCfg c = {};
    c.logo = menu;
    c.h = menu ? LROW_H : EROW_H;
    c.logo_w = ICON_W;
    c.tile_w = ICON_TILE_W;
    c.name_x = menu ? LROW_TX : EROW_TX;
    c.f_name = F_TEXT;
    c.f_small = F_SMALL;
    c.ver_max = LROW_VER_W;
    c.ver_gap = RGRP_GAP;
    c.pic_gap = PIC_GAP;
    c.auto_w = DEF_W;
    c.cfg_w = menu ? CFGM_W : CFG_W;
    c.cfg_room = CFG_W - 12;                        // as the rows always had it (the marker's label keeps the badge's room)
    if (menu) {
        const int bty = (BADGE_H - 2 - lv_font_get_line_height(F_SMALL)) / 2;
        c.badge_h = BADGE_H;
        c.badge_y = (LROW_H - 2 - BADGE_H) / 2;
        c.auto_ly = bty + 1;
        c.cfg_ly = bty;
    } else {
        c.badge_h = 22;
        c.badge_y = 17;
        c.auto_ly = 2;
        c.cfg_ly = 2;
        c.name_y = 6;
        c.sub_y = 30;
    }
    c.ink = C_INK;
    c.muted = C_MUTED;
    c.panel = C_PANEL;
    c.panel2 = C_PANEL2;
    c.line = C_LINE;
    c.accent = C_HOST;
    c.mark_t = MARK_T;
    c.mark_bar = MARK_BAR;
    c.bg = C_BG;
    return c;
}

// Row i of the boot menu (logo or text tile, name, version, badges) and of the editor (the same entries, the path as the second line): the entry's texts into the logo row.
static void fill_logo_row(Row &r, int i, bool menu)
{
    HcEntryRow v;
    if (!hc_row_entry(i, true, &v)) {
        trx_logo_row_fill(r, 0);
        return;
    }
    TrxLogoData d = {};
    d.name = v.name;
    d.sub = v.sub;
    d.ver = v.ver;
    d.tile = v.tile;
    d.badge = menu ? v.cfgmark : v.cfgbadge;
    d.pic = v.pic;
    d.is_auto = v.def;
    d.icon = menu && icon_c_ok[i] ? icon_p[i] : 0;
    d.icon_gen = icons_gen;
    d.ver_w = vcol_w;
    trx_logo_row_fill(r, &d);
}

// ---- header chips: rebuilt only when their text changed --------------------------------------------------------
// The frame of the host (T239.6 row 0): trx_shell's host variant draws the top bar, the rail and the foot and patches them in place (trx_shell's frame_patch).
static const TrxRoute &host_route(void)
{
    static TrxArea areas[NAV_N];
    static TrxRoute route = { areas, NAV_N, false };
    route.nareas = rail_apps ? NAV_N : NAV_N - 1;
    for (int i = 0; i < route.nareas; i++) {
        if (rail_apps && i == NAV_APPS_AT) {
            areas[i] = { hc_apps_key(), APPS_PAGE_TITLE, 0, 0 };
        } else {
            const int v = rail_apps && i > NAV_APPS_AT ? i - 1 : i;
            areas[i] = { hc_nav_key(v), nav_title(v), 0, 0 };
        }
    }
    return route;
}

// The header chips as they were last read: hc_chips runs only when the screen is built and when update_chips sees their signature change; a frame drawn
// for another reason (update_nav) shows the chips it has.
static HcChip s_chips[TRX_HOST_CHIPS_MAX];
static int s_nchips;
static void chips_read(void) { s_nchips = hc_chips(s_chips, TRX_HOST_CHIPS_MAX); }

static lv_obj_t *apps_scr;                             // T324 D7: the screen of an application while it is up
// T324 D10: a copy, move or delete while an application's text screen is up (defined with apps_screen_sync): the screen stays
static bool apps_over_job(void);
static void apps_job_draws(void);
static bool sj_active(void);
static int menu_getch(void);
static lv_obj_t *host_frame(void)
{
    if (apps_scr) {
        return 0;                                       // the shell's state is the application screen's now; the host's frame is built anew when it goes
    }
    static TrxHostLook look;
    static TrxShellInfo info;
    memset(&info, 0, sizeof(info));
    info.product = "TRX64";
    info.section = "host";
    info.host = &look;
    look.nav_w = COMPACT ? nav_w_compact() : 170;
    for (int i = 0; i < s_nchips; i++) {
        look.chips[i].label = s_chips[i].text;
        look.chips[i].ok = s_chips[i].ok;
    }
    look.nchips = (uint8_t)s_nchips;
    return trx_shell(scr, info, host_route(), rail_of_view((int)nv.view), 0);
}

// ---- header chips: the SDK's frame redraws them when their text changed ------------------------------------------
static void update_chips(void)
{
    char sig[64];
    hc_chips_sig(sig, sizeof(sig));
    if (!chips_box || !strcmp(sig, chips_sig)) {
        return;
    }
    strcpy(chips_sig, sig);
    chips_read();
    host_frame();
}

// ---- views: build once ------------------------------------------------------------------------------------------------
// The legends of the screens are generated from the key map (host_core.cc, hc_foot): no key is named here. The F keys stand in the navigation on the left
// (Alex 2026-10-21). One line, never wrapped (foot_label is DOTS); hostui_test_foot_overflow() measures each against the footer.
// T111: the footer of the File Browser follows what is selected: on the media level the format, on a boot-menu file the add and the start,
// elsewhere only the keys that do something. (HCF_BROWSE is the longest of them.)
#define foot_br_media hc_foot(HCF_BR_MEDIA)
#define foot_br_plain hc_foot(HCF_BR_PLAIN)
#define foot_br_file hc_foot(HCF_BR_FILE)
#define foot_br_dir hc_foot(HCF_BR_DIR)
#define foot_br_pick_copy hc_foot(HCF_BR_PICK_COPY)
#define foot_br_pick_move hc_foot(HCF_BR_PICK_MOVE)
#define foot_br_ask hc_foot(HCF_BR_ASK)
#define foot_br_ask_reg hc_foot(HCF_BR_ASK_REG)
#define foot_br_backup hc_foot(HCF_BR_BACKUP)
#define foot_br_txu hc_foot(HCF_BR_TXU)
#define foot_br_inspect hc_foot(HCF_BR_INSPECT)
#define foot_br_cfw hc_foot(HCF_BR_CFW)
#define foot_br_app hc_foot(HCF_BR_APP)
#define foot_cm_list hc_foot(HCF_CM_LIST)
#define foot_cm_ask1 hc_foot(HCF_CM_ASK1)
#define foot_cm_ask2 hc_foot(HCF_CM_ASK2)
#define foot_wm hc_foot(HCF_WM)
#define foot_pm hc_foot(HCF_PM)
static const int foot_all[] = { HCF_MENU, HCF_BROWSE, HCF_EDIT, HCF_DOWNLOAD, HCF_SET, HCF_SET_TAB, HCF_ET, HCF_BR_TXU, HCF_BR_APP, HCF_BR_INSPECT, HCF_BR_CFW, HCF_BR_BACKUP, HCF_BR_MEDIA, HCF_BR_PLAIN, HCF_BR_FILE,
                                HCF_BR_DIR, HCF_BR_PICK_COPY, HCF_BR_PICK_MOVE, HCF_BR_PICK_ROMS, HCF_BR_ASK, HCF_BR_ASK_REG, HCF_BR_TXP, HCF_CFG_PATCH, HCF_CM_LIST, HCF_CM_EMPTY, HCF_CM_ASK1, HCF_CM_ASK2, HCF_WM, HCF_BR_PATCH, HCF_SET_ASK, HCF_SET_ACT, HCF_SET_JOB, HCF_SET_WRITE, HCF_BR_MARKS };

static lv_obj_t *vhold;                         // T229: the views built after the first frame live in this container (below the overlay): adding a child to the screen
                                                // would put the overlay out of last place, and moving it back redraws the whole screen (600-800 ms on the board)
static lv_obj_t *view_box(int v)
{
    lv_obj_t *o = trx_page_box(vhold ? vhold : scr, NAV_W, TOP_H, SW - NAV_W, CH);
    vwin[v] = o;
    trx_lbl_hide(o, true);
    return o;
}

// T229 (build phase): what the first frame does not show is built after it. An AREA is a view (browser, editor, network, settings, colours) or a group of
// overlay panels (rename, wifi, start); its builder is written as STEPS: each BSTEP block runs in one call, the builder runs through again for the next
// one (the values outside the blocks are computed again, they only read). A step is a few objects (about 7 ms each on the board), so the main loop can
// build between two key checks, as much as the pass budget leaves (95 ms less the recent render time, build_pass); a key that opens an area not built yet builds the rest of it at once (EN).
enum { A_BROWSE, A_DOWNLOAD, A_EDIT, A_SET, A_COLORS, A_APPS, A_RENAME, A_WIFI, A_START, A_ASK, A_N };      // A_ASK: the picture question's box alone (T391 D1)
#ifdef HOSTUI_RENDER_TEST
static bool lazy_build = false;                 // the benches build everything at the start, as before (the lazy bench turns it on)
#else
static bool lazy_build = true;
#endif
static bool b_done[A_N];
static int b_stage[A_N];
static struct { int target, idx; } bs;
#define BSTEP if (bs.idx++ == bs.target)
static void ensure_area(int a);
#define EN(a) do { if (!b_done[a]) ensure_area(a); } while (0)
static lv_obj_t *bview(int v)
{
    return vwin[v] ? vwin[v] : view_box(v);
}

// Two lines: one line of F_TEXT is wider than the content column (emulator screenshot 2026-10-30: it was cut at the right edge).

static void build_menu(void)
{
    lv_obj_t *p = view_box(V_MENU);
    trx_page_title(p, CX0, COMPACT ? 8 : 14, page_title("menu"));
    m_sub = trx_page_line(p, CX0, COMPACT ? 38 : 46, CW);
    m_pos = trx_page_pos(p, CX0 + CW - 200, COMPACT ? 14 : 22, 200);      // T209: on the title's line, so the subtitle has the whole column
    m_hint = trx_page_hint(p, CX0, 100, HC_NO_CORES_HINT);
    for (int i = 0; i < mrows_full; i++) {
        trx_logo_row_build(mrow[i], p, CX0, MENU_ROW0 + i * LROW_P, CW, logo_cfg(true));
    }
    m_note = trx_page_line(p, CX0, CH - 26, CW);
    m_note2 = trx_page_line(p, CX0, CH - 26, CW);      // T290 D10: after the state word, "- RETURN starts with: <config>"
    lv_obj_set_width(m_note2, 1);                                           // as wide as its text (trx_lbl_set): empty, it invalidates nothing when it moves
}

// T209 D10/D14: the status line (the note slot) of the boot menu and of the editor shows the selected row's state word while there is no note
static void state_status(lv_obj_t *slot)
{
    HcEntryRow v;
    if (nv.note[0] || !hc_row_entry(nv.sel, true, &v)) {
        trx_question_line(slot, nv.note, note_color());      // the note: a question, the arm note of DEL DEL, or a message
        return;
    }
    trx_lbl_set(slot, v.badge);
    trx_lbl_col(slot, pic_col(v.pic));
}
static void menu_status(void)
{
    state_status(m_note);
    if (!m_note2) {
        return;
    }
    char a[96], t[112] = "";
    HcEntryRow v;
    if (!nv.note[0] && hc_row_entry(nv.sel, true, &v)) {
        hc_entry_auto_text(nv.sel, a, sizeof(a));
        if (a[0]) {
            snprintf(t, sizeof(t), " - %s", a);
        }
    }
    lv_point_t sz;
    lv_text_get_size(&sz, lv_label_get_text(m_note), lv_obj_get_style_text_font(m_note, LV_PART_MAIN), 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    const int x = sz.x + 4;                                     // where the state word's label ends (trx_lbl_set makes it as wide as its text + 4)
    if (lv_obj_get_x(m_note2) != CX0 + x) {
        lv_obj_set_pos(m_note2, CX0 + x, CH - 26);
    }
    lv_obj_set_user_data(m_note2, (void *)(intptr_t)(CW - x));
    trx_lbl_set(m_note2, t);
    trx_lbl_col(m_note2, C_MUTED);
}

static void update_menu(void)
{
    int total = cfg.n;
    hc_nav_menu_first(total);
    HcMenuTexts t;
    vcol_w = ver_col_w();
    hc_menu_texts(nv.mfirst, total, &t);
    trx_lbl_hide(m_hint, !t.hint_on);
    trx_lbl_set(m_hint, t.hint);
    trx_lbl_set(m_sub, t.sub);
    trx_lbl_set(m_pos, t.pos);
    for (int i = 0; i < mrows_full; i++) {
        if (i >= MROWS) {
            trx_lbl_hide(mrow[i].box, true);
            continue;
        }
        fill_logo_row(mrow[i], nv.mfirst + i, true);
        if (nv.mfirst + i < total) {
            row_style(mrow[i], nv.mfirst + i == nv.sel);
        }
    }
    menu_status();
    if (!hc_cfgov_is_open()) {
        set_foot(foot_label, hc_menu_foot());              // T198 D9: "RIGHT configs" only while the selected row has configs
    }
}

static void build_edit(void)
{
    lv_obj_t *p = bview(V_EDIT);
    BSTEP {
        trx_page_title(p, CX0, COMPACT ? 8 : 14, page_title("edit"));
        sub1(p, "Order, auto entry and names. Boot behaviour: F8.", "Order, auto entry and names. Boot behaviour: F8.");
        e_pos = trx_page_pos(p, CX0 + CW - 200, COMPACT ? 14 : 22, 200);
        // T209 D19 (Alex 2026-11-13): two lines, the auto core with its auto config and the file of the menu; the boot behaviour is an F8 setting
        lv_obj_t *ed_lines[2];
        trx_info_panel(p, CX0, COMPACT ? 64 : 74, CW, ED_PN_H, ed_lines, 2, 22);
        e_def = ed_lines[0];
        e_menu = ed_lines[1];
    }
    for (int i = 0; i < EROWS; i++) {
        BSTEP {
            trx_logo_row_build(erow[i], p, CX0, (COMPACT ? 64 : 74) + ED_PN_H + 12 + i * EROW_P, CW, logo_cfg(false));
        }
    }
    BSTEP {
        e_note = trx_page_line(p, CX0, CH - 26, CW);
    }
}

static void update_edit(void)
{
    EN(A_EDIT);
    hc_nav_edit_first(cfg.n);
    HcEditTexts t;
    vcol_w = ver_col_w();
    hc_edit_texts(nv.efirst, &t);
    trx_lbl_set_mid(e_def, t.autol);
    trx_lbl_set_mid(e_menu, t.menu);
    trx_lbl_set(e_pos, t.pos);
    for (int i = 0; i < EROWS; i++) {
        fill_logo_row(erow[i], nv.efirst + i, false);
        if (nv.efirst + i < cfg.n) {
            row_style(erow[i], nv.efirst + i == nv.sel);
        }
    }
    state_status(e_note);
    set_foot(foot_label, hc_edit_foot());              // the hint follows the selected row (RIGHT configs, not on a foreign firmware)
}

static void build_browse(void)
{
    lv_obj_t *p = bview(V_BROWSE);
    const TrxBrowseGeo g = { CX0, CW, CH, COMPACT };
    BSTEP {
        trx_page_title(p, CX0, COMPACT ? 8 : 14, page_title("browse"));
        b_sub = sub1(p, "Media and files. A adds to the menu, C copy, M move, DEL delete, F format a medium.", "A adds to the menu, C copy, M move, DEL delete, F format.");
        trx_browse_build_list(bw, p, g);
    }
    for (int i = 0; i < BROWS; i++) {
        BSTEP {
            trx_browse_build_row(bw, i);
        }
    }
    BSTEP {
        trx_browse_build_panel(bw, p);
    }
    for (int i0 = 0; i0 < TRX_BROWSE_KV; i0 += 2) {       // T229 B: two rows of the panel per step (a step may take about 30 ms)
        BSTEP {
            trx_browse_build_kv(bw, i0, i0 + 2);
        }
    }
    BSTEP {
        trx_browse_build_msgs(bw);
        b_note = trx_page_line(p, CX0, CH - 26, CW);
    }
}

// A cell of a page: its text when the core says it is to be written, its colour when it names one.
static void put_cell(lv_obj_t *l, const HcCell &c)
{
    if (c.set) {
        trx_lbl_set(l, c.text);
    }
    if (c.tone) {
        trx_lbl_col(l, tone_col(c.tone));
    }
}

// The right panel of the browser (the core makes it: the manifest of the selection, the medium, the update, the note).
static void browse_right_update(void)
{
    EN(A_BROWSE);
    static HcPanel p;
    hc_browse_panel(&p);
    static TrxBrowsePanel v;
    v.keys_mode = p.keys_mode;
    for (int i = 0; i < TRX_BROWSE_KV; i++) {
        v.keys[i] = hc_panel_key(p.keys_mode, i);
        v.kv_vis[i] = p.kv_vis[i];
        v.val[i] = { p.val[i].set ? p.val[i].text : 0, p.val[i].tone != 0, p.val[i].tone ? tone_col(p.val[i].tone) : 0 };
    }
    v.msg_vis = p.msg_vis;
    v.err_vis = p.err_vis;
    v.title = { p.title.set ? p.title.text : 0, p.title.tone != 0, p.title.tone ? tone_col(p.title.tone) : 0 };
    v.msg = { p.msg.set ? p.msg.text : 0, p.msg.tone != 0, p.msg.tone ? tone_col(p.msg.tone) : 0 };
    v.err = { p.err.set ? p.err.text : 0, p.err.tone != 0, p.err.tone ? tone_col(p.err.tone) : 0 };
    trx_browse_set_panel(bw, v);
}

// The mark follows the selection (trxbrowse.cc moves its four strips).
static void browse_mark(void)
{
    EN(A_BROWSE);
    trx_browse_set_mark(bw, nv.bn != 0, nv.bsel - nv.bfirst);
}

// The footer of the File Browser for what is selected (T111).
static bool page_over_keys(void);                     // the settings overlay, or a page over the screen (a flow, an application's dialog): its keys are the foot's
static void browse_foot(void)
{
    if (!hc_cfgov_is_open() && !page_over_keys()) {       // T198: the overlay's keys are the footer while it is open
        set_foot(foot_label, hc_browse_foot());
    }
}

// The key line under the title.
static void browse_sub_update(void)
{
    EN(A_BROWSE);
    if (nv.br_mode != HCB_NORMAL) {                          // a pick: the line says what is chosen, and for how many marked
        const char *t = nv.br_mode == HCB_INSPECT ? "Choose a .cfw or .ue2 file." : hc_fo_pick_roms() ? "Choose the folder that is searched for ROM files."
                        : hc_fo_pick_mc() ? "Choose the folder that MultiCore moves to." : hc_fo_pick_move() ? "Choose the folder to move to." : "Choose the folder to copy to.";
        char m[64];
        const int marked = hc_marks().count();
        if (marked && nv.br_mode == HCB_PICK && !hc_fo_pick_roms() && !hc_fo_pick_mc()) {
            snprintf(m, sizeof(m), "Choose the folder to %s %d marked to.", hc_fo_pick_move() ? "move" : "copy", marked);
            t = m;
        }
        trx_lbl_set(b_sub, t);
        return;
    }
    trx_lbl_set(b_sub, "Media and files.");                  // the keys stand in the foot
}

// The status line of the browser: a text wider than the line takes two, and the two panels end higher by their spare space below the last row.
static void browse_note(const char *text, uint32_t col)
{
    lv_point_t sz;
    lv_text_get_size(&sz, text, F_SMALL, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    const bool two = sz.x > CW;
    const int lh = lv_font_get_line_height(F_SMALL), bottom = COMPACT ? CH : CH - 10, y = two ? bottom - 2 * lh : CH - 26;
    if (lv_obj_get_style_y(b_note, LV_PART_MAIN) != y) {
        lv_obj_set_y(b_note, y);
        lv_obj_set_height(b_note, two ? 2 * lh : lh);
        lv_label_set_long_mode(b_note, two ? LV_LABEL_LONG_MODE_WRAP : LV_LABEL_LONG_MODE_DOTS);
        lv_obj_set_height(bw.left, two ? bw.ph - (COMPACT ? 14 : 16) : bw.ph);
        lv_obj_set_height(bw.right, two ? bw.ph - (COMPACT ? 14 : 16) : bw.ph);
    }
    trx_question_line(b_note, text, col);
}

static void update_browse(void)
{
    EN(A_BROWSE);
    char t[200];
    browse_sub_update();
    hc_nav_browse_first(BROWS);                              // T209 D3: scrolls while 2 rows are still hidden ahead of the selection (the model moves it; hc_nav() is const)
    char pos[40], empty[200];
    hc_browse_pos_text(pos, sizeof(pos), nv.bfirst, BROWS);
    hc_browse_title(t, sizeof(t));
    hc_browse_empty_text(empty, sizeof(empty));
    trx_browse_set_head(bw, t, pos, empty);
    for (int i = 0; i < BROWS; i++) {
        HcBrowseRow r;
        bool on = hc_browse_row(nv.bfirst + i, &r);
        trx_browse_set_row(bw, i, on, on ? r.mark : "", on ? r.name : "", on ? r.size : "", on && r.marked);
    }
    browse_mark();
    browse_right_update();
    browse_foot();
    browse_note(nv.note, note_color());                  // F3 replace question, DEL DEL arm note, or a message
}

// ---- T184: the network data of F8 tab 2 (T328 D10): the host app's Ethernet and FTP, and the board's WiFi state; the WiFi is set on its page (D3) ---------
// The two boxes above the rows of tab 2 show Ethernet, FTP and REST, then State, Connected to, IP address and MAC of the WiFi (the items of Gideon's WiFi menu, network_esp32.cc
// wifi_config; with U64 == 2 there is no "WiFi Enabled"); "Media" is not here (D9). The WiFi page (build_wm) holds Use DHCP and the four static addresses as rows you change, and
// Select AP from list, Enter AP manually, Connect to last AP, Disconnect and Forget APs as keys (its footer); the Ethernet page (build_em) holds the same rows for the cable. The
// module is only asked by the 3 s status refresh and by the modal lists, and never while a view is built; connect, disconnect and forget run on a task of their own (wifinet.cc).
static lv_obj_t *n_wst, *n_wnet, *n_wip, *n_wmac, *n_note;
static lv_obj_t *n_box1, *n_box2;                           // the two boxes of tab 2's data
static TrxBoxRow wm_row[NS_N];                              // the WiFi page's rows: name, value, selection
static lv_obj_t *wm_root, *wm_a, *wm_b, *wm_c, *wm_note;   // the WiFi page of the settings (F8): its root, the three state lines, its note
static TrxBoxRow em_row[EN_N];                              // T328 D13: the Ethernet page's rows
static lv_obj_t *em_root, *em_a, *em_b, *em_c, *em_note;

static int set_top(void) { return COMPACT ? 4 : 8; }       // the tab strip's y in the page
static int set_y0(void) { return set_top() + trx_tabstrip_h() + (COMPACT ? 8 : 12); }   // the first row (tab 1) or the data box (tab 2)
static int set_data_h(void) { return trx_kvp_h(3) + (COMPACT ? 6 : 8) + trx_kvp_h(4) + (COMPACT ? 6 : 8); }
// T53 8.1 D4: tab 1's information box "Board" above the rows: two columns of two lines (left FPGA and FPGA ID, right Flash and Flash ID), little padding, because the
// rows of tab 1 give the room: the box costs tab 1 rows height, the other tabs none (tab 1 has a pitch of its own, s_pitch1)
#define BD_KV 4
static lv_obj_t *b_box, *b_val[BD_KV];
static int board_box_h(void) { return 2 * (COMPACT ? 19 : 22) + (COMPACT ? 8 : 10); }
static int board_data_h(void) { return board_box_h() + (COMPACT ? 4 : 6); }       // the box and its gap to the first row

// T327 D4, S7, Q9: tab 3's data: the drive as ONE bar over the whole value column (one segment per run of cells of one class) in the first line, its legend under it in the
// second line (a line of its own at every mode: the bar keeps the column), then the numbers
#define FH_KV 6
static lv_obj_t *f_box, *f_val[FH_KV], *f_seg[HC_FH_CELLS], *f_leg[HFC_N], *f_legl[HFC_N];
static int f_mx, f_my, f_mw, f_cols, f_bh;
static int fh_data_h(void) { return trx_kvp_h(FH_KV) + (COMPACT ? 6 : 8); }
// free cells: the line colour is dark on the panel (the bar read as nothing); a third of the way to the muted ink makes it a lighter graphite, still quieter than a file (muted) - the
// scheme's own two tokens, mixed, no colour of its own
static uint32_t fh_free_col(void)
{
    const uint32_t a = C_LINE, b = C_MUTED;
    uint32_t o = 0;
    for (int sh = 0; sh <= 16; sh += 8) {
        const uint32_t ca = (a >> sh) & 0xff, cb = (b >> sh) & 0xff;
        o |= ((ca * 2 + cb) / 3) << sh;
    }
    return o;
}
static uint32_t fh_col(int c) { return c == HFC_SLOT ? C_HOST : c == HFC_FILE ? C_MUTED : c == HFC_LOST ? C_WARN : fh_free_col(); }
static void build_fh_data(lv_obj_t *p)
{
    BSTEP {
        const char *lab[FH_KV] = { "Drive", "", "Largest free run", "Lost / bad", "Slots", "Check" };
        const uint32_t tn[FH_KV] = { 0, 0, 0, 0, 0, 0 };
        f_box = trx_kvp(p, CX0, set_y0(), CW, FH_KV, lab, tn, f_val);
        trx_lbl_hide(f_box, true);
        const int vx = (int)lv_obj_get_style_x(f_val[0], LV_PART_MAIN), vy = (int)lv_obj_get_style_y(f_val[0], LV_PART_MAIN);
        const int pitch = COMPACT ? 19 : 22;
        f_bh = COMPACT ? 9 : 10;
        f_mx = vx;
        f_my = vy + (lv_font_get_line_height(F_SMALL) - f_bh) / 2;
        f_mw = (int)(intptr_t)lv_obj_get_user_data(f_val[0]);        // the value column's width, as trx_kvp gives it to its labels
        f_cols = f_mw / 2 > HC_FH_CELLS ? HC_FH_CELLS : f_mw / 2 < 1 ? 1 : f_mw / 2;
        int lx = vx;                                                   // the legend under the bar: a swatch and its word per class
        const int ly = vy + pitch;
        for (int c = 0; c < HFC_N; c++) {
            f_leg[c] = trx_box(f_box, lx, ly + 4, 8, 8, fh_col(c), 0);
            f_legl[c] = trx_txt(f_box, lx + 12, ly, hc_fh_legend(c), F_SMALL, C_MUTED);
            lx += 8 + 4 + trx_text_w(hc_fh_legend(c), F_SMALL) + 10;
        }
    }
}

static void update_fh(void)
{
    static HcFhView v;
    hc_fh_view(&v, f_cols);
    for (int i = 0; i < HC_FH_LINES; i++) {
        trx_lbl_set(f_val[i + 2], v.val[i]);
        trx_lbl_col(f_val[i + 2], tone_col(v.tone[i]));
    }
    trx_lbl_set(f_val[0], v.ncell ? "" : "no map");
    int nseg = 0;
    for (int k = 0; k < v.ncell && nseg < HC_FH_CELLS;) {
        int e = k + 1;
        while (e < v.ncell && v.cell[e] == v.cell[k]) {
            e++;
        }
        if (!f_seg[nseg]) {
            f_seg[nseg] = trx_box(f_box, 0, 0, 4, 4, C_LINE, 0);
        }
        lv_obj_t *o = f_seg[nseg++];
        const int x1 = f_mx + k * f_mw / v.ncell, x2 = f_mx + e * f_mw / v.ncell;      // the segments tile the column exactly: the last ends at its right edge
        lv_obj_set_pos(o, x1, f_my);
        lv_obj_set_size(o, x2 - x1, f_bh);
        lv_obj_set_style_bg_color(o, lv_color_hex(fh_col(v.cell[k])), LV_PART_MAIN);
        trx_lbl_hide(o, false);
        k = e;
    }
    for (int i = nseg; i < HC_FH_CELLS && f_seg[i]; i++) {
        trx_lbl_hide(f_seg[i], true);
    }
}

static void build_board_data(lv_obj_t *p)
{
    BSTEP {
        const lv_font_t *f = F_SMALL;
        const char *lab[BD_KV] = { "FPGA", "FPGA ID", "Flash", "Flash ID" };    // column 0: lines 0 and 1 (FPGA); column 1: lines 0 and 1 (Flash)
        const int pad = 10, lg = 8, pitch = COMPACT ? 19 : 22;
        auto w = [&](const char *t) { return trx_text_w(t, f); };
        auto mx = [](int a, int b) { return a > b ? a : b; };
        // The room of each value: the texts the board makes now (the device DNA and the chip's unique ID do not change while the host runs), "not available" and, for the flash,
        // the longest name the chip table makes; where the board's own identifiers are not there (yet), the width of 15 and 16 hex digits of a mixed kind is kept as far as the
        // box has room for it (+ 4: trx_lbl_set gives a label its text and 4 px, and cuts what does not fit)
        static HcBoardTexts t;
        hc_board_texts(&t);
        int vw0 = 4 + mx(mx(w(t.fpga.text), w(t.fpga_id.text)), w("not available"));
        int vw1 = 4 + mx(mx(w(t.flash.text), w(t.flash_id.text)), mx(w("Winbond W25Q128, 16 MB"), w("not available")));
        const int lw0 = mx(w(lab[0]), w(lab[1])), lw1 = mx(w(lab[2]), w(lab[3]));
        int gap = 16;                                                           // between the columns; the room that is left widens it, at most by 32
        int slack = CW - (pad + lw0 + lg + vw0 + gap + lw1 + lg + vw1 + pad);
        {
            const int e0 = 4 + w("0123456789abcde") - vw0, e1 = 4 + w("0123456789abcdef") - vw1;
            const int d0 = e0 > 0 ? (e0 < slack ? e0 : slack) : 0;
            vw0 += d0 > 0 ? d0 : 0;
            slack -= d0 > 0 ? d0 : 0;
            const int d1 = e1 > 0 ? (e1 < slack ? e1 : slack) : 0;
            vw1 += d1 > 0 ? d1 : 0;
            slack -= d1 > 0 ? d1 : 0;
        }
        gap += slack > 0 ? (slack < 64 ? slack / 2 : 32) : 0;
        const int x1 = pad + lw0 + lg + vw0 + gap;                              // the right column's label
        const int vx0 = pad + lw0 + lg, vx1 = x1 + lw1 + lg;
        const int vwa0 = x1 - gap / 2 - vx0, vwa1 = CW - pad - vx1;             // what each value may take: the left one up to the middle of the gap
        b_box = trx_box(p, CX0, set_y0(), CW, board_box_h(), trx_theme().surface, 1);
        const int ly = COMPACT ? 4 : 5;
        for (int i = 0; i < BD_KV; i++) {
            const int col = i / 2, line = i % 2, vx = col ? vx1 : vx0, vwa = col ? vwa1 : vwa0;
            trx_txt(b_box, col ? x1 : pad, ly + line * pitch, lab[i], f, C_MUTED);
            b_val[i] = trx_lbl_fit(trx_txt(b_box, vx, ly + line * pitch, "", f, C_INK, vwa), vwa);
        }
    }
}

static void update_board(void)
{
    static HcBoardTexts t;
    hc_board_texts(&t);
    put_cell(b_val[0], t.fpga);
    put_cell(b_val[1], t.fpga_id);
    put_cell(b_val[2], t.flash);
    put_cell(b_val[3], t.flash_id);
}

static void build_net_data(lv_obj_t *p)
{
    int y0 = set_y0();
    BSTEP {
        const char *lab[3] = { item_title("net", "ethernet"), item_title("net", "ftp"), "REST" };
        const uint32_t tn[3] = { C_OK, 0, 0 };
        lv_obj_t *v[3];
        n_box1 = trx_kvp(p, CX0, y0, CW, 3, lab, tn, v);
        n_eth = v[0]; n_ftp = v[1]; n_rest = v[2];
    }
    BSTEP {
        int y1 = y0 + trx_kvp_h(3) + (COMPACT ? 6 : 8);
        const char *lab[4] = { item_title("net", "wifi_state"), item_title("net", "wifi_net"), item_title("net", "wifi_addr"), item_title("net", "wifi_mac") };
        const uint32_t tn[4] = { 0, 0, 0, C_MUTED };
        lv_obj_t *v[4];
        n_box2 = trx_kvp(p, CX0, y1, CW, 4, lab, tn, v);
        n_wst = v[0]; n_wnet = v[1]; n_wip = v[2]; n_wmac = v[3];
    }
}

// F5 Download (T328 D15-D22, T239.4.2): the sub line, the column heads, the rows (Name, Version, Registry, the mark at the right; the host row first, set apart: D18),
// the help under them (the question or the note in its place), the bar of a download over the list (D22), the box of the four checks (D20). T239.4.2 D10:
// the bar's box sits in the middle of the page and names the step (the app, a connection, an index, the bytes); the read of the indexes shows it too.
#define DL_COLS 3
static lv_obj_t *dl_sub, *dl_pos, *dl_empty, *dl_gate, *dl_gate_v[4], *dl_why, *dl_prog;   // dl_prog: T407, the bar of "core k of n"
static TrxCells dl_head;
static TrxFlowPage fm;                // the SDK's flow page (trx_flow_*): fm.root is the scrim, fm.box the page
static TrxBoxRow dl_row[HC_DL_ROWS];
static lv_obj_t *dl_reg[HC_DL_ROWS], *dl_badge[HC_DL_ROWS], *dl_badge_l[HC_DL_ROWS];
static TrxHelp dl_help;
static int dl_y0, dl_pitch, dl_sh, dl_hgap, dl_nrows;
static int dl_col_x(int k) { return k == 1 ? CW * (COMPACT ? 45 : 46) / 100 : CW * (COMPACT ? 58 : 62) / 100; }     // 480p: the registry's name has the room the badge leaves (the help names it whole)
static int dl_badge_w(void) { return COMPACT ? 80 : 92; }

// T324 D17: the page Apps, a host page like the others: a row per application (hc_apps_list), name left, version right, and the note line.
static TrxBoxRow a_row[APPS_MAX];
static lv_obj_t *a_note;
static void build_apps(void)
{
    lv_obj_t *p = bview(V_APPS);
    const int y0 = COMPACT ? 66 : 76, pitch = COMPACT ? 29 : 34, sh = COMPACT ? 26 : 30, vw = 100;
    const int lh = lv_font_get_line_height(F_TEXT), ty = sh - 2 < lh ? (sh - 2 - lh) / 2 : (sh - lh) / 2;
    BSTEP {
        trx_page_title(p, CX0, COMPACT ? 8 : 14, page_title("apps"));
        sub1(p, "Applications of the folder cores/apps.", "Applications of the folder cores/apps.");
    }
    for (int i0 = 0; i0 < APPS_MAX; i0 += 4) {
        BSTEP {
            for (int i = i0; i < APPS_MAX && i < i0 + 4; i++) {
                trx_brow(p, CX0, y0 + i * pitch, CW, sh, ty, CW - vw - 40, CW - vw - 14, vw, "", true, &a_row[i]);
                lv_obj_set_user_data(a_row[i].val, 0);                   // the label keeps its width: the versions end at one edge
                lv_obj_set_style_text_align(a_row[i].val, LV_TEXT_ALIGN_RIGHT, 0);
                trx_lbl_hide(a_row[i].box, true);
            }
        }
    }
    BSTEP {
        a_note = trx_page_line(p, CX0, CH - 26, CW);
    }
}

static void update_apps(void)
{
    EN(A_APPS);
    const int n = hc_apps_list ? hc_apps_list->count() : 0, sel = n ? hc_apps_list->sel() : -1;
    for (int i = 0; i < APPS_MAX; i++) {
        char name[32], ver[16];
        const bool on = i < n && hc_apps_list->row(i, name, sizeof(name), ver, sizeof(ver));
        trx_lbl_hide(a_row[i].box, !on);
        if (on) {
            trx_lbl_set(a_row[i].name, name);
            trx_lbl_set(a_row[i].val, ver);
            trx_brow_select(&a_row[i], i == sel);
        }
    }
    trx_question_line(a_note, nv.note, note_color());
}

static void build_download(void)
{
    lv_obj_t *p = bview(V_DOWNLOAD);
    dl_pitch = COMPACT ? 29 : 34;
    dl_sh = COMPACT ? 26 : 30;
    dl_hgap = COMPACT ? 6 : 8;                                   // D18: the host row is set slightly apart
    dl_y0 = COMPACT ? 84 : 98;
    const int help_h = 4 * lv_font_get_line_height(F_SMALL) + 4, help_y = CH - 4 - help_h;
    dl_nrows = (help_y - dl_y0 - dl_hgap - 4) / dl_pitch;
    dl_nrows = dl_nrows > HC_DL_ROWS ? HC_DL_ROWS : dl_nrows < 1 ? 1 : dl_nrows;
    hc_dl_geometry(dl_nrows);
    BSTEP {
        trx_page_title(p, CX0, COMPACT ? 8 : 14, page_title("download"));
        dl_pos = trx_page_pos(p, CX0 + CW - 160, COMPACT ? 18 : 24, 160);
        trx_line1(dl_pos);
        dl_sub = trx_page_line(p, CX0, COMPACT ? 38 : 46, CW);
        dl_prog = lv_bar_create(p);
        lv_obj_set_pos(dl_prog, CX0, COMPACT ? 57 : 68);
        lv_obj_set_size(dl_prog, CW, 3);
        lv_obj_set_style_bg_color(dl_prog, lv_color_hex(C_LINE), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(dl_prog, LV_OPA_COVER, LV_PART_MAIN);
        lv_obj_set_style_bg_color(dl_prog, lv_color_hex(C_HOST), LV_PART_INDICATOR);
        trx_lbl_hide(dl_prog, true);
        const int cols[DL_COLS] = { 14, dl_col_x(1), dl_col_x(2) };
        trx_cells_build(&dl_head, p, CX0, COMPACT ? 62 : 74, CW, cols, DL_COLS, F_SMALL, C_MUTED);
        trx_cells_set(&dl_head, 0, "Name");
        trx_cells_set(&dl_head, 1, "Version");
        trx_cells_set(&dl_head, 2, "Registry");                  // D17: the registry, not the maintainer
        dl_empty = trx_txt(p, CX0, dl_y0 + 4, "", F_TEXT, C_MUTED, CW);          // an empty list's hint, wrapped in the column
    }
    const int lh = lv_font_get_line_height(F_TEXT), ty = dl_sh - 2 < lh ? (dl_sh - 2 - lh) / 2 : (dl_sh - lh) / 2;
    const int bh = dl_sh - (COMPACT ? 8 : 10), bty = (bh - 2 - lv_font_get_line_height(F_SMALL)) / 2;
    for (int i0 = 0; i0 < dl_nrows; i0 += 4) {
        BSTEP {
            for (int i = i0; i < dl_nrows && i < i0 + 4; i++) {
                const int vx = dl_col_x(1), rx = dl_col_x(2), bw = dl_badge_w();
                trx_brow(p, CX0, dl_y0 + i * dl_pitch, CW, dl_sh, ty, vx - 14 - 8, vx, rx - vx - 8, "", true, &dl_row[i]);
                const int rty = COMPACT ? ty + (lh - lv_font_get_line_height(F_SMALL)) / 2 : ty;
                dl_reg[i] = trx_lbl_fit(trx_txt(dl_row[i].box, rx, rty, "", COMPACT ? F_SMALL : F_TEXT, C_MUTED, CW - rx - bw - 20), CW - rx - bw - 20);
                trx_line1(dl_reg[i]);
                dl_badge[i] = trx_box(dl_row[i].box, CW - bw - 12, (dl_sh - 2 - bh) / 2, bw, bh, C_PANEL, 1, C_LINE);
                dl_badge_l[i] = trx_txt(dl_badge[i], 0, bty, "", F_SMALL, C_INK, bw - 2);
                lv_obj_set_style_text_align(dl_badge_l[i], LV_TEXT_ALIGN_CENTER, 0);
                lv_label_set_long_mode(dl_badge_l[i], LV_LABEL_LONG_CLIP);         // one line: a mark never wraps
                lv_obj_set_width(dl_badge_l[i], bw - 2);
                trx_lbl_hide(dl_row[i].box, true);
            }
        }
    }
    BSTEP {
        trx_help(p, CX0, CW, help_y, dl_pitch, help_y, &dl_help);
        // D20: the box of the four checks, then what to do
        const char *lab[4] = { "Network", "Clock", "TLS", "Random generator" };
        const uint32_t tn[4] = { 0, 0, 0, 0 };
        dl_gate = trx_kvp(p, CX0, COMPACT ? 62 : 74, CW, 4, lab, tn, dl_gate_v);
        trx_lbl_hide(dl_gate, true);
        dl_why = trx_txt(p, CX0, (COMPACT ? 62 : 74) + trx_kvp_h(4) + 10, "", F_TEXT, C_WARN, CW);
        lv_label_set_long_mode(dl_why, LV_LABEL_LONG_WRAP);
        lv_obj_set_width(dl_why, CW);
    }
}

// #496: F5's busy page is drawn on the flow page (fm) by update_download and nowhere else, so it is taken down wherever the view changes (show_view), not only
// when F5 is drawn again: keys pressed while the registry app loads are all handled before the next draw. dl_flow_up says that the page on fm is F5's: another
// flow that draws on fm (format, copy, update: fm_draw) takes it over, and nothing here hides that page.
static bool dl_flow_up;
static void dl_flow_down(void)
{
    if (dl_flow_up) {
        dl_flow_up = false;
        trx_flow_hide(&fm);
    }
}

static void update_download(void)
{
    EN(A_DOWNLOAD);
    static HcDlView v;
    hc_dl_view(&v);
    trx_lbl_set(dl_sub, v.sub);
    trx_lbl_col(dl_sub, C_MUTED);
    trx_lbl_set(dl_pos, v.pos);
    trx_lbl_hide(dl_prog, !v.prog_n);
    if (v.prog_n) {
        lv_bar_set_range(dl_prog, 0, v.prog_n);
        lv_bar_set_value(dl_prog, v.prog_k - 1, LV_ANIM_OFF);
    }
    const bool gate = v.state == HDL_GATE, nolist = v.state != HDL_LIST;
    trx_lbl_hide(dl_gate, !gate);
    for (int i = 0; gate && i < 4; i++) {
        trx_lbl_set(dl_gate_v[i], v.gate_val[i]);
        trx_lbl_col(dl_gate_v[i], tone_col(v.gate_tone[i]));     // D20: the failing one in the error colour
    }
    if (dl_why) {
        lv_obj_set_y(dl_why, gate ? (COMPACT ? 62 : 74) + trx_kvp_h(4) + 10 : (COMPACT ? 62 : 74));
        lv_label_set_text(dl_why, nolist ? v.why : "");
        trx_lbl_hide(dl_why, !nolist || !v.why[0]);
    }
    for (int k = 0; k < DL_COLS; k++) {
        trx_lbl_hide(dl_head.cell[k], nolist || !v.n);
    }
    trx_lbl_set(dl_empty, nolist ? "" : v.empty);
    const bool host_first = !nolist && v.first == 0 && v.n && v.row[0].host;
    for (int k = 0; k < dl_nrows; k++) {
        const bool on = !nolist && k < v.rows && v.first + k < v.n;
        trx_lbl_hide(dl_row[k].box, !on);
        if (!on) {
            continue;
        }
        const HcDlRow &r = v.row[k];
        const int y = dl_y0 + k * dl_pitch + (host_first && k > 0 ? dl_hgap : 0);
        if (lv_obj_get_y(dl_row[k].box) != y) {
            lv_obj_set_y(dl_row[k].box, y);
        }
        trx_lbl_set(dl_row[k].name, r.name);
        trx_lbl_set(dl_row[k].val, r.ver);
        trx_lbl_set(dl_reg[k], r.reg);
        trx_lbl_hide(dl_badge[k], !r.mark[0]);
        if (r.mark[0]) {
            lv_label_set_text(dl_badge_l[k], r.mark);
            trx_lbl_col(dl_badge_l[k], tone_col(r.mark_tone));
            lv_obj_set_style_border_color(dl_badge[k], lv_color_hex(tone_col(r.mark_tone)), LV_PART_MAIN);
        }
        trx_brow_select(&dl_row[k], v.first + k == v.sel);
    }
    // #435 (T331 P3): the progress is the SDK's flow page, as the format page is: the scrim covers the content area in the page's solid background, the box
    // is sized to its lines and centred
    if (v.busy) {
        EN(A_START);                                             // the flow page is built with the start's parts
        TrxFlowData d;
        memset(&d, 0, sizeof(d));
        snprintf(d.title, sizeof(d.title), "%s", v.ptitle);
        d.border = C_HOST;
        char by[sizeof(d.line[1])];
        snprintf(by, sizeof(by), "%s%s%s", v.pbytes, v.pbytes[0] && v.ppct[0] ? ", " : "", v.ppct);
        const char *ln[3] = { v.pwhat, by, v.pstep };
        int nl = 0;
        for (int i = 0; i < 3; i++) {                            // T356: the lines that say something follow each other (a read has no bytes line)
            if (ln[i][0]) {
                snprintf(d.line[nl], sizeof(d.line[nl]), "%s", ln[i]);
                d.lcol[nl++] = C_MUTED;
            }
        }
        d.mcol = C_WARN;
        d.bar = v.pbar && v.prange > 0 ? (int)((int64_t)v.pval * 100 / v.prange) : -1;    // T356 D1: -1 = no bar (the flow page leaves it and its row out)
        d.bar = d.bar < -1 ? -1 : d.bar > 100 ? 100 : d.bar;
        d.hint_foot = true;
        trx_flow_apply(&fm, d);
        dl_flow_up = true;
    } else {
        dl_flow_down();
    }
    trx_lbl_set(dl_help.help, v.note[0] || nolist ? "" : v.help);
    trx_question_line(dl_help.note, v.note, tone_col(v.note_tone));
    set_foot(foot_label, hc_dl_foot(&v));
}

// The screen's side of F5's actions (host_core_dl.cc): a download draws its bar and reads <- between its chunks
static bool abort_key(void);
static void dl_job_page(void);
static void dl_paint(void *)
{
    if (nv.view == V_DOWNLOAD) {
        update_download();
    }
    dl_job_page();
    trx_lv_handler();
    hostapi_progress();                                           // the page's snapshot follows the bar: the install runs inside the UI task
}
static bool dl_abort(void *) { return abort_key(); }
static void dl_update_txu(void *, const char *path);
static void dlfh_init(void);
static int dl_media(void *, char out[][12], int max)
{
    static HostDirEntry e[12];
    int n = hostfs_media(e, 12), k = 0;
    for (int i = 0; i < n && k < max; i++) {
        if (e[i].dir && strcasecmp(e[i].name, "Flash") && strlen(e[i].name) < 12) {
            snprintf(out[k++], 12, "%s", e[i].name);
        }
    }
    return k;
}
static uint32_t dl_now(void *) { return now_ms(); }
// T239.4.2 D10: the read of F5's indexes on a task of its own, with the UI task's stack (the TLS handshake ran there before); it ends itself
static void (*dl_task_fn)(void *);
static void *dl_task_arg;
#ifdef HOSTUI_RENDER_TEST
static bool dl_defer;                                            // the bench holds the read until hostui_test_dl_run (the overlay and <- while it runs)
static bool dl_spawn(void *, void (*fn)(void *), void *arg)
{
    dl_task_fn = fn;
    dl_task_arg = arg;
    if (!dl_defer) {
        dl_task_fn = 0;
        fn(arg);
    }
    return true;
}
#else
static void dl_task(void *)
{
    dl_task_fn(dl_task_arg);
    vTaskDelete(NULL);
}
static bool dl_spawn(void *, void (*fn)(void *), void *arg)
{
    dl_task_fn = fn;
    dl_task_arg = arg;
    return xTaskCreate(dl_task, "Registry", 8 * configMINIMAL_STACK_SIZE, NULL, tskIDLE_PRIORITY + 1, NULL) == pdPASS;
}
#endif
static void dl_menu_changed(void *) { lazy_reset(); }        // F5 wrote boot.cfg: every entry is read again, as after a move or a removal
static void dl_when(void *, uint32_t utc, char *out, int n)
{
    const time_t t = (time_t)utc;
    struct tm tm;
#ifdef HOSTUI_RENDER_TEST
    const bool ok = gmtime_r(&t, &tm) != 0;                      // the bench: UTC, the same on every machine
#else
    const bool ok = localtime_r(&t, &tm) != 0;                   // the RTC's zone, as https_board.cc turns it into UTC
#endif
    if (!ok) {
        out[0] = 0;
        return;
    }
    snprintf(out, (size_t)n, "%04u/%02u/%02u %02u:%02u", (unsigned)tm.tm_year + 1900, (unsigned)tm.tm_mon + 1, (unsigned)tm.tm_mday, (unsigned)tm.tm_hour, (unsigned)tm.tm_min);
}
// each pass of the loop: the read's step on the overlay, its end
static void dl_tick(void)
{
    if (hc_dl_poll() && have_ui && nv.view == V_DOWNLOAD) {
        update_download();
    }
}

// T352: the answer of a network drive's connection test (F8 tab 5, T) comes on the screen's task, as the note of the row's key
static void update_settings(void);
static void nd_tick(void)
{
    char m[200];
    bool ok = false;
    if (hc_nd_testing() && hc_nd_poll(m, sizeof(m), &ok)) {
        hc_ui_note(m, ok ? HCT_OK : HCT_BAD);
        if (have_ui && nv.view == V_SET) {
            update_settings();
        }
    }
}

// T347 D9: F5's idle work, as the lazy reader's: one slice per pass, none while a key is near
static void dl_link_pass(int nkeys, uint32_t now, uint32_t last_key)
{
    if (nkeys || now - last_key < LAZY_QUIET_MS || (nv.view != V_DOWNLOAD && !hc_dl_web_open_now())) {   // T407: the page's rows are read too
        return;
    }
    if (hc_dl_link() && have_ui && nv.view == V_DOWNLOAD) {
        update_download();
    }
}

static void net_note(const char *s, int tone)
{
    hc_nnote_set(s, tone);
    printf("[host] %s: %s\n", nv.em_mode ? "ethernet" : "wifi", nv.nnote);        // the Ethernet page's notes say so; the rest of tab 2 and the WiFi page are the WiFi's
    hostapi_note(nv.nnote, tone == HCT_BAD);
}

static const HcRowsPlatform rows_plat = { hostapi_rest_text, net_note, APP_VERSION_STRING, APP_HOST_VERSION_STRING, hostapi_key_text, hostapi_key_unread, hostapi_pin_text };

static void update_net(void)                                // the data boxes of tab 2
{
    static HcNetTexts t;
    hc_net_texts(&t);
    put_cell(n_eth, t.eth);
    put_cell(n_ftp, t.ftp);
    put_cell(n_rest, t.rest);
    put_cell(n_wst, t.wst);
    put_cell(n_wnet, t.wnet);
    put_cell(n_wip, t.wip);
    put_cell(n_wmac, t.wmac);
}

// ---- T139 D4: the settings page (F8) ---------------------------------------------------------------------------------------
// The boot behaviour (Auto, Last, Menu; T290 D8) and the picture, in one place. Every change is written to boot.cfg at once.
#define SET_SLOTS HC_SET_TAB_ROWS_MAX                                // T328: the rows of the longest tab (the tabs share the slots)
static TrxBoxRow s_row[SET_SLOTS];
static lv_obj_t *s_cell[SET_SLOTS][3];            // T352: tab 5's rows put server, access and state in columns of their own (a row's value with tabs in it)
static int s_cell_x[3], s_cell_w[3];
static int s_vx;                                            // the value column of the rows (set by build_settings)
static lv_obj_t *s_key[SET_SLOTS];                          // T328 D5: the letter of an action row (B, P, O) in a keycap at the right of the row
static lv_obj_t *s_div;                                     // T328 D11: the divider above the actions
static TrxTabStrip s_tabs;                                  // T328 D4: F8's tab strip
static int s_pitch, s_sh, s_gap;                            // the rows' pitch, their box height, the divider's gap (set by build_settings)
static int s_pitch3, s_sh3;                                 // T327 S7: tab 3's pitch and row box height (its data box is taller than tab 2's)
static bool s_board_off;                                    // T395: tab 1's rows leave no room for the Board box (480p): the tab comes without it
static int s_pitch1, s_sh1;                                 // T53 D4: tab 1's pitch and row box height (the Board box above its rows)
static int s_pitch2, s_sh2;                                 // T360: tab 2's (its data boxes above six rows)
static int s_rows_sh;                                       // the height the row boxes have now (they are resized when tab 1 comes or goes)
static TrxHelp s_help;                                      // the info text (and the note, in its place) sits under the rows that are shown, not under all slots (T265 P4, T239.6 S9)
static void fill_snapshot(WebSnapshot *w, bool report);

// ---- T148 D7: the page "Cores and ROMs" in the settings (coremaint.cc does the reading and the removing) -----------------------
// Opens over the settings rows. LIST: one line per core, then what belongs to no core, then what is there twice; UP/DOWN scroll. DEL asks to
// delete the files that belong to no core: ASK1 lists them and asks, ASK2 asks again; only Y answers yes, RETURN and every other key is No.
enum { CMM_OFF = HCM_OFF, CMM_LIST = HCM_LIST, CMM_ASK1 = HCM_ASK1, CMM_ASK2 = HCM_ASK2 };
#define CM_ROWS_MAX 24
#define CM_ROWS (cm_rows_n)                    // layout_counts(): what the canvas height holds (22 on 960x540)
static int cm_rows_n = 1;                      // set by layout_counts() before any view is built
static lv_obj_t *cm_root, *cm_head, *cm_note, *cm_pos;
static TrxCells cm_cells[CM_ROWS_MAX];          // a line's cells (host_core_cm.h): cell 0 the name, 1-3 at their columns (trx_cells_build)
// where cell k starts, in the room of the page; 480p: the ROMs and saves columns get the room of their longest text ("ROMs 12/14", "saves 123") in pixels,
// the percentages of the larger modes put "ROMs 0/1" against "saves" there (T299 UX re-review)
#define CM_COL_X(k) (COMPACT ? 36 * CW / 100 + ((k) == 1 ? 0 : (k) == 2 ? 88 : 162) : ((k) == 1 ? 38 : (k) == 2 ? 52 : 66) * CW / 100)

static uint32_t tone_col(int t);
static const HcFlowEnv &flow_env_ref(void);
static void cm_ask(void *, const char *text, int yes, int no) { hostapi_ask(text, yes, no); }
static void update_settings(void);
static bool abort_key(void);
// S10: the scan of Cores and ROMs runs inside the key; the settings page's note (in the info area) says what it is reading, while a wizard page is up the key bar
// does (T299 round 2 item 10); the screen is drawn at every step, ESC ends it.
static bool cm_progress(void *, const char *what, int done, int total, const char *file)
{
    static uint32_t t0;
    uint32_t t = now_ms();
    if (done <= 1) {
        t0 = t;
    }
    printf("[host] cores and ROMs: %s %d of %d, %s, at +%u ms\n", what, done, total, file, (unsigned)(t - t0));
    static uint32_t drawn;
    if (done <= 1 || t - drawn >= 150 || done == total) {      // a frame costs more than a small step: drawn at most every 150 ms (the keys are looked at every step)
        char tx[96];
        snprintf(tx, sizeof(tx), "%s %d of %d (<- stops): %s", what, done, total, file);
        if (hc_wiz_is_open()) {                                 // T299 round 2: under the wizard's panel the page's note is hidden or covered: the key bar says what runs
            update_settings();
            snprintf(tx, sizeof(tx), "%s %d of %d (<- stops)", what, done, total);
            set_foot(foot_label, tx);
        } else {
            hc_ui_note(tx, HCT_HOST);
            update_settings();
        }
        trx_lv_handler();
        drawn = now_ms();
    }
    return abort_key();
}
static void cm_done(void *) { host_table_save(); }              // T419 D5
static const HcCmEnv &cm_env_ref(void)
{
    static HcCmEnv env;
    cache_clock() = now_ms;                                     // T419 D8
    env.done = cm_done;
    env.cm = host_cores();                                      // T319: the core table in front of the card
    env.fo = hostfs_fo();
    env.flow = &flow_env_ref();
    env.ask = cm_ask;
    env.ctx = 0;
    env.progress = cm_progress;
    return env;
}

// T294: the setup wizard - one panel in the content area over the live page (T299 D17: rail and header show behind it; not the key bar, which shows the wizard's keys): the title "Setup n/N - ...", the step's text with the list's position at its right (the ROM page), the page's list (rows with a selection mark, a pictogram on
// the ROM page, two columns), two foot lines and the note. Built in build_start (A_START) before the picture question's card, so the question lies over it. Every page
// change is one TrxPage on wz_root; a cursor move or a note changes the labels in place.
static WizPanel wz_o;                                          // T239.6 D19: the panel and its drawing are wizpanel.cc's (the SDK's)
static WizStyle wz_style(void)
{
    return WizStyle{ F_TITLE, COMPACT ? F_SMALL : F_TEXT, F_SMALL, C_PANEL, C_OK, C_INK, C_MUTED, C_HOST, PIC_GREEN, PIC_RED, C_WARN, C_BG, COMPACT ? 22 : 26, 34, MARK_T, MARK_BAR, COMPACT };
}
#define wz_root (wz_o.root)
#define wz_title (wz_o.title)

// T299 P6: the coach page - no backdrop: a transparent root over the screen (the live view and its key bar show through), the mark (four strips in the colour
// of the header's "host" label: the lists' selection is the accent colour, R11), the connector and the small panel. One TrxPage on the coach root per step.
static CoachObjs co_o;                                          // T239.6 D19: the coach's objects and drawing are coach.cc's, the same as the core app's
static CoachStyle co_style(void) { return CoachStyle{ F_SMALL, C_PANEL, C_OK, C_INK, C_MUTED, C_WARN, true, false }; }

// T294: a scan of the wizard (the cores' records, the ROM folders) runs inside the key: the key bar says what it reads (a coach step has no panel note, and the panel hides the
// page's note), drawn at most every 150 ms; ESC ends it. The core's note is not touched (it holds what the step before did).
static bool wz_progress(void *, const char *what, int done, int total, const char *file)
{
    static uint32_t drawn;
    uint32_t t = now_ms();
    if (done <= 1 || t - drawn >= 150 || done == total) {
        char tx[120];
        snprintf(tx, sizeof(tx), "%s %d of %d (<- stops)", what, done, total);
        set_foot(foot_label, tx);                               // the key bar, for every scan of the wizard: the panel's note lies over the list's last row on a page without foot lines
        trx_lv_handler();
        drawn = now_ms();
    }
    return abort_key();
}
// Second review nit 8: hostfs_load says -1 for "no file" and for a read that failed; a file that is there but cannot be read is -2, so page 1 says so.
// T299: every file of the setup (the flows, the tours) by its path
static int wz_file_load(void *, const char *path, char *buf, int cap)
{
    int n = hostfs_load(path, buf, cap);
    return n < 0 && hostfs_exists(path) ? -2 : n;
}
static void wz_log(const char *line) { printf("%s\n", line); }
// D7: a host item the wizard sets; the host's picture reads its stored default again (the item may be [Video] System)
static bool wz_host_set(const char *section, const char *item, const char *label)
{
    if (!hs_item_set(section, item, label)) {
        return false;
    }
    hc_picture_load_default(-1, -1);
    return true;
}
// T358 D19: the question whether the settings leave the flash
static HcMoveOffer g_move_offer;
static bool g_moveq_unsaved;                    // T358 D19: the answer is not on the drive yet (the background check of the flash holds it): move_ask_pass writes it again
static bool wz_move_offer(void *, HcMoveOffer *o)
{
    const bool ok = hs_move_ask_due() && hc_move_offer(o);
    g_move_offer = *o;
    return ok;
}
static const char *wz_move_answer(void *, bool yes)
{
    if (!yes) {
        g_moveq_unsaved = !hs_move_ask_done();
        return 0;
    }
    if (const char *b = hc_fh_blocked()) {                       // as the row in F8
        return b;
    }
    hc_ui_env().flow(hc_ui_env().ctx, HUF_MCMOVE, g_move_offer.over ? "settings+" : "settings", 0);
    return 0;
}
static const HcWizEnv &wiz_env_ref(void)
{
    static HcWizEnv env;
    env.cm = host_cores();                                      // T319: the same table as F8 > Cores and ROMs
    env.fo = hostfs_fo();
    env.load = wz_file_load;
    env.go = hc_ui_wiz_go;
    env.progress = wz_progress;
    env.log = wz_log;
    env.host_get = hs_item_get;
    env.host_set = wz_host_set;
    env.move_offer = wz_move_offer;
    env.move_answer = wz_move_answer;
    env.ctx = 0;
    return env;
}

static void build_cm(lv_obj_t *p)
{
    BSTEP {
        cm_root = trx_page_box(p, 0, 0, SW - NAV_W, CH);
        trx_lbl_hide(cm_root, true);
        trx_page_title(cm_root, CX0, COMPACT ? 8 : 14, page_title("settings/cores"));
        cm_pos = trx_page_pos(cm_root, CX0 + CW - 160, COMPACT ? 18 : 24, 160);       // "1-16 of 70", right-aligned beside the title
        trx_line1(cm_pos);
        cm_head = trx_page_line(cm_root, CX0, COMPACT ? 38 : 46, CW);
    }
    for (int i0 = 0; i0 < CM_ROWS; i0 += 4) {
        BSTEP {
            for (int i = i0; i < CM_ROWS && i < i0 + 4; i++) {
                const int cols[4] = { 0, CM_COL_X(1), CM_COL_X(2), CM_COL_X(3) };
                trx_cells_build(&cm_cells[i], cm_root, CX0, (COMPACT ? 60 : 70) + i * 20, CW, cols, 4, F_SMALL, C_INK);
            }
        }
    }
    BSTEP {
        cm_note = trx_page_line(cm_root, CX0, CH - 26, CW);
    }
}

static void cm_update(void)
{
    trx_lbl_hide(cm_root, nv.cm_mode == CMM_OFF);
    if (nv.cm_mode == CMM_OFF) {
        set_foot(foot_label, hc_foot(hc_set_foot()));     // T305: while a question stands the bar says its keys; T328: tab 1 names the colour test and the picture, tab 4 A and DEL
        return;
    }
    hc_cm_clamp_top();
    int hone;
    char h[HC_CM_LINE];
    hc_cm_head(h, sizeof(h), &hone);
    trx_question_line(cm_head, h, tone_col(hone));
    for (int i = 0; i < CM_ROWS; i++) {
        int t = HCT_INK;
        const char *l = hc_cm_line(nv.cm_top + i, &t);
        char cell[HC_CM_LINE];
        const bool tabbed = strchr(l, '\t') != 0;
        trx_cells_set(&cm_cells[i], 0, tabbed ? hc_cm_cell(l, 0, cell, sizeof(cell)) : l);
        trx_cells_color(&cm_cells[i], 0, nv.cm_top + i < hc_cm_lines() ? tone_col(t) : C_INK);
        for (int k = 0; k < 3; k++) {                   // the other cells, each at its own column (a proportional font does not line up with spaces)
            char c2[HC_CM_LINE];
            const char *c = tabbed ? hc_cm_cell(l, k + 1, c2, sizeof(c2)) : 0;
            trx_cells_set(&cm_cells[i], k + 1, c ? c : "");
            trx_cells_color(&cm_cells[i], k + 1, nv.cm_top + i < hc_cm_lines() ? tone_col(t) : C_INK);
        }
    }
    char pos[24];
    hc_cm_pos(pos, sizeof(pos), nv.cm_top, CM_ROWS);
    trx_lbl_set(cm_pos, pos);
    int mt;
    const char *m = hc_cm_msg(&mt);
    trx_lbl_set(cm_note, nv.cm_mode == CMM_LIST ? m : "");
    trx_lbl_col(cm_note, tone_col(mt));
    set_foot(foot_label, hc_cm_foot());
}

// ---- T184 D3: the WiFi page of the settings (F8) ------------------------------------------------------------------------------
// Opens over the settings rows (like Cores and ROMs): the state of the WiFi, then Use DHCP and the four static addresses as rows you change; the
// access point list, the manual entry, the last access point, disconnect and forget are its keys (foot_wm). Every change is written to the WiFi store.
static void build_wm(lv_obj_t *p)
{
    int y0 = COMPACT ? 62 : 74, ph = trx_kvp_h(3);
    int sh = COMPACT ? 24 : 26, sp = sh + 3, y2 = y0 + ph + (COMPACT ? 6 : 8);
    int nw = 200, sx = 14 + nw + 10;
    BSTEP {
        wm_root = trx_page_box(p, 0, 0, SW - NAV_W, CH);
        trx_lbl_hide(wm_root, true);
        trx_page_title(wm_root, CX0, COMPACT ? 8 : 14, page_title("settings/wifi"));
        sub1(wm_root, "Set here, saved at once. The cores show the WiFi and switch it on and off.", "Set here. The cores show it and switch it on and off.");
        const char *lab[3] = { item_title("settings/wifi", "state"), item_title("settings/wifi", "net"), item_title("settings/wifi", "addr") };
        lv_obj_t *v[3];
        trx_kvp(wm_root, CX0, y0, CW, 3, lab, 0, v);
        wm_a = v[0]; wm_b = v[1]; wm_c = v[2];
    }
    for (int i = 0; i < NS_N; i++) {
        BSTEP {
            trx_brow(wm_root, CX0, y2 + i * sp, CW, sh, COMPACT ? 2 : 3, nw, sx, CW - sx - 16, hc_wifi_net_set_name(i), false, &wm_row[i]);
        }
    }
    BSTEP {
        wm_note = trx_page_line(wm_root, CX0, CH - (COMPACT ? 20 : 24), CW);
    }
}

static void wm_update(void)
{
    trx_lbl_hide(wm_root, !nv.wm_mode);
    if (!nv.wm_mode) {
        return;
    }
    static HcWifiTexts t;
    hc_wifi_texts(&t);
    put_cell(wm_a, t.a);
    put_cell(wm_b, t.b);
    put_cell(wm_c, t.c);
    for (int i = 0; i < NS_N; i++) {
        put_cell(wm_row[i].val, t.val[i]);
        trx_lbl_col(wm_row[i].name, t.name_dim[i] ? C_MUTED : C_INK);
        trx_brow_select(&wm_row[i], i == nv.nsel);
    }
    put_cell(wm_note, t.note);
    set_foot(foot_label, foot_wm);
}

// ---- T328 D13: the Ethernet page of the settings (F8 tab 2 > Ethernet) -----------------------------------------------------------------------------
// The WiFi page's shape on the cable's store: the state (Status, Active IP address, Interface MAC), then Use DHCP and the four static addresses as rows you change (the same flow
// as the WiFi page's, host_core_flow_wifi.cc, on the store "Ethernet Settings"). Every change is written to the store and applied to the running interface (hosteth.h).
static void build_em(lv_obj_t *p)
{
    int y0 = COMPACT ? 62 : 74, ph = trx_kvp_h(3);
    int sh = COMPACT ? 24 : 26, sp = sh + 3, y2 = y0 + ph + (COMPACT ? 6 : 8);
    int nw = 200, sx = 14 + nw + 10;
    BSTEP {
        em_root = trx_page_box(p, 0, 0, SW - NAV_W, CH);
        trx_lbl_hide(em_root, true);
        trx_page_title(em_root, CX0, COMPACT ? 8 : 14, page_title("settings/eth"));
        sub1(em_root, "Set here, saved at once and applied to the running interface.", "Set here, saved at once.");
        const char *lab[3] = { item_title("settings/eth", "state"), item_title("settings/eth", "addr"), item_title("settings/eth", "mac") };
        lv_obj_t *v[3];
        trx_kvp(em_root, CX0, y0, CW, 3, lab, 0, v);
        em_a = v[0]; em_b = v[1]; em_c = v[2];
    }
    for (int i = 0; i < EN_N; i++) {
        BSTEP {
            trx_brow(em_root, CX0, y2 + i * sp, CW, sh, COMPACT ? 2 : 3, nw, sx, CW - sx - 16, hc_eth_set_name(i), false, &em_row[i]);
        }
    }
    BSTEP {
        em_note = trx_page_line(em_root, CX0, CH - (COMPACT ? 20 : 24), CW);
    }
}

static void em_update(void)
{
    trx_lbl_hide(em_root, !nv.em_mode);
    if (!nv.em_mode) {
        return;
    }
    static HcEthTexts t;
    hc_eth_texts(&t);
    put_cell(em_a, t.a);
    put_cell(em_b, t.b);
    put_cell(em_c, t.c);
    for (int i = 0; i < EN_N; i++) {
        put_cell(em_row[i].val, t.val[i]);
        trx_lbl_col(em_row[i].name, t.name_dim[i] ? C_MUTED : C_INK);
        trx_brow_select(&em_row[i], i == nv.nsel);
    }
    put_cell(em_note, t.note);
    set_foot(foot_label, hc_foot(HCF_ET));
}

// ---- T187 D5: the Picture page of the settings (F8 > Picture, the V key) ----------------------------------------------------------------------
// The modes the screen names, one row each (Auto first): name, refresh, and at the end the tags "now" / "native". The same rows, texts, cursor and keys as the core's
// page (picmodes.cc). Browsing applies nothing; RETURN uses the mode under the cursor and the 8-second question comes up (pq_*).
#define PM_ROWS (1 + VID_HDMI_COUNT)
static_assert(PM_ROWS <= TRX_PICKPAGE_MAX, "the Picture page component holds a row for Auto and each HDMI mode");
static TrxPickPage pm;                                 // drawn by the SDK's pick page (app/view/trxpick.h)
#define pm_root (pm.root)
#define pm_info (pm.info)
#define pm_note (pm.note)
#define pm_box (pm.box)

static void build_pm(lv_obj_t *p)
{
    const TrxPickPageGeo g = { CX0, CW, SW - NAV_W, CH, CH - 26 };     // the note stands where the settings rows put theirs
    BSTEP {
        trx_pickpage_build_head(&pm, p, g, "Settings > Picture");
    }
    for (int i = 0; i < PM_ROWS; i++) {
        BSTEP {
            trx_pickpage_build_row(&pm, i, g);
        }
    }
    BSTEP {
        trx_pickpage_build_foot(&pm, g);
    }
}

static void pm_update(void)
{
    trx_pickpage_show(&pm, nv.pm_mode);
    if (!nv.pm_mode) {
        return;
    }
    const PicPage &pp = hc_ui_pm();
    char s[160], hz[24] = "", tag[24] = "";
    picmodes_info(&pp.pm, s, sizeof(s));
    trx_pickpage_info(&pm, s);
    for (int i = 0; i < PM_ROWS; i++) {
        const bool on = i < pp.pm.n;
        if (on) {
            picmodes_refresh_text(&pp.pm, i, hz, sizeof(hz));
            picmodes_tag_text(&pp.pm, i, tag, sizeof(tag));
        }
        trx_pickpage_row(&pm, i, on, on ? pp.pm.row[i].name : "", hz, tag, i == pp.sel);
    }
    trx_pickpage_note(&pm, nv.note, note_color());
    set_foot(foot_label, hv_state()->pending ? picmodes_confirm_keys() : foot_pm);       // T187 D9: while the question is up the bar says its keys
}

// the label's y inside a row box of height sh: in the box's content area, inside its 1 px border (LVGL adds the border to a child's position); where the inner height is below the line (480p, T305) the label starts 1 px up
static int row_ty(int sh)
{
    const int lh = lv_font_get_line_height(F_TEXT);
    return sh - 2 < lh ? (sh - 2 - lh) / 2 : (sh - lh) / 2;
}

static void build_settings(void)
{
    lv_obj_t *p = bview(V_SET);
    int pitch = COMPACT ? 29 : 34, sh = COMPACT ? 26 : 30;
    const int y0 = set_y0(), gap = COMPACT ? 8 : 12, dh = set_data_h();
    int nw = 290, vx = 330;
    {                                               // S9 (R1, R2): twelve rows and the divider's gap (T328 D4; tab 1 has more, its own pitch below) and the info area (four lines, the longest text at 480p; the note takes its place) fit the page;
                                                    // tab 2 has a pitch of its own below; the rows give, the page does not scroll
        int help_h = 4 * lv_font_get_line_height(F_SMALL) + 4, avail = CH - 4 - y0 - help_h;
        const int lh = lv_font_get_line_height(F_TEXT);
        int fit = pitch;
        if (HC_SET_OTHER_ROWS * pitch + gap > avail) {
            fit = (avail - gap) / HC_SET_OTHER_ROWS;
        }
        if (fit < pitch) {
            pitch = fit < lh + 1 ? lh + 1 : fit;        // a box of the row text's whole line and a gap of 1; a canvas this small is not a mode the host has
            sh = pitch - 3 < lh ? pitch - 1 : pitch - 3; // the box holds the whole line (descenders too): the gap gives
        }
        // T360: tab 2 has the data boxes above its rows and a pitch of its own, the largest that fits
        int k2[HC_SET_KINDS_CAP];
        const int n2 = hc_set_kinds_of_tab(1, k2);
        s_pitch2 = pitch;
        s_sh2 = sh;
        if (n2 && dh + n2 * pitch > avail) {
            const int f2 = (avail - dh) / n2;
            s_pitch2 = f2 < lh + 1 ? lh + 1 : f2;
            s_sh2 = s_pitch2 - 3 < lh ? s_pitch2 - 1 : s_pitch2 - 3;
        }
        // T53 D4: tab 1 has the Board box above its rows. The box costs the other tabs nothing; tab 1 takes a pitch of its own, the largest that fits its rows (T395: sixteen)
        int k1[HC_SET_KINDS_CAP];
        const int n1 = hc_set_kinds_of_tab(0, k1);
        s_pitch1 = pitch;
        s_sh1 = sh;
        if (n1 && board_data_h() + n1 * pitch + gap > avail) {
            const int f1 = (avail - board_data_h() - gap) / n1;
            s_pitch1 = f1 < lh + 1 ? lh + 1 : f1;
            s_sh1 = s_pitch1 - 3 < lh ? s_pitch1 - 1 : s_pitch1 - 3;
        }
        // T395: where the box and the rows at their smallest leave the help less than two lines, tab 1 comes without the box: the help says what a row does, the box is information
        s_board_off = n1 && y0 + board_data_h() + n1 * s_pitch1 + gap + 2 * lv_font_get_line_height(F_SMALL) > CH - 4;
        if (s_board_off) {
            s_pitch1 = pitch;
            s_sh1 = sh;
            if (n1 * pitch + gap > avail) {
                const int f1 = (avail - gap) / n1;
                s_pitch1 = f1 < lh + 1 ? lh + 1 : f1;
                s_sh1 = s_pitch1 - 3 < lh ? s_pitch1 - 1 : s_pitch1 - 3;
            }
        }
        // T327 S7: tab 3 has its data box above its rows: its rows take a pitch of their own when they need less (the boxes keep their height while a gap of 2 is left)
        int k3[HC_SET_KINDS_CAP], n3 = hc_set_kinds_of_tab(2, k3), p3 = pitch;
        s_sh3 = sh;
        {                                           // T327 Q10: the rows with the core copy shown (the most the page lays out), whether or not the drive has one
            bool has = false;
            for (int i = 0; i < n3; i++) {
                has = has || k3[i] == SK_DELCOPY;
            }
            n3 += has ? 0 : 1;
        }
        if (fh_data_h() + n3 * pitch + gap > avail && n3) {
            p3 = (avail - fh_data_h() - gap) / n3;
            if (p3 < sh + 2) {                      // T358: eight rows at 480p: the boxes give too, so that the help keeps its lines
                p3 = p3 < lh + 1 ? lh + 1 : p3;
                s_sh3 = p3 - 3 < lh ? p3 - 1 : p3 - 3;
            }
        }
        s_pitch3 = p3;
    }
    s_pitch = pitch;
    s_sh = sh;
    s_gap = gap;
    if (COMPACT) {                                  // the label column is the width of the longest label (measured, as the File Browser's keys), the value takes the rest
        int lw = 0;
        for (int sk = 0; sk < SK_COUNT; sk++) {
            const char *nm = hc_set_name(sk);
            lv_point_t sz;
            lv_text_get_size(&sz, nm, F_TEXT, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
            lw = sz.x > lw ? sz.x : lw;
        }
        nw = lw + 4;
        vx = 14 + nw + 12;
    }
    s_vx = vx;
    BSTEP {
        const char *titles[HC_SET_TABS];
        for (int t = 0; t < HC_SET_TABS; t++) {
            titles[t] = hc_set_tab_title(t);
        }
        trx_tabstrip_build(p, CX0, set_top(), titles, HC_SET_TABS, nv.stab, &s_tabs, CW);       // D4, D7: the strip names the tab, no title or line under it
    }
    build_net_data(p);
    build_fh_data(p);
    build_board_data(p);
    // The labels sit in the box's content area, inside its 1 px border (LVGL adds the border to a child's position) and the box cuts them at its outer edge:
    // where the inner height is below the line (480p, T305) the label starts 1 px up, on the border, and fills the box; otherwise it is placed
    // as before (720p, 1080p unchanged).
    const int lh = lv_font_get_line_height(F_TEXT);
    const int ty = row_ty(sh);
    s_rows_sh = sh;
    {                                               // the columns of a network drive's row, right of its type: server (the rest), access, state (the widest each can say)
        lv_point_t a, b, c;
        lv_text_get_size(&a, "SMB", F_TEXT, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
        lv_text_get_size(&b, COMPACT ? "rw" : "read-write", F_TEXT, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);   // 480p and 576p: ro / rw, the columns would meet
        lv_text_get_size(&c, "Offline", F_TEXT, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
        const int vw = CW - vx - 20, gp = COMPACT ? 6 : 12;                 // 480p: the server's address is the one that needs the room
        s_cell_w[2] = c.x + 2;
        s_cell_w[1] = b.x + 2;
        s_cell_x[2] = vx + vw - s_cell_w[2];
        s_cell_x[1] = s_cell_x[2] - gp - s_cell_w[1];
        s_cell_x[0] = vx + a.x + gp + 6;
        s_cell_w[0] = s_cell_x[1] - gp - s_cell_x[0];
        s_cell_w[0] = s_cell_w[0] < 40 ? 40 : s_cell_w[0];
    }
    for (int i = 0; i < SET_SLOTS; i++) {
        BSTEP {
            trx_brow(p, CX0, y0 + i * pitch, CW, sh, ty, nw, vx, CW - vx - 20, "", true, &s_row[i]);   // the strips first: the labels draw over the frame, so its bottom bar hides no descender (480p "Power cycle")
            s_key[i] = trx_row_keycap(s_row[i].box, CW, sh, 'B');
            trx_lbl_hide(s_key[i], true);
            for (int c = 0; c < 3; c++) {
                s_cell[i][c] = trx_lbl_fit(trx_txt(s_row[i].box, s_cell_x[c], ty, "", F_TEXT, C_INK, s_cell_w[c]), s_cell_w[c]);
                trx_lbl_hide(s_cell[i][c], true);
            }
        }
    }
    BSTEP {
        s_div = trx_divider(p, CX0, y0, CW);
        trx_lbl_hide(s_div, true);
        trx_help(p, CX0, CW, y0 + 4, pitch, y0 + SET_SLOTS * pitch + 4, &s_help);      // S9: the note is shown in the info area, in place of the info text
    }
    build_cm(p);
    build_wm(p);
    build_em(p);
    build_pm(p);
}

static void strip_hide(bool h)
{
    for (int k = 0; k < HC_SET_TABS; k++) {
        trx_lbl_hide(s_tabs.tab[k], h);
    }
}

// T53 D4: the row boxes at height sh (tab 1 has a lower one than the other tabs): the box, its selection strips (the bottom one stands at sh - 2, as trx_marks_build puts it),
// the keycap and the labels follow
static void rows_resize(int sh)
{
    if (sh == s_rows_sh) {
        return;
    }
    s_rows_sh = sh;
    const int ty = row_ty(sh), ch = sh - 8 < 14 ? sh - 4 : sh - 8;
    for (int i = 0; i < SET_SLOTS; i++) {
        lv_obj_set_height(s_row[i].box, sh);
        lv_obj_set_y(s_row[i].mk[1], sh - 2);
        lv_obj_set_height(s_row[i].mk[2], sh);
        lv_obj_set_height(s_row[i].mk[3], sh);
        lv_obj_set_height(s_key[i], ch);
        lv_obj_set_y(s_key[i], (sh - ch) / 2 - 1);
        lv_obj_set_y(s_row[i].name, ty);
        lv_obj_set_y(s_row[i].val, ty);
        for (int c = 0; c < 3; c++) {
            lv_obj_set_y(s_cell[i][c], ty);
        }
    }
}

static void update_settings(void)
{
    EN(A_SET);
    cm_update();
    if (nv.cm_mode != CMM_OFF) {
        strip_hide(true);
        return;
    }
    wm_update();
    em_update();
    pm_update();
    if (nv.wm_mode || nv.em_mode || nv.pm_mode) {
        strip_hide(true);                                        // a page over the tab: the strip is not part of it (a tab that was drawn again after the page would stand over it)
        return;
    }
    trx_tabstrip_set(&s_tabs, nv.stab);
    strip_hide(false);
    const bool data = hc_set_tab_has_data(nv.stab), tab1 = data && nv.stab == 0, board = tab1 && !s_board_off, net = data && nv.stab == 1, fh = data && nv.stab == 2;
    trx_lbl_hide(b_box, !board);
    trx_lbl_hide(n_box1, !net);
    trx_lbl_hide(n_box2, !net);
    trx_lbl_hide(f_box, !fh);
    if (board) {
        update_board();
    }
    if (net) {
        update_net();
    }
    if (fh) {
        update_fh();
    }
    int k[HC_SET_KINDS_CAP], n = hc_set_kinds(k);
    hc_nav_clamp_ssel(n);
    const int pitch = fh ? s_pitch3 : tab1 ? s_pitch1 : net ? s_pitch2 : s_pitch;
    rows_resize(fh ? s_sh3 : tab1 ? s_sh1 : net ? s_sh2 : s_sh);
    const int div = hc_set_divider(nv.stab), ybase = set_y0() + (board ? board_data_h() : net ? set_data_h() : fh ? fh_data_h() : 0);
    const char *help = "";
    for (int i = 0; i < SET_SLOTS; i++) {
        trx_lbl_hide(s_row[i].box, i >= n);
        if (i >= n) {
            continue;
        }
        const int y = ybase + i * pitch + (div >= 0 && i >= div ? s_gap : 0);       // D11: the actions stand below the divider
        if (lv_obj_get_y(s_row[i].box) != y) {
            lv_obj_set_y(s_row[i].box, y);
        }
        char v[64];
        const char *name = "";
        const char *row_help = "";
        hc_set_row_text(k[i], name, v, row_help, i == nv.ssel);
        if (i == nv.ssel) {
            help = row_help;
        }
        trx_lbl_set(s_row[i].name, name);
        {                                                           // a value with tabs: the first cell is the value, the others stand in their columns
            char *cell[4] = { v, 0, 0, 0 };
            int nc = 1;
            for (char *q = v; *q && nc < 4; q++) {
                if (*q == '\t') {
                    *q = 0;
                    cell[nc++] = q + 1;
                }
            }
            int x = s_vx, room = CW - s_vx - 20;
            if (k[i] == SK_WEBKEY && trx_text_w(cell[0], F_TEXT) + 4 > room) {      // T360 D17: the key is shown in full: where the column is too narrow (480p, 576p) it starts right of the row's name
                x = 14 + trx_text_w(name, F_TEXT) + 10;
                room = CW - x - 6;
            }
            const lv_font_t *vf = F_TEXT;
            if (k[i] == SK_WEBKEY && trx_text_w(cell[0], vf) + 4 > room) {          // T360 D18: still too wide (which letters a key has decides): the small font, then the one whose 40 characters always fit (320 px)
                vf = trx_text_w(cell[0], F_SMALL) + 4 > room ? &lv_font_unscii_8 : F_SMALL;
            }
            const int vy = lv_obj_get_style_y(s_row[i].name, LV_PART_MAIN) + (lv_font_get_line_height(F_TEXT) - lv_font_get_line_height(vf)) / 2;
            if (lv_obj_get_style_text_font(s_row[i].val, LV_PART_MAIN) != vf) {
                lv_obj_set_style_text_font(s_row[i].val, vf, LV_PART_MAIN);
                lv_obj_set_height(s_row[i].val, lv_font_get_line_height(vf));
                lv_label_set_text(s_row[i].val, "");                               // the same text gets its width anew
            }
            if (lv_obj_get_style_y(s_row[i].val, LV_PART_MAIN) != vy) {
                lv_obj_set_y(s_row[i].val, vy);
            }
            if (lv_obj_get_style_x(s_row[i].val, LV_PART_MAIN) != x) {
                lv_obj_set_x(s_row[i].val, x);
                lv_obj_set_user_data(s_row[i].val, (void *)(intptr_t)room);
            }
            trx_lbl_set(s_row[i].val, cell[0]);
            for (int c = 0; c < 3; c++) {
                trx_lbl_hide(s_cell[i][c], c + 1 >= nc);
                if (c + 1 < nc) {
                    const char *tx = cell[c + 1];
                    trx_lbl_set(s_cell[i][c], COMPACT && c == 1 ? (tx[4] == '-' ? "rw" : "ro") : tx);
                }
            }
        }
        trx_brow_select(&s_row[i], i == nv.ssel);
        const char letter = hc_set_letter(k[i]);                  // D5: B, P and O
        trx_lbl_hide(s_key[i], !letter);
        if (letter) {
            const char ls[2] = { letter, 0 };
            lv_label_set_text(lv_obj_get_child(s_key[i], 0), ls);
        }
    }
    const int ydiv = ybase + div * pitch + s_gap / 2 - 1;
    trx_lbl_hide(s_div, div < 0);
    if (div >= 0 && lv_obj_get_y(s_div) != ydiv) {
        lv_obj_set_y(s_div, ydiv);
    }
    const int yh = ybase + n * pitch + (div >= 0 ? s_gap : 0) + (COMPACT && board ? 0 : 4);   // the info line stays under the list (D6); T385: tab 1 compact keeps three help lines on the page
    if (s_help.y != yh) {
        s_help.y = yh;
        lv_obj_set_y(s_help.help, yh);
        lv_obj_set_y(s_help.note, yh);
    }
    trx_lbl_set(s_help.help, nv.note[0] ? "" : help);
    trx_question_line(s_help.note, nv.note, note_color());      // F8 power question, or a message
}

// The menu canvas (SW x SH, laid out for 540 lines) in the mode that is up: a whole factor only, max(1, active height / 540), centred in the
// active area, the rest black; a canvas larger than the frame starts at 0 and is cut by it (the core app's Video::place_menu does the same). The
// pixel layer scales to this size (PX_OSIZE).
static bool ui_built;                                  // build_ui() and build_start() ran: the widgets exist
static void build_ui(void);
static void build_start(void);
static void areas_forget(void);
static void build_rest_all(void);
static void buffers_mode(bool single);
static void overlay_state_forget(void);             // what the overlay panels remember of what they show (below, after their statics)

// How many rows each list holds on the canvas that is up (the full canvas: 9 menu rows, 5 editor rows, 12 browser rows, 18 list rows; the compact layout
// takes what its height holds, from the same positions the builders use).
static void layout_counts(void)
{
    hc_rows_set_compact(COMPACT);
    // T209 D8: the editor holds what fits between its panel and its note, at the pitch of the boot menu's old row.
    // T209 D6: the boot menu keeps its full-size logo (LROW_H high, LROW_P pitch); both canvases hold what fits between the list's top and its detail line - the row count gives, not the logo.
    int m = (CH - 26 - 6 - MENU_ROW0 + 2) / LROW_P;      // down to the status line at CH - 26
    mrows_full = m < 1 ? 1 : (m > MROWS_MAX ? MROWS_MAX : m);
    mrows_n = mrows_full;
    int e = (CH - 26 - ((COMPACT ? 64 : 74) + ED_PN_H + 12) + 4) / EROW_P;
    erows_n = e < 1 ? 1 : (e > MROWS_MAX ? MROWS_MAX : e);
    if (!COMPACT) {
        brows_n = trx_browse_rows(CH, false);              // T223 R2: the panel ends above the note line; the last row sits inside it
        cm_rows_n = (CH - 26 - 6 - 70 + 2) / 20;
        hc_nav_geometry(mrows_n, brows_n, cm_rows_n, erows_n);
        return;
    }
    brows_n = trx_browse_rows(CH, true);                 // the panel's height less its first row's offset
    cm_rows_n = (CH - 26 - 6 - 60 + 2) / 20;
    cm_rows_n = cm_rows_n < 1 ? 1 : (cm_rows_n > CM_ROWS_MAX ? CM_ROWS_MAX : cm_rows_n);
    hc_nav_geometry(mrows_n, brows_n, cm_rows_n, erows_n);
}

// The canvas changed (a mode below 960 wide, or back): the view, the port and the display take it; the widgets of the first frame are built again for it at once, the areas are built
// again by the build passes (all at once when lazy_build is off; areas_forget), all drawn at the next render. The state of the pages (selection, windows, notes) is kept; the widgets are not.
// `show` false (T391 D1): only the shell; the caller calls show_view() itself.
static void show_view(View v);
static void host_rebuild(bool show);
static void pq_update(void);
static bool apps_dirty;                                // T324: the application's screen is to be drawn again
static void canvas_apply(const TrxCanvas &c, bool show)
{
    if (c.w == trx_canvas_w() && c.h == trx_canvas_h()) {
        return;
    }
    trx_canvas_set(c.w, c.h);
    trx_lv_set_canvas(c.w, c.h);
    layout_counts();
    if (have_ui && trx_splash_up()) {
        trx_splash_relayout(trx_overlay());          // the start-up splash is up while the mode is found: drawn again for the canvas
    }
    if (!have_ui || !ui_built) {
        return;
    }
    if (apps_scr) {
        ui_menu_visible(false);                      // T324: drawn again for the canvas; the host's widgets when the application's screen goes
        apps_dirty = true;
        return;
    }
    host_rebuild(show);
}

// Every widget of the host's screen anew, on the canvas that is up.
static void host_rebuild(bool show)
{
    buffers_mode(true);
    snap_shown = false;                              // a saved picture of the other canvas is not on the layer any more
    lv_obj_clean(scr);                               // the pages, the overlay container and its panels
    memset(mrow, 0, sizeof(mrow));
    memset(erow, 0, sizeof(erow));
    areas_forget();                                  // T229: an area that is not built again yet has no widgets (its pointers would dangle)
    chips_sig[0] = 0;
    bw.keys_mode = -1;
    overlay_state_forget();
    build_ui();
    if (!lazy_build) {
        build_rest_all();
    }
    if (show) {
        show_view(cur_view());                             // build_ui() makes every view's container hidden: without this the page in view (and its message line) stays blank
        if (hv_state()->pending) {                         // T324 D10: the question about the picture and the config list lay over the view: drawn again
            pq_update();
        }
        if (hc_cfgov_is_open()) {
            hc_ui_cfgov_draw(true);
        }
    }
    need_full = true;
}

// The menu canvas (trxcanvas.h) in the mode that is up: 960 x 540 at a whole factor, max(1, active height / 540), or the mode's own size below 960 wide,
// centred in the active area, the rest black (the core app's Video::place_menu does the same). The pixel layer scales to this size (PX_OSIZE).
static void menu_place(bool show = true)
{
    int fw = 0, fh = 0;
    video_active_size(hc_picture_hdmi() < 0 ? VID_HDMI_1080P : hc_picture_hdmi(), hc_picture_sys(), &fw, &fh);
    if (fw <= 0 || fh <= 0) {
        video_active_size(VID_HDMI_1080P, hc_picture_sys(), &fw, &fh);
    }
    TrxCanvas c = trx_canvas_for(fw, fh);
    canvas_apply(c, show);
    trx_lv_set_place(c.x0, c.y0, c.w * c.factor, c.h * c.factor);
}

// T164 WP17: the picture the host runs follows hostvideo.cc. hc_picture_sys() / hc_picture_hdmi() mirror what is up.
static void picture_sync(bool show = true)
{
    hc_picture_sync();
    menu_place(show);
}

// The V key's work, shared with the settings page and the web page: `hdmi` (-1 = from the screen) is asked of the screen's list and put up; with
// the mode-request gateware the choice waits for a key (Q7), without it it is stored at once.
static int pic_shown = -1;          // the second the question shows (picture_tick)

// T164 Q7 (amended 2026-11-04): the picture question is a box in the middle of the screen: the picture, the seconds left and, after a blank line, its key
// (T152 D10). It is up as long as a change waits (hv_state()->pending) and goes with the key, the revert or a new question.
static TrxQBox pq;
#define pq_root (pq.root)
#define pq_title (pq.title)
#define pq_l0 (pq.l0)
#define pq_l1 (pq.l1)
#define pq_key (pq.keys)
static void pq_hide(void)
{
    if (trx_qbox_up(&pq)) {
        trx_qbox_hide(&pq);
        trx_lv_handler();
    }
}
static void pq_update(void)
{
    if (!hv_state()->pending) {
        pq_hide();
        return;
    }
    EN(A_ASK);
    if (!pq.root) {
        return;
    }
    char now[64], prev[64], body[240], l0[96], l1[96], keys[96];
    const HvState *hs = hv_state();
    picmodes_mode_text(hs->mask, hs->def_sys, hc_picture_hdmi(), now, sizeof(now));
    picmodes_mode_text(hs->mask, hs->def_sys, hs->prev_hdmi, prev, sizeof(prev));
    picmodes_confirm(hv_seconds_left(), now, prev, body, sizeof(body));     // T187 D5: the text both apps show; its lines: the mode, the seconds, a blank, the keys
    const char *p1 = strchr(body, '\n');
    const char *p2 = p1 ? strchr(p1 + 1, '\n') : 0;
    {   // no "%.*s": the RISC-V image's printf (small_printf.cc) reads the length as the string's address; the lines are cut by hand
        size_t n0 = p1 ? (size_t)(p1 - body) : 0, n1 = p2 ? (size_t)(p2 - p1 - 1) : 0;
        n0 = n0 < sizeof(l0) - 1 ? n0 : sizeof(l0) - 1;
        n1 = n1 < sizeof(l1) - 1 ? n1 : sizeof(l1) - 1;
        memcpy(l0, body, n0);
        l0[n0] = 0;
        if (n1) {
            memcpy(l1, p1 + 1, n1);
        }
        l1[n1] = 0;
    }
    snprintf(keys, sizeof(keys), "%s", p2 && p2[1] == '\n' ? p2 + 2 : "");
    trx_qbox_show(&pq, SW, SH, "Keep this picture?", l0, l1, keys);
    trx_lv_handler();
}
// T391 D1: the question is on the screen before the page of a new canvas is built (that takes seconds). Keys from before it are dropped (any key
// but LEFT keeps the mode); the Confirm time (T395 D5) starts when it stands, and again after the page, in which time no key was read.
static void picture_ask(void)
{
    if (have_ui) {
        EN(A_ASK);
        while (host_getch_nowait() >= 0) {
        }
        hv_confirm_start();
        pic_shown = hv_seconds_left();
        pq_update();
        lv_refr_now(NULL);
        printf("[host] picture question drawn\n");
        show_view(cur_view());
        printf("[host] page behind the question built\n");
    }
    hv_confirm_start();
}
static bool picture_set(int hdmi, const char *how)
{
    char why[64];
    char m[112];
    if (!hc_picture_set(hdmi, why, sizeof(why))) {
        snprintf(m, sizeof(m), "Picture not changed: %s", why);
        set_note(m, HCT_BAD);
        need_full = true;
        return false;
    }
    const bool ask = hv_state()->pending;
    picture_sync(!ask);                      // T391 D1: with a question the page waits, only the shell is built
    video_current = video_pack(hc_picture_sys(), hc_picture_hdmi());
    if (ask) {
        snprintf(m, sizeof(m), "Picture: %s", video_hdmi_name(hc_picture_hdmi()));
    } else {
        snprintf(m, sizeof(m), "Picture: %s (%s)", video_hdmi_name(hc_picture_hdmi()), how);
        pq_hide();
    }
    set_note(m, HCT_HOST);
    need_full = true;
    if (ask) {
        picture_ask();
    }
    return true;
}

// The loop's side of the picture: Q7's settle timer and the hot-plug follow (D11b).
// A picture event (the loop's tick, or a key: HV_REVERTED): the mirror follows, the question's box goes, the note says what came up.
static void picture_event(HvEvent e)
{
    picture_sync();
    char m[112];
    if (e == HV_FOLLOWED || e == HV_REVERTED) {
        pq_hide();
    }
    if (e == HV_FOLLOWED) {
        video_current = video_pack(hc_picture_sys(), hc_picture_hdmi());
        snprintf(m, sizeof(m), "The screen changed: Picture %s", video_hdmi_name(hc_picture_hdmi()));
        set_note(m, HCT_HOST);
        need_full = true;
    } else if (e == HV_REVERTED) {
        video_current = video_pack(hc_picture_sys(), hc_picture_hdmi());
        picmodes_back_text(video_hdmi_name(hc_picture_hdmi()), m, sizeof(m));
        set_note(m, HCT_HOST);
        need_full = true;
    } else if (e == HV_CONFIRM_TICK) {
        int left = hv_seconds_left();
        if (left != pic_shown) {
            pic_shown = left;
            pq_update();
        }
    }
    if (nv.pm_mode && (e == HV_FOLLOWED || e == HV_REVERTED)) {
        hc_ui_pm_refresh(e == HV_REVERTED || e == HV_FOLLOWED);     // the page follows: a hot-plug list, or the old mode back; the cursor keeps its mode by name
        need_full = true;
    }
}
static void ue_picture_event(void *, int ev) { picture_event((HvEvent)ev); }

static void picture_tick(void)
{
    HvEvent e = hc_picture_tick();
    if (e != HV_NONE) {
        picture_event(e);
    }
}

static void go(View v);

// ---- T139 D3: rename an entry ---------------------------------------------------------------------------------------------
static TrxEntry rn;                                           // drawn by the SDK's text entry (app/view/trxpick.h)
#define rn_root (rn.root)
static char rn_for_path[sizeof(((BootEntry *)0)->path)];      // the entry being renamed, for the service's entry modal

static void build_rename(void)
{
    BSTEP {
        trx_entry_build(&rn, true, "RETURN saves  <- cancels  LEFT/RIGHT move  INS blank", NAV_W, SW - NAV_W);   // the content column: the rail and the info box stay visible
    }
}

// The modal itself is the core's (host_core_ui.cc, RenameJob); this draws its page.
static void rename_set(const HcRenamePage &p)
{
    EN(A_RENAME);
    trx_entry_head(&rn, p.head, 0, 0);
    hostapi_entry(p.head, rn_for_path, p.typed, p.msg[0] ? p.msg : "RETURN saves  <- cancels  LEFT/RIGHT move  INS blank");   // a refusal ("A config of that name exists.") shows on the page too
    trx_entry_input(&rn, p.typed, p.cur);
    trx_entry_msg(&rn, p.msg);
}
static void rn_draw(void *, const HcRenamePage &p, bool first)
{
    if (first) {
        set_foot(foot_label, "RETURN saves    <- cancels");   // the keys of the page below are text now
        lv_obj_move_foreground(rn_root);             // a config's name or a setting's text is typed while the config or settings overlay is up: the entry stands on it, not behind it
        {
            TrxPage page(rn_root);
            trx_entry_head(&rn, 0, p.sub, 0);
            snprintf(rn_for_path, sizeof(rn_for_path), "%s", p.sub);
            rename_set(p);
        }
        trx_lv_handler();
    } else {
        rename_set(p);
        trx_lv_handler();
    }
}
static void rn_end(void *)
{
    trx_page_hide(rn_root);
    need_full = true;                                // the page and its foot again (T389 D9)
    trx_lv_handler();
    hostapi_entry_end();
}
static void rn_history(void *, const char *text) { hostapi_history(text); }
static const HcRenameEnv rename_env = { rn_draw, rn_end, rn_history, 0 };

// ---- T184: the WiFi flows of the network page ---------------------------------------------------------------------------------
// Two panels over the screen, both built once: a pick list (the access points, the authentication) and an entry field (SSID, password, the static
// addresses). Modal like rename_flow: each returns when the person has chosen or cancelled. A password is masked, and its buffer is wiped after use.
#define WL_MAX TRX_PICK_MAX
static TrxPickList wl;                                // the access point list, the config overlay and the entry: the SDK's pick list and text entry (app/view/trxpick.h)
static TrxCfgOv oc;
static TrxEntry we;
#define OC_MAX TRX_CFGOV_MAX
static_assert(HC_CFGOV_ROWS == TRX_CFGOV_MAX, "the overlay holds the rows the config overlay of the core lists");
#define wl_root (wl.root)
#define wl_rows (wl.rows)
#define oc_root (oc.root)
#define oc_panel (oc.panel)
#define oc_title (oc.title)
#define oc_msg (oc.msg)
#define oc_a (oc.a)
#define oc_mk (oc.mk)
#define oc_rp (oc.rp)
#define oc_ay (oc.ay)
#define we_root (we.root)

static void build_wifi_panels(void)
{
    BSTEP {
        trx_pick_build_panel(&wl, NAV_W, SW - NAV_W, TOP_H, FOOT_H);
    }
    for (int i = 0; i < WL_MAX; i++) {
        BSTEP {
            trx_pick_build_row(&wl, i);
        }
    }
    BSTEP {
        trx_pick_build_foot(&wl);
    }
    BSTEP {
        trx_cfgov_build_panel(&oc, FOOT_H);           // the dimmer covers the page but not the key bar
    }
    for (int i = 0; i < OC_MAX; i++) {
        BSTEP {
            trx_cfgov_build_row(&oc, i);
        }
    }
    BSTEP {
        trx_cfgov_build_foot(&oc);
    }
    BSTEP {
        trx_entry_build(&we, false, "", NAV_W, SW - NAV_W, TOP_H, FOOT_H);   // alone in the column: the page and its keys are covered, the keys are the foot's
    }
}

static const HcWifiEnv &wifi_env_ref(void);       // the flows' environment (host_core_flow_wifi.h), defined with the other flows' next to flow_env

static void wl_fill(const HcWifiPick &p)
{
    EN(A_WIFI);
    TrxPickItem it[HCW_PICK_MAX];
    const int n = p.n < HCW_PICK_MAX ? p.n : HCW_PICK_MAX;
    for (int i = 0; i < n; i++) {
        it[i].a = p.item[i].a;
        it[i].b = p.item[i].b;
        it[i].c = p.item[i].c;
        it[i].ccol = tone_col(p.item[i].ctone);
    }
    const TrxPickFill f = { p.title, p.sub, tone_col(p.subtone), it, n, p.sel, p.first, p.msg, tone_col(p.msgtone), "" };
    trx_pick_fill(&wl, f);
    set_foot(foot_label, p.keys);                          // the pick's keys are the foot's (the page behind does not take them), as the config overlay's
}

// T198: the config overlay's page. Rows: one line (the name), the "default" badge right; the panel is as high as its rows.
static void oc_fill(const HcWifiPick &p)
{
    EN(A_WIFI);
    TrxCfgItem it[OC_MAX];
    const int n = p.n < OC_MAX ? p.n : OC_MAX;
    for (int i = 0; i < n; i++) {
        it[i].name = p.item[i].a;
        it[i].autob = p.item[i].c[0] != 0;
        it[i].patch = p.item[i].patch;
        it[i].patch_text = p.item[i].b;
    }
    const TrxCfgFill f = { p.title, p.sub, tone_col(p.subtone), it, n, p.sel, p.msg, tone_col(p.msgtone) };
    trx_cfgov_fill(&oc, f);
    set_foot(foot_label, p.keys);                          // one key line: the screen's, as the mock-up
}

// The pick list as the screen draws it and tells the service (fresh: the panel opens).
static void wifi_pick_show(const HcWifiPick &p, bool fresh)
{
    EN(A_WIFI);
    const char *labels[HCW_PICK_MAX];
    for (int i = 0; i < p.n && i < HCW_PICK_MAX; i++) {
        labels[i] = p.item[i].a;
    }
    hostapi_pick(p.title, labels, p.n < HCW_PICK_MAX ? p.n : HCW_PICK_MAX, p.sel, p.sub);
    if (p.cfgov) {
        const char *badges[HCW_PICK_MAX];
        for (int i = 0; i < p.n && i < HCW_PICK_MAX; i++) {
            badges[i] = p.item[i].c[0] ? p.item[i].c : p.item[i].b;       // "auto", or what a patch row says ("Patch", why it is greyed)
        }
        hostapi_pick_cfg(badges, p.msg, p.msgtone, hc_cfgov().ask != 0);
        if (fresh) {
            TrxPage page(oc_root);
            oc_fill(p);
        } else {
            oc_fill(p);
        }
        return;
    }
    if (fresh) {
        TrxPage page(wl_root);
        wl_fill(p);
    } else {
        wl_fill(p);
    }
}

static void we_draw(const HcWifiEntry &e)
{
    EN(A_WIFI);
    hostapi_entry(e.title, e.sub, e.shown, e.msg[0] ? e.msg : e.keys, e.secret);          // a refusal ("This is needed.") shows on the page too, as on the board
    set_foot(foot_label, e.keys);                          // the entry's keys are the foot's: the page behind is covered
    trx_entry_input(&we, e.row, -1);
    trx_entry_msg(&we, e.msg);
}

static int wifi_entry_vis(void)
{
    EN(A_WIFI);
    lv_point_t sz;
    lv_text_get_size(&sz, "0", F_TEXT, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    return (lv_obj_get_width(we.panel) - 100) / (sz.x > 0 ? sz.x + 1 : 10);
}

// ---- layer proof (colour screen), built when first used ---------------------------------------------------------
static void buffer_report(void);
static void buffers_mode(bool single);
static TrxColorTest ctest;
static void build_colors(void)
{
    for (int i = 0; i < TRX_COLORTEST_STEPS; i++) {
        BSTEP {
            trx_colortest_build(&ctest, vhold ? vhold : scr, i, HC_COLORS_TEXT);
            vwin[V_COLORS] = ctest.screen;
        }
    }
}

static void update_colors(void)
{
    EN(A_COLORS);
    trx_colortest_pattern(&ctest, nv.cpat);
}

// ---- shell and switching ------------------------------------------------------------------------------------------------
static void build_ui(void)
{
    trx_shell_forget();                             // the screen was cleaned: the frame is built again
    memset(chips_sig, 0, sizeof(chips_sig));
    {
        char sig[64];
        hc_chips_sig(sig, sizeof(sig));
        strcpy(chips_sig, sig);
    }
    chips_read();
    host_frame();
    chips_box = trx_host_chips_box();
    foot_label = trx_host_foot_label();

    vhold = lv_obj_create(scr);
    lv_obj_remove_style_all(vhold);
    lv_obj_set_pos(vhold, 0, 0);
    lv_obj_set_size(vhold, SW, SH);
    lv_obj_set_flag(vhold, LV_OBJ_FLAG_SCROLLABLE, false);
    lv_obj_set_flag(vhold, LV_OBJ_FLAG_CLICKABLE, false);
    lv_obj_move_to_index(lv_obj_get_parent(foot_label), lv_obj_get_index(vhold));      // the foot lies above the pages: its taller form covers their empty bottom
    trx_overlay();                                  // the overlay container is the last child of the screen, above the holder (before the first frame: nothing to redraw yet)
    mt_mark("build_ui: header, nav, foot");
    build_menu();
    mt_mark("build_ui: menu view");
    // T229: the other areas are built after the first frame (build_pass), or when a key needs one (EN)
    memset(b_done, 0, sizeof(b_done));
    memset(b_stage, 0, sizeof(b_stage));
}

static void update_nav(void)
{
    host_frame();                                   // only the two entries that change are restyled, the chips redrawn when they differ
}

// Brings the current view's widgets up to date (changes only what differs).
static void refresh_current(void)
{
    if (!have_ui) {
        return;
    }
    switch (nv.view) {
    case V_MENU: update_menu(); break;
    case V_BROWSE: update_browse(); break;
    case V_EDIT: update_edit(); break;
    case V_DOWNLOAD: update_download(); break;
    case V_SET: update_settings(); break;
    case V_COLORS: update_colors(); break;
    case V_APPS: update_apps(); break;
    }
}

static void show_view(View v)
{
    if (!have_ui) {
        return;
    }
    if (v != V_DOWNLOAD) {
        dl_flow_down();                             // #496: leaving F5 takes its busy page down, however the view changed
    }
    switch (v) {                                    // T229: the view is built when it is first shown (the rest of it, when the main loop has started on it)
    case V_BROWSE: EN(A_BROWSE); break;
    case V_EDIT: EN(A_EDIT); break;
    case V_DOWNLOAD: EN(A_DOWNLOAD); break;
    case V_SET: EN(A_SET); break;
    case V_COLORS: EN(A_COLORS); break;
    case V_APPS: EN(A_APPS); break;
    default: break;
    }
    for (int i = 0; i < HCV_N; i++) {
        trx_lbl_hide(vwin[i], i != (int)v);
    }
    update_nav();
    if (v != V_COLORS && v != V_BROWSE) {
        set_foot(foot_label, v == V_MENU ? hc_menu_foot() : v == V_EDIT ? hc_edit_foot() : hc_foot_of_view((int)v));
    }
    refresh_current();
}

static void draw(void)          // everything of the current view, now (start-up and after bulk changes)
{
    if (!have_ui) {
        return;
    }
    uint32_t t0 = core_cycles();
    show_view(cur_view());
    uint32_t t1 = core_cycles();
    if (!g_mt.t_frame) {
        mt_mark("first frame: widgets updated");
    }
    trx_lv_handler();
    if (!g_mt.t_frame) {
        mt_mark("first frame: LVGL handler done");
    }
    printf("[host] view %d: update %u ms, handler %u ms\n", (int)nv.view, (unsigned)(t1 - t0), (unsigned)(core_cycles() - t1));
}

static void buffer_report(void)
{
    lv_display_t *d = lv_display_get_default();
    if (!d || !d->buf_1) {
        printf("[host] no display\n");
        return;
    }
    const uint16_t *b[2] = { (const uint16_t *)d->buf_1->data, d->buf_2 ? (const uint16_t *)d->buf_2->data : 0 };
    for (int i = 0; i < 2; i++) {
        if (b[i]) {
            printf("[host] buffer %d at %p: bg %04x header %04x nav %04x line %04x red-test %04x\n", i + 1, (const void *)b[i],
                   b[i][300 * 960 + 500], b[i][20 * 960 + 300], b[i][200 * 960 + 20], b[i][(TOP_H - 1) * 960 + 300], b[i][5 * 960 + 5]);
        }
    }
    if (b[0] && b[1]) {
        uint32_t diff = 0;
        for (uint32_t k = 0; k < 960u * 540u; k++) {
            diff += b[0][k] != b[1][k];
        }
        printf("[host] buffers differ in %u of %u pixels; LVGL draws next into buffer %d\n", (unsigned)diff, 960 * 540,
               lv_display_get_buf_active(d) == d->buf_1 ? 1 : 2);
    }
}

static void buffers_mode(bool single)
{
    lv_display_t *d = lv_display_get_default();
    if (!d || !d->buf_1) {
        return;
    }
    static lv_draw_buf_t *b1, *b2;
    if (!b1) {
        b1 = d->buf_1;
        b2 = d->buf_2;
    }
    uint32_t sz = 960u * 540u * 2u;
    // T146: with the saved picture up (in buffer 1), LVGL's one buffer is the second; its first flush flips to it
    lv_display_set_buffers(d, (single && snap_shown) ? b2->data : b1->data, single ? NULL : b2->data, sz, LV_DISPLAY_RENDER_MODE_DIRECT);
    printf("[host] LVGL renders into %s\n", single ? "ONE buffer (shown directly)" : "two buffers (flipped)");
}


// ---- starting a core ------------------------------------------------------------------------------------------------------
// The start panel is resident (built in build_start, hidden) on LVGL's top layer: a solid 600x270 panel, no full-screen
// dimmer (a blend reads the destination: ~100 ms for a full screen). Progress only changes labels and the bar, rendered at
// most every UPDATE_MS. Everything runs in this one task, so LVGL is never entered while a staging loop holds the CPU.
#define UPDATE_MS 100                // the other panels (the format page); the start panel is drawn by drawgate.h: START_UPDATE_MS
// The steps of a start (every core is a large core since T284: the firmware way). T297 D12: each is the line of text while the step runs.
static const char *step_name[STEPS] = { "Checking the firmware image...", "Copying core to flash...",
                                        "Core ready in the flash drive", "Handing over...", "Restarting..." };
static int st_step, st_pct;
static TrxConfirm cf;     // T115: the confirm panel of a full firmware
#define cf_root (cf.root)
#define cf_title (cf.title)
#define cf_text (cf.text)
#define cf_hint (cf.hint)
#define CF_START "RETURN starts    any other key cancels"
// T111: the pages of the format (warning and name, last chance, progress, result): one resident panel, red while it asks, on the top layer
#define FM_LINES 8
// fm.root is the scrim: the whole content area in the page's solid background (the view behind and its note do not show, D11); fm.box is the page,
// sized to its lines and centred in it. A page change is one TrxPage on fm.root. The page's keys are the footer's text while it is up (fm_draw).
static char fm_foot_saved[200];       // the footer the page covers (its key line takes the place: one place for keys)
#define FM_W (COMPACT ? SW - NAV_W - 20 : 740)          // the page is as wide as the content column less 10 a side on the compact canvas
#define FM_P (COMPACT ? 24 : 28)                          // the pitch of its lines
static TrxStartPanel st;      // T297 D12: one line of text, one bar over the whole start; drawn by the SDK's start panel (T239.6 row 21)
static DrawGate st_gate;
static uint32_t st_first_draw_ms;
static char st_msg[72], st_shown_msg[72];     // T297 D6/D12: the line of text while a step runs (the message of progress()); empty: the step's own words
static int st_shown_step = -1, st_shown_pct = -2;

static void build_start(void)
{
    int w = 600;
    BSTEP {
        trx_start_build(&st, 0);
    }
    BSTEP {
        trx_start_build(&st, 1);
    }
    BSTEP {
        trx_confirm_build(&cf, trx_overlay(), (SW - w) / 2, 150 + (SH - 540) / 2, w, 200, CF_START);
    }
    const int wz_w = SW - NAV_W - 20 < 780 ? SW - NAV_W - 20 : 780;     // T299 D17: the panel lies in the content area: rail, header and key bar stay visible
    const int wz_h = SH - TOP_H - FOOT_H - 12;
    BSTEP {
        wizpanel_build(&wz_o, trx_overlay(), SW, SH - FOOT_H, NAV_W + (SW - NAV_W - wz_w) / 2, TOP_H + 6, wz_w, wz_h, wz_style());
    }
    static_assert(HC_WIZ_ROWS == WIZP_ROWS, "the panel holds the rows the wizard's page view gives (wz_fill reads them all)");
    for (int i = 0; i < WIZP_ROWS; i++) {
        BSTEP {
            wizpanel_build_row(&wz_o, i, wz_style());
        }
    }
    BSTEP {
        wizpanel_build_foot(&wz_o, wz_style());
    }
    BSTEP {
        coach_build(&co_o, trx_overlay(), SW, SH, co_style());
    }
    BSTEP {
        trx_flow_build(&fm, NAV_W, TOP_H, SW - NAV_W, CH, FM_W, FM_P, COMPACT ? CH - 20 : 440);
    }
    for (int i = 0; i < TRX_FLOW_LINES; i++) {
        BSTEP {
            trx_flow_build_line(&fm, i);
        }
    }
    BSTEP {
        trx_flow_build_rest(&fm);
    }
}

static void build_ask(void)
{
    BSTEP {
        trx_qbox_build(&pq, SW);
    }
}

static int co_rows(TRect *r, const char **name, int max, int *sel);

// T299 round 2: the panel ends where a row of the page behind ends: the row its lower edge would cut is covered whole (a sliver of a row under the frame reads as a drawing error).
// `bottom` and the result are screen y; the panel never grows into the key bar.
static int wz_snap_bottom(int bottom)
{
    TRect r[24];
    const char *nm[24];
    int sel;
    lv_obj_update_layout(lv_screen_active());
    const int n = co_rows(r, nm, 24, &sel), limit = SH - FOOT_H;
    for (int pass = 0; pass < 2; pass++) {
        for (int i = 0; i < n; i++) {
            if (r[i].y < bottom && r[i].y + r[i].h > bottom) {
                bottom = r[i].y + r[i].h;
            }
        }
    }
    return bottom > limit ? limit : bottom;
}

// The wizard's page from the core's view (host_core_wiz.h). `v` holds the view asked with every row; the list's window is asked again once the text's height is known.
static void wz_fill(HcWizView *v)
{
    const WizStyle st = wz_style();
    const int top = wizpanel_head(&wz_o, st, v->title, v->text, v->counted, v->total);
    int rows = wizpanel_rows_fit(&wz_o, st, top, true);
    hc_wiz_view(v, rows, wizpanel_foot_chars(&wz_o, st));
    if (!v->foot1[0] && !v->foot2[0] && !v->note[0] && !v->counted) {   // a page without foot lines keeps no room for them (D17: the panel lies in the content area, 480p is short)
        const int more = wizpanel_rows_fit(&wz_o, st, top, false);
        if (more > rows) {
            rows = more;
            hc_wiz_view(v, rows, wizpanel_foot_chars(&wz_o, st));
        }
    }
    WizRowV rv[WIZP_ROWS];
    for (int i = 0; i < WIZP_ROWS; i++) {
        const HcWizRow &r = v->row[i];
        rv[i] = WizRowV{ r.a, r.b, tone_col(r.tone), tone_col(r.tone_b != HCT_NONE ? r.tone_b : HCT_MUTED), r.sel,
                         r.pic == HCW_PIC_NONE ? WIZP_PIC_NONE : r.pic == HCW_PIC_OK ? WIZP_PIC_OK : r.pic == HCW_PIC_UNKNOWN ? WIZP_PIC_UNKNOWN : WIZP_PIC_BAD, r.cnt };
    }
    const WizPageV pg = { v->title, v->text, v->pos, v->foot1, v->foot2, v->note, tone_col(v->foot1_tone), tone_col(v->note_tone), v->counted, v->total, v->nrows < WIZP_ROWS ? v->nrows : WIZP_ROWS, rv };
    wizpanel_draw(&wz_o, st, pg, top, wz_snap_bottom);
    set_foot(foot_label, v->keys);                          // one key line: the wizard's, in the key bar
}

// ---- T299 P6, P11: the coach page and the anchor resolver -------------------------------------------------------------------------------------------------
static bool co_vis(lv_obj_t *o) { return coach_vis(o); }
static bool co_rect(lv_obj_t *o, TRect *r) { return coach_rect(o, r); }
static TRect co_union(const TRect &a, const TRect &b) { return coach_union(a, b); }

// The container of the page that is up under the wizard (a page over the settings is a child of theirs)
static lv_obj_t *co_page(void)
{
    if (nv.view == V_SET && nv.cm_mode != CMM_OFF) {
        return cm_root;
    }
    return nv.view >= 0 && nv.view < HCV_N ? vwin[nv.view] : 0;
}

// The first title-font label of a page: its title (no per-page handle needed)
static lv_obj_t *co_title_of(lv_obj_t *p)
{
    const uint32_t n = p ? lv_obj_get_child_count(p) : 0;
    for (uint32_t i = 0; i < n; i++) {
        lv_obj_t *c = lv_obj_get_child(p, (int32_t)i);
        if (lv_obj_check_type(c, &lv_label_class) && lv_obj_get_style_text_font(c, LV_PART_MAIN) == F_TITLE && co_vis(c)) {
            return c;
        }
    }
    return 0;
}

static lv_obj_t *co_status(void)
{
    if (nv.view == V_SET) {
        return nv.cm_mode != CMM_OFF ? cm_note : s_help.note;
    }
    return nv.view == V_MENU ? m_note : nv.view == V_EDIT ? e_note : nv.view == V_BROWSE ? b_note : 0;
}

// The visible rows of the page as rectangles, their names, and the selected one (-1 none). At most `max`. co_cmi[k]: the line of Cores and ROMs that row k is (-1 none),
// whose other cells (ROMs, saves, missing) a `row:$missing` anchor reads too
static int co_cmi[24];
static int co_rows(TRect *r, const char **name, int max, int *sel)
{
    int n = 0;
    *sel = -1;
    for (int k = 0; k < 24; k++) {
        co_cmi[k] = -1;
    }
    if (nv.view == V_MENU || nv.view == V_EDIT) {
        Row *rows = nv.view == V_MENU ? mrow : erow;
        for (int i = 0; i < MROWS_MAX && n < max; i++) {
            if (co_rect(rows[i].box, &r[n])) {
                name[n] = rows[i].name ? lv_label_get_text(rows[i].name) : "";
                if (co_vis(trx_logo_row_mark(rows[i]))) {
                    *sel = n;
                }
                n++;
            }
        }
    } else if (nv.view == V_BROWSE) {
        TRect hl = { 0, 0, 0, 0 }, t;
        for (int k = 0; k < 4; k++) {
            if (co_rect(bw.hl[k], &t)) {
                hl = co_union(hl, t);
            }
        }
        for (int i = 0; i < BROWS_MAX && n < max; i++) {
            TRect a = { 0, 0, 0, 0 };
            if (!co_rect(bw.name[i], &t)) {
                continue;
            }
            a = t;
            if (co_rect(bw.mark[i], &t)) {
                a = co_union(a, t);
            }
            if (co_rect(bw.size[i], &t)) {
                a = co_union(a, t);
            }
            if (hl.w > 0 && a.y >= hl.y && a.y < hl.y + hl.h) {
                a = { hl.x, a.y, hl.w, a.h };                       // the list's width, as its selection
                *sel = n;
            }
            r[n] = a;
            name[n] = lv_label_get_text(bw.name[i]);
            n++;
        }
    } else if (nv.view == V_SET && nv.cm_mode != CMM_OFF) {
        for (int i = 0; i < CM_ROWS && n < max; i++) {
            TRect t;
            if (co_rect(cm_cells[i].cell[0], &t) && lv_label_get_text(cm_cells[i].cell[0])[0]) {
                r[n] = { t.x, t.y, CW, t.h };
                name[n] = lv_label_get_text(cm_cells[i].cell[0]);
                if (n < 24) {
                    co_cmi[n] = i;
                }
                n++;
            }
        }
        *sel = n ? 0 : -1;
    } else if (nv.view == V_SET) {
        for (int i = 0; i < SET_SLOTS && n < max; i++) {
            if (co_rect(s_row[i].box, &r[n])) {
                name[n] = s_row[i].name ? lv_label_get_text(s_row[i].name) : "";
                if (s_row[i].mk[0] && co_vis(s_row[i].mk[0])) {
                    *sel = n;
                }
                n++;
            }
        }
    }
    return n;
}

// A row's name as the page shows it, compared with the anchor's: the browser's folder may end in "/"
static bool co_name_is(const char *shown, const char *want)
{
    size_t l = strlen(want);
    return !strncmp(shown, want, l) && (shown[l] == 0 || (shown[l] == '/' && shown[l + 1] == 0));
}

// T299 P11: the anchor (kind:name) to the rectangle of the live element; false when it is not on the screen now (S14)
static bool co_resolve(const char *anchor, const char *keys, TRect *out)
{
    char kind[16];
    const char *name = "";
    if (!anchor[0] || !tour_anchor_split(anchor, kind, sizeof(kind), &name)) {
        return false;
    }
    lv_obj_update_layout(lv_screen_active());
    if (!strcmp(kind, "nav")) {                                // the rail item of the intent's area: the rail's items are the views HCV_MENU .. HCV_SET (T328 D1)
        static const char *const NAVN[] = { "nav.menu", "nav.browse", "nav.download", "nav.edit", "nav.net", "nav.settings" };
        static const int VIEW[] = { HCV_MENU, HCV_BROWSE, HCV_DOWNLOAD, HCV_EDIT, HCV_SET, HCV_SET };   // nav.net has no key of its own: F8 tab 2
        for (int i = 0; i < 6; i++) {
            if (!strcmp(name, NAVN[i])) {
                return co_rect(trx_host_nav_item(rail_of_view(VIEW[i])), out);
            }
        }
        return false;
    }
    if (!strcmp(kind, "key")) {                                // the segment of the bar that names the intent, measured line by line as set_foot wraps it
        char seg[64];
        if (!hc_seg_text(hc_ui_view_ctx(), hc_act_by_name(name), seg, sizeof(seg)) || !foot_label) {
            return false;
        }
        const char *t = lv_label_get_text(foot_label);
        const char *at = strstr(t, seg);
        TRect fl;
        if (!at || !co_rect(foot_label, &fl)) {
            return false;
        }
        const char *ls = t;
        int line = 0;
        for (const char *c = t; c < at; c++) {
            if (*c == '\n') {
                ls = c + 1;
                line++;
            }
        }
        char pre[256];
        int pl = (int)(at - ls) + (int)strlen(seg) < (int)sizeof(pre) - 1 ? (int)(at - ls) + (int)strlen(seg) : (int)sizeof(pre) - 1;
        memcpy(pre, ls, (size_t)pl);                           // the line up to the segment's end: its spaces before the segment count (a trailing space would not)
        pre[pl] = 0;
        const lv_font_t *f = lv_obj_get_style_text_font(foot_label, LV_PART_MAIN);
        lv_point_t a, b;
        lv_text_get_size(&a, pre, f, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
        lv_text_get_size(&b, seg, f, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
        const int lh = lv_font_get_line_height(f);
        *out = { fl.x + a.x - b.x, fl.y + line * (lh + lv_obj_get_style_text_line_space(foot_label, LV_PART_MAIN)), b.x, lh };
        (void)keys;
        return true;
    }
    if (!strcmp(kind, "title")) {
        return co_rect(co_title_of(co_page()), out);
    }
    if (!strcmp(kind, "status")) {
        return co_rect(co_status(), out);
    }
    TRect rows[24];
    const char *names[24];
    int sel;
    const int n = co_rows(rows, names, 24, &sel);
    if (!strcmp(kind, "row")) {
        if (!strcmp(name, "sel")) {
            if (sel < 0) {
                return false;
            }
            *out = rows[sel];
            return true;
        }
        if (name[0] == '#') {
            const int k = atoi(name + 1);
            if (k < 1 || k > n) {
                return false;
            }
            *out = rows[k - 1];
            return true;
        }
        for (int i = 0; i < n; i++) {
            if (!strcmp(name, "$cells")) {                     // the first line that has cells (a core's), not the section heading above it
                if (i < 24 && co_cmi[i] >= 0 && lv_label_get_text(cm_cells[co_cmi[i]].cell[1])[0]) {
                    *out = rows[i];
                    return true;
                }
                continue;
            }
            bool miss = strstr(names[i], "missing") != 0;
            for (int k = 0; !miss && i < 24 && co_cmi[i] >= 0 && k < 3; k++) {
                miss = strstr(lv_label_get_text(cm_cells[co_cmi[i]].cell[k + 1]), "missing") != 0;    // the line's last cell names what it misses
            }
            if (!strcmp(name, "$missing") ? miss : co_name_is(names[i], name)) {
                *out = rows[i];
                return true;
            }
        }
        return false;
    }
    if (!strcmp(kind, "part")) {                               // a part of the selected row of the boot menu or the Edit menu
        if (!strcmp(name, "missing")) {                        // S24: on Cores and ROMs, the cell of the first line that names what it misses (the ROM tour's $romcore)
            for (int i = 0; i < n && i < 24; i++) {
                for (int k = 0; co_cmi[i] >= 0 && k < 3; k++) {
                    lv_obj_t *c = cm_cells[co_cmi[i]].cell[k + 1];
                    if (strstr(lv_label_get_text(c), "missing") && co_rect(c, out)) {
                        lv_point_t ts;                         // the cell runs to the page's edge: the mark frames its words
                        lv_text_get_size(&ts, lv_label_get_text(c), lv_obj_get_style_text_font(c, LV_PART_MAIN), 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
                        out->w = ts.x + 2 < out->w ? ts.x + 2 : out->w;
                        return true;
                    }
                }
            }
            return false;
        }
        if ((nv.view != V_MENU && nv.view != V_EDIT) || sel < 0) {
            return false;
        }
        Row *rw = nv.view == V_MENU ? mrow : erow;
        for (int i = 0; i < MROWS_MAX; i++) {
            TRect t;
            if (!co_rect(rw[i].box, &t) || t.y != rows[sel].y) {
                continue;
            }
            lv_obj_t *o = !strcmp(name, "auto") ? rw[i].auto_box : !strcmp(name, "config") ? rw[i].cfg_box : !strcmp(name, "state") ? rw[i].pic
                        : !strcmp(name, "path") ? (nv.view == V_EDIT ? rw[i].sub : rw[i].ver) : 0;
            return co_rect(o, out);
        }
        return false;
    }
    if (!strcmp(kind, "item")) {                               // an F8 row by its declared name
        if (nv.view != V_SET || nv.cm_mode != CMM_OFF) {
            return false;
        }
        int kinds[HC_SET_KINDS_CAP];
        const int k = hc_set_kinds(kinds);
        for (int i = 0; i < k && i < SET_SLOTS; i++) {
            char id[48];
            snprintf(id, sizeof(id), "settings.%s", hc_set_id(kinds[i]));
            if (!strcmp(id, name)) {
                return co_rect(s_row[i].box, out);
            }
        }
    }
    return false;
}

static void co_draw(const HcWizView *v)
{
    if (!co_o.root) {
        return;
    }
    const char *foot = v->hint ? v->hint_text : "";                   // S16; S14: an anchor not on the page: no mark, the step's text carries the empty case
    set_foot(foot_label, v->keys);                                      // S19: the keys that work in this step - before the resolve, which measures a key: anchor in this bar
    TRect el = { 0, 0, 0, 0 };
    const bool found = co_resolve(v->anchor, v->keys, &el);
    const TRect content = { NAV_W, TOP_H, SW - NAV_W, SH - TOP_H - FOOT_H };
    // rule 3: the content area, what the panel never meets (the selected row and the anchor's row too), the labels it may cover (the rows' text before the
    // page's lines)
    const TRect markarea = { 0, TOP_H, SW, SH - TOP_H };
    TRect avoid[5];
    int na = 0;
    avoid[na++] = { 0, SH - FOOT_H, SW, FOOT_H };                       // the key bar
    TRect st;
    if (found && co_rect(co_status(), &st)) {                           // an unmarked step (nothing to point at) may lie over the info area so the rows stay readable (the core app keeps clear of its status line always)
        avoid[na++] = { NAV_W, st.y, SW - NAV_W, st.h };                // the status line, its whole width
    }
    if (co_rect(chips_box, &st)) {
        avoid[na++] = st;                                               // the header chips
    }
    TRect rows[24];
    const char *names[24];
    int sel;
    const int nr = co_rows(rows, names, 24, &sel);
    if (sel >= 0) {
        avoid[na++] = rows[sel];                                        // the cursor's row
    }
    for (int i = 0; found && i < nr; i++) {
        const int ey = el.y + el.h / 2;
        if (i != sel && el.x >= content.x && ey >= rows[i].y && ey < rows[i].y + rows[i].h) {
            avoid[na++] = rows[i];                                      // the row the anchor is in (a cell of it, its badge)
            break;
        }
    }
    static TRect labs[160];
    static unsigned char pgl[160];
    const int nl = coach_labels(co_page(), labs, 0, 160, 0);
    coach_pagelines(labs, nl, rows, nr, pgl);
    CoachIn in;
    in.title = v->title;
    in.pos = v->tpos;
    in.text = v->text;
    in.hint = foot;
    in.hinting = v->hint;
    in.found = found;
    in.narrow = COMPACT;
    in.el = el;
    in.content = content;
    in.markarea = markarea;
    in.avoid = avoid;
    in.navoid = na;
    in.labs = labs;
    in.pgl = pgl;
    in.nlabs = nl;
    coach_draw(&co_o, co_style(), in);
}

// Draws the wizard's state; a new page (another title) or a panel that is not up yet opens a TrxPage, a cursor move or a note does not.
static void wz_draw(void)
{
    EN(A_START);
    if (!wz_root) {
        return;
    }
    HcWizView *v = (HcWizView *)malloc(sizeof(HcWizView));       // only while it is drawn (T294 RAM)
    if (!v) {
        return;
    }
    hc_wiz_view(v, HC_WIZ_ROWS, 0);
    if (v->coach) {                                                // T299: a coach step: the live view, the mark and the small panel
        if (!lv_obj_has_flag(wz_root, LV_OBJ_FLAG_HIDDEN)) {
            trx_page_hide(wz_root);
        }
        co_draw(v);
        free(v);
        trx_lv_handler();
        return;
    }
    if (co_o.root && !lv_obj_has_flag(co_o.root, LV_OBJ_FLAG_HIDDEN)) {
        trx_page_hide(co_o.root);
    }
    if (lv_obj_has_flag(wz_root, LV_OBJ_FLAG_HIDDEN) || strcmp(lv_label_get_text(wz_title), v->title)) {
        TrxPage page(wz_root);
        wz_fill(v);
    } else {
        wz_fill(v);
    }
    free(v);
    trx_lv_handler();
}

static void areas_forget(void)
{
    vhold = 0;
    memset(vwin, 0, sizeof(vwin));
    rn_root = wl_root = oc_root = we_root = cf_root = pq_root = 0;
    memset(&co_o, 0, sizeof(co_o));
    memset(&wz_o, 0, sizeof(wz_o));
    trx_browse_forget(bw);
    memset(&ctest, 0, sizeof(ctest));
    memset(s_row, 0, sizeof(s_row));
    memset(a_row, 0, sizeof(a_row));
    a_note = 0;
    cm_root = wm_root = pm_root = 0;
    memset(&pm, 0, sizeof(pm));
    memset(wm_row, 0, sizeof(wm_row));
    // every other child of a lazy area: the canvas change deleted the objects, a pointer left behind would be written to
    e_def = e_menu = e_note = e_pos = 0;
    b_note = b_sub = 0;
    n_eth = n_ftp = n_rest = n_wst = n_wnet = n_wip = n_wmac = n_note = 0;
    wm_a = wm_b = wm_c = wm_note = 0;
    em_root = em_a = em_b = em_c = em_note = 0;
    memset(em_row, 0, sizeof(em_row));
    memset(&s_tabs, 0, sizeof(s_tabs));
    memset(s_key, 0, sizeof(s_key));
    s_div = n_box1 = n_box2 = 0;
    dl_sub = dl_pos = dl_empty = dl_gate = dl_why = dl_prog = 0;   // T328 UI-2: F5
    memset(dl_gate_v, 0, sizeof(dl_gate_v));
    memset(&dl_head, 0, sizeof(dl_head));
    memset(dl_row, 0, sizeof(dl_row));
    memset(dl_reg, 0, sizeof(dl_reg));
    memset(dl_badge, 0, sizeof(dl_badge));
    memset(dl_badge_l, 0, sizeof(dl_badge_l));
    memset(&dl_help, 0, sizeof(dl_help));
    f_box = 0;                                                   // T327 S7: tab 3's data
    memset(f_val, 0, sizeof(f_val));
    memset(f_seg, 0, sizeof(f_seg));
    memset(f_leg, 0, sizeof(f_leg));
    memset(f_legl, 0, sizeof(f_legl));
    memset(&s_help, 0, sizeof(s_help));
    cm_head = cm_note = cm_pos = 0;
    memset(cm_cells, 0, sizeof(cm_cells));
    pq_title = pq_l0 = pq_l1 = pq_key = 0;
    memset(&rn, 0, sizeof(rn));
    memset(&wl, 0, sizeof(wl));
    memset(&oc, 0, sizeof(oc));
    memset(&we, 0, sizeof(we));
    cf_title = cf_text = cf_hint = 0;
    memset(&fm, 0, sizeof(fm));
    trx_flow_forget(&fm);
    trx_start_forget(&st);
}

// One step of an area; true when the area is complete.
static bool area_step(int a)
{
    bs.target = b_stage[a];
    bs.idx = 0;
    switch (a) {
    case A_BROWSE: build_browse(); break;
    case A_EDIT: build_edit(); break;
    case A_DOWNLOAD: build_download(); break;
    case A_SET: build_settings(); break;
    case A_COLORS: build_colors(); break;
    case A_APPS: build_apps(); break;
    case A_RENAME: build_rename(); break;
    case A_WIFI: build_wifi_panels(); break;
    case A_START: build_start(); break;
    case A_ASK: build_ask(); break;
    }
    b_stage[a]++;
    if (b_stage[a] < bs.idx) {
        return false;
    }
    b_done[a] = true;
    // the panels sit in one container, in the order the eager build made them: rename, wifi list, config overlay, entry, start, confirm, wizard, picture, format
    // only when a panel of a later area was built before this one (a key asked for it): moving a panel to the front redraws its area
    bool later = a == A_ASK && b_done[A_START];       // the question's box stands under the flow page, as the panels of the start were built
    for (int x = a + 1; x < A_N; x++) {
        later = later || (x >= A_RENAME && b_done[x]);
    }
    lv_obj_t *const ord[] = { rn_root, wl_root, oc_root, we_root, st.root, cf_root, wz_root, co_o.root, pq_root, fm.root };
    if (a >= A_RENAME && later) {
        for (lv_obj_t *o : ord) {
            if (o) {
                lv_obj_move_foreground(o);
            }
        }
    }
    if (g_mt.t_frame) {
        // a mark keeps the pointer: literals, one per area
        static const char *const marks[] = { "area built: browser", "area built: download", "area built: editor", "area built: settings", "area built: colours", "area built: apps",
                                             "area built: rename", "area built: wifi panels", "area built: start panels", "area built: question" };
        static_assert(sizeof(marks) / sizeof(marks[0]) == A_N, "a mark for every area");
        mt_mark(marks[a]);
    }
    return true;
}

static void ensure_area(int a)
{
    if (!have_ui) {
        return;                                      // no pixel layer: no LVGL object is built
    }
    while (!b_done[a]) {
        area_step(a);
    }
}

static void build_rest_all(void)
{
    for (int a = 0; a < A_N; a++) {
        EN(a);
    }
}

// True while an area is still to be built (the main loop's build_pass does the steps).
static bool build_pending(void)
{
    for (int a = 0; a < A_N; a++) {
        if (!b_done[a]) {
            return true;
        }
    }
    return false;
}
// T229 B (Q4: a pass of the main loop is bounded by 180 ms): the build share of a pass renders after it builds, so the build gets what is left of 95 ms after the
// render time of the last passes; at least one step runs, and a step that would not fit (judged by the longest step so far) is not started.
static uint32_t g_render_recent[4];                  // what the last passes that built took besides the building (ms): the render, the updates, the rest
static uint32_t render_recent_max(void)
{
    uint32_t m = 25;
    for (uint32_t v : g_render_recent) {
        m = v > m ? v : m;
    }
    return m;
}
static void build_pass(bool one_step = false)
{
    uint32_t t0 = now_ms();
    uint32_t rmax = render_recent_max();
    uint32_t budget_ms = (one_step || rmax >= 95) ? 0 : 95 - rmax;
    uint32_t longest = 0;
    for (int a = 0; a < A_N; a++) {
        while (!b_done[a]) {
            uint32_t ts = now_ms();
            int stg = b_stage[a];
            area_step(a);
            uint32_t te = now_ms();
            if (te - ts >= 20) {
                printf("[host] build step: area %d stage %d took %u ms\n", a, stg, (unsigned)(te - ts));
            }
            longest = te - ts > longest ? te - ts : longest;
            if (one_step || te - t0 + longest > budget_ms) {      // one_step: exactly one step, also when the clock has not moved (a step under 1 ms)
                return;
            }
        }
    }
}

static void start_screen_open(const char *title)
{
    if (!have_ui) {
        return;
    }
    EN(A_START);
    trx_start_open(&st, title, step_name[0], "RUN/STOP or <- stops the start");
    st_shown_step = -1;
    st_shown_pct = -2;
    st_msg[0] = st_shown_msg[0] = 0;
    trx_lv_handler();
    st_gate.last = st_first_draw_ms = now_ms();
    st_gate.draws = 1;
}

// T356 D1, D2: the bar is the one running sum over the bytes the copy reads and writes (legacy_bar.h), as the progress call hands it over; a step that counts no bytes
// reports PROGRESS_NONE and shows its line of text only. (T164: a bar of the current step alone fell back to 0 at "Hand over" and "Jump"; the equal fifths of T297 D12
// ran 20 to 40 % twice, #472.)
static void start_screen_update(bool force)
{
    if (have_ui) {
        EN(A_START);
    }
    if (!have_ui || !st.root) {
        return;
    }
    if (!dg_due(st_gate, now_ms(), force)) {
        return;
    }
    // one line of text that changes with the phase: the message of progress(), else the step's own words; nothing is stopped by the host after the hand-over step
    const char *line = st_step < STEPS ? (st_msg[0] ? st_msg : step_name[st_step]) : 0;
    if (st_shown_step != st_step) {
        trx_start_step(&st, line, st_step >= STEP_HANDOVER ? "" : "RUN/STOP or <- stops the start");     // line and hint together: one redraw of the panel
        if (line) {
            snprintf(st_shown_msg, sizeof(st_shown_msg), "%s", st_msg);
        }
        st_shown_step = st_step;
    } else if (line && strcmp(st_msg, st_shown_msg)) {
        trx_start_text(&st, line);           // only the line changes within a step: one label, no page change
        snprintf(st_shown_msg, sizeof(st_shown_msg), "%s", st_msg);
    }
    if (st_shown_pct != st_pct && st_step < STEPS) {
        trx_start_bar(&st, st_pct);
        st_shown_pct = st_pct;
    }
    trx_lv_handler();
}

// The bench: the start bar's fill in pixels (0: hidden) and the track's width.
int hostui_test_start_bar(int *track_w)
{
    return trx_start_bar_px(&st, track_w);
}

static void start_screen_close(void)
{
    trx_start_close(&st);
    if (st.root) {
        trx_lv_handler();
    }
}

static bool abort_key(void)
{
    int k;
    while ((k = host_getch_nowait()) >= 0) {
        if (k == KEY_BREAK || k == KEY_ESCAPE) {
            return true;
        }
    }
    return false;
}

static int progress(int step, int pct, const char *msg, void *)
{
    bool newstep = step != st_step;
    if (newstep) {
        printf("[host] step %d: %s\n", step, step_name[step]);
    }
    st_step = step;
    st_pct = pct;
    snprintf(st_msg, sizeof(st_msg), "%s", msg ? msg : "");
    hostapi_flow_progress(pct < 0 ? 0 : pct, pct < 0 ? 0 : 100, msg ? msg : step_name[step]);     // T356 D6: the network gets the screen's number, a step without one as text (total 0)
    // T297 S6: a step change is drawn at the next due draw (at most twice a second), not at once. T304 (UX review): a new line after the hand-over step is drawn at once:
    // nothing follows it on the panel while the settings seesaw runs (its CS_SAY, its medium wait's line)
    start_screen_update(step >= STEP_HANDOVER && st_msg[0] && strcmp(st_msg, st_shown_msg) != 0);
    static uint32_t last_poll;
    uint32_t t = now_ms();
    if (!newstep && t - last_poll < 50) {
        return 0;
    }
    last_poll = t;
    if (abort_key()) {
        printf("[host] RUN/STOP: abort requested at step %d (%d percent)\n", step, pct);
        return 1;
    }
    return 0;
}

// T414 D3, D6: the search before a start (romimport.h ri_start). Its line stands on the start panel; a direct start shows it on its overlay text.
// hint_r: the start came from a menu entry and was refused while it read the file (missing, changed, damaged): the person is told
// what to do about the entry. The check at the start of the host is gone (T101 S10); this is where a bad file is found.
static char st_err_last[240];
static void start_fail(const char *why, bool hint_r = false)
{
    printf("[host] start failed: %s\n", why ? why : "failed");
    hint_r = hint_r && why && strcmp(why, CORE_ABORTED) != 0;
    char em[240];
    snprintf(em, sizeof(em), "%s. %sAny key returns to the menu.", why ? why : "failed",
             hint_r ? "Press R on the entry in the menu to check it again. " : "");
    snprintf(st_err_last, sizeof(st_err_last), "%s", em);
    if (st.err) {
        trx_start_error(&st, em);
        start_screen_update(true);
    }
    hostapi_ask(em, KEY_RETURN, KEY_RETURN);                   // any key leaves: the service answers either way with RETURN
    while (host_getch() < 0) {
        vTaskDelay(20);
    }
    hostapi_ask("", 0, 0);
    start_screen_close();
}

namespace {
struct RomsSay {
    const HcStartHooks *h;
    bool direct;
    char shown[200];
};
bool roms_say(void *ctx, const char *line)
{
    RomsSay &s = *(RomsSay *)ctx;
    const bool fresh = strcmp(line, s.shown) != 0;
    snprintf(s.shown, sizeof(s.shown), "%s", line);
    char first[160];
    snprintf(first, sizeof(first), "%s", line);
    char *rest = strchr(first, '\n');
    if (rest) {
        *rest++ = 0;
    }
    if (s.direct) {
#ifndef HOSTUI_RENDER_TEST             // the render bench has no text layer and no direct start
        if (fresh) {
            if (!rest && strlen(first) > 40 && (rest = strrchr(first, ' ')) != 0) {      // 40 characters a row
                *rest++ = 0;
            }
            char two[100], names[48] = "";
            if (rest && line[strlen(first)] == '\n') {          // the missing ROMs: whole names on the one row
                ri_cut_names(rest, names, sizeof(names), 40);
                rest = names;
            }
            snprintf(two, sizeof(two), "%s%s%s", first, rest ? "\n" : "", rest ? rest : "");
            ovtext_line(two);
        }
#else
        (void)fresh;
#endif
        return s.h->progress(0, 0, NULL, s.h->ctx) != 0;
    }
    const bool stop = s.h->progress(st_step, PROGRESS_NONE, first, s.h->ctx) != 0;      // the step stays, the line changes; the bar of the step before goes
    if (fresh) {
        start_screen_update(true);
        if (have_ui && st.err) {
            trx_start_notice(&st, rest ? rest : "");
            trx_lv_handler();
        }
    }
    return stop;
}
void roms_wait(void *, int ms) { vTaskDelay(pdMS_TO_TICKS(ms)); }
void roms_log(void *, const char *line)
{
    printf("%s\n", line);
    startrec_event("%s", !strncmp(line, "[host] ", 7) ? line + 7 : line);
}
uint32_t roms_now(void *) { return now_ms(); }
}  // namespace

static int core_roms_start(const char *cor, const HcStartHooks &h, bool direct, const char **why)
{
    RomsSay s = { &h, direct, "" };
    const RiStartIo io = { &s, roms_say, roms_wait, roms_log, roms_now };
    cache_clock() = now_ms;                                     // T419 D8
    const int r = ri_start(*host_cores(), *hostfs_fo(), hostfs_page, hc_folder_there, cor, hs_romdir(), io, why);
    if (hs_romdir()[0]) {                                       // T419 D5; without the folder nothing was read
        host_table_save();
    }
    if (!direct && have_ui && st.err && s.shown[0]) {
        trx_start_notice(&st, "");
    }
    return r;
}

// The menu's way of starting (hostui.cc paints, host_core.cc decides the order: hc_start_sequence). The same sequence serves the direct boot.
static bool st_abort_key(void *) { return abort_key(); }
static void st_pause(void *, int ms) { vTaskDelay(pdMS_TO_TICKS(ms)); }
static void st_settle(void *)
{
    start_screen_update(true);
    printf("[host] start panel: %u draws in %u ms\n", (unsigned)st_gate.draws, (unsigned)(now_ms() - st_first_draw_ms));
    startrec_event("start panel: %u draws in %u ms", (unsigned)st_gate.draws, (unsigned)(now_ms() - st_first_draw_ms));   // T297 M2: startlog.txt is where the board videos are read
}
static uint32_t lap_t0;
static void st_lap(void *, const char *what)
{
    if (!what) {
        lap_t0 = core_cycles();
        return;
    }
    printf("[host] %s in %u ms\n", what, (unsigned)((core_cycles() - lap_t0) / CORE_CYC_PER_MS));
}
static void st_before_jump(void *, bool) { }
static void st_cfg_failed(void *) { cfg_after(HCR_SAVE_FAILED); }          // the moved order could not be written before the start: the same note as any failed save
static const HcStartHooks menu_start_hooks = { progress, st_abort_key, st_pause, st_settle, st_lap, st_before_jump, NULL, st_cfg_failed };

// T360: the machine is about to go (a core starts, the power is switched): no new upload, and the one that runs ends with this sentence for its page and its part removed. An upload whose
// client is silent ends after the transport's 5 s. False: it did not end (a slow network drive): then the machine stays.
#ifndef HOSTUI_RENDER_TEST
static bool uploads_stop(const char *why)
{
    webfile_up_stop(why);
    const uint32_t t0 = now_ms();
    while (webfile_up_running() && now_ms() - t0 < 8000) {
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    if (webfile_up_running()) {
        printf("[host] an upload of the page did not end\n");
        webfile_up_stop(0);
        return false;
    }
    return true;
}
static void uploads_go(void) { webfile_up_stop(0); }
#else
static bool uploads_stop(const char *) { return true; }
static void uploads_go(void) { }
#endif
static bool move_uploads_stop(void) { return uploads_stop("The board moves the MultiCore folder now. The file was not kept: send it again afterwards."); }
static void move_decided(void) { hs_move_ask_done(); }
static const HcMoveGate move_gate = { move_uploads_stop, uploads_go, hostfs_hold, move_decided };
static uint32_t g_power_t;                               // when the module took the command: the power goes about a second later; when it does not, web_hold_poll lets uploads in again
static bool power_now(bool off, const char **why)
{
    if (!uploads_stop("The board is switched off or started again now. The file was not kept: send it again when the board is back.")) {
        *why = "an upload from the browser is still running";
        return false;
    }
    hc_order_flush();
    if (!(off ? esp_power_off(why) : esp_power_cycle(why))) {
        uploads_go();
        return false;
    }
    g_power_t = now_ms() | 1;
    return true;
}

// T115: a full firmware (.cfw). Same screen, its own steps; nothing is handed over unless every check passed.
static void start_full(const char *path, const char *title, bool verify)
{
    FlowScope flow_("start", title, true);
    hc_ui_changed();
    char tt[96];
    snprintf(tt, sizeof(tt), "Starting %s", title);
    st_step = STEP_VERIFY;
    st_pct = PROGRESS_NONE;
    printf("[host] %s from %s (full firmware)\n", tt, path);
    start_screen_open(tt);
    start_screen_update(true);
    if (!uploads_stop("The board starts a core now. The file was not kept: send it again when the menu is back.")) {
        start_fail("an upload from the browser is still running", false);
        return;
    }
    const HcStartEntry entry = { path, true, 0, verify };
    HcStartOutcome oc;
    const char *why = hc_start_sequence(entry, HC_START_MENU, menu_start_hooks, &oc);
    uploads_go();
    start_fail(why, !verify && !oc.staged);
}

// A question that ended by itself (its time was over, the browser answered or took it back): a key of the board pressed for it just then is not for the screen behind it (key_quiet)
static uint32_t g_quiet_t;
static void question_gone(void) { g_quiet_t = now_ms() | 1; }

// T115 D5 (Q2): the way back is a power cycle, and nothing else is said. RETURN starts, any other key leaves it.
static char last_confirm[200];
static int n_confirms;
static bool confirm_full(const char *title)
{
    snprintf(last_confirm, sizeof(last_confirm), "%s replaces the host. The way back is to switch the power off and on.", title);
    n_confirms++;
    EN(A_START);
    if (cf_root) {
        {
            TrxPage page(cf_root);
            trx_lbl_set(cf_title, "Start full firmware?");
            trx_lbl_set(cf_text, last_confirm);
            trx_lbl_set(cf_hint, CF_START);
        }
        trx_lv_handler();
    }
    int k;
    hostapi_ask(last_confirm, KEY_RETURN, KEY_ESCAPE, hc_ui_remote_ask());      // a remote start: no after 60 s; RETURN at the board: no time-out
    while ((k = host_getch()) < 0) {
        vTaskDelay(20);
    }
    if (!hostapi_key_local()) {
        question_gone();
    }
    hostapi_ask("", 0, 0);
    if (cf_root) {
        trx_page_hide(cf_root);
        trx_lv_handler();
    }
    hc_ui_changed();
    return k == KEY_RETURN;
}

// ---- T203: the start log (startfile.h) ---------------------------------------------------------------------------------------
// The record is kept in RAM during the start and written once, when the decision is made; a later event (a key or the network
// starting a core) adds its line and writes the block again. No SD card or a read-only one: nothing is written, the next call tries again.
static void slog_flush(void)
{
    if (startrec_decided()) {
        hostreport_startlog_store(APP_VERSION_STRING, APP_BUILD_DATE);
    }
}
static void core_record_flush(void) { slog_flush(); }
// T383 D9: the settings and what became of the last power cycle, after the decision's own lines
static void slog_facts(void)
{
    const StickWait &sw = directboot_stick_wait();          // T411 D5: only a start that waited for the settings stick has the line
    if (sw.end != STICK_NONE) {
        char w[120];
        stickwait_log(sw, w, sizeof(w));
        startrec_event("%s", w);
    }
    startrec_event("last start by power cycle: %s", legacy_fast_text());
    wifi_net_status(&c_wifi);
    static char t[1024];
    hc_settings_text(t, sizeof(t));
    char l[180];
    int o = 0;
    for (char *p = t; *p;) {                                 // several settings on a line: the block is small
        char *e = strchr(p, '\n');
        if (!e) {
            break;
        }
        *e = 0;
        const int n = (int)strlen(p);
        if (o && o + n + 3 >= (int)sizeof(l)) {
            startrec_event("settings: %s", l);
            o = 0;
        }
        o += snprintf(l + o, sizeof(l) - o, "%s%s", o ? "; " : "", p);
        p = e + 1;
    }
    if (o) {
        startrec_event("settings: %s", l);
    }
}
static const char *start_origin = "menu (key or network request)";
static void slog_started(void)
{
    startrec_event("started by: %s", start_origin);
    slog_flush();
}

static bool confirm_patch_esp(const char *file);   // T271: defined with the other pages (fm_draw and the key loop are below)

// A start from the menu: a .cfw goes the full-firmware way, a .cor the core way. ask: the person pressed RETURN or S
// (a direct boot has no one to ask; a network request asks the same question, which is a service question).
static bool apps_leave(void);
static void start_any(const char *path, const char *title, const BootEntry *trusted, bool ask)
{
    if (!apps_leave()) {                                     // T324 D6
        return;
    }
    slog_started();
    if (is_full(path)) {
        // Alex 2026-10-28: "We don't need this requester before the start of a large core." Only foreign firmware (.cfw / .ue2) asks.
        if (!ask || !cfw_is_name(path) || confirm_full(title)) {
            // T271 D2, D16: a start with a patch asks "Boot anyway?" when the module is older or not read (the direct boot too: it waits here for the key)
            const char *pc = hc_start_config();
            if (hc_txp_defcfg(pc) && !confirm_patch_esp(hc_txp_defcfg_file(pc))) {
                STARTLOG("patch: not started, the ESP32 question was answered no");
                return;
            }
            start_full(path, title, !hc_entry_hashed(trusted));   // T297 D14: an entry hashed when it was added and unchanged since is not hashed again; anything else is checked when copied
        }
        return;
    }
    // T284: a .cor that is no large core is a partial core of 0.3.x; its row is ES_PARTIAL and hc_startable is false, so the keys never get here. A start that asks anyway
    // (a network request for a path, a stale selection) gets the same refusal as the row.
    const char *why = cor_result_str(COR_ERR_PARTIAL);
    printf("[host] %s: %s\n", path, why);
    start_screen_open(title);
    start_screen_update(true);
    start_fail(why, false);
}


// ---- the format (T111) ------------------------------------------------------------------------------------------------------------------
// Reached from the media level of the File Browser with F. One modal loop in the UI task (like a core start): while it runs nothing else of
// the UI runs, so no key starts a core; a command from the network is answered "busy" and dropped, never kept for later.
// There is no route for it in webui.cc and no state of it in the snapshot (D9, S3).
typedef TrxFlowData FmPage;

#ifdef HOSTUI_RENDER_TEST
static bool fm_kept;          // fm_close left the page standing for the bench's picture: for the program it is closed
#else
static const bool fm_kept = false;
#endif
static bool page_over_keys(void) { return hc_setov_is_open() || (fm.root && fm.up && !fm_kept); }
static FmPage fm_last;               // what the panel shows now (the bench reads it)
static int fm_pages;                 // pages drawn, for the bench
static uint32_t fm_last_draw;

// A new page (T167 5.9) and a tick of the page that is up are told apart by what is drawn: the title, the frame colour, the input field, the bar
// being there and the colour of any line are the page; the text of a line, the message, the hint and the bar's value are what a tick changes.
// A page is drawn through TrxPage (one redraw of the panel); a tick changes its labels in place, so a number does not redraw 760x440 pixels.
static void overlay_state_forget(void)
{
    st_shown_step = -1;
    st_shown_pct = -2;
    dl_flow_up = false;
    trx_flow_forget(&fm);
}
static bool apps_up;                                  // T324: an application's page is drawn
static const HcPage *fm_src;                                  // T389: the page of a flow that is drawn now: its answers, its list
// The page as the service sees it (hostdomain.h): the same lines the panel shows, without colours.
static void fm_tell(const FmPage &pg)
{
    HostPageInfo hp;
    memset(&hp, 0, sizeof(hp));
    snprintf(hp.title, sizeof(hp.title), "%s", pg.title);
    for (int i = 0; i < FM_LINES && i < 8; i++) {
        if (pg.line[i][0]) {
            snprintf(hp.line[hp.nlines++], sizeof(hp.line[0]), "%s", pg.line[i]);
        }
    }
    snprintf(hp.hint, sizeof(hp.hint), "%s", pg.hint);
    snprintf(hp.msg, sizeof(hp.msg), "%s", pg.msg);
    hp.input = pg.input;
    snprintf(hp.typed, sizeof(hp.typed), "%s", pg.typed);
    hp.bar = pg.bar;
    snprintf(hp.pct, sizeof(hp.pct), "%s", pg.pct);
    const HcJob *job = hc_job_current();
    hp.late = job && !job->can_cancel;
    if (const HcPage *p = fm_src) {
        if (p->nrows) {                                       // the service has it as a list: its rows are the items, the keys move the page's own cursor
            char sub[260];
            snprintf(sub, sizeof(sub), "%s%s%s", p->line[0], p->line[0][0] ? "    " : "", p->hint);
            hostapi_pick(p->title, p->rows, p->nrows, p->sel, sub);
            hostapi_pump();
            return;
        }
        hp.scroll = p->scroll;
        snprintf(hp.ask, sizeof(hp.ask), "%s", p->ask);
        for (int i = 0; i < p->nchoice; i++) {
            HostChoice &c = hp.choice[hp.nchoice++];
            snprintf(c.id, sizeof(c.id), "%s", p->choice[i].id);
            snprintf(c.label, sizeof(c.label), "%s", p->choice[i].label);
            c.key = p->choice[i].key;
        }
        if (hp.nchoice) {
            snprintf(hp.yes, sizeof(hp.yes), "%s", hp.choice[0].label);
        }
    }
    const bool waits = pg.bar < 0 && (hp.nchoice || hp.input);
    hostapi_page(hp, !waits ? 0 : hp.nchoice ? hp.choice[0].key : KEY_RETURN, KEY_ESCAPE, waits && hp.nchoice != 1);
    hostapi_pump();                                           // a progress page is drawn between steps: the service runs, a remote cancel arrives
}

static void fm_draw(const FmPage &pg, bool force = true)
{
    fm_last = pg;
    fm_pages++;
    fm_tell(pg);
    if (apps_over_job()) {                                // the application's text screen shows the job: this page is not drawn
        apps_job_draws();
        return;
    }
    if (apps_scr && sj_active()) {
        apps_job_draws();                                 // the job asks now: the host's screen is back before it draws
    }
    if (have_ui) {
        EN(A_START);
    }
    if (!have_ui || !fm.root) {
        return;
    }
    uint32_t t = now_ms();
    if (!force && t - fm_last_draw < UPDATE_MS) {
        return;
    }
    fm_last_draw = t;
    bool newpage = trx_flow_is_new(&fm, pg);
    if (!fm.up) {                                       // the page comes up: its keys are the footer from now on
        snprintf(fm_foot_saved, sizeof(fm_foot_saved), "%s", lv_label_get_text(foot_label));
    }
    if (strcmp(lv_label_get_text(foot_label), pg.hint)) {
        set_foot(foot_label, pg.hint);
        if (newpage) {
            trx_lv_handler();                           // the footer is its own small refresh, so that the page change below stays one area
        }
    }
#ifdef HOSTUI_RENDER_TEST
    fm_kept = false;
#endif
    dl_flow_up = false;                                 // #496: the page on fm is this flow's now, F5's busy page does not hide it
    trx_flow_apply(&fm, pg);
    trx_lv_handler();
}

#ifdef HOSTUI_RENDER_TEST
static bool fm_keep;                 // the bench keeps the page up to take its picture
#endif
static void fm_close(void)
{
    hostapi_page_end();
    hostapi_pick_end();
#ifdef HOSTUI_RENDER_TEST
    if (fm_keep) {
        fm_kept = true;
        return;
    }
#endif
    dl_flow_up = false;
    if (fm.root) {
        const bool was_up = fm.up;
        trx_flow_hide(&fm);
        if (was_up) {
            set_foot(foot_label, fm_foot_saved);
            if (nv.view == V_BROWSE) {
                browse_foot();                          // the row under the cursor may be another one by now
            }
        }
        trx_lv_handler();
    }
}

// ---- T360 D13: what the board holds while the browser works ------------------------------------------------------------------------------------------------
// The settings overlay (opened from the page; one state in host_core_webcfg.cc, drawn here in the manner of the config overlay) and an upload that runs (a page of F5's reads, fm_draw): BACK there
// ends the overlay or cancels the upload. Not a modal loop: each pass of the main loop looks (web_hold_poll), the keys come through on_key (web_hold_key), the service and every other task go on.
// 1 the settings overlay, 2 an upload.
static struct { int kind; uint32_t drawn; uint32_t rev; } wh;
static bool sj_active(void);
#ifndef HOSTUI_RENDER_TEST
static void web_hold_page(const char *title, const char *l0, const char *l1, const char *hint, int bar, const char *pct, bool force)
{
    FmPage pg;
    memset(&pg, 0, sizeof(pg));
    snprintf(pg.title, sizeof(pg.title), "%s", title);
    pg.border = C_HOST;
    snprintf(pg.line[0], sizeof(pg.line[0]), "%s", l0);
    pg.lcol[0] = C_INK;
    snprintf(pg.line[1], sizeof(pg.line[1]), "%s", l1);
    pg.lcol[1] = C_MUTED;
    pg.bar = bar;
    snprintf(pg.pct, sizeof(pg.pct), "%s", pct);
    snprintf(pg.hint, sizeof(pg.hint), "%s", hint);
    fm_draw(pg, force);
    trx_lv_handler();
}
#endif
static void ww_pick_end(void *);
static void setov_draw(bool fresh)
{
    EN(A_WIFI);
    HcSetView v;
    hc_setov_view(&v);
    TrxCfgItem it[OC_MAX];
    const int n = v.n < OC_MAX ? v.n : OC_MAX;
    for (int i = 0; i < n; i++) {
        it[i].name = v.row[i].name;
        it[i].autob = false;
        it[i].patch = v.row[i].kind == HC_SETROW_HEAD ? 6 : v.row[i].kind == HC_SETROW_SAVED ? 3 : v.row[i].kind == HC_SETROW_DEFAULT ? 4 : 5;
        it[i].patch_text = v.row[i].value;
    }
    const TrxCfgFill f = { v.title, v.sub, tone_col(HCT_MUTED), it, n, v.sel, v.msg, tone_col(v.tone) };
    if (fresh) {
        TrxPage page(oc_root);
        trx_cfgov_fill(&oc, f);
    } else {
        trx_cfgov_fill(&oc, f);
    }
    set_foot(foot_label, v.legend);
    trx_lv_handler();
}
#ifdef HOSTUI_RENDER_TEST
void hostui_test_setov_draw(bool fresh) { setov_draw(fresh); }          // the bench draws the settings overlay of the state hc_setov_start made
#endif
#ifndef HOSTUI_RENDER_TEST
static void web_hold_poll(void)
{
    if (g_power_t && now_ms() - g_power_t > 15000) {            // the power did not go
        g_power_t = 0;
        uploads_go();
    }
    if (sj_active() || fmt_active || apps_up || apps_scr || hostapi_flow_running()) {
        wh.drawn = 0;                                           // another page of the board is up: nothing is drawn over it (an upload goes on without it); the overlay is drawn again after it
        return;
    }
    char sel[220];
    WebUpState us;
    const bool so = hc_setov_is_open();
    const bool up = !so && webfile_up_state(&us);
    const int want = so ? 1 : up ? 2 : 0;
    if (want != wh.kind) {
        if (wh.kind == 1) {
            ww_pick_end(0);
            need_full = true;
            if (!want) {
                hc_web_cfg_back();                              // the settings were opened from the core's config list: closing them returns to it
                if (hc_cfgov_is_open()) {
                    hc_ui_cfgov_draw(true);
                    hc_ui_changed();
                }
            }
        } else if (wh.kind) {
            fm_close();
            need_full = true;
        }
        if (want == 1) {
            hostapi_pick_end();                                 // the config overlay the page opened it from is gone (HWC_EDIT closed it): the service's pick list with it
        }
        wh.kind = want;
        wh.drawn = 0;
        hostapi_hold(want == 2 ? "upload" : 0);
    }
    if (!want && webfile_up_finished(sel, sizeof(sel))) {         // an upload ended (seen or not: a small one is over within a pass): the rows are read again and the new file is the cursor's, here as in the page
        const char *bn = strrchr(sel, '/');
        if (hc_nav().view == HCV_BROWSE && hc_nav().br_mode == HCB_NORMAL) {
            browse_load();
            for (int i = 0; bn && i < hc_nav().bn; i++) {
                if (!strcmp(hc_nav().bl[i].name, bn + 1)) {
                    hc_nav_set_bsel(i);
                    break;
                }
            }
            need_full = true;
        }
    }
    if (!want) {
        return;
    }
    const uint32_t t = now_ms();
    if (want == 1) {
        if (!wh.drawn || wh.rev != hc_setov_rev()) {
            setov_draw(!wh.drawn);
            hc_ui_changed();                                    // the service publishes the same rows to the page
            wh.rev = hc_setov_rev();
            wh.drawn = t | 1;
        }
    } else if (want == 2 && (!wh.drawn || t - wh.drawn >= 200)) {
        char l0[140], l1[64];
        snprintf(l0, sizeof(l0), "%s", us.name);
        const int bar = us.total ? (int)(us.got * 100 / us.total) : 0;
        snprintf(l1, sizeof(l1), "%d %s, into the folder open here", bar, "%");          // the firmware's printf has no %% (it prints both)
        web_hold_page("Upload from the browser", l0, l1, "<- or ESC cancels", bar, "", !wh.drawn);
        wh.drawn = t | 1;
    }
}
// A key while the board holds a page: the settings overlay takes every key (UP/DOWN, LEFT/RIGHT, RETURN, BACK = ESC or RUN/STOP; RETURN on a text opens the board's text entry), BACK cancels an upload.
static bool web_hold_key(int k)
{
    if (hc_setov_is_open()) {
        const int r = hc_setov_key(k);
        if (r == HC_SETOV_TEXT) {
            int mx;
            hc_ui_web_name(3, hc_setov_text(&mx));
        }
        return true;
    }
    if (!wh.kind) {
        return false;
    }
    if (k == KEY_ESCAPE || k == KEY_LEFT || k == KEY_BREAK) {
        webfile_up_cancel();
    }
    return true;
}
#else
static void web_hold_poll(void) { }
static bool web_hold_key(int) { return false; }
#endif

// A command from the network meanwhile: answered, not kept (the mailbox holds one; left in it, it would start a core the moment the format ends).
static void fm_service(void)
{
    hostapi_waiting();                                  // every page that waits for a key calls this: the service runs from here
    WebCmd c;
    if (web_take(&c)) {
        web_result("busy: a format is open on the device");
        printf("[host] network command %d dropped: a format is open\n", (int)c.kind);
    }
}

// ---- T139 D1/D2: delete, copy and move in the File Browser (the rules are fileops.cc's, the operations are host_core_flow_fileops.cc's; the glue is below flow_env) ------
static uint8_t fo_buf[32768] __attribute__((aligned(64)));

static const char *base_of(const char *path)
{
    const char *s = strrchr(path, '/');
    return s ? s + 1 : path;
}

// ---- the shared page helpers of the modal flows (restore, below) and the bench's hook ----------------------------------------------------------
// The conversion (T137 D9) and the ESP32 flows (T152 D8/S8/S9) are the core's: host_core_flow_convert.cc, host_core_flow_esp.cc.
#ifdef HOSTUI_RENDER_TEST
void (*hostui_cv_hook)(int phase, uint64_t done, uint64_t total);       // the bench presses a key in the middle of the write
#define CV_HOOK(p, d, t) do { if (hostui_cv_hook) hostui_cv_hook(p, d, t); } while (0)
#else
#define CV_HOOK(p, d, t) do { } while (0)
#endif

// ---- the flash and the staging areas the firmware flows work on (the flows themselves are the core's: host_core_flow_*.cc) ------------------------------------------
#ifdef HOSTUI_RENDER_TEST
Flash *hostui_test_flash;                                     // the bench's flash: a model with erase semantics
static uint8_t fw_bit_area[FWR_BIT_SLOT_FULL_MAX + 8192], fw_app_area[FWR_APP_SLOT_MAX + 8192];
#define FW_FLASH()   (hostui_test_flash)
#define FW_BIT_BUF   (fw_bit_area)
#define FW_APP_BUF   (fw_app_area)
#else
#define FW_FLASH()   (get_flash())
#define FW_BIT_BUF   ((uint8_t *)FW_STAGE_BIT)
#define FW_APP_BUF   ((uint8_t *)FW_STAGE_APP)
#endif

static bool fw_written;                                       // a restore was written in this session: the running firmware is not what is in the flash
static char last_fw_why[160];

// ---- T152 D3/D5: the MultiCore update from a .txu (U) -------------------------------------------------------------------------------------
// Our own host and/or host app, separate from restoring the vendors' firmware (D2): its own module (txu.cc), its own pages. Shares only the lowest layer with the
// restore: the flash chip check, the check before the first erase, the write and its read-back (flashfw.cc), the two questions (fwconfirm.cc).
//   check page     the file is read into DDR2 and every part checked against its SHA-256; ESC cancels, nothing is written
//   question 1/2   what is replaced, what it does to the cores (D1), what is skipped; "Y"; "Y" again (no time limit); every other key is No
//   progress       only the parts that are written; from the first erase on every key is read and dropped
//   result         written and read back, or the page that says the flash may not boot and offers the write again from memory
// The flows' pages and their order are host_core_flow.cc's (hc_update_run, ...): they come as data (HcPage), this file draws them and reads the keys.
static char last_up_why[160];                                 // the reason of the last failed write of the update or the ESP32 (the bench reads it)
static uint32_t tone_col(int t)
{
    switch (t) {
    case HCT_INK: return C_INK;
    case HCT_MUTED: return C_MUTED;
    case HCT_OK: return C_OK;
    case HCT_WARN: return C_WARN;
    case HCT_BAD: return C_BAD;
    case HCT_HOST: return C_HOST;
    }
    return 0;
}
static void page_to_fm(const HcPage &p, FmPage *pg)
{
    memset(pg, 0, sizeof(*pg));
    snprintf(pg->title, sizeof(pg->title), "%s", p.title);
    pg->border = tone_col(p.border);
    for (int i = 0; i < FM_LINES && i < HC_PAGE_LINES; i++) {
        snprintf(pg->line[i], sizeof(pg->line[i]), "%s", p.line[i]);
        pg->lcol[i] = tone_col(p.lcol[i]);
    }
    pg->input = p.input;
    snprintf(pg->typed, sizeof(pg->typed), "%s", p.typed);
    snprintf(pg->msg, sizeof(pg->msg), "%s", p.msg);
    pg->mcol = tone_col(p.mcol);
    pg->bar = p.bar;
    snprintf(pg->hint, sizeof(pg->hint), "%s", p.hint);
    snprintf(pg->pct, sizeof(pg->pct), "%s", p.pct);
    pg->hint_foot = p.hint_foot;
}
static void fe_draw(void *, const HcPage &p, bool force)
{
    FmPage pg;
    page_to_fm(p, &pg);
    if (HcJob *j = hc_job_current()) {
        const bool done = j->state == HCJ_RESULT;
        char why[160];
        snprintf(why, sizeof(why), done ? "It is done: the board shows how it went (%s)." : "%s: what is being written now cannot be stopped.", p.title);
        hostapi_flow_cancelable(j->can_cancel && !done, why);
    }
    fm_src = &p;
    fm_draw(pg, force);
    fm_src = 0;
}
// While an application's text screen stays over a file job, its keys go to it; RUN/STOP and ESC are the job's, as on the job's own page.
static int fe_getch_nowait(void *)
{
    if (!apps_over_job()) {
        return host_getch_nowait();
    }
    for (int n = 0; n < 24; n++) {
        const int k = menu_getch();
        if (k <= 0 || k == KEY_BREAK || k == KEY_ESCAPE) {
            return k > 0 ? k : -1;
        }
        hostapps_key(k);
        apps_dirty = true;
    }
    return -1;
}
static int fe_getch(void *) { return host_getch(); }
static void fe_idle(void *) { fm_service(); }
static void fe_sleep(void *, int ms) { vTaskDelay(pdMS_TO_TICKS(ms)); }
static void fe_hook(void *, int phase, uint64_t a, uint64_t b) { CV_HOOK(phase, a, b); }
static void fe_note(void *, const char *text, int tone) { set_note(text, tone); }
static void fe_refused(void *, const char *l0) { snprintf(last_fw_why, sizeof(last_fw_why), "%s", l0); }
static void fe_write_failed(void *, const char *why) { snprintf(last_up_why, sizeof(last_up_why), "%s", why); }
static void fe_log(void *, const char *line) { printf("%s\n", line); }
static uint32_t fe_now(void *) { return now_ms(); }
static Flash *fe_flash(void *) { return FW_FLASH(); }
static uint8_t *fe_bit_buf(void *) { return FW_BIT_BUF; }
static uint8_t *fe_app_buf(void *) { return FW_APP_BUF; }
static CorSource *fe_open(void *, const char *path) { return board_fs.open(path); }
static int fe_list(void *, const char *dir, HostDirEntry *out, int max, bool only_bundles) { return hostfs_list(dir, out, max, only_bundles); }
static bool fe_power_cycle(void *, const char **why) { return power_now(false, why); }
static bool fe_flash_locked(void *) { return flashprot_is_locked(); }          // #499: a host update asks before it reads the file
static bool sj_granted_now(void);
static bool fe_ask_once(void *) { return flashprot_ask(false, flashprot_enabled(), sj_granted_now()) == FPA_ONCE; }   // #499: the setting is on, the chip is open: asks, unless this update was allowed at F5
static bool fe_updated(void *) { return hs_wizard_mark_update(); }        // T299 D15: the next start plays the update flow once
static bool ue_power(void *, bool off, const char **why) { return power_now(off, why); }     // T305
// T327 D10: F8 > Format flash drive. The drive's lock is held throughout (it waits for the boot check and the recovery copy's writer); the fast-start record names files
// on the drive, so it is cleared first; then mediaglue lets go of the drive and formats it. Nothing is kept: the person copies the files back by FTP.
static bool ue_format_flash(void *, const char **why)
{
    static char w[96];
    if (const char *b = hc_fh_blocked()) {          // review 2, finding 8: the answer may come after a boot check started: refused, never a wait in the UI task
        *why = b;
        return false;
    }
    FdriveHold hold("the format");                  // T327: no other writer of the flash drive runs beside the format
    legacy_fast_clear();
    printf("[host] flash drive: formatting (F8)\n");
    if (!media_reformat_flash(w, sizeof(w))) {
        *why = w;
        return false;
    }
    return true;
}

// T271 D2, D8, D16: the question before a start with a patch. True: go on (no question due, or yes). Y remembers the pair (patch, module version); N remembers nothing.
static bool confirm_patch_esp(const char *file)
{
    HcEspAsk q;
    hc_patch_esp(file, &q);
    if (!q.ask) {
        return true;
    }
    HcPage pg;
    hc_patch_esp_page(&pg, q);
    fmt_active = true;                                  // nothing else starts while the question is up
    hc_ui_changed();
    fe_draw(0, pg, true);
    int k;
    while ((k = host_getch()) < 0) {
        fm_service();
        vTaskDelay(20);
    }
    fm_close();
    fmt_active = false;
    hc_ui_changed();
    const bool yes = k == 'y' || k == 'Y';
    if (yes && hc_patch_esp_answer(file, true) == HCR_SAVE_FAILED) {
        printf("[host] the answer could not be written to %s: the question comes again next time\n", setloc_cpath(SETF_TXP_CFG));
    }
    return yes;
}
static const HcFlowEnv flow_env = { fe_draw, fe_getch_nowait, fe_getch, fe_idle, fe_sleep,
#ifdef HOSTUI_RENDER_TEST
                                    fe_hook,
#else
                                    0,
#endif
                                    fe_note, fe_refused, fe_write_failed, fe_log, fe_now, fe_flash, fe_bit_buf, fe_app_buf, fe_open, fe_list, fe_power_cycle, 0, fe_updated, fe_flash_locked, fe_ask_once };
static const HcFlowEnv &flow_env_ref(void) { return flow_env; }

// ---- the WiFi page's actions and modals: the screen's side (host_core_flow_wifi.cc runs them) ----
static void ww_note(void *, const char *text, int tone) { net_note(text, tone); }
static const char *ww_set_name(void *, int row) { return hc_wifi_net_set_name(row); }
static bool ww_panels(void *)
{
    EN(A_WIFI);
    return wl_root && we_root && oc_root;
}
static int ww_pick_rows(void *)
{
    EN(A_WIFI);
    return wl_rows;
}
static int ww_entry_vis(void *) { return wifi_entry_vis(); }
static bool ww_list_up(void *) { return wl_root && !lv_obj_has_flag(wl_root, LV_OBJ_FLAG_HIDDEN); }
static void ww_draw_pick(void *, const HcWifiPick &p, bool fresh)
{
    if (fresh && fm.root && fm.up) {                          // T358: a list after a page of the same flow (the bar of the move, then "Keep the old copy"): the page lies over the list
        fm_close();
    }
    wifi_pick_show(p, fresh);
    trx_lv_handler();
}
static void ww_pick_end(void *)
{
    hostapi_pick_end();
    trx_page_hide(wl_root);
    trx_page_hide(oc_root);
    trx_lv_handler();
    hc_ui_changed();
}
static bool ww_entry_open(void *)
{
    bool was_up = ww_list_up(0);                          // the entry stands alone, the list comes back after it
    if (was_up) {
        trx_page_hide(wl_root);
    }
    return was_up;
}
static void ww_draw_entry(void *, const HcWifiEntry &e, bool first)
{
    if (first) {
        TrxPage page(we_root);
        trx_entry_head(&we, e.title, e.sub, e.keys);
        we_draw(e);
    } else {
        we_draw(e);
    }
    trx_lv_handler();
}
static void ww_entry_end(void *, bool list_was_up)
{
    trx_page_hide(we_root);
    if (list_was_up) {
        TrxPage page(wl_root);
    }
    trx_lv_handler();
    hostapi_entry_end();
    hc_ui_changed();
}
static void ww_history(void *, const char *text) { hostapi_history(text); }
static bool ww_arm_yes(void *) { return hc_arm_yes(); }
static const HcWifiEnv wifi_env = { &flow_env, &c_wifi, &c_wcfg, &c_wcfg_ok, ww_set_name, ww_note, ww_panels, ww_pick_rows, ww_entry_vis, ww_list_up, ww_draw_pick,
                                    ww_pick_end, ww_entry_open, ww_draw_entry, ww_entry_end, ww_history, ww_arm_yes, 0 };
static const HcWifiEnv &wifi_env_ref(void) { return wifi_env; }
// T328 D13: the Ethernet page runs the same rows on the cable's store (its read and write, hosteth.h); the panels, the entry field and the notes are the WiFi page's
static const char *ee_set_name(void *, int row) { return hc_eth_set_name(row - NS_DHCP); }
static const HcWifiEnv eth_env = { &flow_env, &c_wifi, &c_ecfg, &c_ecfg_ok, ee_set_name, ww_note, ww_panels, ww_pick_rows, ww_entry_vis, ww_list_up, ww_draw_pick,
                                   ww_pick_end, ww_entry_open, ww_draw_entry, ww_entry_end, ww_history, ww_arm_yes, 0, eth_net_cfg_get, eth_net_cfg_set, "Ethernet" };

// ---- the File Browser's file operations: the screen's side (host_core_flow_fileops.cc runs them) ----------------------------------------------------------------------
static bool fo_scope_begin(void *, const char *kind, const char *title, bool cancelable) { return hostapi_flow_begin(kind, title, cancelable); }
static void fo_scope_end(void *, bool own)
{
    if (own) {
        hostapi_flow_end(true, "");
    }
}
static void fo_progress_ui(void *, int pct, const char *label, const char *text)
{
    hostapi_flow_progress(pct, 100, label);
    if (text) {
        hc_note_set(text, HCT_MUTED);
        browse_note(nv.note, note_color());
        trx_lv_handler();
    }
}
// T360: the page's copy or move runs in slices; between them this draws the progress line and keeps the screen and the keys alive (a pass at most every 150 ms)
static bool web_job_tick(const char *text)
{
    static uint32_t last;
    const uint32_t t = now_ms();
    if (t - last < 150) {
        return false;
    }
    last = t;
    const int k = host_getch_nowait();
    if (k == KEY_ESCAPE || k == KEY_BREAK) {
        hostapi_local_key(KEY_ESCAPE);                   // the abort key of a cancelable flow: the job ends as cancelled
    }
    set_note(text, HCT_MUTED);
    refresh_current();
    trx_lv_handler();
    return true;
}
static void fo_busy(void *, const char *text)
{
    set_note(text, HCT_MUTED);
    refresh_current();
    trx_lv_handler();
}
static void fo_pick_end(void *) { hc_ui_pick_end(); }
static void fo_mark(void *, int entry) { lazy_mark(entry); }
static void fo_after_add(void *, int added, const char *path)
{
    cfg_after(added);
    int at = in_menu(path);
    if (at >= 0) {
        probe_entry(at);
    }
}
static void fo_reload(void *) { browse_load(); }
static void fo_batch_end(void *, const char *from, const FoNames *left) { hc_mark_set(from, left); hc_ui_changed(); }      // T393 D2: what was left out stays marked
static void fo_ask(void *, const char *text) { hostapi_ask(text, KEY_RETURN, KEY_ESCAPE); }
static const HcFoEnv fo_env = { &flow_env, fo_buf, sizeof(fo_buf), fo_scope_begin, fo_scope_end, fo_progress_ui, fo_busy, fo_pick_end, fo_mark, fo_after_add, fo_reload, fo_ask, 0, fo_batch_end };

static bool re_file_stat(void *, const char *path, uint32_t *size, uint32_t *mtime) { return hostfs_stat(path, size, mtime); }
static void re_write_failed(void *, const char *why) { snprintf(last_fw_why, sizeof(last_fw_why), "%s", why); }
static const HcRestoreEnv restore_env = { &flow_env, re_file_stat, fe_refused, re_write_failed, 0 };

// ---- the format (T111): the pages and the order are host_core_flow_format.cc's; this is the screen's side ---------------------------------
// One modal loop in the UI task (like a core start): while it runs nothing else of the UI runs, so no key starts a core; a command from the
// network is answered "busy" and dropped (fe_idle -> fm_service), never kept for later. There is no route for it in webui.cc and no state of it in the snapshot (D9, S3).
static int ff_boot_rows(void *, const char *name) { return hc_boot_rows_on(name); }
static void ff_begin(void *)
{
    fmt_active = true;
    hc_ui_changed();
}
static void ff_end(void *)
{
    fm_close();
    fmt_active = false;
}
static const HcFormatEnv format_env = { &flow_env, ff_boot_rows, ff_begin, ff_end, 0 };

static const uint8_t *cve_icon(void *, const char *path, const char *name)
{
    static uint16_t icon[ICON_PX] __attribute__((aligned(4)));
    load_full_icon(path, name, icon);
    return (const uint8_t *)icon;
}
static uint8_t *cve_buf(void *, uint32_t *len)
{
    *len = sizeof(fo_buf);
    return fo_buf;
}
static const HcConvertEnv convert_env = { &flow_env, cve_icon, cve_buf, 0 };

// ---- T152 D8/S8/S9: the ESP32 inspection and write are the core's (host_core_flow_esp.cc); this is the screen's side. ------------------------------
static const HcEspEnv esp_env = { &flow_env, 0 };

// T265: the guard's board half is not in the render bench; there the answers are "no guard"
#ifdef HOSTUI_RENDER_TEST
static bool guard_flash_writer_busy(void) { return false; }
static bool guard_recovery_start(void) { return false; }
static void guard_poll_note(void) { }
#else
static bool guard_flash_writer_busy(void) { return guard_busy(); }
static bool guard_recovery_start(void) { return guard_info().start == GS_RECOVERY; }
static void guard_poll_note(void)
{
    char t[GUARD_NOTE_MAX];
    int tone;
    if (guard_take_note(t, sizeof(t), &tone)) {
        set_note(t, tone);
    }
}
#endif
// ---- the flows as jobs the loop steps (host_core_job.h) ---------------------------------------------------------------------------------------------------
// ue_flow starts a job and returns; the loop steps it (sj_pump) instead of reading keys, so the UI task is never inside a flow: a flow waits where it asks and the loop
// goes round. While a job runs nothing else of the UI runs (no key starts a core: fmt_active), as when the flows were one modal call each; what the person
// sees and presses is the same. sj_finish is what each flow's function did after the call.
enum { SJ_RESTORE = 1, SJ_UPDATE, SJ_CONVERT, SJ_INSPECT, SJ_FORMAT, SJ_RENAME, SJ_WIFI, SJ_REPAIR, SJ_UNLOCK, SJ_CHECKALL, SJ_ROMS, SJ_MCMOVE, SJ_TAKE, SJ_ASK, SJ_FILES, SJ_INSTALL, SJ_JOIN, SJ_CALL };
static struct {
    HcJob *job;
    FlowScope *scope;
    int kind;
    char arg[200];
    int index;
    bool granted;                                   // #499: this update was allowed at the question that came before its download (F5): it does not ask again
} sj;
static bool sj_active(void) { return sj.job != 0; }
static bool g_once_arm;                             // #499: set while hc_dl_resume starts the update the person just allowed
static bool sj_granted_now(void) { return sj.granted; }
static char g_dl_txu[220];                          // T389: the host update that an install job downloaded: its flow follows that job
// T389: the bar of an install that an operation started: for a client always, at the board as a page when F5 is not up
static void dl_job_page(void)
{
    if (!sj.job || sj.kind != SJ_INSTALL) {
        return;
    }
    static HcDlView v;
    hc_dl_view(&v);
    const int pct = v.pbar && v.prange > 0 ? (int)((int64_t)v.pval * 100 / v.prange) : -1;
    if (v.busy && nv.view == V_DOWNLOAD && fm.up) {
        fm_close();                                                 // the question "Where do the cores go?" is answered: F5 and its bar are the screen
    }
    if (v.busy && nv.view != V_DOWNLOAD) {
        HcPage pg;
        hp_page(&pg, HCT_HOST, v.ptitle);
        hp_line(&pg, 0, HCT_MUTED, v.pwhat);
        hp_line(&pg, 1, HCT_MUTED, v.pbytes);
        hp_line(&pg, 2, HCT_MUTED, v.pstep);
        pg.bar = pct;
        snprintf(pg.hint, sizeof(pg.hint), "<- or RUN/STOP cancels");
        fe_draw(0, pg, true);
    }
    if (v.busy) {
        hostapi_flow_progress(pct < 0 ? 0 : pct, pct < 0 ? 0 : 100, v.pwhat);
    }
}
#ifdef HOSTUI_RENDER_TEST
bool hostui_test_async_jobs;                              // the bench steps the job itself (hostui_test_job_*)
#endif
static void sj_start(int kind, const char *arg, int index = 0);
static void sj_finish(void)
{
    HcJob *j = sj.job;
    bool ok = j->ok;
    bool resume = false, pick_folder = false, overlay = false;
    const bool granted = sj.granted, remote = hostapi_flow_remote();
    switch (sj.kind) {
    case SJ_RESTORE:
        fm_close();
        fmt_active = false;
        if (ok) {
            fw_written = true;
            set_note("Firmware written. Switch the power off and on.", HCT_OK);
        }
        refresh_status();
        browse_load();
        break;
    case SJ_UNLOCK:                                 // #499: the question ended (no, or the restart did not happen): back where the person was
        fm_close();
        fmt_active = false;
        resume = ok;                                // yes to "Deactivate once and update?": F5 goes on with the update it asked for (after this job is gone: the next job is a new one)
        break;
    case SJ_UPDATE:
        fm_close();
        fmt_active = false;
        if (ok) {
            fw_written = true;
            set_note("Update written. Switch the power off and on.", HCT_OK);
        }
        refresh_status();
        browse_load();
        break;
    case SJ_CONVERT:
        fm_close();
        fmt_active = false;
        if (ok) {
            char n[96];
            snprintf(n, sizeof(n), "%s written", base_of(hc_convert_dst(j)));
            set_note(n, HCT_OK);
        }
        browse_load();
        break;
    case SJ_ROMS:                                          // T373: back on Cores and ROMs, read again (from the board's action as from the page's dropped files)
        fm_close();
        fmt_active = false;
        hc_ui_cores_reopen();
        break;
    case SJ_MCMOVE:                                        // T358 D9: only a move that did not happen comes back here (a done one restarts the board)
        pick_folder = hc_move_wants_folder(j);
        fm_close();
        fmt_active = false;
        break;
    case SJ_TAKE:                                          // T382: back on the config overlay, whose message line says how it went (drawn below, when the job is gone)
        fm_close();
        fmt_active = false;
        overlay = hc_cfgov_is_open();
        break;
    case SJ_INSTALL: {
        fm_close();
        fmt_active = false;
        int tone;
        const char *n = hc_dl_note(&tone);
        if (nv.view != V_DOWNLOAD) {
            set_note(n, tone);
        }
        hostapi_flow_end(ok, n);
        break;
    }
    case SJ_JOIN:
        hostapi_flow_end(ok, ok ? hc_wifi_op_text() : "");
        break;
    case SJ_FILES:
        fm_close();
        fmt_active = false;
        hostapi_flow_end(ok, "");
        break;
    case SJ_CALL:
        fm_close();
        fmt_active = false;
        hostapi_flow_end(ok, "");
        break;
    case SJ_ASK:
    case SJ_CHECKALL:
    case SJ_INSPECT:
        fm_close();
        fmt_active = false;
        break;
    case SJ_RENAME:
    case SJ_WIFI:
        break;
    case SJ_REPAIR:                                        // T265: the repair after the recovery program started this application; the menu follows
        fmt_active = false;
        if (ok) {
            set_note("Host application repaired. The next power-on starts normally.", HCT_OK);
        } else {
            set_note("The host application was not repaired. Restart the board to try again.", HCT_WARN);
        }
        refresh_status();
        break;
    case SJ_FORMAT:
        if (hc_format_outcome(j) == HCFO_RAN) {
            refresh_status();
            for (int i = 0; i < cfg.n; i++) {              // the medium changed under the menu rows: read every entry again (T101 S10b)
                lazy_mark(i);
            }
            browse_load();
        }
        break;
    }
    const bool asked = sj.kind == SJ_ASK;
    delete j;
    sj.job = 0;
    delete sj.scope;                                       // the service's flow ends with the call, as the old function's scope did
    sj.scope = 0;
    need_full = true;
    if (overlay) {
        hc_ui_cfgov_draw(true);
    }
    if (pick_folder) {
        hc_ui_mc_pick_start();
    }
    if (resume) {                                          // #499: F5 goes on with the host update the person allowed once
        g_once_arm = true;
        if (remote) {
            sj_start(SJ_INSTALL, "host update");
        } else {
            hc_dl_resume();
        }
        g_once_arm = false;
    }
    if (g_dl_txu[0]) {
        g_once_arm = granted;
        sj_start(SJ_UPDATE, g_dl_txu);
        g_once_arm = false;
        g_dl_txu[0] = 0;
    }
    if (remote && sj.job) {
        hostapi_flow_remote(true);
    }
    if (asked) {                                           // T389: the operation runs now: this job is gone, so it may start one
        hostapi_op_answered(ok);
    }
}
// One step of the running flow. Returns true when it ended (the aftermath is done).
static bool sj_pump(void)
{
    if (!sj.job) {
        return true;
    }
    HcJobIn in;
    in.key = -1;
    const bool asking = sj.job->state == HCJ_ASKING;
    const unsigned keys = g_local_keys;
    if (!sj.job->step(in)) {
        return false;
    }
    if (asking && keys == g_local_keys) {
        question_gone();
    }
    sj_finish();
    return true;
}
// A job the core made (the WiFi page's modals) is adopted: stepped like the others.
static void sj_adopt(int kind, HcJob *j)
{
    if (sj.job) {
        delete j;
        return;
    }
    sj.kind = kind;
    sj.job = j;
}
static void sj_start(int kind, const char *arg, int index)
{
    if (sj.job) {
        return;
    }
    if (guard_flash_writer_busy() && (kind == SJ_RESTORE || kind == SJ_UPDATE)) {          // T265: the recovery copy is being written; the flash has one writer at a time
        set_note("The recovery copy is being written. Try again in a minute.", HCT_WARN);
        return;
    }
    snprintf(sj.arg, sizeof(sj.arg), "%s", arg);
    sj.kind = kind;
    sj.index = index;
    sj.granted = g_once_arm;
    switch (kind) {
    case SJ_RESTORE:
        sj.scope = new FlowScope("restore", base_of(sj.arg));
        fmt_active = true;                                          // nothing starts while this runs (the same flag as the format)
        hc_ui_changed();
        sj.job = hc_restore_job(restore_env, sj.arg);
        break;
    case SJ_UNLOCK:
        sj.scope = new FlowScope("unlock", "flash");
        fmt_active = true;
        hc_ui_changed();
        sj.job = hc_unlock_job(flow_env, !strcmp(sj.arg, "once"));
        break;
    case SJ_UPDATE:
        sj.scope = new FlowScope("update", base_of(sj.arg));
        fmt_active = true;
        hc_ui_changed();
        sj.job = hc_update_job(flow_env, sj.arg);
        break;
    case SJ_CONVERT:
        sj.scope = new FlowScope("convert", base_of(sj.arg), true);
        fmt_active = true;
        hc_ui_changed();
        sj.job = hc_convert_job(convert_env, sj.arg);
        break;
    case SJ_INSPECT:
        sj.scope = new FlowScope("inspect", base_of(sj.arg), true);
        fmt_active = true;
        hc_ui_changed();
        sj.job = hc_inspect_job(esp_env, sj.arg);
        break;
    case SJ_CHECKALL:
        sj.scope = new FlowScope("check", "all cores", true);
        fmt_active = true;
        hc_ui_changed();
        sj.job = hc_checkall_job(fo_env);
        break;
    case SJ_ROMS:
        sj.scope = new FlowScope("roms", base_of(sj.arg), true);
        fmt_active = true;
        hc_ui_changed();
        sj.job = hc_roms_job(fo_env, *host_cores(), sj.arg, index != 0);
        break;
    case SJ_MCMOVE:
        sj.scope = new FlowScope("move", "MultiCore folder", true);
        fmt_active = true;
        hc_ui_changed();
        sj.job = hc_move_job(fo_env, wifi_env_ref(), move_gate, sj.arg);
        break;
    case SJ_TAKE:
        sj.scope = new FlowScope("settings", "take over", true);
        fmt_active = true;
        hc_ui_changed();
        sj.job = hc_take_job(flow_env, wifi_env_ref());
        break;
    case SJ_FILES:
        sj.scope = new FlowScope("files", base_of(sj.arg), true);
        fmt_active = true;
        hc_ui_changed();
        sj.job = hc_fo_job(fo_env);
        break;
    case SJ_INSTALL:
        sj.scope = new FlowScope("install", sj.arg, true);
        fmt_active = true;
        hc_ui_changed();
        sj.job = hc_dl_install_job(flow_env);
        break;
    case SJ_REPAIR:
        sj.scope = new FlowScope("repair", "host application", true);
        fmt_active = true;
        hc_ui_changed();
        sj.job = hc_repair_job(flow_env, guard_info(), (const uint8_t *)(uintptr_t)guard_info().stage_addr);
        break;
    case SJ_RENAME:
        if (have_ui) {
            EN(A_RENAME);
        }
        if (rn_root) {                                              // the panel exists (a build with no pixel layer has none)
            sj.job = hc_rename_job(flow_env, rename_env, sj.index);
        }
        break;
    case SJ_FORMAT:
        sj.scope = new FlowScope("format", sj.arg, true);
        sj.job = hc_format_job(format_env, sj.arg);                 // the job's begin() sets fmt_active
        break;
    }
}
// ---- keys -----------------------------------------------------------------------------------------------------------------------

static void go(View v)
{
    hc_fo_replace_drop();                     // T139: a pending question ends with the view
    hc_nav_go((int)v);
    show_view(v);
}

// ---- the network side (T106): one writer, and it is this task --------------------------------------
// The web task only reads the snapshot below and leaves a command behind; nothing there touches the
// menu, the settings or the picture. Published whenever anything it shows has changed.
static void fill_snapshot(WebSnapshot *wp, bool report)       // report: the bug report at the board, the flash drive is read for it
{
    WebSnapshot &w = *wp;
    memset(&w, 0, sizeof(w));
    snprintf(w.app, sizeof(w.app), "%s", APP_VERSION_STRING);
    snprintf(w.host_ver, sizeof(w.host_ver), "%s", APP_HOST_VERSION_STRING);
    snprintf(w.app_date, sizeof(w.app_date), "%s", APP_BUILD_DATE);
    snprintf(w.board, sizeof(w.board), "%s", hostreport_board());
    {
        BoardRaw br;
        boardinfo_read(&br);
        boardinfo_report_line(br, w.chips, sizeof(w.chips));      // T53 D3: the part and the flash in the report; the device DNA and the flash's unique ID are in the Board box of F8 only
    }
    w.boot = cfg.boot;
    {
        // T162: the settings as the store writes them (boot.cfg of T347 has no core= line; the report lists the entries with their size and hash); the default line shows the real default, menu.cfg's
        char txt[400];
        int tn = bootcfg_format_settings(&cfg, txt, sizeof(txt));
        int o = 0;
        for (int i = 0; i < tn && txt[i];) {
            int e = i;
            while (e < tn && txt[e] && txt[e] != '\n') {
                e++;
            }
            char ln[80];
            if (!strncmp(txt + i, "default=", 8)) {
                snprintf(ln, sizeof(ln), "default=%d", cfg.def);
            } else {
                int cl = e - i < (int)sizeof(ln) - 1 ? e - i : (int)sizeof(ln) - 1;
                memcpy(ln, txt + i, cl);
                ln[cl] = 0;
            }
            int ll = (int)strlen(ln);
            if (o + ll + 1 < (int)sizeof(w.cfgtext)) {
                memcpy(w.cfgtext + o, ln, ll);
                o += ll;
                w.cfgtext[o++] = '\n';
            }
            i = e + 1;
        }
        char st[BOOTSTATE_MAX];                  // T290 D8: boot.state's lines too (behaviour, core started last), so a report shows what the host decides by
        int sn = bootstate_format(&cfg, st, sizeof(st), true);
        if (sn > 0 && o + sn < (int)sizeof(w.cfgtext)) {
            memcpy(w.cfgtext + o, st, sn);
            o += sn;
        }
        w.cfgtext[o] = 0;
    }
    int stn = hc_settings_text(w.settext, sizeof(w.settext));
    if (report) {                                              // T389 3.7: what the register and the longer calls leave
        stn += snprintf(w.settext + stn, sizeof(w.settext) - stn, "Memory: %u KB free\n", (unsigned)(media_free_heap() / 1024));
    }
    hc_fh_report_text(w.settext + stn, (int)sizeof(w.settext) - stn, report);
    w.net = c_net;
    snprintf(w.ip, sizeof(w.ip), "%s", c_ip);
    w.usb = c_usb;
    w.sd = c_sd;
    snprintf(w.media, sizeof(w.media), "%s", c_media);
    w.vid_sys = hc_picture_sys();
    w.vid_hdmi = hc_picture_hdmi();
    w.vid_mask = hv_state()->mask;
    w.vid_def = hv_state()->def_hdmi;
    w.def = cfg.def;
    w.n = cfg.n < BOOT_MAX ? cfg.n : BOOT_MAX;
    for (int i = 0; i < w.n; i++) {
        snprintf(w.name[i], WEB_NAME_MAX, "%s", cfg.e[i].name);
        snprintf(w.path[i], WEB_PATH_MAX, "%s", cfg.e[i].path);
        HcEntryRow v;
        char t[24];
        w.configs[i] = 0;
        if (hc_row_entry(i, true, &v)) {
            w.configs[i] = v.configs;
            snprintf(t, sizeof(t), "%s", v.badge);
            snprintf(w.state[i], sizeof(w.state[i]), "%s", t);
        }
        w.startable[i] = startable(i);
        w.size[i] = cfg.e[i].size;
        snprintf(w.hash[i], sizeof(w.hash[i]), "%s", cfg.e[i].hash);
        snprintf(w.defcfg[i], sizeof(w.defcfg[i]), "%s", cfg.e[i].defcfg);
    }
}

static void web_snapshot(void)
{
    WebSnapshot *w = (WebSnapshot *)malloc(sizeof(WebSnapshot));         // T347 D6: ~60 KB with 256 entries: from the heap, not a static
    if (w) {
        fill_snapshot(w, false);
        web_publish(w);
        free(w);
    }
}

// The old addresses of the T106 forms (/v1/boot, /v1/default, /v1/video, /v1/powercycle) are other names for operations (T389 3.2): the same intent a client's POST /v1/ops
// makes (hostdomain.cc do_op). What the call says, or why it was refused, is the answer the old page shows.
static void web_op_run(const char *op, int entry, const char *key, const char *value)
{
    UicIntent in;
    memset(&in, 0, sizeof(in));
    in.kind = UD_OP;
    snprintf(in.item, sizeof(in.item), "%s", op);
    int p = 0;
    json_put(in.args, sizeof(in.args), &p, "{");
    if (entry >= 0 && entry < cfg.n) {
        char id[16];
        webapi_make_id(entry, cfg.e[entry].path, id);
        json_put(in.args, sizeof(in.args), &p, "\"entry\":\"%s\"%s", id, key ? "," : "");
    }
    if (key) {
        json_put(in.args, sizeof(in.args), &p, "\"%s\":", key);
        json_put_string(in.args, sizeof(in.args), &p, value);
    }
    json_put(in.args, sizeof(in.args), &p, "}");
    UicReply r;
    hostapi_apply(in, &r);
    web_result(r.why[0] ? r.why : r.r == UR_TAKEN ? "done" : "not done");
}


static void web_video(int hdmi)
{
    UicIntent in;
    memset(&in, 0, sizeof(in));
    in.kind = UD_OP;
    snprintf(in.item, sizeof(in.item), "settings.set");
    snprintf(in.args, sizeof(in.args), "{\"name\":\"settings.hdmi\",\"value\":\"%s\"}", hdmi < 0 ? "screen" : video_hdmi_name(hdmi));
    UicReply r;
    hostapi_apply(in, &r);
    char kept[80];
    snprintf(kept, sizeof(kept), "picture changed, kept after a key on the host within %d s", (int)(hv_state()->confirm_ms / 1000));
    web_result(r.r != UR_TAKEN ? "picture not changed: the screen does not list it" : hv_state()->pending ? kept : "picture changed");
}

static void web_pump(void)
{
    static bool started;
    static unsigned last_fp;
    WebCmd c;
    if (web_take(&c)) {
        switch (c.kind) {
        case WEB_VIDEO:
            web_video(c.b);
            break;
        case WEB_BOOT:
            web_op_run("menu.start", c.a, c.config[0] ? "config" : 0, c.config);
            break;
        case WEB_REMOVE:                                          // D19a: the page's remove is a question (webnet.cc); no path removes unasked
            web_result("a removal asks first: answer the question on the page");
            break;
        case WEB_DEFAULT:
            web_op_run("menu.default", c.a, 0, 0);
            break;
        case WEB_POWERCYCLE:
            web_op_run("board.power_cycle", -1, 0, 0);
            break;
        case WEB_NONE:
            break;
        }
        web_snapshot();
    }
    static unsigned set_fp;                      // T383 D9: a setting changed: the report over the network shows it (looked at every 2 s)
    static uint32_t set_t;
    if (now_ms() - set_t > 2000) {
        set_t = now_ms();
        static char t[1024];
        hc_settings_text(t, sizeof(t));
        set_fp = 5381;
        for (const char *p = t; *p; p++) {
            set_fp = set_fp * 33 + (unsigned char)*p;
        }
    }
    unsigned fp = hc_ui_fingerprint() + (unsigned)c_net * 7919 + (unsigned)hc_picture_hdmi() * 131 + set_fp;
    if (fp != last_fp) {
        last_fp = fp;
        web_snapshot();
    }
    if (!started && c_net) {
        started = true;
        web_start();                             // D6: only once there is an address
    }
}

// What the keys of one batch asked for: a rebuild of the view, or only a selection move (two rows restyled /
// the highlight bar moved and the manifest panel refilled; no full-screen render).
static uint32_t last_inv;
static int last_inv_n;                  // invalid areas LVGL held at the last count (the bench prints them)
static uint32_t inv_pixels(void)
{
    lv_display_t *d = lv_display_get_default();
    uint32_t n = 0;
    last_inv_n = d ? d->inv_p : 0;
    if (d) {
        for (int i = 0; i < d->inv_p; i++) {
            if (!d->inv_area_joined[i]) {
#ifdef HOSTUI_RENDER_TEST
                if (getenv("AREA_DUMP")) {          // the bench: which rectangles a key left (x1 y1 x2 y2)
                    printf("  area %d,%d..%d,%d\n", (int)d->inv_areas[i].x1, (int)d->inv_areas[i].y1, (int)d->inv_areas[i].x2, (int)d->inv_areas[i].y2);
                }
#endif
                n += (uint32_t)lv_area_get_width(&d->inv_areas[i]) * lv_area_get_height(&d->inv_areas[i]);
            }
        }
    }
    return n;
}


static bool need_sel;
static bool bling_on;                     // T290 D4/D9: the keyboard LED chain was enabled (once: by the direct phase, else with the menu up)
static int sel_old, bsel_old;

// T348 D2: the File Browser reads the selected file when the keys have rested, one step per pass (host_core_brread.h): never before the row is drawn, never while a key is near.
static bool browse_pass(int nkeys, uint32_t now, uint32_t last_key)
{
    if (nkeys || now - last_key < LAZY_QUIET_MS || nv.view != V_BROWSE || !have_ui || !hc_browse_settle()) {
        return false;
    }
    sel_old = nv.sel;
    bsel_old = nv.bsel;
    need_sel = true;                                        // the panel and the foot are drawn again, the rows stay
    return true;
}

static int g_redraws;                   // T229: full refills of the current view (the bench counts what a cache hit costs)
static void apply_updates(void)
{
    const bool was_full = need_full;
    if (need_full) {
        g_redraws++;
        refresh_current();
    } else if (need_sel && have_ui) {
        if (nv.view == V_MENU || nv.view == V_EDIT) {
            Row *rows = nv.view == V_MENU ? mrow : erow;
            int first = nv.view == V_MENU ? nv.mfirst : nv.efirst;
            int o = sel_old - first, n = nv.sel - first;
            const int cnt = nv.view == V_MENU ? MROWS : EROWS;
            if (o >= 0 && o < cnt) row_style(rows[o], false);
            if (n >= 0 && n < cnt) row_style(rows[n], true);
            if (nv.view == V_MENU) {
                menu_status();
            } else {
                state_status(e_note);
            }
            if (nv.view == V_MENU && !hc_cfgov_is_open()) {
                set_foot(foot_label, hc_menu_foot());       // T198 D9: the hint follows the selected row
            } else if (nv.view == V_EDIT) {
                set_foot(foot_label, hc_edit_foot());
            }
        } else if (nv.view == V_BROWSE) {
            int first = nv.bfirst;
            listwin_fix(nv.bsel, hc_browse_nrows(), BROWS, &first);
            if (first != nv.bfirst) {
                update_browse();                    // the list scrolls: refill the 13 rows
            } else {
                browse_mark();
                browse_right_update();
                browse_foot();
                browse_sub_update();
            }
        }
    }
    need_full = need_sel = false;
    {                                                         // T294: the setup wizard's panel, from the core's state when it changed (a full redraw put the view's keys back: drawn again)
        static uint32_t wz_shown;
        static bool wz_was;
        if (wz_was && !hc_wiz_is_open()) {
            host_table_save();                                // T419 D5: the setup read the cores
        }
        wz_was = hc_wiz_is_open();
        if (have_ui && hc_wiz_is_open()) {
            lv_obj_t *up = hc_wiz_coach() ? co_o.root : wz_root;       // T299 R8: a coach step hides the wizard's panel; its own root says whether it is up
            if (wz_shown != hc_wiz_rev() || was_full || (up && lv_obj_has_flag(up, LV_OBJ_FLAG_HIDDEN))) {
                wz_draw();
                wz_shown = hc_wiz_rev();
            }
        } else if ((wz_root && !lv_obj_has_flag(wz_root, LV_OBJ_FLAG_HIDDEN)) || (co_o.root && !lv_obj_has_flag(co_o.root, LV_OBJ_FLAG_HIDDEN))) {
            if (wz_root && !lv_obj_has_flag(wz_root, LV_OBJ_FLAG_HIDDEN)) {
                trx_page_hide(wz_root);                       // the wizard ended: the view under it was drawn again (on_key's redraw)
            }
            if (co_o.root && !lv_obj_has_flag(co_o.root, LV_OBJ_FLAG_HIDDEN)) {
                trx_page_hide(co_o.root);                       // T299: a coach step was up
            }
            trx_lv_handler();
            wz_shown = 0;
        }
    }
    {                                                         // T192.4: the search overlay is a child of the overlay container (trx_overlay()), made after the page of this pass, from the core's state when it changed
        static uint32_t shown_rev = 0xFFFFFFFFu;               // a frame rebuild takes the container with the overlay: trx_find_up() is false then and the state is shown again
        static_assert(FIND_ROWS == TRX_FIND_ROWS, "the overlay's window and the view's rows agree");
        if (hc_find_open() && hv_state()->pending) {
            hc_find_close();                                   // the question's card is resident, made before the overlay's box: it would lie under it
        }
        if (have_ui && hc_find_open()) {
            if (shown_rev != hc_find_rev() || !trx_find_up()) {
                TrxFindView fv;
                find_fill(&hc_find_state(), &fv);
                trx_find_show(fv);
                shown_rev = hc_find_rev();
            }
        } else if (have_ui && trx_find_up()) {
            trx_find_hide();
            shown_rev = 0xFFFFFFFFu;
        }
    }
}

// T348 D1: the USB keyboard's SHIFT (host_core.cc hc_usb_*). The sink gets every report of the USB driver (usb_hid_set_keyboard_sink) and stamps the press with its own time.
#ifndef HOSTUI_RENDER_TEST
void usb_hid_set_keyboard_sink(void (*sink)(const uint8_t report[8]));      // usb_hid.h (the driver's hook: one call per keyboard report)
static void host_usb_report(const uint8_t r[8]) { hc_usb_report(r, now_ms()); }
#endif

// The legend names the jump only where the text still fits the lines the foot already takes (never a line more).
static bool foot_fits_line(const char *base, const char *with)
{
    lv_point_t a, b;
    lv_text_get_size(&a, base, F_SMALL, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    lv_text_get_size(&b, with, F_SMALL, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    const int one = SW - 28;
    return a.x > one ? b.x <= 2 * (SW - 20) - 40 : b.x <= one;
}

// One input of the screen: a key (the board's, or a `key` intent's) or an intent (HC_ACT_KEY, from a declared action). The core resolves it by the key map and acts on the
// intent (host_core_ui.cc); this is what is left to do on the screen afterwards.
static bool key_quiet(void)
{
    if (g_quiet_t && now_ms() - g_quiet_t < 800) {
        return hostapi_key_local();
    }
    g_quiet_t = 0;
    return false;
}
static void on_key(int k)
{
    if (key_quiet()) {
        return;
    }
    if (web_hold_key(k)) {
        return;
    }
    // apps_up: the question on the screen is the application's own page (hostapi_asking sees it too); the question about the picture lies over everything
    if (!hv_state()->pending && (apps_up || !hostapi_asking()) && hostapps_key(k)) {   // T324 D5: an application's screens, its question, bar or choice of an action, or the page Apps have the keys
        apps_dirty = true;
        g_key_usb = false;
        return;
    }
    HcUiResult r;
    const bool from_usb = g_key_usb;                       // set by the getch that returned this key, only for a key of the USB keyboard (web and REST keys, the matrix: false)
    g_key_usb = false;
    if (!hc_find_open()) {                                  // the search field types them; a jump is no input of it
        k = hc_input_key(k, from_usb, now_ms());
    }
    hc_ui_input(k, &r);
    if (r.selmove && !need_full) {
        if (!need_sel) {
            sel_old = r.sel0;
            bsel_old = r.bsel0;
        }
        need_sel = true;
    } else if (r.redraw) {
        need_full = true;
    }
#ifdef HOSTUI_RENDER_TEST
    while (sj_active() && !hostui_test_async_jobs) {          // the bench's scenarios are written as one call per flow: the job is stepped to its end here
        sj_pump();
    }
#endif
}

// ---- boot.cfg: the Flash disk may not be mounted when the UI starts, so a failed load is retried ----
static bool try_load_cfg(void)
{
    int sr;
    if (!hc_cfg_try_load(&sr)) {
        return false;
    }
    if (sr != HCR_REFUSED) {
        cfg_after(sr);
    }
    STARTLOG("[host] %s: %d cores, default %d, boot %s", BOOTCFG_PATH, cfg.n, cfg.def, bootcfg_boot_name(cfg.boot));
    if (startrec_cfg(cfg.n, cfg.def, cfg.boot)) {
        slog_flush();                                    // a read after the decision (the menu's retry) is a line of its own
    }
    return true;
}

// ---- T135: the direct start --------------------------------------------------------------------------------------------------
// Before any LVGL work: boot.cfg, the return marker, the menu keys and a cheap look at the default decide (directboot.h). A start goes
// through the same code as the menu's start, without its checks (D10): legacy_stage as for every start (the stamp decides, T297 D14). Feedback is the hardware text layer (ovtext.h); LVGL is not started on a direct start.
#define DIRECT_CFG_WAIT_MS    1500      // how long a boot.cfg that cannot be read yet (the flash disk is mounted late) is waited for
#define DIRECT_KEY_WINDOW_MS  1500      // T290 D9: a core is about to start: the keys are taken for this long once the start line is up
#define DIRECT_MENU_KEYS_MS   500       // Q4: nothing to start (the menu comes): the keys are taken for this long from the start of the decision
#define DIRECT_MEDIUM_WAIT_MS BOOT_WAIT_MS   // issue #14: a default on SD / USB whose file is not there yet: the medium may still be coming up (a USB stick takes many seconds)
static bool direct_video_done;          // the picture was put up by the direct phase: the menu's start-up must not do it again
static bool wiz_first;                   // T294 D6, D20: the first start of a new installation whose mark landed (directboot_setup_due): the wizard opens over the menu's first frame, once
static int wiz_occ;                      // T299 P1: its occasion (tour.h TO_NEW, TO_UPDATE), read before the mark
static int direct_target = -1;           // T290 D8: the entry a power-on starts (hc_boot_target) and the config it starts with
static char direct_cfg[CONFIG_NAME_MAX + 1];
#ifndef HOSTUI_RENDER_TEST             // the render bench has no hardware to decide with: it always shows the menu

static DbDefault direct_default_state(void)
{
    probe_state(direct_target);
    if (hc_probe_unread()) {
        return DD_MISSING;                                      // there and not readable yet: directboot_look looks again until its limit
    }
    switch (hc_est(direct_target)) {
    case ES_OK: return DD_OK;
    case ES_CHANGED: return cfg.e[direct_target].mtime ? DD_CHANGED : DD_OK;     // an entry without a stored check (an installer wrote it) starts as it is
    case ES_MISSING: return DD_MISSING;
    default: return DD_REFUSED;
    }
}

// Issue #14: the hardware behind directboot_look (directboot.h).
static uint32_t direct_env_now(void *) { return now_ms(); }
static void direct_env_sleep(void *, uint32_t ms) { menukeys_sample(); vTaskDelay(pdMS_TO_TICKS(ms)); }
static DbDefault direct_env_look(void *) { return direct_default_state(); }
static bool direct_env_key(void *) { menukeys_sample(); return menukeys_cbm() || menukeys_fire(); }
static void direct_env_waiting(void *ctx, bool on)
{
    if (!*(bool *)ctx) {                                   // the text layer is not up
        return;
    }
    if (on) {
        const char *p = cfg.e[direct_target].path;
        char medium[24] = "";
        if (*p == '/') {
            p++;
        }
        for (size_t i = 0; *p && *p != '/' && i < sizeof(medium) - 1; i++) {
            medium[i] = *p++;
        }
        char line[48];
        snprintf(line, sizeof(line), "Waiting for %s - hold C= for the menu", medium);
        ovtext_line(line);
    } else {
        ovtext_start_line(cfg.e[direct_target].name);
    }
}
static bool direct_env_root(void *)
{
    const char *p = cfg.e[direct_target].path;
    if (*p == '/') {
        p++;
    }
    const size_t l = (size_t)setloc_volume_len(p);                 // "SD/Part2" is one medium (T358 D15)
    HostDirEntry r[16];
    int n = hostfs_media(r, 16);
    for (int i = 0; i < n; i++) {
        if (strlen(r[i].name) == l && !strncasecmp(r[i].name, p, l)) {
            return true;
        }
    }
    return false;
}

// T135 Q4b: the keys are polled on through the staging, up to the jump; C= or fire asks the stage to stop (CORE_ABORTED).
static int direct_keys_cb(int step, int percent, const char *msg, void *ctx)
{
    (void)step; (void)percent; (void)msg; (void)ctx;
    menukeys_sample();
    return menukeys_cbm() || menukeys_fire();
}

// Returns only when the default was not started: the text says what was wrong, or CORE_ABORTED when a key stopped it (Q4b).
static bool dr_no_key(void *) { return false; }
static void dr_no_pause(void *, int) { }
static void dr_no_settle(void *) { }
static void dr_before_jump(void *, bool full)
{
    ovtext_off();
    STARTLOG(full ? "direct boot: jump (full firmware)" : "direct boot: jump");
}
static int dr_progress(int step, int percent, const char *msg, void *ctx) { return direct_keys_cb(step, percent, msg, ctx); }
static const HcStartHooks direct_start_hooks = { dr_progress, dr_no_key, dr_no_pause, dr_no_settle, st_lap, dr_before_jump, NULL, NULL };

static const char *direct_run(void)
{
    const BootEntry &e = cfg.e[direct_target];
    const HcStartEntry entry = { e.path, hc_efull(direct_target), hc_efull(direct_target) ? NULL : &e, hc_efull(direct_target) && !hc_entry_hashed(&e), direct_cfg };
    const char *why = hc_start_sequence(entry, HC_START_DIRECT, direct_start_hooks, NULL);
    return why ? why : "failed";
}

// T358 D13: the limit for the medium of the default. The stick of the settings was waited for before the picture (15 s in all, fm_setio.cc): when that wait ended without it, a default on a USB drive is
// not waited for a second time.
static uint32_t direct_medium_wait(void)
{
    const char *p = cfg.e[direct_target].path;
    if (*p == '/') {
        p++;
    }
    if (!strncasecmp(p, "usb", 3) && setloc_mc_medium() == SETM_USB && setloc_state() != SETS_THERE) {
        return 0;
    }
    return DIRECT_MEDIUM_WAIT_MS;
}

// T366 D4: a core asked to be started again (handover_restart_take: Load config in its menu). Its file and the config come in the hand-over page; the start is the one of the menu.
// No key window: the person is at the machine and asked for it; C= or fire held brings the menu, as everywhere. Returns when the core did not start: the menu comes with a note.
static void direct_restart(const char *cor, const char *name, const char *config)
{
    STARTLOG("direct boot: a core asks to be started again: %s, config \"%s\"", cor, config);
    startrec_event("restart asked by the core: %s, config %s", cor, config);
    hc_picture_start(true, 0, 0);
    direct_video_done = true;
    ovtext_start_line(name[0] ? name : cor);
    const uint32_t t0 = now_ms();
    while (!hostfs_exists(cor) && now_ms() - t0 < DIRECT_MEDIUM_WAIT_MS && !menukeys_cbm() && !menukeys_fire()) {       // its medium comes up again with this start
        menukeys_sample();
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    menukeys_sample();
    const char *fail = CORE_ABORTED;
    if (!menukeys_cbm() && !menukeys_fire()) {
        const int ei = hc_in_menu(cor);
        const HcStartEntry entry = { cor, true, NULL, ei < 0 || !hc_entry_hashed(&cfg.e[ei]), config };
        const bool file = hostfs_exists(cor);
        if (file) {
            hc_start_again_set();
        }
        const char *why = file ? hc_start_sequence(entry, HC_START_DIRECT, direct_start_hooks, NULL) : "its file is not there";
        fail = why ? why : "failed";
    }
    char nb[96];
    if (fail == CORE_ABORTED || !strcmp(fail, CORE_ABORTED)) {
        snprintf(nb, sizeof(nb), "%s", directboot_text(menukeys_cbm() ? DB_KEY_CBM : DB_KEY_FIRE));
    } else {
        snprintf(nb, sizeof(nb), "The core did not start again: %s", fail);
    }
    startrec_event("%s", nb);
    slog_flush();
    set_note(nb, HCT_WARN);
    ovtext_off();
}

static void direct_phase(void)
{
    uint32_t t_begin = now_ms();
    DirectIn in;
    memset(&in, 0, sizeof(in));
    startrec_init(now_ms);
    startrec_window_open(DIRECT_MENU_KEYS_MS);
    STARTLOG("direct boot: decision begins");
    // T290 D9: the C64U keyboard board sends its keys on the serial line of its one announce, probably only once it sees LED data: the chain goes on before the key window.
    // A stock core starts through the power cycle afterwards, so the announce taken here costs it nothing; the menu's own enable later is the same write.
    bling_led_enable();
    bling_on = true;
    in.fast_failed = legacy_fast_failed();
    // T358 D13: settings on a card or stick that is not there (the wait for it is over): boot.cfg is not going to appear, the menu comes with the notice, nothing starts
    const bool settings_gone = setloc_medium() != SETM_FLASH && setloc_state() != SETS_THERE;
    while (!try_load_cfg() && !settings_gone && now_ms() - t_begin < DIRECT_CFG_WAIT_MS) {
        menukeys_sample();
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    in.cfg_loaded = hc_cfg_loaded();
    in.cfg_absent = directboot_cfg_absent(in.cfg_loaded, hostfs_exists(BOOTCFG_PATH), hostfs_exists(MENUCFG_PATH) || hostfs_exists(MENUNEW_PATH));      // a first start has neither file: the menu's hint says what to do, no note
    in.boot = cfg.boot;
    in.n = cfg.n;
    direct_target = in.cfg_loaded ? hc_boot_target(direct_cfg, sizeof(direct_cfg)) : -1;     // T290 D8: Auto the default entry, Last the one started last
    in.target = direct_target;
    static char re_cor[HANDOVER_PATH_MAX], re_name[48], re_cfg[48];
    if (handover_restart_take((void *)HANDOVER_ADDR, re_cor, sizeof(re_cor), re_name, sizeof(re_name), re_cfg, sizeof(re_cfg))) {
        menukeys_sample();
        startrec_window_close();
        startrec_decide(in, DB_START);
        slog_facts();
        direct_restart(re_cor, re_name, re_cfg);                    // it comes back only when the core did not start: the menu follows
        legacy_fast_clear();
        return;
    }
    in.marker = handover_menu_take((void *)HANDOVER_ADDR);
    if (in.fast_failed && !in.marker) {                 // T297 D15: a core that asks for the menu ran; its boot ROM marker is no failure
        STARTLOG("direct boot: a fast start failed at this boot, no second try");
    }
    menukeys_sample();
    in.key_cbm = menukeys_cbm();
    in.key_fire = menukeys_fire();
    in.dstate = DD_OK;
    bool patch_unused = false;                          // T408 D1
    bool repaired = false;                                       // T412 D4: the repair of a cut update changed something
    // T294 D6, D20, review S1: the first start shows the menu with the setup wizard. The mark is written here, before the decision, and the first start is taken
    // only when it landed: a host.cfg that reads but cannot be written would otherwise replace the auto core with the wizard at every power-on
    wiz_occ = hs_wizard_occasion();                     // T299 S2: new or update, read before the mark makes it none
    in.setup_due = directboot_setup_due(hs_wizard_due, hs_wizard_mark);
    wiz_first = in.setup_due;                           // the wizard opens over the menu's first frame, whatever brings the menu up
    // everything but the default's file says "start": the picture and the one line go up now, so the person sees what to hold during the window
    bool text = directboot_decide(in) == DB_START;
    uint32_t t_text = now_ms();
    if (text) {
        hc_picture_start(true, 0, 0);
        direct_video_done = true;
        uint32_t ms = ovtext_start_line(cfg.e[direct_target].name);
        STARTLOG("direct boot: text line up (%u ms to write it)", (unsigned)ms);
        t_text = now_ms();
        startrec_window_open(DIRECT_KEY_WINDOW_MS);
    }
    // T290 D9: with a core to start, the key window runs for DIRECT_KEY_WINDOW_MS from the moment the start line is up; otherwise (the menu comes)
    // for DIRECT_MENU_KEYS_MS from the start of the decision, as before (a C= that comes late over the keyboard board's line still brings the menu)
    while ((text ? now_ms() - t_text < DIRECT_KEY_WINDOW_MS : now_ms() - t_begin < DIRECT_MENU_KEYS_MS) && !menukeys_cbm() && !menukeys_fire()) {
        menukeys_sample();
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    menukeys_sample();
    startrec_window_close();
    in.key_cbm = menukeys_cbm();
    in.key_fire = menukeys_fire();
    if (directboot_needs_file(in)) {
        bool removable = strncasecmp(cfg.e[direct_target].path, "/Flash", 6) != 0;
        DbEnv env = { direct_env_now, direct_env_sleep, direct_env_look, direct_env_root, direct_env_key, direct_env_waiting, &text };
        in.dstate = directboot_look(env, removable, direct_medium_wait(), DB_GRACE_MS);
        if (in.dstate == DD_MISSING || in.dstate == DD_CHANGED) {    // T412 D4: a cut in an update or a way back; a start whose file fits its line never comes here
            CoreFiles f;
            char cor[sizeof(cfg.e[0].path)];
            snprintf(cor, sizeof(cor), "%s", cfg.e[direct_target].path);
            core_repair(rc_board_env(), cor, &f);
            repaired = f.changed;                                    // into the start log behind startrec_decide, as patch_unused
            in.dstate = direct_default_state();                      // also when the line follows in memory and only its save failed
        }
        if (in.dstate == DD_OK && !in.key_cbm && !in.key_fire && in.target >= 0 && in.target < in.n) {
            // T271 D20, T408 D1: a patch starts from here when no question is due. When the media of the patches do not answer yet, the menu comes up and starts the
            // core a moment later; a patch that is gone or does not fit is left out
            if (hc_txp_defcfg(hc_boot_wanted_config()) && !hc_txp_defcfg(direct_cfg)) {
                hc_txp_forget();                                 // looked for before the key window: its medium may have come up since, and the registry is read once
                hc_boot_target(direct_cfg, sizeof(direct_cfg));
            }
            DbPatch p = { hc_txp_defcfg(hc_boot_wanted_config()), hc_txp_defcfg(direct_cfg), false, true };
            if (p.wanted) {
                p.asks = p.resolved && hc_config_asks(direct_cfg);
                p.answers = p.resolved || hc_txp_media_there(startlog_ms() >= SETLOC_WAIT_SD_MS);
                in.ask = directboot_patch_asks(p);
                if (directboot_patch_unused(p)) {
                    STARTLOG("direct boot: the patch %s is not there or does not fit: started without it", hc_txp_defcfg_file(hc_boot_wanted_config()));
                    patch_unused = true;                   // into the start log behind startrec_decide, which begins the record
                }
            }
        }
        in.key_cbm = menukeys_cbm();
        in.key_fire = menukeys_fire();
    }
    DbReason why = directboot_decide(in);
    startrec_decide(in, why);
    if (patch_unused) {
        startrec_event("auto config: patch %s not used (not there, or made for another core)", hc_txp_defcfg_file(hc_boot_wanted_config()));
    }
    if (repaired) {
        startrec_event("a cut update: repaired: %s", cfg.e[direct_target].path);
    }
    slog_facts();
    slog_flush();                                                // on the SD card before the core is loaded
    STARTLOG("direct boot: decision %s (cfg %d, boot %s, marker %d, C= %d, fire %d, %u key samples)", why == DB_START ? "START" : directboot_text(why, in.boot),
             in.cfg_loaded, bootcfg_boot_name(in.boot), in.marker, in.key_cbm, in.key_fire, (unsigned)menukeys_samples());
    if (why == DB_START) {
        printf("[host] direct boot: %s\n", cfg.e[direct_target].name);
        const char *fail = direct_run();
        if (fail == CORE_ABORTED || !strcmp(fail, CORE_ABORTED)) {    // Q4b: a key during the staging, the start is cancelled
            DbReason k = menukeys_cbm() ? DB_KEY_CBM : DB_KEY_FIRE;
            STARTLOG("direct boot: cancelled, %s (%u key samples)", directboot_text(k), (unsigned)menukeys_samples());
            startrec_event("direct start cancelled: %s", directboot_text(k));
            slog_flush();
            set_note(directboot_text(k), HCT_WARN);
        } else {
            printf("[host] direct boot failed: %s\n", fail);
            startrec_event("direct start failed: %s", fail);
            slog_flush();
            char nb[96];
            snprintf(nb, sizeof(nb), "Direct start failed: %s", fail);
            set_note(nb, HCT_BAD);
        }
    } else {
        if (why == DB_ASK) {
            direct_ask_pending = true;                         // the loop starts the core once the menu is up
        }
        if (directboot_has_note(why)) {
            set_note(directboot_text(why, cfg.boot), why == DB_NOLAST ? HCT_MUTED : HCT_WARN);   // no Last core yet is the normal state after choosing Last
        }
    }
    // T290: the menu is coming up: no fast-start record outlives this (a one-shot the boot ROM refused, or a persistent record an older host wrote; D9: this host writes none)
    legacy_fast_clear();
    if (text) {
        ovtext_off();
    }
}

#else
static void direct_phase(void) { }
#endif

// ---- T146: the saved picture of the menu --------------------------------------------------------------------------------------
// Flash:/menu.snap holds the menu as the last settled frame showed it (menusnap.h). At a start into the menu it is decoded into one
// frame buffer and put on the layer before LVGL builds anything; LVGL renders into the other buffer and its first flush flips.
static MsSettle snap_st;
static MsKeyQ snap_keys;                    // D4: keys read while the picture is up
static bool snap_file_known;                // the file's key and data CRC at the last load / save
static uint32_t snap_file_key, snap_file_crc;

static int snap_text(char *out, int max)      // boot.cfg and menu.cfg as one text (the list is part of what the picture shows), the behaviour of boot.state and the row the cursor starts on (T372)
{
    int n = bootcfg_format(&cfg, out, max);
    if (n < 0) {
        return -1;
    }
    int m = bootstate_format(&cfg, out + n, max - n, false);
    if (m < 0) {
        return -1;
    }
    int h = snprintf(out + n + m, (size_t)(max - n - m), "cursor=%d\n", hc_nav_sel_home());   // T372: a picture with the cursor on another row than the menu's is not shown
    return h < 0 || h >= max - n - m ? -1 : n + m + h;
}

// The menu's text boiled down to a CRC without making the text: every field snap_text writes.
static uint32_t menu_digest(void)
{
    uint32_t c = ms_crc32(0, &cfg.boot, sizeof(cfg.boot));
    int32_t v[5] = { cfg.def, cfg.vid_sys, cfg.vid_hdmi, cfg.vid_av, cfg.vid_avcol };
    c = ms_crc32(c, v, sizeof(v));
    c = ms_crc32(c, &cfg.n, sizeof(cfg.n));
    for (int i = 0; i < cfg.n; i++) {
        const BootEntry &b = cfg.e[i];
        c = ms_crc32(c, b.path, (uint32_t)strlen(b.path));
        c = ms_crc32(c, b.name, (uint32_t)strlen(b.name));
        c = ms_crc32(c, b.hash, (uint32_t)strlen(b.hash));
        c = ms_crc32(c, b.defcfg, (uint32_t)strlen(b.defcfg));
        uint32_t f[3] = { b.size, b.mtime, b.hdr };
        c = ms_crc32(c, f, sizeof(f));
    }
    return c;
}

static uint32_t snap_key_now(void)
{
    char *text = (char *)malloc(BOOT_LIST_TEXT_MAX + BOOTSTATE_MAX);        // T347 D6: the text of the whole menu: boot.cfg's settings, menu.cfg's list and boot.state's lines
    int n = text ? snap_text(text, BOOT_LIST_TEXT_MAX + BOOTSTATE_MAX) : -1;
    uint32_t k = ms_key(text, n, hv_state()->def_sys, hv_state()->def_hdmi, APP_VERSION_HASH);
    free(text);
    return k;
}

// At the start, with the layer's buffers allocated and nothing on the layer. True when the picture is up.
static bool snap_try_show(bool show = true)      // show = false: the splash is on the layer, only the menu's file is read
{
    ms_settle_init(&snap_st);
    ms_keyq_init(&snap_keys);
    if (!hc_cfg_loaded()) {
        try_load_cfg();
    }
    uint16_t *a, *b;
    trx_lv_buffers(&a, &b);
    if (!show || !hc_cfg_loaded() || !a || !b) {
        return false;
    }
    int n = hostfs_load(MS_PATH, (char *)b, MS_RAW_BYTES);        // the idle buffer is the read buffer
    if (n < 0) {
        STARTLOG("menu picture: none");
        return false;
    }
    uint32_t hk, hc;
    if (ms_header_info((const uint8_t *)b, n, &hk, &hc)) {
        snap_file_known = true;
        snap_file_key = hk;
        snap_file_crc = hc;
    }
    MsResult r = ms_load((const uint8_t *)b, n, MS_W, MS_H, snap_key_now(), a);
    if (r != MS_OK) {
        STARTLOG("menu picture: refused (%s), splash", ms_result_text(r));
        return false;
    }
    if (!trx_lv_show_picture(a)) {
        STARTLOG("menu picture: the layer did not take it");
        return false;
    }
    STARTLOG("menu picture shown (%d bytes)", n);
    return true;
}

// Keys pressed while the picture is up are taken in between the start-up phases and handed to the loop in order.
static void snap_poll_keys(void)
{
    int k;
    while ((k = host_getch_nowait()) > 0) {
        if (splash_shown && !splash_key) {
            splash_key = true;                       // the key that ends the splash is its own: the menu does not see it
            continue;
        }
        ms_keyq_push(&snap_keys, k);
    }
}

// T331 D2: the splash on the layer (buffer 1, as the saved picture); false: not now (no layer buffers, the compact canvas has no 960 x 540 picture).
static bool splash_show(void)
{
    uint16_t *a, *b;
    trx_lv_buffers(&a, &b);
    if (!splash_on || !a || !b || trx_canvas_w() != MS_W || trx_canvas_h() != MS_H) {
        return false;
    }
    if (ms_load(hostsplash_data, sizeof(hostsplash_data), MS_W, MS_H, 0, a) != MS_OK || !trx_lv_show_picture(a)) {
        return false;
    }
    splash_t0 = now_ms();
    splash_shown = true;
    return true;
}

// The menu is built: the splash stays until SPLASH_MS since it came up, or until a key.
static void splash_hold(void)
{
    while (!splash_key && (uint32_t)(now_ms() - splash_t0) < SPLASH_MS) {
        snap_poll_keys();
        direct_ask_keys();
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    splash_shown = false;
}

static int menu_getch(void)
{
    int k = ms_keyq_pop(&snap_keys);
    if (k > 0) {
        g_key_usb = false;
        return k;
    }
    return host_getch_nowait();
}

// T229 B: the picture is encoded in slices (the whole frame is about 200 ms of CPU, one pass may take 100). The pixels must not change between the
// slices: a key, a pass that rendered something (g_render_gen) or anything invalid drops the encoding; the settle timer asks again.
static MsEnc snap_enc;
static bool snap_enc_on;
static uint32_t snap_enc_gen, snap_enc_t0, snap_enc_slices;
static uint16_t *snap_enc_scratch;
static uint32_t g_render_gen;                        // counts the passes that rendered pixels

static bool snap_begin(void)
{
    if (COMPACT) {
        return false;                                // the saved picture is the 960 x 540 canvas (MS_W x MS_H); a compact canvas is not saved
    }
    lv_display_t *d = lv_display_get_default();
    uint16_t *a, *b;
    trx_lv_buffers(&a, &b);
    if (!d || !d->buf_1 || !a || !b) {
        return false;
    }
    const uint16_t *px = (const uint16_t *)d->buf_1->data;           // the single buffer LVGL renders into and shows
    snap_enc_scratch = (px == a) ? b : a;                            // the other one is idle
    snap_enc_t0 = now_ms();
    snap_enc_slices = 0;
    snap_enc_gen = g_render_gen;
    ms_enc_begin(&snap_enc, px, MS_W, MS_H, snap_key_now(), (uint8_t *)snap_enc_scratch, MS_RAW_BYTES);
    snap_enc_on = true;
    return true;
}

// One slice of at most MS_SLICE_PX pixels; true when the picture is finished (saved, or found the same, or too big): the caller settles it.
static bool snap_step(int nkeys)
{
    if (nkeys || inv_pixels() != 0 || snap_enc_gen != g_render_gen) {
        snap_enc_on = false;                         // the screen moved: not this one; the settle timer comes round again
        return false;
    }
    snap_enc_slices++;
    if (!ms_enc_step(&snap_enc, MS_SLICE_PX)) {
        return false;
    }
    snap_enc_on = false;
    int n = ms_enc_finish(&snap_enc);
    uint8_t *scratch = (uint8_t *)snap_enc_scratch;
    if (n < 0) {
        printf("[host] menu picture: not saved, above %d bytes\n", (int)(MS_RAW_BYTES < MS_LIMIT ? MS_RAW_BYTES : MS_LIMIT));
        return true;
    }
    uint32_t k2, c2;
    ms_header_info(scratch, n, &k2, &c2);
    if (snap_file_known && snap_file_key == k2 && snap_file_crc == c2) {
        printf("[host] menu picture: same as the file, not written (%d bytes, %u slices)\n", n, (unsigned)snap_enc_slices);
        return true;
    }
    uint32_t t1 = now_ms();
    bool ok = hostfs_save(MS_DIR, MS_FILE, scratch, n);
    if (ok) {
        snap_file_known = true;
        snap_file_key = k2;
        snap_file_crc = c2;
    }
    printf("[host] menu picture: %s, %d bytes, %u ms (%u slices, the file write %u ms)\n", ok ? "saved" : "NOT saved", n, (unsigned)(now_ms() - snap_enc_t0),
           (unsigned)snap_enc_slices, (unsigned)(now_ms() - t1));
    return true;
}

// The loop calls this every pass: every 250 ms the state of the screen is boiled down to a signature; when it has not changed for
// MS_QUIET_MS (and is a state a picture may show: the menu, no note, nothing left to draw) the picture is saved.
static void snap_tick(uint32_t t, int nkeys)
{
    static uint32_t last;
    if (!have_ui || splash_on) {                     // T331 D2: every start shows the splash, so the picture would be written for nobody (T372: at every start after another core)
        return;
    }
    if (nkeys) {
        ms_settle_touch(&snap_st, t);
    }
    if (snap_enc_on) {                               // an encoding in slices: one slice per pass, no 250 ms gate
        if (snap_step(nkeys)) {
            ms_settle_saved(&snap_st);
        }
        return;
    }
    if (t - last < 250) {
        return;
    }
    last = t;
    uint32_t sig = menu_digest();                    // T347: the settings and the list's fields, summed in place: 256 entries are not formatted every 250 ms
    int32_t st[6] = { hv_state()->def_sys, hv_state()->def_hdmi, nv.sel, nv.mfirst, (int32_t)nv.view, nv.note[0] };
    sig = ms_crc32(sig, st, sizeof(st));
    int32_t es[BOOT_MAX];
    for (int i = 0; i < BOOT_MAX; i++) {
        es[i] = hc_est(i);
    }
    sig = ms_crc32(sig, es, sizeof(es));
    bool ok = nv.view == V_MENU && !nv.note[0] && !lazy_busy() && !nkeys && inv_pixels() == 0 &&
              hc_nav_at_home() && hc_cfg_loaded();
    if (ms_settle(&snap_st, t, sig, ok, MS_QUIET_MS)) {
        if (!snap_begin()) {
            ms_settle_saved(&snap_st);               // a compact canvas or no buffers: nothing to save for this signature
        }
    }
}

// ---- the loop -----------------------------------------------------------------------------------------------------------------
// T101 S9: the splash is the first thing on the pixel layer; each step is one bar value and one label, rendered at once.
// The steps are the work that precedes the first menu frame, in order. Nothing searches the media (T101 S10).
#define HS_STEPS 3
#ifdef HOSTUI_RENDER_TEST
static void (*hs_probe)(int step);                   // the bench looks at the frame after every step
#endif
static void hs_step(int step, const char *label)
{
    STARTLOG("phase %s", label);
    if (snap_shown) {
        snap_poll_keys();
    } else if (have_ui) {
        trx_splash_step(step, label);
        lv_refr_now(NULL);
    }
#ifdef HOSTUI_RENDER_TEST
    if (hs_probe) {
        hs_probe(step);
    }
#endif
}

static const HcUiEnv &ui_env_ref(void);

// Everything up to the first menu frame; the loop is hostui_run()'s.
static void startup(void)
{
    STARTLOG("phase UI task starts");
    mt_mark("startup begins");
    hc_init(&core_plat);
    hc_cfgov_take_io(CORE_TAKE);
    hc_txp_install(hc_txp_board_io());
    hc_cfgov_io(hostfs_cm(), hostfs_fo());
    hc_wiz_env(&wiz_env_ref());                     // T294
    hc_nav_init(&nav_plat);
    hc_rows_init(&rows_plat);
    snprintf(txu_running_version, sizeof(txu_running_version), "%s", APP_BUNDLE_VERSION_STRING);   // T221 D19
    hc_ui_init(&ui_env_ref());
    dlfh_init();
    hc_cfg_clear();
    fh_board_set_app_clusters(hs_app_slot());        // T327 D6: the application slot of host.cfg, before a direct start writes the slot and before the guard's boot check
    stage_guard_install(fh_board_stage_guard);       // T327 review 2: before the direct start stages: nothing stages over a DDR2 backup that is the only copy of the drive's files
    if (!guard_recovery_start()) {
        direct_phase();                              // T135: a direct start never returns; otherwise the menu below, with the reason in its note (and wiz_first, T294 D6)
    }                                                // T265: started by the recovery program, no autostart and no wizard: the repair comes first (below, once the screen is up);
                                                     // T294 D20: host.cfg keeps Wizard=new, so the next normal boot shows the wizard
    if (setloc_notice_early(now_ms())) {
        // the stick with the MultiCore folder is still coming up: setloc_ui_poll tells when it stays away
    } else if (setloc_notice()[0]) {
        setloc_said = true;
        set_note(setloc_notice(), HCT_BAD);          // T358 S8: the card or stick of the settings is not there: what is missing and what to do, on the first page
    } else {
        McEnv me;
        McPlace to;
        hc_move_env(&me);
        if (mc_unfinished(me, &to)) {                // T358 D9: the old place counts, and nothing waited for the other medium
            set_note("A copy of MultiCore was cut. See F8, MultiCore folder", HCT_WARN);
        }
    }
#ifndef HOSTUI_RENDER_TEST
    usb_hid_set_keyboard_sink(host_usb_report);      // T348 D1: the modifier and the SHIFT of each press, for SHIFT with + / - (the driver's own handling of the report goes on)
#endif
    hc_foot_set_fit(foot_fits_line);
    matrix_kb = new Keyboard_C64(&matrix_host, &U64II_KEYB_ROW, &U64II_KEYB_COL, &U64II_KEYB_JOY);
    matrix_kb->set_keyboard_only(!hs_joystick_menu());  // T135 Q9, T287 D1: the joystick drives the host menu only when F8 says so (default Off); port-1 fire is the power-on key either way (menukeys.cc)

    have_ui = trx_lv_open();
    if (have_ui) {
        picture_sync();   // T164 boot720: the placement of the mode that is up, before the saved picture or the splash is shown (else the layer opens with the 1080p one)
        scr = lv_screen_active();
        lv_obj_set_style_bg_color(scr, lv_color_hex(C_BG), 0);
        lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
        lv_obj_set_flag(scr, LV_OBJ_FLAG_SCROLLABLE, false);
        mt_mark("layer open, colours");
        if (splash_show()) {            // T331 D2: the splash first; the saved picture is neither read nor written then (snap_tick)
            snap_shown = true;
            snap_try_show(false);
        } else {
            snap_shown = snap_try_show();   // T146: the last settled menu on the layer at once, instead of the splash
        }
        g_mt.t_pic = snap_shown ? mt_now() : 0;
        mt_mark(splash_shown ? "splash shown" : snap_shown ? "picture shown (boot.cfg + picture file read, decoded)" : "no picture");
        buffers_mode(true);   // one buffer: no sync copy of the previous frame (that copy reads DDR2, the CPU has no data cache)
        if (!snap_shown) {
            char ver[64];
            snprintf(ver, sizeof(ver), "%s  %s", APP_VERSION_STRING, APP_BUILD_DATE);
            trx_splash_open(trx_overlay(), "TRX64", "host", ver, HS_STEPS);
        }
    } else {
        printf("[host] no pixel layer in this bitstream: the menu runs on the console only\n");
    }
    hs_step(0, "Reading boot.cfg");
    STARTLOG("first frame (splash) shown: %d", (int)have_ui);
    if (!hc_cfg_loaded()) {
        try_load_cfg();
    }
    mt_mark("boot.cfg");
    // The picture the user chose, if there is one: hostapp.cc had to bring a mode up before the flash
    // disk was mounted, and that one came from the screen (T105).
    // ADR-0057: the host puts its own mode up whenever it is the one running - a core that changed the
    // picture for itself must not leave the board in it. With nothing stored, the screen is asked again
    // and the answer is kept, so the host knows what it has and hands that to the next core instead of
    // a -1 that means "nobody chose".
    hs_step(1, "Setting the screen mode");
    if (!direct_video_done) {
        hc_picture_start(true, 0, 0);               // the stored picture is host.cfg's, boot.cfg or not (T164 picsave)
    }
    mt_mark("screen mode");
    menu_place();                                    // T164 boot720: also when the direct phase put the mode up; the layer was opened with the 1080p placement
    hs_step(2, "Building the menu");   // the last label: what follows only builds objects, drawn once by draw()
    if (have_ui) {
        mt_mark("menu place");
        layout_counts();                             // T209: the rows of the full canvas are computed too (one line per row), not only after a canvas change
        mt_mark("layout counts");
        build_ui();
        mt_mark("build_ui total (first screen)");
        ui_built = true;
        if (!lazy_build) {
            build_rest_all();                        // the benches: everything before the first frame, as it was
            mt_mark("all areas built");
        }
    }
    lazy_reset();                                    // no file of an entry is opened before the first frame (T101 S10)
    rows_load();                                     // T229: the rows the last settled menu held, taken at once; the files are only stat-checked afterwards
    mt_mark("lazy reset + row cache");
    refresh_status();
    update_chips();                                  // T184: a medium or a network that is up before the first frame is in the header at once
    hc_nav_sel_default();
    g_mt.t_built = mt_now();
    STARTLOG("phase menu built, drawing the first frame");
    if (splash_shown) {
        splash_hold();
    }
    if (snap_shown) {
        snap_poll_keys();
        lv_obj_invalidate(scr);                      // LVGL renders into the buffer the picture is not in: all of it
    } else {
        trx_splash_close();
    }
    draw();
    g_mt.t_frame = mt_now();
    mt_mark("first frame drawn");
    STARTLOG("first menu frame shown");
    if (snap_shown) {
        snap_poll_keys();
    }
#ifndef HOSTUI_RENDER_TEST
    guard_board_install();
    if (guard_recovery_start()) {
        sj_start(SJ_REPAIR, "");                     // T265: the application in the flash was replaced; the repair is the first job, before any menu key
    } else {
        guard_start_background();                    // T265: started from the flash: the recovery program, the copy and the record are brought up to date in the background
    }
#endif
    if (have_ui) {
        // colour check for the log: LVGL's first buffer must hold 0x0042 (#070a12) at the background and
        // 0x0884 (#0d1220) in the header. (The layer registers are write-only, they cannot be read back.)
        lv_display_t *dp = lv_display_get_default();
        const uint16_t *px = dp ? (const uint16_t *)((lv_display_t *)dp)->buf_1->data : 0;
        if (px) {
            printf("[host] pixels (buffer 1): bg %04x header %04x nav %04x line %04x\n", px[300 * 960 + 500], px[20 * 960 + 300],
                   px[200 * 960 + 20], px[(TOP_H - 1) * 960 + 300]);
        }
    }
}

// ---- the screen's side of the core's intents (host_core_ui.h) --------------------------------------------------------------------------------------
// The core acts on every key and intent; what only the screen can do comes through here: draw, run a flow's pages, put a picture mode up, start a core with its page. The
// model the service sees (host_core_model.cc) is the core's too.
static void ue_redraw(void *) { need_full = true; }
// a click on a row of F5 in the page: the board's cursor goes there, and the next pass of the main loop draws it
static bool ue_dl_select(const char *rid)
{
    if (!hc_dl_web_select(rid)) {
        return false;
    }
    need_full = true;
    return true;
}
static void ue_show(void *, int v) { show_view((View)v); }
static void ue_note_out(void *, const char *text, int tone, bool net)
{
    if (net) {
        printf("[host] %s: %s\n", nv.em_mode ? "ethernet" : "wifi", text);
    } else {
        printf("[host] %s\n", text);
    }
    hostapi_note(text, tone == HCT_BAD);
}
static void ue_lazy_reset(void *) { lazy_reset(); }
static void ue_swapped(void *, int i, int j)
{
    std::swap(icon_p[i], icon_p[j]);
    std::swap(icon_raw[i], icon_raw[j]);
    std::swap(icon_c_ok[i], icon_c_ok[j]);
    icons_gen++;
}
static void ue_lazy_mark(void *, int i) { lazy_mark(i); }
static void ue_pq_hide(void *) { pq_hide(); }
static bool ue_picture_set(void *, int hdmi, const char *how) { return picture_set(hdmi, how); }
static void ue_start_any(void *, const char *path, const char *title, const BootEntry *trusted, bool ask) { start_any(path, title, trusted, ask); }
static void ue_flow(void *, int kind, const char *arg, int index)
{
    switch (kind) {
    case HUF_RENAME:
    case HUF_CFGRENAME: sj_start(SJ_RENAME, "", index); break;
    case HUF_CONVERT: sj_start(SJ_CONVERT, arg); break;
    case HUF_RESTORE: sj_start(SJ_RESTORE, arg); break;
    case HUF_UPDATE: sj_start(SJ_UPDATE, arg); break;
    case HUF_FORMAT: sj_start(SJ_FORMAT, arg); break;
    case HUF_INSPECT: sj_start(SJ_INSPECT, arg); break;
    case HUF_CHECKALL: sj_start(SJ_CHECKALL, arg); break;
    case HUF_ROMS: sj_start(SJ_ROMS, arg, index); break;        // index 1: the folder the page dropped the files into, removed at the end
    case HUF_MCMOVE: sj_start(SJ_MCMOVE, arg); break;
    case HUF_TAKE: sj_start(SJ_TAKE, arg); break;
    case HUF_FILES: sj_start(SJ_FILES, arg); break;
    case HUF_INSTALL: sj_start(SJ_INSTALL, arg); break;
    }
}
// T239.4.2 S24: the host update F5 downloaded and checked goes to the update flow of a .txu (it asks before it writes)
static void dl_update_txu(void *, const char *path)
{
    if (sj.job) {
        snprintf(g_dl_txu, sizeof(g_dl_txu), "%s", path);
    } else {
        sj_start(SJ_UPDATE, path);
    }
}
// T360: the page's models (hostdomain.h HostWebModel): F5's client and rows, a core's ROM needs and the host update, on this task
static bool wm_view_busy(void) { return have_ui && nv.view == V_DOWNLOAD; }
static bool web_key_new(void)                                // T360 D17: the old key ends, and with it the sockets that were opened with it (before the next snapshot shows the new key)
{
    const bool ok = hostapi_key_new();
    if (ok) {
        webnet_drop_pages();
    }
    return ok;
}
static const HostWebModel web_model = { wm_view_busy, hc_dl_web_open, hc_dl_web_close, hc_dl_web_open_now,
                                        hc_web_cfg_op, hc_web_set_tab, hc_web_tab_title, hc_ui_web_add_progress, ue_dl_select, hc_dl_web_live, hc_web_set_data, hc_web_set_order };
static bool dl_locked(void *)                                  // #499: asked before the host update is downloaded
{
    const FlashAsk a = flashprot_ask(flashprot_is_locked(), flashprot_enabled(), g_once_arm || (sj.job && sj.granted));
    if (a == FPA_NONE) {
        return false;
    }
    sj_start(SJ_UNLOCK, a == FPA_ONCE ? "once" : "");
    return true;
}
// T327 S7: a long job of tab 3 (compact) says where it is in the note of the tab; <- stops it before it deletes
static void fh_progress(void *, int pct, const char *what)
{
    static uint32_t drawn;
    const uint32_t t = now_ms();
    hostapi_flow_cancelable(hc_fh_stoppable(), "The flash drive is being written: it cannot be stopped now. Do not switch the power off.");
    hostapi_flow_progress(pct, 100, what);
    if (pct > 0 && pct < 100 && t - drawn < 150) {
        return;
    }
    char m[120];
    snprintf(m, sizeof(m), hc_fh_stoppable() ? "%s %d %s (<- stops)" : "%s %d %s (do not power off)", what, pct, "%");   // the firmware's printf has no %% (it prints both); <- only while it is honoured
    hc_ui_note(m, HCT_HOST);
    if (nv.view == V_SET) {
        update_settings();
    }
    trx_lv_handler();
    drawn = now_ms();
}
static bool fh_abort(void *) { return abort_key(); }
static void dlfh_init(void)
{
    static const HcDlEnv de = { dl_paint, dl_abort, dl_update_txu, dl_media, dl_now, dl_spawn, dl_when, dl_menu_changed, 0, dl_locked };
    hc_dl_init(&de);
    hc_convert_bind(&convert_env);                               // T374: F5 makes a .cor of a maker's firmware with P's converter
    static const HcFhEnv fe = { fh_progress, fh_abort, 0 };
    hc_fh_init(&fe);
}
static void ue_colors(void *, int what)
{
    switch (what) {
    case HUC_REPORT: buffer_report(); break;
    case HUC_SINGLE: buffers_mode(true); break;
    case HUC_MULTI: buffers_mode(false); break;
    }
}
static bool ue_busy(void *) { return fmt_active || sj_active(); }
static bool ue_report(void *, char *name, int ncap, char *why, int wcap)
{
    static WebSnapshot rs;
    fill_snapshot(&rs, true);
    return hostreport_write(&rs, name, ncap, why, wcap);
}
static void ue_report_dir(void *, char *out, int cap) { snprintf(out, cap, "%s", hostreport_dir()); }
static void ue_ask(void *, const char *text, int yes, int no) { hostapi_ask(text, yes, no); }
static void ue_history(void *, const char *value) { hostapi_history(value); }
static void ue_job(void *, HcJob *j)
{
    if (j->kind == HCJK_ASK && !sj.job) {
        fmt_active = true;
        hc_ui_changed();
    }
    if (j->kind == HCJK_JOIN && !sj.job) {
        sj.scope = new FlowScope("wifi", "Join a WiFi", true);
    }
    if (j->kind == HCJK_CALL && !sj.job) {
        sj.scope = new FlowScope("call", hc_call_title(j));
        fmt_active = true;
    }
    sj_adopt(j->kind == HCJK_ASK ? SJ_ASK : j->kind == HCJK_CALL ? SJ_CALL : j->kind == HCJK_JOIN ? SJ_JOIN : SJ_WIFI, j);
}
// ---- T324: the host's applications (hostapps.cc) - the screen's side ----
static void apps_text_screen(bool on)                  // T324 D8: CTRL alone is a key while an application's text screen is up
{
    if (matrix_kb) {
        matrix_kb->set_report_ctrl(on);
    }
}
// T324 D7: an application's screens are drawn by the base (ui.cc) on an LVGL screen of their own; the host's screen stays behind it and is
// built again when that goes, because the shell and the overlay container are one for both.
static void apps_screen_sync(void)
{
    // T324 D10: a question of the host's is asked at the board, and a job of the host's draws there: both on the host's own screen. A file job is the exception while a
    // text screen is up: that stays and shows the job itself (the terminal's JOB panel), until the job asks something
    MenuCtl *m = have_ui && ui_built && (apps_over_job() || (!sj_active() && !hostapi_asking())) ? hostapps_screen() : 0;
    if (m) {
        if (!apps_scr) {
            apps_scr = lv_obj_create(NULL);
            lv_obj_set_style_bg_color(apps_scr, lv_color_hex(C_BG), 0);
            lv_obj_set_style_bg_opa(apps_scr, LV_OPA_COVER, 0);
            lv_obj_set_flag(apps_scr, LV_OBJ_FLAG_SCROLLABLE, false);
            lv_screen_load(apps_scr);
            ui_attach(apps_scr, 0);
            ui_menu_visible(false);                       // the shell of the host's screen is forgotten
            apps_dirty = true;
        }
        if (apps_dirty) {
            apps_dirty = false;
            ui_menu_render(*m);
            ui_dialog_render(hostapps_apphost()->dialog());
        }
    } else if (apps_scr) {
        ui_dialog_render(hostapps_apphost()->dialog());     // none is open: a card left in the top layer goes
        ui_menu_visible(false);
        lv_screen_load(scr);
        lv_obj_delete(apps_scr);
        apps_scr = 0;
        ui_attach(scr, 0);
        rail_apps = hc_apps_state && hc_apps_state();
        host_rebuild(true);
    }
}
static bool apps_over_job(void)
{
    MenuCtl *m = sj.job && sj.kind == SJ_FILES && (sj.job->state == HCJ_PROBING || sj.job->state == HCJ_RUNNING) ? hostapps_screen() : 0;
    return m && m->text_screen();
}
// The job wants to draw: the application's screen is kept up to date instead, or (it asks) gives the picture back.
static void apps_job_draws(void)
{
    static bool in;                                       // a page drawn from in here is not a second one
    static uint32_t last;
    const uint32_t t = now_ms();
    const bool over = apps_over_job();
    if (in || (over && t - last < 50)) {
        return;
    }
    in = true;
    last = t;
    if (over) {
        apps_dirty |= hostapps_service(false);
    }
    apps_screen_sync();
    if (apps_scr) {
        trx_lv_handler();
    }
    in = false;
}
// T324 D16: the row F6 comes and goes with the applications. Nothing is redrawn during a job, a text field or a question: it waits for a plain view.
static void apps_rail_sync(void)
{
    const bool shown = hc_apps_state && hc_apps_state();
    if (shown == rail_apps || !have_ui || !ui_built || apps_scr || apps_up || sj_active() || fmt_active || hostapi_asking() || hv_state()->pending || page_over_keys() || !hc_ui_plain()) {
        return;
    }
    rail_apps = shown;
    host_rebuild(true);
    hc_ui_changed();
}
static bool apps_leave(void)
{
    char why[160];
    if (hostapps_leave(why, sizeof(why))) {
        apps_screen_sync();                                // the start's panel comes over the host's screen
        return true;
    }
    set_note(why, HCT_WARN);
    return false;
}
static void apps_note(const char *text, bool bad) { set_note(text, bad ? HCT_WARN : HCT_OK); }
// T319 S4: what an application wrote lies beside the file or in a folder there: the core table forgets the .cor files below, the browser reads its rows again
static void apps_ended(const char *file)
{
    if (file[0]) {
        char where[FS_PATH_MAX];
        snprintf(where, sizeof(where), "%s", file);
        char *sl = strrchr(where, '/');
        if (sl && sl != where) {
            *sl = 0;
        }
        core_touched(where);
    }
    if (hc_nav().view == HCV_BROWSE && hc_nav().br_mode == HCB_NORMAL) {
        browse_load();
        need_full = true;
    }
}
static void apps_host_action(const char *, int what) { hostapi_push_key(what == HAPP_START ? 's' : 'u'); }   // the File Browser's own keys on the row the cursor is on
static void ue_open_apps(void *) { hostapps_open_page(); }
static void ue_open_file(void *, const char *path)
{
    hostapps_browse(path);
}
// The application's page and its question leave the host's screen and the service; apps_pass puts both up again.
static void apps_page_drop(void)
{
    hostapi_app_question(false, 0, "", 0);
    if (apps_up) {
        apps_up = false;
        fm_close();
        need_full = true;
    }
}
// One pass: the application host, its progress as the service's job, its question and its page.
static void apps_pass(void)
{
    if (!hostapps_ready()) {
        return;
    }
    apps_dirty |= hostapps_service(!sj_active() && !fmt_active);
    apps_screen_sync();
    if (sj_active()) {                                  // a job of the host's was started in this pass: the screen is the job's
        apps_page_drop();
        return;
    }
    // D16, D17: the last application went while the page Apps is up: back to the view it was opened over
    if (hc_nav().view == HCV_APPS && hc_apps_state && !hc_apps_state() && !hostapi_asking() && !hv_state()->pending && !page_over_keys()) {
        hc_ui_apps_back();
        need_full = true;
    }
    apps_rail_sync();
    static HcPage pg, shown;
    static bool flow;
    const DlgView &v = hostapps_apphost()->dialog_view();
    const int qkind = v.kind == DK_TEXT ? UQ_TEXT : v.kind == DK_PICK_FILE ? UQ_FILE : v.kind == DK_PICK_FOLDER ? UQ_FOLDER : 0;
    hostapi_app_question(v.kind != DK_NONE, qkind, v.title, hostapps_answer);
    if (flow && !v.bar) {
        hostapi_flow_end(true, "");
        flow = false;
    }
    if (hostapps_page(&pg)) {
        if (!apps_up || memcmp(&pg, &shown, sizeof(pg))) {
            apps_up = true;
            shown = pg;
            fe_draw(0, pg, true);
        }
    } else if (apps_up) {
        apps_up = false;
        fm_close();
        need_full = true;
    }
    if (v.bar) {
        if (!flow) {
            flow = hostapi_flow_begin("app", v.bar_title, false);
        }
        if (flow) {
            hostapi_flow_progress(v.bar_value, v.bar_total, v.bar_text);
        }
    }
}

static bool ue_key(void *, int k) { return hostapi_push_key(k); }
static const char *ue_footer(void *) { return have_ui && foot_label ? lv_label_get_text(foot_label) : 0; }
static const HcUiEnv &ui_env_ref(void)
{
    static HcUiEnv env;
    env.ctx = 0;
    env.redraw = ue_redraw;
    env.show = ue_show;
    env.note_out = ue_note_out;
    env.lazy_reset = ue_lazy_reset;
    env.swapped = ue_swapped;
    env.lazy_mark = ue_lazy_mark;
    env.pq_hide = ue_pq_hide;
    env.picture_set = ue_picture_set;
    env.picture_event = ue_picture_event;
    env.start_any = ue_start_any;
    env.flow = ue_flow;
    env.colors = ue_colors;
    env.busy = ue_busy;
    env.report = ue_report;
    env.report_dir = ue_report_dir;
    env.ask = ue_ask;
    env.history = ue_history;
    env.key = ue_key;
    env.footer = ue_footer;
    env.job = ue_job;
    env.open_file = ue_open_file;
    env.open_apps = ue_open_apps;
    env.fo = &fo_env;
    env.cm = &cm_env_ref();
    env.wifi = &wifi_env;
    env.eth = &eth_env;
    env.power = ue_power;
    env.format_flash = ue_format_flash;
    return env;
}


// The core a power-on starts (the default with its auto config, or the one started last with its config), when its ESP32 question is due (T198 D8; S5, S8; T271 D20; T290 D8)
static void start_boot_target(const char *origin)
{
    direct_target = hc_boot_target(direct_cfg, sizeof(direct_cfg));     // S5, S8: again, the card may have come up since; a patch that is gone or no longer fits is dropped (the start goes plain)
    if (direct_target < 0) {
        return;
    }
    hc_start_config_set(direct_cfg);
    start_origin = origin;
    start_any(cfg.e[direct_target].path, cfg.e[direct_target].name, &cfg.e[direct_target], false);
    start_origin = "menu (key or network request)";
    hc_start_config_set("");
    go(V_MENU);
}

// T358 D19: the question whether the settings leave the flash, when the update flow could not hold it: a stick that enumerates seconds after the menu, or a later start with a card. Asked only while
// the menu of this start stands untouched, at most MOVEQ_MS after it (or after the update flow) came up. A board where nothing is due pays one comparison; one with no medium counts the volumes the
// file manager lists already, twice a second; a medium is looked at once, when it came.
#define MOVEQ_MS 15000
static void move_ask_pass(int keys, uint32_t t)
{
    static bool on = true, begun, wiz;
    static uint32_t t0, look, saved;
    static int vols;
    if (g_moveq_unsaved && t - saved > 2000) {
        saved = t;
        g_moveq_unsaved = !hs_move_ask_done();
    }
    if (!on || wiz_first) {
        return;
    }
    if (!begun) {
        begun = true;
        t0 = t;
        look = t - 1000;
        on = have_ui && hs_move_ask_due() && setloc_medium() == SETM_FLASH && !direct_ask_pending;
        if (!on) {
            return;
        }
    }
    if (hc_wiz_is_open()) {
        on = !hc_wiz_asks_move();                                 // the flow holds the question; ended before it, the next start asks
        wiz = true;
        t0 = t;
        return;
    }
    const bool closed = wiz;                                      // this pass's keys ended the flow
    wiz = false;
    if ((keys && !closed) || nv.view != V_MENU || t - t0 > MOVEQ_MS) {
        on = false;
        return;
    }
    if (hv_state()->pending || hc_find_open() || hc_cfgov_is_open() || sj_active() || t - look < 500) {
        return;
    }
    look = t;
    SetVolume v[SETLOC_VOLS_MAX];
    const int n = setloc_volumes_fn() ? setloc_volumes_fn()(v, SETLOC_VOLS_MAX) : 0;
    if (n != vols) {
        vols = n;
        if (n && hc_wiz_open_move()) {
            on = false;
            STARTLOG("the question about the settings opens");
        }
    }
}

// The main loop while a flow runs: it is stepped, no key goes elsewhere; the service answers (state, a list, an answer, a cancel; a changing call hears `busy`). False: none runs
static bool job_pass(void)
{
    if (!sj_active()) {
        return false;
    }
    hostapi_pump();
    apps_page_drop();                                       // T324: before the job draws; after it apps_pass brings the application back
    apps_screen_sync();
    if (sj_pump()) {                                        // the flow ended: its aftermath is drawn here, as the key that ran the old call did (no pass between sees need_full)
        apply_updates();
        if (have_ui) {
            lv_refr_now(NULL);
        }
    }
    return true;
}
#ifdef HOSTUI_RENDER_TEST
bool hostui_test_job_pass(void) { return job_pass(); }
#endif

void hostui_run(void)
{
    startup();
#ifndef HOSTUI_RENDER_TEST
    hostapi_set_version(APP_VERSION_STRING);
    hostapi_set_job_tick(web_job_tick);
    hc_ui_set_key(web_key_new);
    hc_ui_set_pin(hostapi_pin_set);
    hostapi_set_web_model(&web_model);
    hostops_init();
    if (have_ui) {
        ui_attach(scr, 0);                                  // T324 D7: else the loader's dialogs take the host for one without a screen
    }
    hostapps_board_init(apps_note, apps_ended, apps_host_action, apps_text_screen);      // T324
    hostapi_init(hc_model(), hostapi_board_platform());      // T192 D21: the service of the host; its routes are served once the network is up (web_pump)
    webnet_set_service(hostapi_service());
    web_env_init();                                          // T324 D10: an application's requests need no network
#endif
    uint32_t last = 0, last_key_ms = 0;
    bool redraw_pending = false;
    bool build_turn = false;
    mt_mark("main loop begins (keys are read from here)");
    for (;;) {
        uint32_t pass0 = now_ms();
        if (job_pass()) {
            vTaskDelay(pdMS_TO_TICKS(1));
            continue;
        }
        guard_poll_note();                                  // T265: something the guard's background job could not write
        setloc_ui_poll();                                   // T358: a card or stick that was missing at the start, looked for now and then
        web_hold_poll();
        if (hostapi_fs_changed() && hc_nav().view == HCV_BROWSE && hc_nav().br_mode == HCB_NORMAL) {      // T360: the page changed a file: the rows on the screen are read anew (the cursor stays)
            browse_load();
            need_full = true;
            redraw_pending = true;
        }
        redraw_pending = hostapi_pass(redraw_pending || need_full || need_sel) || redraw_pending;      // the service: remote intents queue keys, the snapshot follows
        if (redraw_pending && !apps_scr) {
            apply_updates();
            redraw_pending = false;
        }
        // all queued keys first (a held key's repeats collapse into one move), then one update and one render
        int k, nk = 0;
        uint32_t t_key = 0;
        int last_key = 0;
        while (nk < 24 && !sj_active() && (k = menu_getch()) > 0) {      // a key that opened a job leaves the rest of the queue to the job
            if (!nk) {
                t_key = core_cycles();
            }
            on_key(k);
            last_key = k;
            nk++;
        }
        if (nk) {
            if (!g_mt.t_key1) {
                g_mt.t_key1 = mt_now();
                mt_mark("first key handled");
            }
            last_key_ms = now_ms();
            uint32_t t0 = core_cycles();
            apps_screen_sync();
            if (!apps_scr) {
                apply_updates();
            }
            uint32_t t1 = core_cycles();
            last_inv = inv_pixels();
            if (have_ui) {
                lv_refr_now(NULL);                  // render now, not at the next refresh tick
            }
            uint32_t t2 = core_cycles();
            printf("[host] key %02x (%d queued): update %u ms, render+flush %u ms, key to screen %u ms, area %u px\n", last_key, nk,
                   (unsigned)(t1 - t0), (unsigned)(t2 - t1), (unsigned)(t2 - t_key), (unsigned)last_inv);
        }
        apps_pass();                                        // T324
        uint32_t t = now_ms();
        if (t - last >= 3000 && t - last_key_ms >= 1500) {   // not while the user is typing
            last = t;
            if (hostapps_rescan() && hc_nav().view == HCV_APPS) {
                need_full = true;
            }
            // an entry whose medium has not shown up yet is looked at again
            bool redraw = false;
            {
                uint32_t ts = core_cycles();
                if (refresh_status() && have_ui) {
                    update_chips();                  // only the header chips (and the network data of F8 tab 2) change
                    if (nv.view == V_SET && (nv.wm_mode || nv.em_mode || nv.stab == 1)) {
                        update_settings();           // tab 2 and the WiFi and Ethernet pages show the interfaces' state
                    }
                    if (nv.view == V_BROWSE && at_media_level()) {
                        browse_load();               // a medium came or went: the media level lists it
                        need_full = true;
                    }
                }
                if (status_media_changed) {
                    status_media_changed = false;
                    hc_cfgov_forget();               // S4: /SD/patches may not have been there when the registry was first read
                }
                uint32_t dt = core_cycles() - ts;
                if (dt >= 20) {
                    printf("[host] status refresh took %u ms\n", (unsigned)dt);
                }
            }
            if (!hc_cfg_loaded() && !hc_cfg_edited() && try_load_cfg()) {
                lazy_reset();
                hc_nav_sel_default();
                redraw = true;
            }
            for (int i = 0; i < cfg.n; i++) {
                if (hc_est(i) == ES_MISSING) {
                    lazy_mark(i);                    // its medium may have shown up since: looked at again, lazily
                }
            }
            if (redraw) {
                need_full = true;
            }
        }
        if (wiz_first && !apps_scr && have_ui && nv.view == V_MENU && !hv_state()->pending) {
            wiz_first = false;                                    // T294 D6: the mark was written in direct_phase, so ESC, the last page and a power cycle all end it for good
            hc_wiz_open(wiz_occ ? wiz_occ : TO_NEW);                // T299 P1: the flow of the occasion
            STARTLOG("first start: the setup wizard opens");
        }
        if (!apps_scr) {
            move_ask_pass(nk, t);                                     // T358 D19
        }
        save_held_pass(t);                                        // #528
        direct_ask_keys();
        if (direct_ask_pending && !apps_scr && have_ui && nv.view == V_MENU) {
            direct_ask_pending = false;                           // T271 D20: the question is due; the menu is up, the core starts as RETURN on its row would: Y starts, N stays here
            DbReason held = DB_START;
#ifndef HOSTUI_RENDER_TEST
            held = directboot_menu_start(menukeys_cbm(), menukeys_fire());   // T408 D2: C= or fire seen since power-on keeps the menu
#endif
            if (held == DB_START) {
                start_boot_target("direct boot (ESP32 question)");
            } else {
                STARTLOG("direct boot: not started, %s", directboot_text(held));
                startrec_event("automatic start cancelled: %s", directboot_text(held));
                slog_flush();
                set_note(directboot_text(held), HCT_WARN);
                need_full = true;
            }
        }
        {
            int or_ = hc_order_tick();                  // T347 D5: a moved order is written once the keys have rested
            if (or_ == HCR_SAVE_FAILED) {
                cfg_after(or_);
            }
        }
        if (!apps_up && !apps_scr) {
            snap_tick(t, nk);
        }
        rows_tick(t, nk);                    // T229 D6: the file of the rows, when they have settled
        // T229: what the first frame did not need is built in steps within the pass budget, when no key came in this pass; with rows to read, in turn with them
        bool built_now = false;
        uint32_t tb0 = now_ms();
        if (have_ui && !apps_scr && !nk && build_pending() && (!lazy_busy() || (build_turn = !build_turn))) {
            build_pass();
            built_now = true;
        }
        uint32_t tb1 = now_ms();
        if (!apps_scr && !built_now && !browse_pass(nk, t, last_key_ms)) {
            lazy_pass(nk, t, last_key_ms);   // after the keys of this pass: one phase of one entry, when no key is near
        }
        uint32_t tb2 = now_ms();
        web_pump();                          // T106 D2: the one place the web task's commands are applied
        if (!bling_on && have_ui) {
            bling_on = true;
            bling_led_enable();              // T290 D4: the keyboard LED chain stays dark until the menu is up, unless the direct phase enabled it (D9; it would take the keyboard board's one announce from a stock firmware)
        }
        picture_tick();                      // T164: the hot-plug follow and the question's timer
        dl_tick();                           // T239.4.2 D10: F5's read on its task
        nd_tick();                           // T352: the answer of a network drive's test
        dl_link_pass(nk, t, last_key_ms);    // T347 D9
        if (!nk && !apps_scr && (need_full || need_sel)) {
            apply_updates();
        }
        uint32_t r0 = core_cycles();
        uint32_t px_before = inv_pixels();
        int ms = have_ui ? trx_lv_handler() : 20;
        uint32_t r1 = core_cycles();
        if (r1 - r0 >= 5) {
            printf("[host] render %u ms, %u px invalid\n", (unsigned)(r1 - r0), (unsigned)px_before);
        }
        if (px_before) {
            g_render_gen++;
        }
        if (ms < 0) {
            have_ui = false;
            ui_built = false;
        }
        {
            uint32_t pass1 = now_ms();
            if (g_mt.redraw_row1) {                  // T229 S1: what the redraw after a unit cost
                MtRow &mr = g_mt.row[g_mt.redraw_row1 - 1];
                uint32_t d = pass1 - g_mt.t_unit_end;
                mr.redraw += d > 65535 ? 65535 : (uint16_t)d;
                g_mt.redraw_row1 = 0;
            }
            if (built_now) {
                static uint32_t rn;
                g_render_recent[rn++ & 3] = (pass1 - pass0) - (tb1 - tb0);
            }
            if (pass1 - pass0 > 100 && g_mt.t_frame) {
                printf("[host] long pass %u ms: keys+status %u, build %u, reader %u, render+rest %u\n", (unsigned)(pass1 - pass0), (unsigned)(tb0 - pass0), (unsigned)(tb1 - tb0), (unsigned)(tb2 - tb1), (unsigned)(pass1 - tb2));
            }
            if (pass1 - pass0 > g_mt.pass_max) {
                g_mt.pass_max = pass1 - pass0;
                g_mt.pass_at = mt_now();
            }
            if (!g_mt.t_idle && g_mt.t_frame && !lazy_busy()) {
                g_mt.t_idle = mt_now();                  // the reader has nothing left to read or check
            }
            if (!g_mt.reported && g_mt.t_idle && !nk && !build_pending() && mt_now() - g_mt.t_idle >= 1000) {
                mt_report();
            }
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}


#ifdef HOSTUI_RENDER_TEST
// T101 S9: the start-up sequence as the app runs it (splash steps, then the first menu frame); `probe` sees the frame after each step.
int hostui_test_fw_writes(void) { return hc_restore_writes(); }
// The flow as a job the bench steps by hand (hostui_test_job_async): is one running, where it stands, one step (true: it ended).
// T229 build phase: the benches start with everything built; the lazy bench turns the lazy build on before the start and asks which areas exist
void hostui_test_lazy_build(bool on) { lazy_build = on; }
int hostui_test_built(void)
{
    int m = 0;
    for (int a = 0; a < A_N; a++) {
        m |= b_done[a] ? 1 << a : 0;
    }
    return m;
}
int hostui_test_build_steps(void)                // one main-loop pass of the build; one step per pass: the number of passes to the end
{
    int n = 0;
    while (build_pending() && n < 10000) {
        build_pass(true);                              // one step per pass: what the board does in the worst case
        n++;
    }
    return n;
}
bool hostui_test_job_active(void) { return sj_active(); }
void hostui_test_dl_defer(bool on) { dl_defer = on; }      // T239.4.2 D10: F5's read waits for hostui_test_dl_run
lv_obj_t *hostui_test_dl_box(void) { return fm.box; }  // its box, for the bench's geometry (R1, R2)
bool hostui_test_dl_run(void)                               // the held read runs, then one pass of the loop's tick; false: none was held
{
    void (*fn)(void *) = dl_task_fn;
    dl_task_fn = 0;
    if (fn) {
        fn(dl_task_arg);
    }
    dl_tick();
    return fn != 0;
}
int hostui_test_job_state(void) { return sj.job ? sj.job->state : (int)HCJ_DONE; }
bool hostui_test_job_step(void) { return sj_pump(); }
void hostui_test_job_async(bool on) { hostui_test_async_jobs = on; }
int hostui_test_up_writes(void) { return hc_update_writes(); }
const char *hostui_test_up_why(void) { return last_up_why; }
const char *hostui_test_esp_line(void) { return hc_inspect_line(); }
int hostui_test_esp_writes(void) { return hc_esp_writes(); }
const char *hostui_test_oc_title(int *w, int *room)       // T198: what the overlay's title label shows, its box width, the width it may use
{
    lv_obj_update_layout(oc_title);
    *w = (int)lv_obj_get_width(oc_title);
    *room = (int)(intptr_t)lv_obj_get_user_data(oc_title);
    return lv_label_get_text(oc_title);
}
bool hostui_test_inspect(void) { return nv.br_mode == BM_INSPECT; }
const char *hostui_test_fw_why(void) { return last_fw_why; }
void hostui_test_direct_video(bool done) { direct_video_done = done; }      // T164 boot720: the direct phase has put the picture up (and left)
void hostui_test_startup(void (*probe)(int step))
{
    hs_probe = probe;
    startup();
    hs_probe = 0;
}
// T146: the settle timer as the loop calls it, the key the picture would carry now, the key queue.
void hostui_test_snap_tick(uint32_t t, int nkeys)
{
    snap_tick(t, nkeys);
    rows_tick(t, nkeys);
}
// T229: the row cache as the bench sees it
int hostui_test_rows_loaded(void) { return g_mt.rows_loaded; }
int hostui_test_cfgcount(const char *cor_path) { int n; return hc_cfgov_peek(cor_path, &n) ? n : -1; }      // T229 Q3: the count the row shows now (-1: none cached)
int hostui_test_redraws(void) { return g_redraws; }
int hostui_test_est(int i) { return (int)hc_est(i); }
void hostui_test_lazy_reset(void) { lazy_reset(); }
uint32_t hostui_test_rows_key(void) { return rows_key(); }
void hostui_test_rows_save_now(void) { rows_save(); }
void hostui_test_rows_rect(int *y0, int *y1)           // the screen rows the menu's table covers (top of the first row to the bottom of the last)
{
    *y0 = lv_obj_get_y(mrow[0].box) + (int)lv_obj_get_y(lv_obj_get_parent(mrow[0].box));
    *y1 = *y0 + (int)(lv_obj_get_y(mrow[MROWS - 1].box) - lv_obj_get_y(mrow[0].box)) + (int)lv_obj_get_height(mrow[MROWS - 1].box);
}
uint32_t hostui_test_snap_key(void) { return snap_key_now(); }
int hostui_test_next_key(void) { return menu_getch(); }
bool hostui_test_snap_shown(void) { return snap_shown; }
void hostui_test_splash(bool on) { splash_on = on; }      // T331 D2: the bench and the simulator start without the splash unless they ask for it
void hostui_test_set_note(const char *s)
{
    if (s[0]) set_note(s, HCT_BAD); else hc_note_clear();
    need_full = true;
    apply_updates();
    lv_refr_now(NULL);
}
const char *hostui_test_start_err(void) { return st_err_last; }
const char *hostui_test_hint(void) { return lv_label_get_text(m_hint); }
// The rename panel's geometry (the panel built by hostui_test_rename_panel): its left edge, its width, the rail's width, the canvas width
void hostui_test_rename_geo(int *x, int *w, int *rail, int *canvas)
{
    *x = lv_obj_get_x(rn_root);
    *w = lv_obj_get_width(rn_root);
    *rail = NAV_W;
    *canvas = SW;
}
bool hostui_test_hint_shown(void) { return !lv_obj_has_flag(m_hint, LV_OBJ_FLAG_HIDDEN); }
// The lazy reader to its end (the old synchronous start): every phase of every entry, then the migrations.
void hostui_test_lazy_drain(void)
{
    while (lazy_step(true)) {
    }
}
// What the loop does in one pass: keys handled (nkeys), the time now and the time of the last key.
bool hostui_test_lazy_pass(int nkeys, uint32_t now, uint32_t last_key)
{
    bool r = lazy_pass(nkeys, now, last_key);
    if (need_full) {                                 // what the loop does next: draw what the step changed
        apply_updates();
        lv_refr_now(NULL);
    }
    return r;
}
bool hostui_test_lazy_busy(void) { return lazy_busy(); }
// tests/hostapp/render: drives the real UI over a real directory tree (no hardware, no loop).
static void test_open(void)
{
    if (!have_ui) {
        trx_lv_open();
        have_ui = true;
        scr = lv_screen_active();
        lv_obj_set_style_bg_color(scr, lv_color_hex(C_BG), 0);
        lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
        lv_obj_set_flag(scr, LV_OBJ_FLAG_SCROLLABLE, false);
        layout_counts();
        build_ui();
        ui_built = true;
        if (!lazy_build) {
            build_rest_all();
        }
    }
}

// The state a fresh start has: boot.cfg text `cfgtext` (NULL = empty), probe, scan, menu view.
void hostui_test_init_lazy(const char *cfgtext);
void hostui_test_init(const char *cfgtext)
{
    hostui_test_init_lazy(cfgtext);
    hostui_test_lazy_drain();
    show_view(cur_view());
    const int occ = hs_wizard_occasion();                       // T299: the occasion, read before the mark
    if (directboot_setup_due(hs_wizard_due, hs_wizard_mark)) {   // T294 D6: the first start (the rig's mark, the menu simulator's --first-start), as direct_phase and the main loop open it
        hc_wiz_open(occ ? occ : TO_NEW);
        apply_updates();
    }
    lv_refr_now(NULL);
}
// The same, but no entry is read yet: the state a fresh start has at its first menu frame.
void hostui_test_init_lazy(const char *cfgtext)
{
    test_open();
    hc_init(&core_plat);
    hc_txp_install(hc_txp_board_io());
    hc_cfgov_io(hostfs_cm(), hostfs_fo());
    hc_wiz_env(&wiz_env_ref());                     // T294
    hc_nav_init(&nav_plat);
    hc_rows_init(&rows_plat);
    snprintf(txu_running_version, sizeof(txu_running_version), "%s", APP_BUNDLE_VERSION_STRING);   // T221 D19
    hc_ui_init(&ui_env_ref());
    dlfh_init();
    hc_cfg_reset(cfgtext);
    lazy_reset();
    refresh_status();
    arm_drop(HARM_END_GONE);
    hc_nav_test_init();
    hc_fo_replace_drop();
    start_screen_close();
    update_chips();
    show_view(cur_view());
    lv_refr_now(NULL);
}

void hostui_test_view(int v) { go((View)v); lv_refr_now(NULL); }
// The picture state of a fresh boot: the hooks of the bench, nothing stored, the Q9 list, the start sequence run once.
void hostui_test_video(int sys, int hdmi)
{
    (void)sys;
    (void)hdmi;
    video_current = 0;
    hc_picture_init(hostvideo_board_io());
    hc_picture_load_default(-1, -1);
    hc_picture_start(true, 0, 0);
}

// T164 Q7: where the message line of the page in view is on the canvas (absolute, inclusive) and what it says. false: the line is hidden, or its
// page is. The bench looks for the line's pixels in the frame, the label's text alone does not show that anything was drawn.
// T164 Q7: the picture question's box: its labels, the top of the key line, the bottom of what stands above it, the box's bottom, its centre's offset from the canvas centre
bool hostui_test_pq(char *title, char *l0, char *l1, char *key, int n, int *key_y, int *above_y2, int *box_y2, int *cx_off, int *cy_off)
{
    if (!pq_root) {
        return false;
    }
    for (lv_obj_t *p = pq_root; p; p = lv_obj_get_parent(p)) {
        if (lv_obj_has_flag(p, LV_OBJ_FLAG_HIDDEN)) {
            return false;
        }
    }
    lv_area_t a, k, u;
    lv_obj_get_coords(pq_root, &a);
    lv_obj_get_coords(pq_key, &k);
    lv_obj_get_coords(pq_l1, &u);
    snprintf(title, n, "%s", lv_label_get_text(pq_title));
    snprintf(l0, n, "%s", lv_label_get_text(pq_l0));
    snprintf(l1, n, "%s", lv_label_get_text(pq_l1));
    snprintf(key, n, "%s", lv_label_get_text(pq_key));
    *key_y = k.y1;
    *above_y2 = u.y2;
    *box_y2 = a.y2;
    *cx_off = (a.x1 + a.x2) / 2 - SW / 2;
    *cy_off = (a.y1 + a.y2) / 2 - SH / 2;
    return true;
}
// T209 D15: the text tile of boot menu row i (a visible row): its label's text and both rectangles (label, tile), as drawn
bool hostui_test_tile(int i, char *text, int tn, int *lx1, int *lx2, int *tx1, int *tx2)
{
    const int r = i - nv.mfirst;
    if (nv.view != V_MENU || r < 0 || r >= MROWS || lv_obj_has_flag(mrow[r].icl, LV_OBJ_FLAG_HIDDEN)) {
        return false;
    }
    lv_area_t a, b;
    lv_obj_get_coords(mrow[r].icl, &a);
    lv_obj_get_coords(mrow[r].ic, &b);
    *lx1 = a.x1; *lx2 = a.x2; *tx1 = b.x1; *tx2 = b.x2;
    snprintf(text, tn, "%s", lv_label_get_text(mrow[r].icl));
    return true;
}
bool hostui_test_note2(char *text, int tn)
{
    text[0] = 0;
    if (nv.view != V_MENU || !m_note2) {
        return false;
    }
    snprintf(text, tn, "%s", lv_label_get_text(m_note2));
    return true;
}
bool hostui_test_note_rect(int *x1, int *y1, int *x2, int *y2, char *text, int tn)
{
    lv_obj_t *o = nv.view == V_MENU ? m_note : nv.view == V_BROWSE ? b_note : nv.view == V_EDIT ? e_note : nv.view == V_SET ? (nv.pm_mode ? pm_note : s_help.note) : NULL;
    if (!o) {
        return false;
    }
    for (lv_obj_t *p = o; p; p = lv_obj_get_parent(p)) {
        if (lv_obj_has_flag(p, LV_OBJ_FLAG_HIDDEN)) {
            return false;
        }
    }
    lv_area_t a;
    lv_obj_get_coords(o, &a);
    *x1 = a.x1; *y1 = a.y1; *x2 = a.x2; *y2 = a.y2;
    snprintf(text, tn, "%s", lv_label_get_text(o));
    return true;
}

// How many footer texts are wider than the footer (one line, F_SMALL). 0: all fit.
// T164 D10a: the picture mode is up (as the V key or the stored choice puts it): the canvas, the port and the pages follow, as on the board.
int hostui_test_canvas_w(void) { return trx_canvas_w(); }
int hostui_test_canvas_h(void) { return trx_canvas_h(); }
void hostui_test_mode(int sys, int hdmi)
{
    hc_picture_mirror_test(sys, hdmi);
    menu_place();                       // as the V key does: when the canvas changes, the page in view is built again and shown by canvas_apply()
    need_full = true;
    refresh_current();
    lv_refr_now(NULL);
}
void hostui_test_panels_hide(void)
{
    build_rest_all();
    trx_page_hide(st.root);
    trx_page_hide(cf_root);
    trx_page_hide(rn_root);
    trx_page_hide(wl_root);
    trx_page_hide(oc_root);
    trx_page_hide(we_root);
    trx_page_hide(pq_root);
    lv_refr_now(NULL);
}
int hostui_test_foot_overflow(void)
{
    int bad = 0;
    for (unsigned v = 0; v < sizeof(foot_all) / sizeof(foot_all[0]); v++) {
        const char *f = hc_foot(foot_all[v]);
        lv_point_t sz;
        lv_text_get_size(&sz, f, F_SMALL, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
        bad += COMPACT || strstr(f, "new folder") ? sz.x > 2 * (SW - 20) - 40 : sz.x > SW - 28;     // the compact footer has two lines, and so has the File Browser's with rename and new folder (T389 D9)
    }
    static const int paged[] = { HCF_DOWNLOAD, HCF_DL_NOU, HCF_DL_BEFORE, HCF_DL_NOU_BEFORE };          // T328 D15: F5's list longer than its window adds "+/- page"
    for (unsigned v = 0; v < sizeof(paged) / sizeof(paged[0]); v++) {
        HcDlView dv = HcDlView();                                    // a list one row longer than its window: the foot the view draws
        dv.foot = paged[v];
        dv.rows = 1;
        dv.n = 2;
        const char *f = hc_dl_foot(&dv);
        lv_point_t sz;
        lv_text_get_size(&sz, f, F_SMALL, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
        bad += COMPACT ? sz.x > 2 * (SW - 20) - 40 : sz.x > SW - 28;
    }
    return bad;
}

// 1 if a line of the "No cores yet" hint is wider than the content column.
int hostui_test_hint_overflow(void)
{
    lv_point_t sz;
    lv_text_get_size(&sz, HC_NO_CORES_HINT, F_TEXT, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    return sz.x > CW;
}

// One key as the loop handles it: on_key, one update, one render. Returns the invalidated pixels.
uint32_t hostui_test_key(int k)
{
    g_key_usb = false;
    on_key(k);
    apps_screen_sync();                                       // T324: as the main loop, before anything is drawn
    if (hc_order_flush() == HCR_SAVE_FAILED) {                // T347 D5: the bench has no clock that rests: a moved order is written after each key, as before
        cfg_after(HCR_SAVE_FAILED);
    }
    if (!apps_scr) {
        apply_updates();
    }
    uint32_t px = inv_pixels();
    lv_refr_now(NULL);
    return px;
}

// T192 D21: the host's API in the bench, with the screen's own model: a remote intent queues keys, the loop takes them as the board's main loop does, and the board's
// own key enters through the same key path (hostapi_local_key) as in host_getch.
static bool tp_on = false;                    // true while the bench plays the UI task; a submit from outside waits for a pass
static void tp_nop(void) { }
static bool tp_ui(void) { return tp_on; }
static void tp_pass(void)
{
    bool was = tp_on;
    tp_on = true;
    hostapi_pass(false);
    tp_on = was;
}
static bool tp_stalled;
static bool tp_loop;
static void tp_sleep(int)
{
    if (tp_stalled) return;
    const bool was = tp_on;
    tp_on = true;
    const bool job = tp_loop && job_pass();
    tp_on = was;
    if (!job) tp_pass();
}
void hostui_test_api_loop(bool on) { tp_loop = on; }        // T389: a request waits for the main loop's own pass while a job runs, not for hostapi_pass
void hostui_test_api_stall(bool on) { tp_stalled = on; }    // T389 S7: the UI task sits in a long read and takes nothing
static uint32_t tp_now(void) { static uint32_t t = 1000; return t += 50; }
void hostui_test_ui_task(bool on) { tp_on = on; }           // the bench plays the UI task while a modal wait pumps the service (the question's time-out runs then)
void hostui_test_api_init(void)
{
    static HostApiPlatform pl = { tp_nop, tp_nop, tp_ui, tp_sleep, 0, tp_now, 0, 0 };
    hostops_init();
    hostapi_init(hc_model(), &pl);
}
void hostui_test_web_publish(void) { web_snapshot(); }
void hostui_test_web_model(void) { hostapi_set_web_model(&web_model); }
// One main-loop pass of the service: the keys that come out of the queue go to the screen. Returns how many.
static void tp_redraw(void)
{
    if (need_full || need_sel) {                  // what the main loop does after an intent was applied
        apply_updates();
        lv_refr_now(NULL);
    }
}
int hostui_test_api_pass(void)
{
    int n = 0, k;
    tp_on = true;
    hostapi_pass(false);
    tp_redraw();
    while ((k = hostapi_pop_key()) >= 0) {
        hostui_test_key(k);
        n++;
    }
    hostapi_pass(false);
    tp_redraw();
    tp_on = false;
    return n;
}
// T324: one pass of hostui_run as far as the keys, the jobs and the applications go, in its order. The board's keys come through menu_getch (kb), the clients' through the service.
void hostui_test_loop_pass(void)
{
    tp_on = true;
    if (!job_pass()) {
        hostapi_pass(false);
        if (!apps_scr) {
            tp_redraw();
        }
        int k;
        for (int n = 0; n < 24 && !sj_active() && (k = menu_getch()) > 0; n++) {
            on_key(k);
        }
        apps_screen_sync();
        if (!apps_scr) {
            tp_redraw();
        }
        apps_pass();
        web_pump();
        picture_tick();
        if (!apps_scr) {
            tp_redraw();
        }
    }
    lv_refr_now(NULL);
    tp_on = false;
}
bool hostui_test_apps_screen(void) { return apps_scr != 0; }     // an application's screens have the picture
bool hostui_test_apps_page(void) { return apps_up; }             // an application's question, bar or choice is drawn on the host's screen
void hostui_test_board_key(int k)
{
    tp_on = true;
    hostapi_local_key(k);
    int q = hostapi_pop_key();
    if (q >= 0) {
        hostui_test_key(q);
    }
    hostapi_pass(false);
    tp_redraw();
    tp_on = false;
}

// T184: the status refresh as the board runs it (interfaces from the stub), the header chip's state and address.
bool hostui_test_status_refresh(char *ip, int n)
{
    refresh_status();
    update_chips();
    snprintf(ip, n, "%s", c_ip);
    return c_net;
}

const char *hostui_test_chip_text(void) { return hc_chip_net_text(); }

uint32_t hostui_test_chips(bool net)
{
    c_net = c_enet = c_lan = net;
    snprintf(c_eip, sizeof(c_eip), net ? "192.168.1.77" : "");
    snprintf(c_ip, sizeof(c_ip), net ? "192.168.1.77" : "");
    update_chips();
    if (nv.view == V_SET && nv.stab == 1) {
        update_settings();
    }
    uint32_t px = inv_pixels();
    lv_refr_now(NULL);
    return px;
}

// One command from the network as the loop handles it (T106 S2/S3/S6): the web task would only have
// queued it; this is the UI task picking it up.
void hostui_test_web(int kind, int a, int b, const char *path)
{
    WebCmd c;
    memset(&c, 0, sizeof(c));
    c.kind = (WebCmdKind)kind;
    c.a = a;
    c.b = b;
    (void)path;
    web_queue_for_test(&c);
    hostapi_bind_model(hc_model());                          // the page's commands go through the service's dispatcher (the service itself need not run)
    web_pump();
    {
        int k;                                               // the intents the service queued are taken as the loop takes keys
        while ((k = hostapi_pop_key()) >= 0) {
            g_key_usb = false;
            on_key(k);
        }
    }
    apply_updates();
    lv_refr_now(NULL);
}

void hostui_test_start_panel(void)
{
    st_step = STEP_READY; st_pct = 42;
    start_screen_open("Starting VC-20 (PAL)");
    start_screen_update(true);
    lv_refr_now(NULL);
}

// The foot as one line, whatever the width made of it (set_foot breaks between two keys, where four blanks stood)
static const char *foot_text(void)
{
    static char out[400];
    int n = 0;
    for (const char *c = lv_label_get_text(foot_label); *c && n < (int)sizeof(out) - 5; c++) {
        if (*c == '\n') {
            memcpy(out + n, "    ", 4);
            n += 4;
        } else {
            out[n++] = *c;
        }
    }
    out[n] = 0;
    return out;
}

// What is on the screen, as text, read from the LVGL objects: one header line, then one line per visible row.
int hostui_test_dump(char *out, int max)
{
    Row *rows = nv.view == V_EDIT ? erow : mrow;
    int first = nv.view == V_EDIT ? nv.efirst : nv.mfirst;
    int total = nv.view == V_EDIT ? cfg.n : cfg.n;
    int n = snprintf(out, max, "view=%d sel=%d first=%d total=%d entries=%d def=%d pos='%s' sub='%s' note='%s' foot='%s' rows=%d detail='%s'\n",
                     (int)nv.view, nv.sel, first, total, cfg.n, cfg.def,
                     nv.view == V_EDIT ? lv_label_get_text(e_pos) : lv_label_get_text(m_pos), lv_label_get_text(m_sub), nv.note,
                     foot_text(), nv.view == V_EDIT ? erows_n : mrows_n,
                     lv_label_get_text(nv.view == V_EDIT ? e_note : m_note));
    int bottom = 0;
    for (int r = 0; r < (nv.view == V_EDIT ? EROWS : MROWS); r++) {
        if (lv_obj_has_flag(rows[r].box, LV_OBJ_FLAG_HIDDEN)) {
            continue;
        }
        int b = lv_obj_get_y(rows[r].box) + lv_obj_get_height(rows[r].box);
        if (b > bottom) bottom = b;
        char ic[24] = "tag";                            // the menu's rows carry the logo (T209 D6), the editor's rows none
        char subb[200];
        const char *sub = lv_label_get_text(nv.view == V_EDIT ? rows[r].sub : rows[r].ver);   // the menu: the version; the editor: the path, then its right group's version (D16)
        if (nv.view == V_EDIT && lv_label_get_text(rows[r].ver)[0]) {
            snprintf(subb, sizeof(subb), "%s  %s", sub, lv_label_get_text(rows[r].ver));
            sub = subb;
        }
        if (nv.view != V_EDIT && !lv_obj_has_flag(rows[r].img, LV_OBJ_FLAG_HIDDEN)) {
            snprintf(ic, sizeof(ic), "img %04x", rows[r].dsc.data ? ((const uint16_t *)rows[r].dsc.data)[0] : 0);
        }
        HcEntryRow er;
        const char *word = "";                                 // the state word; both lists draw a pictogram instead (T209 D10/D12)
        if (hc_row_entry(first + r, true, &er)) {
            word = er.badge;
        }
        n += snprintf(out + n, max - n, "row %d|%s|%s|%s|%s|%s|%s\n", first + r, lv_label_get_text(rows[r].name), sub, word,
                      lv_obj_has_flag(rows[r].auto_box, LV_OBJ_FLAG_HIDDEN) ? "" : "auto", first + r == nv.sel ? "SEL" : "", ic);
        {                                                                  // T209 D10/D11/D12: the pictogram as drawn (group, tint, size) and the marker's text
            n += snprintf(out + n, max - n, "pic %d|%s|%06x|%dx%d|%s\n", first + r, trx_state_pic_group(rows[r].pic) == HCP_OK ? "ok" : trx_state_pic_group(rows[r].pic) == HCP_CHECK ? "check" : "bad",
                          (unsigned)lv_color_to_u32(lv_obj_get_style_image_recolor(rows[r].pic, LV_PART_MAIN)) & 0xffffff,
                          (int)lv_obj_get_width(rows[r].pic), (int)lv_obj_get_height(rows[r].pic), lv_label_get_text(rows[r].auto_l));
        }
        if (!lv_obj_has_flag(rows[r].cfg_box, LV_OBJ_FLAG_HIDDEN)) {           // T198 D15: the "N configs" badge as drawn, a line of its own (the row line above is matched by prefix)
            n += snprintf(out + n, max - n, "cfgbadge %d|%s\n", first + r, lv_label_get_text(rows[r].cfg_l));
        }
    }
    int note_y = lv_obj_get_y(nv.view == V_EDIT ? e_note : m_note);
    n += snprintf(out + n, max - n, "geometry rows_bottom=%d note_top=%d\n", bottom, note_y);
    return n;
}

// T115: the text the confirm panel showed last, the panel itself for a screenshot, and the manifest panel of the browser
const char *hostui_test_confirm(void) { return last_confirm; }
int hostui_test_confirms(void) { return n_confirms; }

void hostui_test_confirm_panel(bool show)
{
    EN(A_START);
    if (show) {
        snprintf(last_confirm, sizeof(last_confirm), "%s replaces the host. The way back is to switch the power off and on.", "u64_mk2_artix 2026/09/10 11:00:57");
        TrxPage page(cf_root);
        trx_lbl_set(cf_title, "Start full firmware?");
        trx_lbl_set(cf_text, last_confirm);
    } else {
        trx_page_hide(cf_root);
    }
    lv_refr_now(NULL);
}

void hostui_test_start_panel_full(void)
{
    st_step = STEP_STAGE; st_pct = 37;
    start_screen_open("Starting u64_mk2_artix 2026/09/10 11:00:57");
    start_screen_update(true);
    lv_refr_now(NULL);
}

const char *hostui_test_browse_sub(void) { return lv_label_get_text(b_sub); }

int hostui_test_browse_right(char *out, int max)
{
    int n = snprintf(out, max, "title=%s|", lv_label_get_text(bw.title));
    for (int i = 0; i < 7; i++) {
        n += snprintf(out + n, max - n, "%s=%s|", lv_label_get_text(bw.key[i]), lv_label_get_text(bw.val[i]));
    }
    n += snprintf(out + n, max - n, "msg=%s|err=%s|shown=%d", lv_label_get_text(bw.msg), lv_label_get_text(bw.err), !lv_obj_has_flag(bw.msg, LV_OBJ_FLAG_HIDDEN));
    return n;
}

// T139: the settings page as the person reads it: "sel=N|name=value|..." for the visible rows.
// T148: the Cores and ROMs page as the person reads it: "mode=N top=N|line|line|..." with every line of the list, and the visible head, note and footer.
int hostui_test_cm(char *out, int max)
{
    int n = snprintf(out, max, "mode=%d top=%d nlines=%d|", nv.cm_mode, nv.cm_top, hc_cm_lines());
    for (int i = 0; i < hc_cm_lines() && n < max; i++) {
        {
            char fl[HC_CM_LINE + 8];
            n += snprintf(out + n, max - n, "%s|", hc_cm_flat(i, 0, fl, sizeof(fl)));
        }
    }
    return n;
}
const char *hostui_test_cm_head(void) { return lv_label_get_text(cm_head); }
const char *hostui_test_cm_note(void) { return lv_label_get_text(cm_note); }
const char *hostui_test_foot(void) { return foot_text(); }
// T348 D2: the keys have rested. The File Browser's own pass (browse_pass: the board's loop calls it) runs until the selected file has nothing left to read, each step
// drawn as the loop draws it; no test-only way to fill the panel or the foot.
void hostui_test_rest(void)
{
    for (int i = 0; i < 16 && browse_pass(0, 1000000u, 0); i++) {
        apply_updates();
    }
    lv_refr_now(NULL);
}
// T198: the overlay's geometry in panel coordinates (render bench): g[0..1] panel y/h, g[2..3] the selected row's top/bottom (-1 none), g[4..5] the message's
// top/bottom (-1 empty), g[6] last drawn row's bottom, g[7] the dimmer's height. Read from the objects, not from the layout variables.
void hostui_test_oc_geom(int *g)
{
    g[0] = lv_obj_get_y(oc_panel);
    g[1] = lv_obj_get_style_height(oc_panel, LV_PART_MAIN);
    g[2] = g[3] = g[6] = -1;
    for (int i = 0; i < OC_MAX; i++) {
        if (!lv_obj_has_flag(oc_a[i], LV_OBJ_FLAG_HIDDEN)) {
            g[6] = lv_obj_get_y(oc_a[i]) - oc_ay + oc_rp - 2;
        }
        if (!lv_obj_has_flag(oc_mk[i][0], LV_OBJ_FLAG_HIDDEN)) {
            g[2] = lv_obj_get_y(oc_mk[i][0]);
            g[3] = lv_obj_get_y(oc_mk[i][1]) + lv_obj_get_style_height(oc_mk[i][1], LV_PART_MAIN);
        }
    }
    const bool m = lv_label_get_text(oc_msg)[0] != 0;
    g[4] = m ? lv_obj_get_y(oc_msg) : -1;
    g[5] = m ? g[4] + lv_font_get_line_height(F_SMALL) : -1;
    g[7] = lv_obj_get_style_height(oc_root, LV_PART_MAIN);
}
int hostui_test_settings(char *out, int max)
{
    int n = snprintf(out, max, "sel=%d|", nv.ssel);
    for (int i = 0; i < SET_SLOTS; i++) {
        if (!lv_obj_has_flag(s_row[i].box, LV_OBJ_FLAG_HIDDEN)) {
            n += snprintf(out + n, max - n, "%s=%s|", lv_label_get_text(s_row[i].name), lv_label_get_text(s_row[i].val));
        }
    }
    return n;
}
bool hostui_test_pick(void) { return nv.br_mode == BM_PICK; }
// The rename field for a screenshot: `name` with the cursor at `cur` (the bench cannot look into the modal loop); show=false closes it.
void hostui_test_rename_panel(bool show, const char *name, int cur, const char *msg)
{
    EN(A_RENAME);
    if (!show) {
        trx_page_hide(rn_root);
        lv_refr_now(NULL);
        return;
    }
    LineEdit e;
    le_init(&e, name, BOOT_NAME_MAX, "|");
    e.cur = cur < e.len ? cur : e.len;
    {
        TrxPage page(rn_root);
        trx_entry_head(&rn, 0, "/SD/cores/amiga1200.cor", 0);
        HcRenamePage p;
        memset(&p, 0, sizeof(p));
        memcpy(p.typed, e.buf, sizeof(p.typed));
        p.cur = e.cur;
        snprintf(p.msg, sizeof(p.msg), "%s", msg);
        rename_set(p);
    }
    lv_refr_now(NULL);
}
// T184: the WiFi status and settings as the stubs give them (the 3 s refresh does this on the board), the selected setting row, the page's note.
void hostui_test_wifi_sync(void)
{
    wifi_net_status(&c_wifi);
    c_wcfg_ok = wifi_net_cfg_get(&c_wcfg);
    c_ecfg_ok = eth_net_cfg_get(&c_ecfg);
    EN(A_SET);
    update_net();
    update_settings();
    lv_refr_now(NULL);
}
int hostui_test_net_sel(void) { return nv.nsel; }
int hostui_test_pages(void) { return (nv.wm_mode ? 1 : 0) | (nv.em_mode ? 2 : 0); }      // T328: which page is up over F8: 1 the WiFi page, 2 the Ethernet page
const char *hostui_test_net_note(void) { return nv.nnote; }
const char *hostui_test_wl_sub(void) { return hc_wifi_last_sub(); }
bool hostui_test_wf_op_run(void) { return hc_wifi_op_run(); }
const char *hostui_test_net_text(int which)
{
    lv_obj_t *l = which == 97 ? n_rest : which == 98 ? n_ftp : which == 0 ? n_wst : which == 1 ? n_wnet : which == 2 ? n_wip : which == 3 ? n_wmac : which == 4 ? n_eth : wm_row[which - 5].val;
    return lv_label_get_text(l);
}
const char *hostui_test_net_label(int i) { return i < NS_N ? hc_wifi_net_set_name(i) : 0; }
// The WiFi panels for a screenshot, the modal loops being out of reach of the bench: 0 closes both, 1 the access point list, 2 the password field
// (masked), 3 the field for a name, 4 the authentication list, 5 a field for an address with its message.
void hostui_test_wifi_panel(int what, int sel_)
{
    EN(A_WIFI);
    if (what == 0) {
        trx_page_hide(wl_root);
        trx_page_hide(oc_root);
        trx_page_hide(we_root);
        lv_refr_now(NULL);
        return;
    }
    static HcWifiPick pk;
    static HcWifiEntry en;
    LineEdit e;
    if (what == 1) {
        static WifiNetAp aps[HCW_PICK_MAX];
        int n = wifi_net_aps(aps, HCW_PICK_MAX);
        int first = 0;
        listwin_fix(sel_, n, wl_rows, &first);
        wifi_net_status(&c_wifi);
        hc_wifi_aps_pick(&pk, aps, n, sel_, first, c_wifi, "", HCT_WARN);
        wifi_pick_show(pk, true);
    } else if (what == 4) {
        int first = 0;
        listwin_fix(sel_, WIFI_AUTH_N, wl_rows, &first);
        trx_page_hide(we_root);
        hc_wifi_auth_pick(&pk, "Authentication", "Cafe Lumiere", sel_, first);
        TrxPage page(wl_root);
        wl_fill(pk);
    } else {
        trx_page_hide(wl_root);                                       // as the entry: it stands alone
        TrxPage page(we_root);
        int vis = wifi_entry_vis();
        if (what == 2) {
            le_init(&e, "correct horse battery", 62, "");
            trx_entry_head(&we, "Password", "Home WLAN    WPA2 PSK", "RETURN connects    <- cancels    LEFT/RIGHT HOME END move    INS blank");
            hc_wifi_entry_make(&en, "Password", "Home WLAN    WPA2 PSK", "RETURN connects    <- cancels    LEFT/RIGHT HOME END move    INS blank", e, true, "", vis);
        } else if (what == 3) {
            le_init(&e, "Cafe Lumiere", 32, "");
            trx_entry_head(&we, "Enter access point", "The name of the network (SSID)", "RETURN next    <- cancels    LEFT/RIGHT HOME END move    INS blank");
            hc_wifi_entry_make(&en, "Enter access point", "The name of the network (SSID)", "RETURN next    <- cancels    LEFT/RIGHT HOME END move    INS blank", e, false, "", vis);
        } else {
            le_init(&e, "192.168.2.", 15, "");
            trx_entry_head(&we, hc_wifi_net_set_name(NS_IP), "Static IP, used when DHCP is disabled", "RETURN saves    <- cancels    LEFT/RIGHT HOME END move    INS blank");
            hc_wifi_entry_make(&en, hc_wifi_net_set_name(NS_IP), "Static IP, used when DHCP is disabled", "RETURN saves    <- cancels    LEFT/RIGHT HOME END move    INS blank", e, false, hc_wifi_check_ipv4(e.buf), vis);
        }
        we_draw(en);
    }
    lv_refr_now(NULL);
}
int hostui_test_sel(void) { return nv.sel; }
int hostui_test_bsel(void) { return nv.bsel; }
int hostui_test_bn(void) { return nv.bn; }
int hostui_test_brows(void) { return BROWS; }
bool hostui_test_startable(int i) { return startable(i); }
int hostui_test_cfg_n(void) { return cfg.n; }

// T111: what the format page shows (the bench reads the words), how many formats were started, the browser's footer.
// T167 5.9: three states of the format panel for the bench to measure what LVGL has to redraw: 0 = page A, 1 = page B (new title, colours, bar), 2 = a tick of B
// (texts and the bar's value), 3 = closed.
int hostui_test_fm_demo(int which, int *)
{
    FmPage pg;
    memset(&pg, 0, sizeof(pg));
    pg.bar = -1;
    pg.border = C_BAD;
    pg.mcol = C_WARN;
    if (which == 3) {
        bool k = fm_keep;
        fm_keep = false;
        fm_close();
        fm_keep = k;
        return 0;
    }
    if (which == 0) {
        snprintf(pg.title, sizeof(pg.title), "Demo page A");
        for (int i = 0; i < FM_LINES; i++) {
            snprintf(pg.line[i], sizeof(pg.line[i]), "A line %d of the first page", i);
            pg.lcol[i] = C_INK;
        }
        snprintf(pg.hint, sizeof(pg.hint), "any key");
    } else {
        snprintf(pg.title, sizeof(pg.title), "Demo page B");           // the frame colour stays: a changed one invalidates the whole panel by itself
        for (int i = 0; i < FM_LINES; i++) {
            snprintf(pg.line[i], sizeof(pg.line[i]), "B line %d of the second page %d", i, which == 2 ? 50 : 40);
            pg.lcol[i] = i & 1 ? C_OK : C_INK;
        }
        pg.bar = which == 2 ? 50 : 40;
        snprintf(pg.msg, sizeof(pg.msg), "%d percent", pg.bar);
        snprintf(pg.hint, sizeof(pg.hint), "<- cancels");
    }
    fm_draw(pg);
    return 0;
}

// #496: the keys that were pressed while a key blocked (the registry app loads) are all handled in one pass of the main loop, then one update and one render
void hostui_test_keys(const int *keys, int n)
{
    g_key_usb = false;
    for (int i = 0; i < n; i++) {
        on_key(keys[i]);
    }
    apply_updates();
    lv_refr_now(NULL);
}

int hostui_test_fm_page(char *out, int max)
{
    int n = snprintf(out, max, "title=%s|border=%06x|", fm_last.title, (unsigned)fm_last.border);
    for (int i = 0; i < FM_LINES; i++) {
        n += snprintf(out + n, max - n, "l%d=%s|", i, fm_last.line[i]);
    }
    n += snprintf(out + n, max - n, "input=%d:%s|msg=%s|pct=%s|bar=%d|hint=%s|open=%d|foot=%s", (int)fm_last.input, fm_last.typed, fm_last.msg, fm_last.pct, fm_last.bar,
                  fm_last.hint, (int)(fm.root && !lv_obj_has_flag(fm.root, LV_OBJ_FLAG_HIDDEN)), lv_label_get_text(foot_label));
    return n;
}
// D11: where the scrim and the page are on the screen (x, y, w, h each), after a refresh
void hostui_test_fm_geom(int *scrim, int *box_)
{
    lv_area_t a;
    lv_obj_get_coords(fm.root, &a);
    scrim[0] = a.x1; scrim[1] = a.y1; scrim[2] = a.x2 - a.x1 + 1; scrim[3] = a.y2 - a.y1 + 1;
    lv_obj_get_coords(fm.box, &a);
    box_[0] = a.x1; box_[1] = a.y1; box_[2] = a.x2 - a.x1 + 1; box_[3] = a.y2 - a.y1 + 1;
}
int hostui_test_fm_bar(void) { return fm.shown.bar; }               // T356: the bar of the page that is on fm (-1: none)
bool hostui_test_fm_hint_foot(void) { return fm.shown.hint_foot; }     // the page's keys are in the footer only (UX review 0.3.5)
// T152 D10: the key line inside the page: its text, its top, the bottom of what stands above it, the page's bottom (screen y; false = no key line shown)
bool hostui_test_fm_key(char *text, int max, int *key_y, int *above_y2, int *box_y2)
{
    if (!fm.key || lv_obj_has_flag(fm.key, LV_OBJ_FLAG_HIDDEN)) {
        return false;
    }
    lv_area_t a, k;
    lv_obj_get_coords(fm.key, &k);
    lv_obj_get_coords(fm.box, &a);
    snprintf(text, max, "%s", lv_label_get_text(fm.key));
    *key_y = k.y1;
    *box_y2 = a.y2;
    int up = a.y1;
    for (uint32_t i = 0; i < lv_obj_get_child_count(fm.box); i++) {
        lv_obj_t *c = lv_obj_get_child(fm.box, i);
        lv_area_t ca;
        if (c == fm.key || lv_obj_has_flag(c, LV_OBJ_FLAG_HIDDEN) || (lv_obj_check_type(c, &lv_label_class) && !lv_label_get_text(c)[0])) {
            continue;
        }
        lv_obj_get_coords(c, &ca);
        if (ca.y2 > up) {
            up = ca.y2;
        }
    }
    *above_y2 = up;
    return true;
}
int hostui_test_fmt_runs(void) { return hc_format_runs(); }
int hostui_test_cv_runs(void) { return hc_convert_runs(); }
const char *hostui_test_cv_why(void) { return hc_convert_why(); }
const char *hostui_test_fmt_why(void) { return hc_format_why(); }
bool hostui_test_fmt_active(void) { return fmt_active; }
void hostui_test_fm_keep(bool on) { fm_keep = on; if (!on) { fm_close(); } }
const char *hostui_test_nav_name(int i) { return nav_title(i); }
int hostui_test_anchor_nav(const char *anchor)            // the rail item a coach anchor "nav:<intent>" marks: its index, -1 for none
{
    TRect a, r;
    if (!co_resolve(anchor, "", &a)) {
        return -1;
    }
    for (int i = 0; i < NAV_N; i++) {
        if (co_rect(trx_host_nav_item(i), &r) && r.x == a.x && r.y == a.y && r.w == a.w && r.h == a.h) {
            return i;
        }
    }
    return -1;
}
const char *hostui_test_set_name(int k) { return k >= 0 && k < 10 ? hc_set_name(k) : 0; }
// T187 D5: the Picture page as the bench reads it: open (1/0), the cursor, the name under it, the rows and the info line
int hostui_test_pm(char *name, int ncap, int *sel, int *rows, char *info, int icap)
{
    const PicPage &pp = hc_ui_pm();
    if (name && ncap > 0) {
        snprintf(name, ncap, "%s", pp.sel < pp.pm.n ? pp.pm.row[pp.sel].name : "");
    }
    if (sel) {
        *sel = pp.sel;
    }
    if (rows) {
        *rows = pp.pm.n;
    }
    if (info && icap > 0) {
        picmodes_info(&pp.pm, info, icap);
    }
    return nv.pm_mode;
}
// The page's texts and places for the render bench: row i (name, refresh, tag), and the rectangles of row i (which >= 0), the page (-1), the info line (-2), the note (-3), the key bar (-4).
bool hostui_test_pm_row(int i, char *name, int nn, char *hz, int hn, char *tag, int tn)
{
    const PicPage &pp = hc_ui_pm();
    if (i < 0 || i >= pp.pm.n) {
        return false;
    }
    snprintf(name, nn, "%s", pp.pm.row[i].name);
    picmodes_refresh_text(&pp.pm, i, hz, hn);
    picmodes_tag_text(&pp.pm, i, tag, tn);
    return true;
}
bool hostui_test_pm_geo(int which, int *x1, int *y1, int *x2, int *y2)
{
    lv_obj_t *o = which == -1 ? pm_root : which == -2 ? pm_info : which == -3 ? pm_note : which == -4 ? foot_label : (which >= 0 && which < PM_ROWS) ? pm_box[which] : NULL;
    if (!o) {
        return false;
    }
    for (lv_obj_t *q = o; q; q = lv_obj_get_parent(q)) {
        if (lv_obj_has_flag(q, LV_OBJ_FLAG_HIDDEN)) {
            return false;
        }
    }
    lv_obj_update_layout(o);
    lv_area_t a;
    lv_obj_get_coords(o, &a);
    *x1 = a.x1; *y1 = a.y1; *x2 = a.x2; *y2 = a.y2;
    return true;
}
// UX flash texts (T327 S7, review 2026-12-18): the widths the tab 3 page gives its texts, for the render bench: a value of the data box and the note are one line each (a label wider
// than its width is cut with "..." by trx_lbl_set), the help wraps in `help`. True when the page is built.
bool hostui_test_fh_widths(int *val_w, int *note_w, int *help_w)
{
    if (!f_val[2] || !s_help.note || !s_help.help) {
        return false;
    }
    lv_obj_update_layout(s_help.help);
    *val_w = (int)(intptr_t)lv_obj_get_user_data(f_val[2]);
    *note_w = (int)lv_obj_get_width(s_help.note);            // the note wraps now (no fit label, no user data): the width the page gives it
    *help_w = (int)lv_obj_get_width(s_help.help);
    return true;
}
// T327 Q9: the drive map of tab 3 for the render bench, in canvas coordinates: the value column (x1, x2), the bar (the union of its segments) and the legend (swatches and words).
// False when tab 3's data are not shown or the map is empty.
bool hostui_test_fh_bar(int *col_x1, int *col_x2, int *bar_x1, int *bar_y1, int *bar_x2, int *bar_y2, int *leg_x1, int *leg_y1, int *leg_x2, int *leg_y2)
{
    if (!f_box || !f_val[0] || !f_seg[0]) {
        return false;
    }
    for (lv_obj_t *q = f_seg[0]; q; q = lv_obj_get_parent(q)) {
        if (lv_obj_has_flag(q, LV_OBJ_FLAG_HIDDEN)) {
            return false;
        }
    }
    lv_obj_update_layout(f_box);
    lv_area_t a;
    lv_obj_get_coords(f_val[0], &a);
    *col_x1 = a.x1;
    *col_x2 = a.x2;                                   // the value label's own right edge (the bar is drawn from f_mw: the check must not read it back)
    bool first = true;
    for (int i = 0; i < HC_FH_CELLS && f_seg[i] && !lv_obj_has_flag(f_seg[i], LV_OBJ_FLAG_HIDDEN); i++) {
        lv_obj_get_coords(f_seg[i], &a);
        if (first) {
            *bar_x1 = a.x1; *bar_y1 = a.y1; *bar_x2 = a.x2; *bar_y2 = a.y2;
            first = false;
        } else {
            *bar_x1 = a.x1 < *bar_x1 ? a.x1 : *bar_x1; *bar_y1 = a.y1 < *bar_y1 ? a.y1 : *bar_y1;
            *bar_x2 = a.x2 > *bar_x2 ? a.x2 : *bar_x2; *bar_y2 = a.y2 > *bar_y2 ? a.y2 : *bar_y2;
        }
    }
    bool lf = true;
    for (int c = 0; c < HFC_N; c++) {
        lv_obj_t *o[2] = { f_leg[c], f_legl[c] };
        for (int j = 0; j < 2; j++) {
            lv_obj_get_coords(o[j], &a);
            if (lf) {
                *leg_x1 = a.x1; *leg_y1 = a.y1; *leg_x2 = a.x2; *leg_y2 = a.y2;
                lf = false;
            } else {
                *leg_x1 = a.x1 < *leg_x1 ? a.x1 : *leg_x1; *leg_y1 = a.y1 < *leg_y1 ? a.y1 : *leg_y1;
                *leg_x2 = a.x2 > *leg_x2 ? a.x2 : *leg_x2; *leg_y2 = a.y2 > *leg_y2 ? a.y2 : *leg_y2;
            }
        }
    }
    return !first;
}
// S9: the settings page's rectangles for the render bench: row i (which >= 0), the info text (-1), the note (-2), the page (-3), tab k of the strip (-10 - k), the divider (-20), the data boxes of tab 2 (-21, -22; -21 is the Board box on tab 1, T53 D4, and the drive's box on tab 3); false when the object or a parent is hidden. The text of -1 / -2 through hostui_test_set_text.
bool hostui_test_set_geo(int which, int *x1, int *y1, int *x2, int *y2)
{
    lv_obj_t *o = which == -1 ? s_help.help : which == -2 ? s_help.note : which == -3 ? (s_row[0].box ? lv_obj_get_parent(s_row[0].box) : NULL) : (which >= 0 && which < SET_SLOTS) ? s_row[which].box : NULL;
    if (which <= -10 && which > -10 - HC_SET_TABS) {                   // T328: the tab strip's tab k (-10 - k)
        o = s_tabs.tab[-10 - which];
    } else if (which == -20) {                                          // the divider above the actions
        o = s_div;
    } else if (which == -21 || which == -22) {                          // the two data boxes of tab 2; on tab 3 -21 is its data box (T327 S7)
        o = which == -21 ? (nv.stab == 0 ? b_box : nv.stab == 2 ? f_box : n_box1) : n_box2;
    } else if (which == -23) {                                          // T328 D22: the bar of a download on F5
        o = fm.box;
    } else if (which <= -30 && which > -30 - HC_DL_ROWS) {              // T328 D18: F5's row k (-30 - k)
        o = dl_row[-30 - which].box;
    }
    if (!o) {
        return false;
    }
    for (lv_obj_t *q = o; q; q = lv_obj_get_parent(q)) {
        if (lv_obj_has_flag(q, LV_OBJ_FLAG_HIDDEN)) {
            return false;
        }
    }
    lv_obj_update_layout(o);
    lv_area_t a;
    lv_obj_get_coords(o, &a);
    *x1 = a.x1; *y1 = a.y1; *x2 = a.x2; *y2 = a.y2;
    return true;
}
// T305 (third review): row i's name label (which 0) or value label (1) against its box, for the render bench: the label's rectangle (lab: x1, y1, x2, y2), the
// box's (bx), the box's border width, and whether the label is drawn over every bar of the row's selection frame (a later child of the box); false when the
// row is hidden.
bool hostui_test_set_label(int i, int which, int lab[4], int bx[4], int *bw, bool *over_marks)
{
    int x1, y1, x2, y2;
    if (i < 0 || i >= SET_SLOTS || !hostui_test_set_geo(i, &x1, &y1, &x2, &y2)) {
        return false;
    }
    lv_obj_t *l = which ? s_row[i].val : s_row[i].name;
    lv_obj_update_layout(l);
    lv_area_t a;
    lv_obj_get_coords(l, &a);
    lab[0] = a.x1; lab[1] = a.y1; lab[2] = a.x2; lab[3] = a.y2;
    bx[0] = x1; bx[1] = y1; bx[2] = x2; bx[3] = y2;
    *bw = lv_obj_get_style_border_width(s_row[i].box, LV_PART_MAIN);
    *over_marks = true;
    for (int m = 0; m < 4; m++) {
        *over_marks = *over_marks && lv_obj_get_index(l) > lv_obj_get_index(s_row[i].mk[m]);
    }
    return true;
}
// T360 D17: the value of row i of F8 and the width of its text
const char *hostui_test_set_value(int i, int *textw)
{
    const char *t = i >= 0 && i < SET_SLOTS && s_row[i].val ? lv_label_get_text(s_row[i].val) : "";
    *textw = t[0] ? trx_text_w(t, lv_obj_get_style_text_font(s_row[i].val, LV_PART_MAIN)) : 0;
    return t;
}
// T53 D4: one value of the Board box (i 0..3: FPGA, FPGA ID, Flash, Flash ID): the label's rectangle and the box's, the text's width and the room the label was given
// (trx_lbl_set cuts a text that is wider than its room less 4 px); false when the box is hidden.
bool hostui_test_board_cell(int i, int lab[4], int bx[4], int *textw, int *room)
{
    int x1, y1, x2, y2;
    if (i < 0 || i >= BD_KV || !hostui_test_set_geo(-21, &x1, &y1, &x2, &y2) || nv.stab != 0) {
        return false;
    }
    lv_obj_update_layout(b_val[i]);
    lv_area_t a;
    lv_obj_get_coords(b_val[i], &a);
    lab[0] = a.x1; lab[1] = a.y1; lab[2] = a.x2; lab[3] = a.y2;
    bx[0] = x1; bx[1] = y1; bx[2] = x2; bx[3] = y2;
    *textw = trx_text_w(lv_label_get_text(b_val[i]), F_SMALL);
    *room = (int)(intptr_t)lv_obj_get_user_data(b_val[i]);
    return true;
}
const char *hostui_test_set_text(int which) { return which == -1 ? lv_label_get_text(s_help.help) : which == -2 ? lv_label_get_text(s_help.note) : ""; }
// T324: the host's applications in the bench and the host simulator: the caller brings the machine (LibHost, files, tasks, clock), the screen's side is this file's.
void hostui_test_apps(HostAppsEnv env)
{
    hostops_init();
    ui_attach(scr, 0);
    env.note = apps_note;
    env.ended = apps_ended;
    env.host_action = apps_host_action;
    env.text_screen = apps_text_screen;
    hostapps_init(env);
}
void hostui_test_pump(void)
{
    web_pump();
    picture_tick();
    apps_pass();
    if (!apps_scr) {
        apply_updates();
    }
    lv_refr_now(NULL);
}
// The path line of the browser as it stands, and whether every key of the foot is in the picture (the whole text fits the label).
const char *hostui_test_browse_path(void) { return lv_label_get_text(bw.path); }
int hostui_test_foot_complete(void)
{
    lv_point_t sz;
    lv_text_get_size(&sz, lv_label_get_text(foot_label), F_SMALL, 0, lv_obj_get_style_text_line_space(foot_label, LV_PART_MAIN), lv_obj_get_style_width(foot_label, LV_PART_MAIN),
                     LV_TEXT_FLAG_NONE);
    return sz.y <= lv_obj_get_style_height(foot_label, LV_PART_MAIN);
}
// The browser's rows as the person reads them: "name|size" per visible row.
int hostui_test_browse_rows(char *out, int max)
{
    int n = 0;
    for (int i = 0; i < BROWS; i++) {
        if (lv_obj_has_flag(bw.name[i], LV_OBJ_FLAG_HIDDEN)) {
            continue;
        }
        n += snprintf(out + n, max - n, "%s%s|%s\n", lv_label_get_text(bw.mark[i]), lv_label_get_text(bw.name[i]), lv_label_get_text(bw.size[i]));
    }
    return n;
}
void hostui_test_browse_media(void)
{
    hc_nav_test_view(HCV_BROWSE, nv.sel, 0);
    hc_browse_set_path("/");
    browse_load();
    show_view(V_BROWSE);
    lv_refr_now(NULL);
}
const char *hostui_test_cfg_path(int i) { return cfg.e[i].path; }
int hostui_test_cfg_def(void) { return cfg.def; }

// Screenshots: the state of the mock (three entries), one view.
void hostui_test(int v, int sel_, int browse_sel, bool start)
{
    hostui_test_init("default=0\ncore=/SD/cores/trx64.cor|TRX64 Ultimate (C64)||0\n"
                     "core=/Usb0/cores/vc20.cor|VC-20 (PAL)||0\ncore=/Usb0/old/trx64-0.9.cor|TRX64 Ultimate (old host)||0\n");
    hc_nav_test_view(v, sel_, browse_sel);
    hc_browse_set_path(v == 1 ? "/Usb0/cores" : "/");
    if (v == 1) {
        browse_load();
        hc_nav_set_bsel(browse_sel);
    }
    show_view(cur_view());
    if (start) {
        st_step = STEP_READY; st_pct = 42;
        start_screen_open("Starting VC-20 (PAL)");
        start_screen_update(true);
    } else {
        start_screen_close();
    }
    lv_refr_now(NULL);
}
// Is the folder title in the font of the rest of the view (the photo of 2026-10-22 had it in a 16 px pixel font)?
bool hostui_test_path_font_is_ui(void)
{
    return lv_obj_get_style_text_font(bw.path, LV_PART_MAIN) == lv_obj_get_style_text_font(bw.title, LV_PART_MAIN) &&
           lv_obj_get_style_text_font(bw.path, LV_PART_MAIN) == F_TEXT;
}
// Lines the hint under the manifest takes (the photo of 2026-10-22 had two long keys wrap into three).
int hostui_test_msg_lines(void)
{
    lv_obj_update_layout(bw.msg);
    return (int)lv_obj_get_height(bw.msg) / (int)lv_font_get_line_height(lv_obj_get_style_text_font(bw.msg, LV_PART_MAIN));
}
// The Add core view on `path` (selection 0).
void hostui_test_browse_at(const char *path)
{
    hostui_test(1, 0, 0, false);
    hc_browse_set_path(path);
    browse_load();
    hc_nav_set_bsel(0);
    show_view(V_BROWSE);
    lv_refr_now(NULL);
}
// The Add core browser at `path` over the menu as it is (hostui_test_browse_at starts from the bench's own three entries).
void hostui_test_browse_keep(const char *path)
{
    hc_nav_test_view(HCV_BROWSE, nv.sel, 0);
    hc_browse_set_path(path);
    browse_load();
    show_view(V_BROWSE);
    lv_refr_now(NULL);
}
int hostui_test_last_areas(void) { return last_inv_n; }
int hostui_test_inv_slots(void) { return (int)(sizeof(((lv_display_t *)0)->inv_areas) / sizeof(lv_area_t)); }
// A selection move or a view switch, rendered at once: returns the invalidated pixels.
uint32_t hostui_test_move(bool full)
{
    if (full) {
        go(nv.view == V_MENU ? V_DOWNLOAD : V_MENU);
    } else {
        on_key(nv.sel + 1 < cfg.n ? KEY_DOWN : KEY_UP);
        apply_updates();
    }
    uint32_t px = inv_pixels();
    lv_refr_now(NULL);
    return px;
}
#endif
