// The host application's headless core: the key map, the intents' names and the generated legends (host_core.h).
#include "host_core.h"
#include "keyboard.h"
#include "listwin.h"
#include <string.h>
#include <stdio.h>
#include <strings.h>
#include "configlist.h"
#include "handover.h"
#include "menurows.h"
#include "host_core_txp.h"
#include "sha256.h"

// ---- the intents' names ------------------------------------------------------------------------------------------------------------------
static const char *const ACT_NAME[] = {
#define HC_X(e, n) n,
    HC_ACT_LIST(HC_X)
#undef HC_X
};

const char *hc_act_name(int act) { return act > 0 && act < HCA_N ? ACT_NAME[act] : ""; }

int hc_act_by_name(const char *name)
{
    if (!name || !name[0]) {
        return HCA_NONE;
    }
    for (int i = 1; i < HCA_N; i++) {
        if (!strcmp(ACT_NAME[i], name)) {
            return i;
        }
    }
    if (!strcmp(name, "menu.page_down") || !strcmp(name, "browse.page_down")) {         // T296: the names the per-view page actions were published under
        return HCA_LIST_PAGE_DOWN;
    }
    if (!strcmp(name, "menu.page_up") || !strcmp(name, "browse.page_up")) {
        return HCA_LIST_PAGE_UP;
    }
    return HCA_NONE;
}

// ---- the key map: the ONE table ----------------------------------------------------------------------------------------------------------
// A letter is two entries (the screen takes both cases); the first entry of an intent names its key in the legends. In a context the first matching entry
// wins, so HC_KEY_ANY goes last. The global entries are consulted before the context's own (not in HCX_PICTURE).
#define LET(ctx, ch, act) { ctx, ch, HCA_##act }, { ctx, (ch) - 'a' + 'A', HCA_##act }
#define K(ctx, key, act) { ctx, key, HCA_##act }

static const HcKey KEYMAP[] = {
    // every context
    K(HCX_GLOBAL, KEY_F1, NAV_MENU), K(HCX_GLOBAL, KEY_F3, NAV_BROWSE), K(HCX_GLOBAL, KEY_F5, NAV_DOWNLOAD), K(HCX_GLOBAL, KEY_F7, NAV_EDIT), K(HCX_GLOBAL, KEY_F8, NAV_SETTINGS),
    LET(HCX_GLOBAL, 'v', PICTURE_STEP),
    // the old web page's commands (T106): intents no key reaches; the service queues them from the page's form (web.start / default: the row is focused first; video: the argument is hc_ui_web_arg)
    K(HCX_GLOBAL, HC_KEY_NONE, WEB_START), K(HCX_GLOBAL, HC_KEY_NONE - 1, WEB_DEFAULT), K(HCX_GLOBAL, HC_KEY_NONE - 2, WEB_VIDEO),
    K(HCX_GLOBAL, HC_KEY_NONE - 3, NAV_NET),                 // T328: the old F7 page's name: the service opens F8 tab 2 Network (no key)
    // a picture change waits: LEFT / ESC goes back at once (T187 D5, Q-D5.2), any other key keeps it (and is spent on that)
    K(HCX_PICTURE, KEY_LEFT, PICTURE_REVERT), K(HCX_PICTURE, KEY_ESCAPE, PICTURE_REVERT), K(HCX_PICTURE, KEY_BREAK, PICTURE_REVERT), K(HCX_PICTURE, HC_KEY_ANY, PICTURE_KEEP),
    // T296: the default of every list context (hc_ctx_is_list), consulted after the context's own entries: + and - page (the first entry of an intent names it in the legends), Page Down / Page Up too
    K(HCX_LIST, LISTWIN_KEY_DOWN, LIST_PAGE_DOWN), K(HCX_LIST, LISTWIN_KEY_UP, LIST_PAGE_UP), K(HCX_LIST, KEY_PAGEDOWN, LIST_PAGE_DOWN), K(HCX_LIST, KEY_PAGEUP, LIST_PAGE_UP),
    // T192.4: C= SPACE opens the search overlay from the pages that are lists or F8 (every tab); not from a picture question, the config overlay, a replace / delete question, the pick modes or the colour test.
    // While it is open every key is its own (the global keys are not consulted in HCX_FIND).
    K(HCX_MENU, KEY_CBM_SPACE, FIND_OPEN), K(HCX_BROWSE, KEY_CBM_SPACE, FIND_OPEN), K(HCX_EDIT, KEY_CBM_SPACE, FIND_OPEN), K(HCX_SET, KEY_CBM_SPACE, FIND_OPEN),
    K(HCX_WIFI, KEY_CBM_SPACE, FIND_OPEN), K(HCX_CORES, KEY_CBM_SPACE, FIND_OPEN), K(HCX_ETH, KEY_CBM_SPACE, FIND_OPEN),
    K(HCX_FIND, HC_KEY_ANY, FIND_KEY),
    // F1
    K(HCX_MENU, KEY_UP, CURSOR_UP), K(HCX_MENU, KEY_DOWN, CURSOR_DOWN), K(HCX_MENU, KEY_RETURN, ENTRY_START), LET(HCX_MENU, 'r', ENTRY_RECHECK),
    K(HCX_MENU, KEY_RIGHT, CONFIG_LIST),
    // the config overlay (T198): UP/DOWN pick, RETURN start, LEFT/ESC close, A auto, R rename, DEL delete (twice)
    K(HCX_CFG, KEY_UP, CURSOR_UP), K(HCX_CFG, KEY_DOWN, CURSOR_DOWN), K(HCX_CFG, KEY_RETURN, CONFIG_START), K(HCX_CFG, KEY_LEFT, BACK), K(HCX_CFG, KEY_ESCAPE, BACK),
    K(HCX_CFG, KEY_BREAK, BACK), LET(HCX_CFG, 'a', CONFIG_DEFAULT), LET(HCX_CFG, 'r', CONFIG_RENAME), K(HCX_CFG, KEY_DELETE, CONFIG_DELETE), K(HCX_CFG, KEY_BACK, CONFIG_DELETE),
    // F3
    K(HCX_BROWSE, KEY_RIGHT, CONFIG_LIST), K(HCX_BROWSE, KEY_UP, CURSOR_UP), K(HCX_BROWSE, KEY_DOWN, CURSOR_DOWN),
    K(HCX_BROWSE, KEY_LEFT, BROWSE_UP), K(HCX_BROWSE, KEY_RETURN, BROWSE_OPEN), K(HCX_BROWSE, KEY_DELETE, BROWSE_DELETE), K(HCX_BROWSE, KEY_BACK, BROWSE_DELETE),
    LET(HCX_BROWSE, 'c', BROWSE_COPY), LET(HCX_BROWSE, 'm', BROWSE_MOVE), LET(HCX_BROWSE, 'a', BROWSE_ADD), LET(HCX_BROWSE, 'p', BROWSE_CONVERT),
    LET(HCX_BROWSE, 'r', BROWSE_RESTORE), LET(HCX_BROWSE, 'u', BROWSE_UPDATE), LET(HCX_BROWSE, 'f', BROWSE_FORMAT), LET(HCX_BROWSE, 'z', BROWSE_UNZIP), LET(HCX_BROWSE, 's', BROWSE_START),
    // F3, the target pick of a copy or move
    K(HCX_BROWSE_PICK, KEY_UP, CURSOR_UP), K(HCX_BROWSE_PICK, KEY_DOWN, CURSOR_DOWN),
    K(HCX_BROWSE_PICK, KEY_LEFT, BROWSE_UP), K(HCX_BROWSE_PICK, KEY_RIGHT, BROWSE_ENTER), K(HCX_BROWSE_PICK, KEY_RETURN, BROWSE_OPEN),
    K(HCX_BROWSE_PICK, KEY_ESCAPE, BROWSE_PICK_CANCEL), K(HCX_BROWSE_PICK, KEY_BREAK, BROWSE_PICK_CANCEL),
    // F3, the pick of a .cfw/.ue2 to look into
    K(HCX_BROWSE_INSPECT, KEY_UP, CURSOR_UP), K(HCX_BROWSE_INSPECT, KEY_DOWN, CURSOR_DOWN),
    K(HCX_BROWSE_INSPECT, KEY_LEFT, BROWSE_UP), K(HCX_BROWSE_INSPECT, KEY_RIGHT, BROWSE_ENTER), K(HCX_BROWSE_INSPECT, KEY_RETURN, BROWSE_OPEN),
    K(HCX_BROWSE_INSPECT, KEY_ESCAPE, BROWSE_PICK_CANCEL), K(HCX_BROWSE_INSPECT, KEY_BREAK, BROWSE_PICK_CANCEL),
    // F3, "replace the file that is there?": RETURN says yes, every other key no
    K(HCX_BROWSE_ASK, KEY_RETURN, BROWSE_REPLACE), K(HCX_BROWSE_ASK, HC_KEY_ANY, BROWSE_REPLACE_CANCEL),
    // T271 D14: the registering of a .txp asks "Replace? Y/N": Y or RETURN says yes (the plain copy above is unchanged)
    K(HCX_BROWSE_ASK_REG, KEY_RETURN, BROWSE_REPLACE), LET(HCX_BROWSE_ASK_REG, 'y', BROWSE_REPLACE), K(HCX_BROWSE_ASK_REG, HC_KEY_ANY, BROWSE_REPLACE_CANCEL),
    // F7
    K(HCX_EDIT, KEY_UP, CURSOR_UP), K(HCX_EDIT, KEY_DOWN, CURSOR_DOWN), K(HCX_EDIT, '+', ENTRY_MOVE_UP), K(HCX_EDIT, '=', ENTRY_MOVE_UP), K(HCX_EDIT, '-', ENTRY_MOVE_DOWN),
    LET(HCX_EDIT, 'a', ENTRY_DEFAULT), K(HCX_EDIT, KEY_DELETE, ENTRY_REMOVE), K(HCX_EDIT, KEY_BACK, ENTRY_REMOVE), LET(HCX_EDIT, 'c', ENTRY_RENAME), K(HCX_EDIT, KEY_LEFT, ENTRY_DEFCFG_PREV), K(HCX_EDIT, KEY_RIGHT, ENTRY_DEFCFG_NEXT),
    // F8
    K(HCX_SET, KEY_UP, CURSOR_UP), K(HCX_SET, KEY_DOWN, CURSOR_DOWN), K(HCX_SET, KEY_LEFT, SET_DEC), K(HCX_SET, KEY_RIGHT, SET_INC), K(HCX_SET, KEY_RETURN, SET_ACTIVATE),
    K(HCX_SET, KEY_SPACE, SET_INC),
    // T328 D4: the digits pick the tab; D5: B, P, O are the letters of the rows Bug report, Power cycle and Power off (tab 1 only, the screen checks); C opens the colour test (tab 1's foot)
    K(HCX_SET, '1', SET_TAB1), K(HCX_SET, '2', SET_TAB2), K(HCX_SET, '3', SET_TAB3), K(HCX_SET, '4', SET_TAB4),
    LET(HCX_SET, 'b', SET_KEY_REPORT), LET(HCX_SET, 'p', SET_KEY_CYCLE), LET(HCX_SET, 'o', SET_KEY_OFF), LET(HCX_SET, 'c', NET_COLORS),
    // T328 D14, D16: tab 4 Registries: A adds a registry by its URL (the letter of the row "Add registry by URL"), DEL removes the selected one after a question
    LET(HCX_SET, 'a', REG_ADD), K(HCX_SET, KEY_DELETE, REG_REMOVE), K(HCX_SET, KEY_BACK, REG_REMOVE),
    // F8, the question of Power cycle / Power off (T305 D2, S5): RETURN says yes, every other key no
    K(HCX_SET_ASK, KEY_RETURN, SET_POWER_YES), K(HCX_SET_ASK, KEY_ESCAPE, SET_POWER_NO), K(HCX_SET_ASK, HC_KEY_ANY, SET_POWER_NO),
    // F5 Download (T328 D15, D16, D21): RETURN and I install or update, D downloads only, DEL removes after a question, U updates every row marked update after a question
    K(HCX_DOWNLOAD, KEY_UP, CURSOR_UP), K(HCX_DOWNLOAD, KEY_DOWN, CURSOR_DOWN), K(HCX_DOWNLOAD, KEY_RETURN, DL_INSTALL), LET(HCX_DOWNLOAD, 'i', DL_KEY_INSTALL),
    LET(HCX_DOWNLOAD, 'd', DL_DOWNLOAD), K(HCX_DOWNLOAD, KEY_DELETE, DL_REMOVE), K(HCX_DOWNLOAD, KEY_BACK, DL_REMOVE), LET(HCX_DOWNLOAD, 'u', DL_ALL),
    LET(HCX_DOWNLOAD, 'r', DL_READ),                          // T239.4.2 D10: R reads the registries anew
    K(HCX_DL_ASK, KEY_RETURN, DL_YES), K(HCX_DL_ASK, KEY_ESCAPE, DL_NO), K(HCX_DL_ASK, HC_KEY_ANY, DL_NO),
    K(HCX_DL_HOME, KEY_LEFT, DL_HOME_PREV), K(HCX_DL_HOME, KEY_RIGHT, DL_HOME_NEXT), K(HCX_DL_HOME, KEY_RETURN, DL_YES), K(HCX_DL_HOME, KEY_ESCAPE, DL_NO),
    K(HCX_DL_HOME, HC_KEY_ANY, DL_NO),
    K(HCX_DL_GATE, KEY_RETURN, DL_RETRY),
    K(HCX_DL_BUSY, KEY_ESCAPE, BACK), K(HCX_DL_BUSY, KEY_BREAK, BACK),       // T239.4.2 D10: <- or RUN/STOP stops the read, as a download
    // F8, the WiFi page
    K(HCX_WIFI, KEY_ESCAPE, BACK), K(HCX_WIFI, KEY_BREAK, BACK), K(HCX_WIFI, KEY_UP, CURSOR_UP), K(HCX_WIFI, KEY_DOWN, CURSOR_DOWN),
    K(HCX_WIFI, KEY_LEFT, WIFI_DEC), K(HCX_WIFI, KEY_RIGHT, WIFI_INC), K(HCX_WIFI, KEY_RETURN, WIFI_ACTIVATE), K(HCX_WIFI, KEY_SPACE, WIFI_INC),
    LET(HCX_WIFI, 's', WIFI_SCAN), LET(HCX_WIFI, 'm', WIFI_MANUAL), LET(HCX_WIFI, 'l', WIFI_LAST), LET(HCX_WIFI, 'd', WIFI_DISCONNECT), LET(HCX_WIFI, 'f', WIFI_FORGET),
    // F8, the Ethernet page (T328 D13): the WiFi page's cursor and change keys on the Ethernet store
    K(HCX_ETH, KEY_ESCAPE, BACK), K(HCX_ETH, KEY_BREAK, BACK), K(HCX_ETH, KEY_LEFT, WIFI_DEC), K(HCX_ETH, KEY_UP, CURSOR_UP), K(HCX_ETH, KEY_DOWN, CURSOR_DOWN),
    K(HCX_ETH, KEY_RIGHT, WIFI_INC), K(HCX_ETH, KEY_RETURN, WIFI_ACTIVATE), K(HCX_ETH, KEY_SPACE, WIFI_INC),
    // F8, the Picture page (T187 D5): browsing applies nothing, RETURN uses the mode under the cursor
    K(HCX_PICMODES, KEY_UP, CURSOR_UP), K(HCX_PICMODES, KEY_DOWN, CURSOR_DOWN), K(HCX_PICMODES, KEY_RETURN, PM_APPLY), K(HCX_PICMODES, KEY_SPACE, PM_APPLY),
    K(HCX_PICMODES, KEY_LEFT, BACK), K(HCX_PICMODES, KEY_ESCAPE, BACK), K(HCX_PICMODES, KEY_BREAK, BACK),
    // F8, Cores and ROMs: the list, then the two questions (Y is yes; RETURN and every other key is no)
    K(HCX_CORES, KEY_UP, CURSOR_UP), K(HCX_CORES, KEY_DOWN, CURSOR_DOWN), K(HCX_CORES, KEY_ESCAPE, BACK), K(HCX_CORES, KEY_BREAK, BACK), K(HCX_CORES, KEY_LEFT, BACK),
    K(HCX_CORES, KEY_DELETE, CORES_DELETE), K(HCX_CORES, KEY_BACK, CORES_DELETE),
    K(HCX_CORES_ASK1, KEY_UP, CURSOR_UP), K(HCX_CORES_ASK1, KEY_DOWN, CURSOR_DOWN), LET(HCX_CORES_ASK1, 'y', CORES_YES), K(HCX_CORES_ASK1, KEY_RETURN, CORES_NO),
    K(HCX_CORES_ASK1, HC_KEY_ANY, CORES_NO),
    K(HCX_CORES_ASK2, KEY_UP, CURSOR_UP), K(HCX_CORES_ASK2, KEY_DOWN, CURSOR_DOWN), LET(HCX_CORES_ASK2, 'y', CORES_YES), K(HCX_CORES_ASK2, KEY_RETURN, CORES_NO),
    K(HCX_CORES_ASK2, HC_KEY_ANY, CORES_NO),
    // the colour test: its pattern keys are lower case, X and x differ
    LET(HCX_COLORS, 'p', COLORS_REPORT), K(HCX_COLORS, 'x', COLORS_SINGLE), K(HCX_COLORS, 'X', COLORS_MULTI),
    K(HCX_COLORS, 'r', COLORS_PATTERN), K(HCX_COLORS, 'g', COLORS_PATTERN), K(HCX_COLORS, 'b', COLORS_PATTERN), K(HCX_COLORS, 'k', COLORS_PATTERN), K(HCX_COLORS, 'h', COLORS_PATTERN),
    K(HCX_COLORS, KEY_ESCAPE, COLORS_CLOSE), K(HCX_COLORS, KEY_BREAK, COLORS_CLOSE), K(HCX_COLORS, KEY_RETURN, COLORS_CLOSE),
    // T294 D4: the setup wizard: RETURN on, LEFT back, ESC ends; UP/DOWN the page's cursor (+ / - and PGDN / PGUP: the list default)
    K(HCX_WIZARD, KEY_RETURN, WIZ_NEXT), K(HCX_WIZARD, KEY_LEFT, WIZ_BACK), K(HCX_WIZARD, KEY_ESCAPE, BACK), K(HCX_WIZARD, KEY_BREAK, BACK),
    K(HCX_WIZARD, KEY_UP, CURSOR_UP), K(HCX_WIZARD, KEY_DOWN, CURSOR_DOWN),
};

const HcKey *hc_keymap(int *n)
{
    if (n) {
        *n = (int)(sizeof(KEYMAP) / sizeof(KEYMAP[0]));
    }
    return KEYMAP;
}

static int find_in(int ctx, int key)
{
    for (unsigned i = 0; i < sizeof(KEYMAP) / sizeof(KEYMAP[0]); i++) {
        if (KEYMAP[i].ctx == ctx && (KEYMAP[i].key == key || KEYMAP[i].key == HC_KEY_ANY)) {
            return KEYMAP[i].act;
        }
    }
    return HCA_NONE;
}

// The contexts that show a list. The Cores and ROMs questions, the replace questions and the colour test are not lists; the list's own page keys are the default's, not a row per context.
bool hc_ctx_is_list(int ctx)
{
    switch (ctx) {
    case HCX_MENU: case HCX_BROWSE: case HCX_BROWSE_PICK: case HCX_BROWSE_INSPECT: case HCX_EDIT: case HCX_SET: case HCX_WIFI: case HCX_ETH: case HCX_PICMODES: case HCX_CORES: case HCX_CFG:
    case HCX_WIZARD: case HCX_DOWNLOAD:
        return true;
    }
    return false;
}

int hc_resolve(int ctx, int key)
{
    if (ctx != HCX_PICTURE && ctx != HCX_FIND && ctx != HCX_WIZARD && ctx != HCX_DL_BUSY) {   // D10: a read or a download of F5 ends before F5 is left
        int a = find_in(HCX_GLOBAL, key);
        if (a != HCA_NONE) {
            return a;
        }
    }
    int a = find_in(ctx, key);
    return a == HCA_NONE && hc_ctx_is_list(ctx) ? find_in(HCX_LIST, key) : a;
}

bool hc_act_in_ctx(int ctx, int act)
{
    for (unsigned i = 0; i < sizeof(KEYMAP) / sizeof(KEYMAP[0]); i++) {
        if (KEYMAP[i].act == act && (KEYMAP[i].ctx == ctx || (KEYMAP[i].ctx == HCX_GLOBAL && ctx != HCX_DL_BUSY) || (KEYMAP[i].ctx == HCX_LIST && hc_ctx_is_list(ctx)))) {
            return true;
        }
    }
    return false;
}

int hc_back_act(int ctx) { return hc_resolve(ctx, KEY_ESCAPE); }

// ---- key names ---------------------------------------------------------------------------------------------------------------------------
static void name_of(int key, char *out, int cap)
{
    switch (key) {
    case KEY_RETURN: snprintf(out, cap, "RETURN"); return;
    case KEY_UP: snprintf(out, cap, "UP"); return;
    case KEY_DOWN: snprintf(out, cap, "DOWN"); return;
    case KEY_LEFT: snprintf(out, cap, "LEFT"); return;
    case KEY_RIGHT: snprintf(out, cap, "RIGHT"); return;
    case KEY_ESCAPE: case KEY_BREAK: snprintf(out, cap, "<-"); return;
    case KEY_DELETE: case KEY_BACK: snprintf(out, cap, "DEL"); return;
    case KEY_SPACE: snprintf(out, cap, "SPACE"); return;
    case KEY_PAGEUP: snprintf(out, cap, "PGUP"); return;           // T296: the default list keys name themselves in a legend where + and - are the view's own
    case KEY_PAGEDOWN: snprintf(out, cap, "PGDN"); return;
    case KEY_F1: snprintf(out, cap, "F1"); return;
    case KEY_F3: snprintf(out, cap, "F3"); return;
    case KEY_F5: snprintf(out, cap, "F5"); return;
    case KEY_F7: snprintf(out, cap, "F7"); return;
    case KEY_F8: snprintf(out, cap, "F8"); return;
    }
    if (key >= 'a' && key <= 'z') {
        snprintf(out, cap, "%c", key - 'a' + 'A');
    } else if (key >= 0x20 && key < 0x7F) {
        snprintf(out, cap, "%c", key);
    } else {
        snprintf(out, cap, "#%d", key);
    }
}

void hc_key_name(int ctx, int act, char *out, int cap)
{
    out[0] = 0;
    for (int pass = 0; pass < (hc_ctx_is_list(ctx) ? 3 : 2) && !out[0]; pass++) {
        int want = pass == 0 ? ctx : pass == 1 ? HCX_GLOBAL : HCX_LIST;          // T296: the default list keys name the list's page intents in the legends
        for (unsigned i = 0; i < sizeof(KEYMAP) / sizeof(KEYMAP[0]); i++) {
            if (KEYMAP[i].ctx == want && KEYMAP[i].act == act && KEYMAP[i].key != HC_KEY_ANY && (want != HCX_LIST || find_in(ctx, KEYMAP[i].key) == HCA_NONE)) {      // a default key the view takes for itself does not name the default
                name_of(KEYMAP[i].key, out, cap);
                break;
            }
        }
    }
}

// ---- the legends -------------------------------------------------------------------------------------------------------------------------
// A segment is a pattern whose each '%' takes the key name of the next intent in the footer's context; a pattern without '%' is a plain text. Segments are
// joined by four spaces. The words are the legend's; no key name is written here.
struct Seg {
    const char *pat;
    uint16_t a[3];
};
struct Foot {
    uint8_t ctx;                       // the context the key names are looked up in
    const Seg *seg;
    uint8_t n;
};

#define S1(p, a0) { p, { HCA_##a0, 0, 0 } }
#define S2(p, a0, a1) { p, { HCA_##a0, HCA_##a1, 0 } }
#define S3(p, a0, a1, a2) { p, { HCA_##a0, HCA_##a1, HCA_##a2 } }
#define SX(p) { p, { 0, 0, 0 } }
#define SEL S2("%/% select", CURSOR_UP, CURSOR_DOWN)
#define PIC S1("% picture", PICTURE_STEP)

static const Seg F_MENU[] = { SEL, S1("% start", ENTRY_START), S1("% configs", CONFIG_LIST), S1("% check entry", ENTRY_RECHECK), PIC };
static const Seg F_MENU_EMPTY[] = { S1("% download", NAV_DOWNLOAD), S1("% add", NAV_BROWSE) };   // UX review 0.3.5: no entry, so no row to select, start or check
static const Seg F_MENU_PLAIN[] = { SEL, S1("% start", ENTRY_START), S1("% check entry", ENTRY_RECHECK), PIC };
static const Seg F_BROWSE_PLAIN[] = { SEL, S1("% open", BROWSE_OPEN), S1("% add", BROWSE_ADD), S1("% start", BROWSE_START), S1("% copy", BROWSE_COPY),
                                      S1("% move", BROWSE_MOVE), S1("% twice deletes", BROWSE_DELETE), S1("% up", BROWSE_UP), PIC };
static const Seg F_BROWSE[] = { SEL, S1("% open", BROWSE_OPEN), S1("% add", BROWSE_ADD), S1("% start", BROWSE_START), S1("% configs", CONFIG_LIST), S1("% copy", BROWSE_COPY),
                                S1("% move", BROWSE_MOVE), S1("% twice deletes", BROWSE_DELETE), S1("% up", BROWSE_UP), PIC };
static const Seg F_BR_MEDIA[] = { SEL, S1("% open", BROWSE_OPEN), S1("% format as exFAT", BROWSE_FORMAT), PIC };
static const Seg F_BR_PLAIN[] = { SEL, S1("% open folder", BROWSE_OPEN), S1("% up a folder", BROWSE_UP), PIC };
static const Seg F_BR_FILE[] = { SEL, S1("% open folder", BROWSE_OPEN), S1("% copy", BROWSE_COPY), S1("% move", BROWSE_MOVE), S1("% twice deletes", BROWSE_DELETE),
                                 S1("% up a folder", BROWSE_UP), PIC };
static const Seg F_BR_DIR[] = { SEL, S1("% open folder", BROWSE_OPEN), S1("% twice deletes an empty folder", BROWSE_DELETE), S1("% up a folder", BROWSE_UP), PIC };
static const Seg F_BR_PICK_COPY[] = { SEL, S1("% opens a folder", BROWSE_OPEN), S1("% up a folder", BROWSE_UP), S1("% on .. or a file copies here", BROWSE_OPEN),
                                      S1("% cancels", BROWSE_PICK_CANCEL) };
static const Seg F_BR_PICK_MOVE[] = { SEL, S1("% opens a folder", BROWSE_OPEN), S1("% up a folder", BROWSE_UP), S1("% on .. or a file moves here", BROWSE_OPEN),
                                      S1("% cancels", BROWSE_PICK_CANCEL) };
static const Seg F_BR_ASK[] = { S1("% replaces the file", BROWSE_REPLACE), SX("any other key cancels") };
static const Seg F_BR_ASK_REG[] = { S1("% or Y replaces the file", BROWSE_REPLACE), SX("any other key cancels") };
static const Seg F_BR_TXP[] = { SEL, S1("% register patch", BROWSE_CONVERT), S1("% copy", BROWSE_COPY), S1("% move", BROWSE_MOVE), S1("% twice deletes", BROWSE_DELETE),
                                S1("% up a folder", BROWSE_UP), PIC };      // T271 D12: a .txp registers, it does not start
static const Seg F_BR_PATCH[] = { SEL, S1("% make patch", BROWSE_CONVERT), S1("% copy", BROWSE_COPY), S1("% move", BROWSE_MOVE), S1("% twice deletes", BROWSE_DELETE),
                                  S1("% up a folder", BROWSE_UP), PIC };      // T292 P2: an application only: P makes a .txp; it is not a firmware to add, start, package or restore
static const Seg F_BR_BACKUP[] = { SEL, S1("% add", BROWSE_ADD), S1("% start", BROWSE_START), S1("% restore", BROWSE_RESTORE), S1("% copy", BROWSE_COPY),
                                   S1("% move", BROWSE_MOVE), S1("% twice deletes", BROWSE_DELETE), S1("% up", BROWSE_UP), PIC };
static const Seg F_BR_TXU[] = { SEL, S1("% update", BROWSE_UPDATE), S1("% copy", BROWSE_COPY), S1("% move", BROWSE_MOVE), S1("% twice deletes", BROWSE_DELETE),
                                S1("% up a folder", BROWSE_UP), PIC };
static const Seg F_BR_ZIP[] = { SEL, S1("% unzip", BROWSE_UNZIP), S1("% copy", BROWSE_COPY), S1("% move", BROWSE_MOVE), S1("% twice deletes", BROWSE_DELETE),
                                S1("% up a folder", BROWSE_UP), PIC };
static const Seg F_BR_INSPECT[] = { SEL, S1("% open folder", BROWSE_ENTER), S1("% up a folder", BROWSE_UP), S1("% inspects a .cfw/.ue2", BROWSE_OPEN),
                                    S1("% back", BROWSE_PICK_CANCEL) };
static const Seg F_BR_CFW[] = { SEL, S1("% add", BROWSE_ADD), S1("% start", BROWSE_START), S1("% package", BROWSE_CONVERT), S1("% restore", BROWSE_RESTORE),
                                S1("% copy", BROWSE_COPY), S1("% move", BROWSE_MOVE), S1("% twice deletes", BROWSE_DELETE), S1("% up", BROWSE_UP), PIC };
static const Seg F_EDIT[] = { SEL, S2("%/% move", ENTRY_MOVE_UP, ENTRY_MOVE_DOWN), S1("% auto", ENTRY_DEFAULT), S1("% rename", ENTRY_RENAME),
                              S2("%/% config of this core", ENTRY_DEFCFG_PREV, ENTRY_DEFCFG_NEXT), S1("% twice removes", ENTRY_REMOVE) };
static const Seg F_EDIT_PLAIN[] = { SEL, S2("%/% move", ENTRY_MOVE_UP, ENTRY_MOVE_DOWN), S1("% auto", ENTRY_DEFAULT), S1("% rename", ENTRY_RENAME),
                                    S1("% twice removes", ENTRY_REMOVE) };   // the same without "config of this core", for a selected row that has none
static const Seg F_DOWNLOAD[] = { SEL, S2("% or % install or update", DL_INSTALL, DL_KEY_INSTALL), S1("% download", DL_DOWNLOAD), S1("% remove", DL_REMOVE),
                                  S1("% update all", DL_ALL), S1("% read again", DL_READ), PIC };   // T328 D15, D16, D21: U only while a row is marked update (else HCF_DL_NOU); V as in UI-1
static const Seg F_DL_NOU[] = { SEL, S2("% or % install or update", DL_INSTALL, DL_KEY_INSTALL), S1("% download", DL_DOWNLOAD), S1("% remove", DL_REMOVE),
                                S1("% read again", DL_READ), PIC };       // T239.4.2 D10: R
static const Seg F_DL_ASK[] = { S1("% yes", DL_YES), S1("% no", DL_NO) };
static const Seg F_DL_HOME[] = { S2("%/% medium", DL_HOME_PREV, DL_HOME_NEXT), S1("% yes", DL_YES), S1("% no", DL_NO) };
static const Seg F_DL_GATE[] = { S1("% try again", DL_RETRY) };            // T328 D20
static const Seg F_DL_BUSY[] = { S1("% cancels", BACK) };                  // T328 D22
static const Seg F_SET_REG[] = { SEL, S3("%/% or % change", SET_DEC, SET_INC, SET_ACTIVATE), S1("% add", REG_ADD), S1("% remove", REG_REMOVE), SX("1-4 tab") };   // T328 D14, D16: tab 4

static const Seg F_SET[] = { SEL, S3("%/% or % change", SET_DEC, SET_INC, SET_ACTIVATE), SX("1-4 tab"), PIC, S1("% colour test", NET_COLORS) };      // T328 D4: tab 1
static const Seg F_SET_TAB[] = { SEL, S3("%/% or % change", SET_DEC, SET_INC, SET_ACTIVATE), SX("1-4 tab") };                                     // tabs 2-4
static const Seg F_SET_ACT[] = { SEL, S1("% run", SET_ACTIVATE), SX("1-4 tab") };                                                                  // tab 3, an action row: only RETURN runs it (T327 Q7: RIGHT, LEFT and SPACE do nothing)
static const Seg F_SET_JOB[] = { S1("% stops", BACK) };                                                                                         // tab 3, a flash job runs (Compact's progress): the one key that acts
static const Seg F_SET_WRITE[] = { SX("Writing the drive: do not power off") };                                                                   // tab 3, a flash job past its stop point (the write-back, a restore, Free lost clusters): no key acts
static const Seg F_ET[] = { SEL, S3("%/% or % change", WIFI_DEC, WIFI_INC, WIFI_ACTIVATE), S1("% back", BACK) };                                // T328 D13: the Ethernet page
static const Seg F_SET_ASK[] = { S1("% yes", SET_POWER_YES), S1("% no", SET_POWER_NO) };          // T305 D2: the words of the question's note
static const Seg F_CM_LIST[] = { S2("%/% scroll", CURSOR_UP, CURSOR_DOWN), S1("% delete the files that belong to no core", CORES_DELETE), S1("% back", BACK) };
static const Seg F_CM_EMPTY[] = { S2("%/% scroll", CURSOR_UP, CURSOR_DOWN), S1("% back", BACK) };
static const Seg F_CM_ASK1[] = { S1("% continues", CORES_YES), S1("% or any other key cancels (No)", CORES_NO) };
static const Seg F_CM_ASK2[] = { S1("% deletes the entries listed", CORES_YES), S1("% or any other key cancels (No)", CORES_NO) };
static const Seg F_WM[] = { SEL, S3("%/% or % change", WIFI_DEC, WIFI_INC, WIFI_ACTIVATE), S1("% AP list", WIFI_SCAN), S1("% enter AP", WIFI_MANUAL), S1("% last AP", WIFI_LAST),
                            S1("% disconnect", WIFI_DISCONNECT), S1("% forget", WIFI_FORGET), S1("% back", BACK) };
static const Seg F_PM[] = { SEL, S1("% use this mode", PM_APPLY), S1("% back", BACK) };

static const Seg F_CFG[] = { S2("%/% pick", CURSOR_UP, CURSOR_DOWN), S1("% start", CONFIG_START), S1("% back", BACK), S1("% auto", CONFIG_DEFAULT), S1("% rename", CONFIG_RENAME), S1("% twice deletes", CONFIG_DELETE) };

static const Seg F_CFG_PATCH[] = { S2("%/% pick", CURSOR_UP, CURSOR_DOWN), S1("% start", CONFIG_START), S1("% back", BACK), S1("% auto", CONFIG_DEFAULT) };   // T271 D12: a patch row has no rename and no delete
static const Seg F_CFG_PLAIN[] = { S2("%/% pick", CURSOR_UP, CURSOR_DOWN), S1("% start", CONFIG_START), S1("% back", BACK) };   // "No config": nothing to default, rename or delete

#define FT(ctx, arr) { ctx, arr, (uint8_t)(sizeof(arr) / sizeof(arr[0])) }
static const Foot FOOTS[HCF_N] = {
    FT(HCX_MENU, F_MENU), FT(HCX_BROWSE, F_BROWSE), FT(HCX_BROWSE, F_BR_MEDIA), FT(HCX_BROWSE, F_BR_PLAIN), FT(HCX_BROWSE, F_BR_FILE), FT(HCX_BROWSE, F_BR_DIR),
    FT(HCX_BROWSE_PICK, F_BR_PICK_COPY), FT(HCX_BROWSE_PICK, F_BR_PICK_MOVE), FT(HCX_BROWSE_ASK, F_BR_ASK), FT(HCX_BROWSE, F_BR_BACKUP), FT(HCX_BROWSE, F_BR_TXU),
    FT(HCX_BROWSE_INSPECT, F_BR_INSPECT), FT(HCX_BROWSE, F_BR_CFW), FT(HCX_EDIT, F_EDIT), FT(HCX_DOWNLOAD, F_DOWNLOAD), FT(HCX_SET, F_SET), FT(HCX_CORES, F_CM_LIST),
    FT(HCX_CORES_ASK1, F_CM_ASK1), FT(HCX_CORES_ASK2, F_CM_ASK2), FT(HCX_WIFI, F_WM), FT(HCX_CORES, F_CM_EMPTY), FT(HCX_PICMODES, F_PM), FT(HCX_CFG, F_CFG), FT(HCX_BROWSE, F_BR_ZIP),
    FT(HCX_MENU, F_MENU_PLAIN), FT(HCX_BROWSE, F_BROWSE_PLAIN), FT(HCX_CFG, F_CFG_PLAIN), FT(HCX_EDIT, F_EDIT_PLAIN), FT(HCX_BROWSE, F_BR_TXP), FT(HCX_CFG, F_CFG_PATCH), FT(HCX_BROWSE_ASK_REG, F_BR_ASK_REG), FT(HCX_BROWSE, F_BR_PATCH), FT(HCX_SET_ASK, F_SET_ASK), FT(HCX_SET, F_SET_TAB), FT(HCX_ETH, F_ET),
    FT(HCX_DOWNLOAD, F_DL_NOU), FT(HCX_DL_ASK, F_DL_ASK), FT(HCX_DL_HOME, F_DL_HOME), FT(HCX_DL_GATE, F_DL_GATE), FT(HCX_DL_BUSY, F_DL_BUSY), FT(HCX_SET, F_SET_REG), FT(HCX_MENU, F_MENU_EMPTY), FT(HCX_SET, F_SET_ACT), FT(HCX_DL_BUSY, F_SET_JOB), FT(HCX_SET, F_SET_WRITE),
};

#define FOOT_MAX 240
static char foot_buf[HCF_N][FOOT_MAX];
static bool foot_done[HCF_N];

static void build_foot(int f)
{
    const Foot &ft = FOOTS[f];
    char *o = foot_buf[f];
    int p = 0;
    o[0] = 0;
    for (int s = 0; s < ft.n; s++) {
        const Seg &sg = ft.seg[s];
        if (s) {
            p += snprintf(o + p, FOOT_MAX - p, "    ");
        }
        int ai = 0;
        for (const char *c = sg.pat; *c && p < FOOT_MAX - 1; c++) {
            if (*c == '%') {
                char nm[16];
                hc_key_name(ft.ctx, sg.a[ai++], nm, sizeof(nm));
                p += snprintf(o + p, FOOT_MAX - p, "%s", nm);
            } else {
                o[p++] = *c;
                o[p] = 0;
            }
        }
    }
}

const char *hc_foot(int foot)
{
    if (foot < 0 || foot >= HCF_N) {
        return "";
    }
    if (!foot_done[foot]) {
        build_foot(foot);
        foot_done[foot] = true;
    }
    return foot_buf[foot];
}

// T299 S19: the segment of a view's bar that names `act` ("A auto"), as the first footer of that context that has one says it; false when none does
bool hc_seg_text(int ctx, int act, char *out, int cap)
{
    out[0] = 0;
    for (int f = 0; f < HCF_N && act > HCA_NONE; f++) {
        const Foot &ft = FOOTS[f];
        if (ft.ctx != ctx) {
            continue;
        }
        for (int s = 0; s < ft.n; s++) {
            const Seg &sg = ft.seg[s];
            if (sg.a[0] != act && sg.a[1] != act && sg.a[2] != act) {
                continue;
            }
            int p = 0, ai = 0;
            for (const char *c = sg.pat; *c && p < cap - 1; c++) {
                if (*c == '%') {
                    char nm[16];
                    hc_key_name(ctx, sg.a[ai++], nm, sizeof(nm));
                    p += snprintf(out + p, cap - p, "%s", nm);
                    if (p >= cap) {
                        p = cap - 1;
                    }
                } else {
                    out[p++] = *c;
                    out[p] = 0;
                }
            }
            return true;
        }
    }
    return false;
}

const char *hc_foot_page(char *buf, int cap, const char *base, int ctx)
{
    char dn[16], up[16];
    hc_key_name(ctx, HCA_LIST_PAGE_DOWN, dn, sizeof(dn));
    hc_key_name(ctx, HCA_LIST_PAGE_UP, up, sizeof(up));
    snprintf(buf, cap, "%s    %s/%s page", base, dn, up);
    return buf;
}

const char *hc_foot_of_view(int view)
{
    static const int F[] = { HCF_MENU, HCF_BROWSE, HCF_DOWNLOAD, HCF_EDIT, HCF_SET };
    return view >= 0 && view < 5 ? hc_foot(F[view]) : "";
}

const char *hc_nav_key(int view)
{
    static const int A[] = { HCA_NAV_MENU, HCA_NAV_BROWSE, HCA_NAV_DOWNLOAD, HCA_NAV_EDIT, HCA_NAV_SETTINGS };
    static char nm[5][8];
    if (view < 0 || view >= 5) {
        return "";
    }
    if (!nm[view][0]) {
        hc_key_name(HCX_GLOBAL, A[view], nm[view], sizeof(nm[view]));
    }
    return nm[view];
}

// ---- the boot menu ---------------------------------------------------------------------------------------------------------------------------
#include "flashlock.h"
#include "ftpstate.h"

namespace {
BootCfg g_cfg;
bool g_loaded, g_edited;
HcPlatform g_plat;

// T297 M2: a console line that belongs to the start log too (startlog.txt, on the SD card): the line without its "[host] " prefix
static void hc_record(const char *line)
{
    if (g_plat.record) {
        g_plat.record(!strncmp(line, "[host] ", 7) ? line + 7 : line);
    }
}
int g_pic_sys = VID_SYS_PAL50;                  // what the picture is set to now (the screen's mirror of hostvideo's state)
int g_pic_hdmi = -1;                            // -1: the screen was asked and nobody chose
char g_text[BOOT_MAX * 260 + 128];
char g_state[BOOTSTATE_MAX];                  // T290 D8: boot.state as last read or written ("" = none known to be on the flash)

// T290 D8: the behaviour and the last record come from boot.state when it agrees with boot.cfg's direct=, otherwise direct= decides (bootstate_apply).
void state_read()
{
    g_state[0] = 0;
    char t[BOOTSTATE_MAX];
    int n = g_plat.state_load ? g_plat.state_load(t, (int)sizeof(t) - 1) : -1;
    if (n >= 0) {
        t[n] = 0;
        bootstate_apply(&g_cfg, t);
        snprintf(g_state, sizeof(g_state), "%s", t);
    }
}

// boot.state is written only when its text differs from what is on the flash: a change of the entries or of the picture touches boot.cfg alone.
bool state_write()
{
    char t[BOOTSTATE_MAX];
    int n = bootstate_format(&g_cfg, t, sizeof(t), true);
    if (n < 0 || !g_plat.state_save) {
        return n >= 0;
    }
    if (!strcmp(t, g_state)) {
        return true;
    }
    if (!g_plat.state_save(t, n)) {
        return false;
    }
    snprintf(g_state, sizeof(g_state), "%s", t);
    return true;
}

void changed()
{
    if (g_plat.cfg_changed) {
        g_plat.cfg_changed();
    }
}
}  // namespace

void hc_init(const HcPlatform *p)
{
    g_plat = *p;
}

StartFs *hc_fs(void) { return g_plat.fs; }
uint32_t hc_now_ms(void) { return g_plat.now_ms ? g_plat.now_ms() : 0; }

const BootCfg &hc_cfg(void) { return g_cfg; }
bool hc_cfg_loaded(void) { return g_loaded; }
bool hc_cfg_edited(void) { return g_edited; }

void hc_cfg_clear(void)
{
    bootcfg_init(&g_cfg);
    g_loaded = false;
    g_edited = false;
    g_state[0] = 0;
}

void hc_cfg_reset(const char *text)
{
    bootcfg_init(&g_cfg);
    if (text) {
        bootcfg_parse(&g_cfg, text);
    }
    state_read();
    g_loaded = true;
}

static unsigned g_cfg_saves;
unsigned hc_cfg_saves(void) { return g_cfg_saves; }

int hc_cfg_save(void)
{
    g_cfg_saves++;
    changed();                                          // the entries changed: an arm on one of them does not hold
    g_edited = true;
    int n = bootcfg_format(&g_cfg, g_text, sizeof(g_text));
    if (n < 0 || !g_plat.cfg_save || !g_plat.cfg_save(g_text, n)) {
        return HCR_SAVE_FAILED;
    }
    return state_write() ? HCR_OK : HCR_SAVE_FAILED;
}

bool hc_cfg_readback_ok(int i)
{
    static char text[BOOT_MAX * 260 + 128];
    static BootCfg back;
    int n = g_plat.cfg_load ? g_plat.cfg_load(text, (int)sizeof(text) - 1) : -1;
    if (n < 0) {
        return false;
    }
    text[n] = 0;
    bootcfg_parse(&back, text);
    return i >= 0 && i < g_cfg.n && back.n == g_cfg.n && !strcmp(back.e[i].name, g_cfg.e[i].name);
}

bool hc_cfg_try_load(int *save)
{
    if (save) {
        *save = HCR_REFUSED;
    }
    int n = g_plat.cfg_load ? g_plat.cfg_load(g_text, (int)sizeof(g_text) - 1) : -1;
    if (n < 0) {
        return false;
    }
    g_text[n] = 0;
    bootcfg_parse(&g_cfg, g_text);
    state_read();
    g_loaded = true;
    changed();
    hv_av_apply(g_cfg.vid_av, g_cfg.vid_avcol);       // T265 P4: the stored A/V port setting goes to the host (its power-on value is RGB, Auto)
    // T164 WP17: boot.cfg's `video=` is read once. The first start that finds a choice there and none in host.cfg moves it over and clears the line.
    if (hc_picture_load_default(g_cfg.vid_sys, g_cfg.vid_hdmi)) {
        g_cfg.vid_sys = -1;
        g_cfg.vid_hdmi = -1;
        int r = hc_cfg_save();
        if (save) {
            *save = r;
        }
    }
    return true;
}

int hc_entry_move(int i, int dir)
{
    bootcfg_move(&g_cfg, i, dir);
    return hc_cfg_save();
}

int hc_entry_default(int i)
{
    g_cfg.def = i;
    return hc_cfg_save();
}

int hc_entry_defcfg(int i, const char *name)
{
    if (!bootcfg_set_defcfg(&g_cfg, i, name)) {
        return HCR_REFUSED;
    }
    return hc_cfg_save();
}

void hc_last_follow(const char *from, const char *to)
{
    if (g_cfg.last_path[0] && g_cfg.last_cfg[0] && !strcmp(g_cfg.last_cfg, from) && strlen(to) <= CONFIG_NAME_MAX) {
        snprintf(g_cfg.last_cfg, sizeof(g_cfg.last_cfg), "%s", to);
        state_write();
    }
}

static char g_start_cfg[CONFIG_NAME_MAX + 1];
void hc_start_config_set(const char *name)
{
    snprintf(g_start_cfg, sizeof(g_start_cfg), "%s", name ? name : "");
}

const char *hc_start_config(void) { return g_start_cfg; }

static bool g_start_safe;
void hc_start_safe_set(bool on) { g_start_safe = on; }
static bool g_start_defaults;
void hc_start_defaults_set(bool on) { g_start_defaults = on; }

int hc_entry_remove(int i)
{
    bootcfg_remove(&g_cfg, i);
    return hc_cfg_save();
}

int hc_entry_rename(int i, const char *name)
{
    if (!bootcfg_rename(&g_cfg, i, name)) {
        return HCR_REFUSED;
    }
    return hc_cfg_save();
}

int hc_entry_add(const char *name, const char *path, const char *hash, unsigned size, unsigned mtime, unsigned hdr, const char *old_name)
{
    // T254 D7: the entry of this file still has the name A gave it before T254 (old_name, the .bit header's): it takes the new name with
    // this refresh, in the same save. Any other name is the person's (T198 D17) and stays: bootcfg_add refreshes an entry without its name.
    int m = old_name && strcmp(name, old_name) ? hc_in_menu(path) : -1;
    if (m >= 0 && !strcmp(g_cfg.e[m].name, old_name) && !bootcfg_rename(&g_cfg, m, name)) {
        return HCR_REFUSED;
    }
    if (!bootcfg_add(&g_cfg, name, path, hash, size, mtime, hdr)) {
        return HCR_REFUSED;
    }
    return hc_cfg_save();
}

static bool bitsha_firmware(const char *path, char *out);

int hc_entry_migrate(int i, StartFs &fs)
{
    if (i < 0 || i >= g_cfg.n || !startcheck_migrate(g_cfg.e[i], fs)) {
        return HCR_REFUSED;
    }
    if (cfw_is_name(g_cfg.e[i].path)) {
        char sha[65];
        g_cfg.e[i].hash[0] = 0;                                    // the file is the one just checked: an old hash is not trusted for it
        if (bitsha_firmware(g_cfg.e[i].path, sha)) {                // T271: the bitstream's SHA-256 (hc_ebitsha); a file that cannot be read now gets it from the quiet pass
            snprintf(g_cfg.e[i].hash, sizeof(g_cfg.e[i].hash), "%s", sha);
        }
    }
    int r = hc_cfg_save();
    g_edited = false;                                   // the host's own rewrite, not an edit by the person
    return r;
}

int hc_boot_set(int boot)
{
    if (!bootcfg_set_boot(&g_cfg, boot)) {
        return HCR_REFUSED;
    }
    return hc_cfg_save();
}

int hc_boot_cycle(int dir)
{
    return hc_boot_set((g_cfg.boot + (dir < 0 ? BOOT_BEHAVIOURS - 1 : 1)) % BOOT_BEHAVIOURS);
}

// T290 D8: written only when the record differs from what boot.state holds (flash wear); a path that is no entry of the menu is not recorded.
static void hc_last_record(const char *path, const char *cfgname)
{
    if (bootcfg_set_last(&g_cfg, path, cfgname)) {
        state_write();                                                  // boot.state only: boot.cfg does not hold the record
    }
}

void hc_av_set(int mode)
{
    g_cfg.vid_av = mode < 0 ? 0 : mode > 2 ? 1 : mode;
    hc_cfg_save();
    hv_av_apply(g_cfg.vid_av, g_cfg.vid_avcol);
}

void hc_avcol_set(int col)
{
    g_cfg.vid_avcol = col == 1 || col == 2 ? col : 0;
    hc_cfg_save();
    hv_av_apply(g_cfg.vid_av, g_cfg.vid_avcol);
}

// ---- the settings that live in modules -------------------------------------------------------------------------------------------------------
bool hc_picture_set(int hdmi, char *why, int why_n) { return hv_user_set(hdmi, why, why_n); }
void hc_picture_init(const HostVideoIo *io) { hv_init(io); }
bool hc_picture_load_default(int boot_sys, int boot_hdmi) { return hv_load_default(boot_sys, boot_hdmi); }
void hc_picture_start(bool use_saved, int *sys, int *hdmi)
{
    hv_start(use_saved, &g_pic_sys, &g_pic_hdmi);
    if (sys) {
        *sys = g_pic_sys;
    }
    if (hdmi) {
        *hdmi = g_pic_hdmi;
    }
}
int hc_picture_sys(void) { return g_pic_sys; }
int hc_picture_hdmi(void) { return g_pic_hdmi; }
void hc_picture_sync(void)
{
    g_pic_sys = hv_state()->sys;
    g_pic_hdmi = hv_state()->hdmi;
}
void hc_picture_mirror_test(int sys, int hdmi)
{
    g_pic_sys = sys;
    g_pic_hdmi = hdmi;
}
HvEvent hc_picture_tick(void) { return hv_tick(); }
bool hc_picture_keep(void) { return hv_keep(); }
void hc_protect_set(bool on) { flashprot_set(on); }
void hc_ftp_set(bool on) { ftp_state_set(on); }

// ---- the start sequence ----------------------------------------------------------------------------------------------------------------------
#include "legacy.h"
#include "hostsetup.h"
#include "faststart_rec.h"
#include "blingled.h"

namespace {
bool g_start_busy;
char g_lock_why[160];
struct StartGuard {
    bool own;
    StartGuard() : own(!g_start_busy) { g_start_busy = true; }
    ~StartGuard() { if (own) g_start_busy = false; }
};
}  // namespace

bool hc_start_running(void) { return g_start_busy; }

bool hc_lock_flash(const char **why)
{
    const char *m = "";
    if (flashprot_before_handover(&m)) {
        return true;
    }
    snprintf(g_lock_why, sizeof(g_lock_why), "the flash could not be protected (%s); nothing was started", m);
    *why = g_lock_why;
    return false;
}

const char *hc_start_sequence(const HcStartEntry &e, int mode, const HcStartHooks &h, HcStartOutcome *out)
{
    HcStartOutcome local;
    if (!out) {
        out = &local;
    }
    out->staged = false;
    char cfgname[CONFIG_NAME_MAX + 1];
    snprintf(cfgname, sizeof(cfgname), "%s", e.config && e.config[0] ? e.config : g_start_cfg);
    g_start_cfg[0] = 0;                                         // one-shot: a start that fails leaves nothing behind for the next one
    char reccfg[CONFIG_NAME_MAX + 1];
    snprintf(reccfg, sizeof(reccfg), "%s", cfgname);            // T290 D8: what boot behaviour Last starts with ("@<file>" for a patch: cfgname is cleared below)
    const bool joymenu = hs_joystick_menu();                    // T287 D3: the F8 setting goes with the start, in the start file
    const bool safe = g_start_safe;                             // T224 D2: the same, for "Boot safe graphics mode"
    g_start_safe = false;
    const bool defaults = g_start_defaults;                     // T304 D3: the same, for "Start with default settings"
    g_start_defaults = false;
    if (safe || defaults) {                                     // T290 D8: safe mode is a one-off: Last records the core with its auto config, as a start by Auto does (T304 D3 too)
        int ei = hc_in_menu(e.path);
        snprintf(reccfg, sizeof(reccfg), "%s", ei >= 0 ? g_cfg.e[ei].defcfg : "");
    }
    StartGuard guard;
    if (!guard.own) {
        return HC_START_BUSY;
    }
    // T271: a config named "@<file>" is a registered .txp: the entry's firmware starts with the patch's application (the bitstream stays the entry's). Everything the patch needs is
    // checked from the files as they are now, before anything is staged; the refusal says why. The patch is no config: nothing of it goes into the start file.
    bool patch = false;
    static TxpInfo pti;
    static char ppath[96];
    if (hc_txp_defcfg(cfgname)) {
        const char *pw = NULL;
        if (!e.full) {
            return "a patch starts a full firmware only";
        }
        if (!hc_patch_prepare(e.path, hc_txp_defcfg_file(cfgname), &pti, ppath, sizeof(ppath), &pw)) {
            return pw ? pw : "the patch cannot be used";
        }
        patch = true;
        cfgname[0] = 0;
        if (g_plat.log) {
            char ln[160];
            snprintf(ln, sizeof(ln), "[host] start with the patch %s %s", pti.name, pti.version);
            g_plat.log(ln);
        }
    }
    const bool direct = mode == HC_START_DIRECT;
    const char *why = NULL;
    h.lap(h.ctx, NULL);
    if (e.full) {
        LegacyPlan plan;
        memset(&plan, 0, sizeof(plan));
        // T297 D14: the stamp alone decides, for every start: a core whose stamp names it and whose two flash files have the stamp's lengths in one run of clusters is used
        // as it is (nothing read from the SD card); anything else is copied once, hashed only when e.verify says it never was (a menu entry was hashed when it was added)
        // T297 D16: [Start] Core program = SD card: an own large core writes only its bitstream and hands over from here
        if (!legacy_stage(e.path, &plan, &why, h.progress, h.ctx, e.verify, patch ? ppath : NULL, !hs_app_flash())) {
            return why;
        }
        out->staged = true;
        if (g_plat.log) {                                       // T297 S7: one line per start, also for the direct boot
            char ln[240];
            if (plan.in_flash) {
                snprintf(ln, sizeof(ln), "[host] staging: %s in flash (checked %u ms), %u ms in all, largest free flash run %u KiB", plan.app_sd ? "bitstream" : "core",
                         (unsigned)plan.ms_check, (unsigned)plan.ms_total, (unsigned)((uint64_t)plan.free_run * plan.cluster / 1024));
            } else if (plan.app_sd) {
                snprintf(ln, sizeof(ln), "[host] staging: bitstream copied to flash, program from the SD card (SD read %u ms, bitstream %u ms), %u ms in all, largest free flash run %u KiB",
                         (unsigned)plan.ms_read, (unsigned)plan.ms_bit, (unsigned)plan.ms_total, (unsigned)((uint64_t)plan.free_run * plan.cluster / 1024));
            } else {
                snprintf(ln, sizeof(ln), "[host] staging: core copied to flash (SD read %u ms, bitstream %u ms, application %u ms), %u ms in all, largest free flash run %u KiB",
                         (unsigned)plan.ms_read, (unsigned)plan.ms_bit, (unsigned)plan.ms_app, (unsigned)plan.ms_total,
                         (unsigned)((uint64_t)plan.free_run * plan.cluster / 1024));
            }
            g_plat.log(ln);
            hc_record(ln);
        }
        if (direct) {
            if (h.progress(0, 0, NULL, h.ctx)) {                // the last moment the start can stop with nothing loaded
                return CORE_ABORTED;
            }
            h.lap(h.ctx, "firmware ready");
        } else {
            h.lap(h.ctx, "firmware ready");
            int ab = h.progress(STEP_READY, 100, NULL, h.ctx);
            ab |= h.progress(STEP_HANDOVER, 0, NULL, h.ctx);
            ab |= h.progress(STEP_JUMP, 0, NULL, h.ctx);
            h.settle(h.ctx);
            if (ab) {
                return CORE_ABORTED;                            // the last point to stop: nothing is handed over after this check
            }
            h.pause_ms(h.ctx, 200);
            if (h.abort_key(h.ctx)) {
                return CORE_ABORTED;
            }
        }
        // T290 D5/D7/D9, T297 D8: a large core on the flash way (a stock firmware needs the boot ROM to configure it within a power-on's time or it does not see the keyboard board,
        // #285; ours with Core program = Flash, D16) writes the start file, arms a one-shot record and has the ESP32 cycle the power (nothing returns when that works), menu start and direct start alike. When the record
        // cannot be armed or the power cycle does not go out, the start goes on from here with legacy_jump. The host writes no persistent record. Before the flash lock: the
        // record is a flash write.
        // T290 review S6: the one-shot start never returns, so the start file of a converted vendor .cor (it carries the choice) is written before it
        bool start_file_done = false;
        auto write_start_file = [&]() {
            if (start_file_done || cfw_is_name(e.path) || patch) {
                return;
            }
            start_file_done = true;
            char text[STARTFILE_MAX];
            int tl = startfile_format(text, sizeof(text), e.path, cfgname, safe, joymenu);
            bool ok = g_plat.start_file && tl > 0 && g_plat.start_file(e.path, text, tl);
            char ln[200];
            snprintf(ln, sizeof(ln), "[host] start file for %s: config \"%s\", safe %d, joymenu %d: %s", e.path, cfgname, safe ? 1 : 0, joymenu ? 1 : 0, ok ? "written" : "not written");
            if (g_plat.log) {
                g_plat.log(ln);
            }
        };
        // T304 D1-D4: the config store of the stock firmwares: the store of the one that ran last is saved as its file, this one's file (or nothing, D2; or erased, D3) is put
        // in place - after the last point to stop, before the start file, the record and the power cycle. Every start that writes the store takes part: a stock .cor and a
        // .cfw/.ue2 (D4), the starts cfw_vendor names
        if (g_plat.seesaw && !g_plat.seesaw(e.path, cfw_vendor(plan.info), defaults, h.progress, h.ctx, &why)) {
            return why;
        }
        hc_last_record(e.path, reccfg);
        // T297 D8: every large core (a stock firmware, ours too) starts by the one-shot record and the power cycle.
        // T297 D16: not an own core whose application comes from the SD card (plan.app_sd): it hands over from here as in 0.3.1, no record, no power cycle.
        if (!plan.app_sd) {
            const char *fw = "";
            write_start_file();
            if (g_plat.record_flush) {
                g_plat.record_flush();                          // T297 M2: the power cycle wipes the RAM copy of the start log: it is on the SD card before the record is armed
            }
            if (!legacy_fast_oneshot(plan, &fw, h.progress, h.ctx)) {
                if (g_plat.log) {
                    char ln[200];
                    snprintf(ln, sizeof(ln), "[host] fast start not possible, starting from here: %s", fw);
                    g_plat.log(ln);
                    hc_record(ln);
                    if (g_plat.record_flush) {
                        g_plat.record_flush();                  // the hand-over from here wipes nothing, but the log should be on the card before the jump
                    }
                }
            }
        } else if (g_plat.record_flush) {
            g_plat.record_flush();                              // D16: the log is on the card before the hand-over from here
        }
        if (!plan.app_in_ram && !legacy_restage_app(e.path, &plan, &why, h.progress, h.ctx, patch ? ppath : NULL)) {
            return why;                                         // the application of a core that is in the flash cannot be read from the SD card for the hand-over from here
        }
        if (!hc_lock_flash(&why)) {
            return why;                                         // T152 D6: the flash could not be protected, the firmware is not started
        }
        hv_av_core();                                           // T259 D33: the A/V port follows the started core's raster again (std 0)
        h.before_jump(h.ctx, true);
        write_start_file();                     // T223 D4: the large core's application reads the choice from this file (the page of a .cfw start may not survive the bitstream change); written last, nothing can fail after it
        legacy_jump(&plan);
    }
    return cor_result_str(COR_ERR_PARTIAL);                     // T284 S3: a partial core of 0.3.x is no entry this host starts (its row is ES_PARTIAL, hc_startable is false)
}

// ---- the entries' state ----------------------------------------------------------------------------------------------------------------------
namespace {
struct Ent {
    EState st;
    CorInfo info;
    bool full;
    char bitsha[65], bitpath[96];                       // T271: the SHA-256 of a large .cor's bitstream (the manifest's), read when a patch asks; bitpath: the entry it was read for
    uint32_t dsize, dmtime;                             // T229: the directory entry as the state was read (what the background stat compares)
};
Ent g_ent[BOOT_MAX];
uint8_t g_pend[BOOT_MAX];                               // 0 done, 1 = state and icon wait, 2 = the icon waits, 3 = a cached row waits for its stat (T229)
bool g_mig_tried[BOOT_MAX];

void say(const char *line)
{
    if (g_plat.log) {
        g_plat.log(line);
    }
}

EState state_of_check(EntryCheck c)
{
    switch (c) {
    case EC_OK: return ES_OK;
    case EC_CHANGED: case EC_UNCHECKED: return ES_CHANGED;
    case EC_MISSING: return ES_MISSING;
    case EC_PARTIAL: return ES_PARTIAL;
    default: return ES_BAD;
    }
}

// T115: a .cfw as a row of the menu. The name comes from the bitstream header; CorInfo is only the carrier the rows read.
EState probe_full(CorSource &s, CorInfo &ci, cfw_result_t *res = 0)
{
    static CfwInfo cw;
    memset(&ci, 0, sizeof(ci));
    cfw_result_t r = cfw_probe(s, cfw_host_idcode(), cw);
    if (res) {
        *res = r;
    }
    if (r != CFW_OK) {
        return ES_FWBAD;
    }
    snprintf(ci.name, sizeof(ci.name), "%s", cw.name);
    snprintf(ci.fpga, sizeof(ci.fpga), "%s", cw.part);
    ci.file_size = cw.file_size;
    if (cw.from_cor) {                                          // T137 D1: who made it (the row's badge says foreign or backup)
        static CorInfo oc;
        if (cor_probe(s, oc) == COR_ERR_LARGE) {
            ci.origin = oc.origin;
        }
    }
    return ES_OK;
}
}  // namespace

EState hc_est(int i) { return i >= 0 && i < BOOT_MAX ? g_ent[i].st : ES_UNKNOWN; }
const CorInfo &hc_einfo(int i) { return g_ent[i < 0 || i >= BOOT_MAX ? 0 : i].info; }
bool hc_efull(int i) { return i >= 0 && i < BOOT_MAX && g_ent[i].full; }
// T223 D4: every entry takes configs and the rescue start but a foreign firmware (.cfw/.ue2): a large .cor is full firmware too, and gets them through the start file.
// T271: a foreign firmware has no configs, but it takes the patches that fit it: its Config overlay lists them.
bool hc_ecfg_ok(int i)
{
    if (i < 0 || i >= g_cfg.n) {
        return false;
    }
    if (!(g_ent[i].full && cfw_is_name(g_cfg.e[i].path))) {
        return true;
    }
    return g_ent[i].st != ES_UNKNOWN && hc_entry_patch_count(i) > 0;      // the first frame reads nothing: the registry is looked at once the entry is read
}

// ---- the bitstream of an entry (T271 D7) ---------------------------------------------------------------------------------------------------------------
// The SHA-256 of the whole .bit file the host picks for this FPGA, as tools/cor_pack.py pack-large and a .txp's `bits` take it. A large .cor's manifest says it
// (bit_sha256); a .cfw / .ue2 has none, so it is hashed once, when the entry is added or checked, and kept in the entry's boot.cfg field `hash` (a firmware has no other
// use for it: startcheck_migrate). It stands while the file is the one the entry stored (size and mtime, startcheck_firmware).
static bool bitsha_firmware(const char *path, char *out)
{
    CorSource *s = g_plat.fs ? g_plat.fs->open(path) : 0;
    if (!s) {
        return false;
    }
    static CfwInfo cw;
    bool ok = cfw_probe(*s, cfw_host_idcode(), cw) == CFW_OK && txp_sha_range(*s, cw.bit_off, cw.bit_len, out);
    delete s;
    return ok;
}

static bool bitsha_large(const char *path, char *out)
{
    CorSource *s = g_plat.fs ? g_plat.fs->open(path) : 0;
    if (!s) {
        return false;
    }
    static CorInfo lc;
    bool ok = cor_probe(*s, lc) == COR_ERR_LARGE && lc.sha[COR_PART_FULL][0];
    if (ok) {
        memcpy(out, lc.sha[COR_PART_FULL], 65);
    }
    delete s;
    return ok;
}

bool hc_bitsha_file(const char *path, char out[65])
{
    out[0] = 0;
    return cfw_is_name(path) ? bitsha_firmware(path, out) : bitsha_large(path, out);
}

bool hc_entry_hashed(const BootEntry *e)
{
    FileStat st;
    return e && g_plat.fs && startcheck_firmware(*e, *g_plat.fs, st) == EC_OK;
}

bool hc_bitsha_now(const char *path, char out[65])
{
    out[0] = 0;
    if (cfw_is_name(path)) {
        const int m = hc_in_menu(path);
        FileStat st;
        if (m >= 0 && strlen(g_cfg.e[m].hash) == 64 && g_plat.fs && startcheck_firmware(g_cfg.e[m], *g_plat.fs, st) == EC_OK) {
            memcpy(out, g_cfg.e[m].hash, 65);
            return true;
        }
    }
    return hc_bitsha_file(path, out);
}

const char *hc_ebitsha(int i)
{
    if (i < 0 || i >= g_cfg.n || !g_ent[i].full || g_ent[i].st != ES_OK) {
        return "";                                          // a file that changed since adding (or was not read yet) has no hash we can trust
    }
    const BootEntry &b = g_cfg.e[i];
    if (cfw_is_name(b.path)) {
        return strlen(b.hash) == 64 ? b.hash : "";
    }
    Ent &e = g_ent[i];
    if (!e.bitsha[0] || strcmp(e.bitpath, b.path)) {
        e.bitsha[0] = 0;
        if (bitsha_large(b.path, e.bitsha)) {
            snprintf(e.bitpath, sizeof(e.bitpath), "%s", b.path);
        }
    }
    return e.bitsha;
}
void hc_entry_origin(int i, int origin) { if (i >= 0 && i < BOOT_MAX) g_ent[i].info.origin = origin; }

bool hc_startable(int i) { return i >= 0 && i < g_cfg.n && (g_ent[i].st == ES_OK || g_ent[i].st == ES_CHANGED || g_ent[i].st == ES_UNKNOWN); }

int hc_in_menu(const char *path)
{
    for (int i = 0; i < g_cfg.n; i++) {
        if (!strcmp(g_cfg.e[i].path, path)) {
            return i;
        }
    }
    return -1;
}

// T115: a row that is started as full firmware: a .cfw, or a .cor that is a LARGE core (T115 section 7).
bool hc_is_full(const char *path)
{
    if (cfw_is_name(path)) {
        return true;
    }
    size_t l = strlen(path);
    if (l < 4 || strcasecmp(path + l - 4, ".cor")) {
        return false;
    }
    static CorInfo ci;
    CorSource *s = g_plat.fs ? g_plat.fs->open(path) : 0;
    if (!s) {
        return false;
    }
    bool large = cor_probe(*s, ci) == COR_ERR_LARGE;
    delete s;
    return large;
}

// T221 D13: the version of a large core is in its .cor manifest; a .cfw names none (its row stays "full firmware")
static void large_version(const char *path, CorInfo &ci)
{
    if (cfw_is_name(path)) {                                    // a .cfw/.ue2 carries no manifest: no probe (the start check reads no byte of it)
        return;
    }
    static CorInfo lc;
    CorSource *s = g_plat.fs ? g_plat.fs->open(path) : 0;
    if (s && cor_probe(*s, lc) == COR_ERR_LARGE) {
        snprintf(ci.version, sizeof(ci.version), "%s", lc.version);
    }
    delete s;
}

void hc_probe_state(int i)
{
    Ent &e = g_ent[i];
    e.full = hc_is_full(g_cfg.e[i].path);
    if (e.full) {
        FileStat fst;
        EntryCheck ec = startcheck_firmware(g_cfg.e[i], *g_plat.fs, fst);
        memset(&e.info, 0, sizeof(e.info));
        e.dsize = ec == EC_MISSING ? 0 : fst.size;
        e.dmtime = ec == EC_MISSING ? 0 : fst.mtime;
        if (ec == EC_MISSING) {
            e.st = ES_MISSING;
            return;
        }
        if (ec == EC_OK) {                           // nothing changed since adding: no bitstream is walked again
            snprintf(e.info.name, sizeof(e.info.name), "%s", g_cfg.e[i].name);
            e.st = ES_OK;
            large_version(g_cfg.e[i].path, e.info);
        } else {
            CorSource *s = g_plat.fs->open(g_cfg.e[i].path);
            e.st = s ? probe_full(*s, e.info) : ES_MISSING;
            delete s;
            large_version(g_cfg.e[i].path, e.info);
            if (e.st == ES_OK) {
                e.st = ES_CHANGED;
            }
        }
        return;
    }
    FileStat fst;
    fst.size = fst.mtime = 0;
    EntryCheck ec = startcheck_entry(g_cfg.e[i], *g_plat.fs, e.info, fst);
    e.st = state_of_check(ec);
    e.dsize = ec == EC_MISSING ? 0 : fst.size;
    e.dmtime = ec == EC_MISSING ? 0 : fst.mtime;
}

void hc_lazy_reset(void)
{
    for (int i = 0; i < BOOT_MAX; i++) {
        g_pend[i] = i < g_cfg.n ? 1 : 0;
        g_mig_tried[i] = false;
        g_ent[i].st = ES_UNKNOWN;
        g_ent[i].full = false;
        g_ent[i].dsize = g_ent[i].dmtime = 0;
        memset(&g_ent[i].info, 0, sizeof(g_ent[i].info));
    }
}

void hc_lazy_mark(int i)
{
    if (i >= 0 && i < g_cfg.n) {
        g_pend[i] = 1;
    }
}

// T223 D2: only the rows on screen are read; the default and the selected row are read first.
static int g_win_first = 0, g_win_n = BOOT_MAX;
void hc_lazy_window(int first, int n) { g_win_first = first; g_win_n = n; }

int hc_lazy_next(int sel_hint)
{
    if (g_cfg.def >= 0 && g_cfg.def < g_cfg.n && g_pend[g_cfg.def]) {
        return g_cfg.def;                              // the default first: nothing else is looked at before it
    }
    if (sel_hint >= 0 && sel_hint < g_cfg.n && g_pend[sel_hint]) {
        return sel_hint;
    }
    for (int i = g_win_first < 0 ? 0 : g_win_first; i < g_cfg.n && i < g_win_first + g_win_n; i++) {
        if (g_pend[i]) {
            return i;
        }
    }
    for (int i = 0; i < g_cfg.n; i++) {                // T229 Q6: a cached row out of view is stat-checked too (one stat; no row is read that was not read before)
        if (g_pend[i] == 3) {
            return i;
        }
    }
    return -1;
}

// An entry of an older boot.cfg carries no mtime: the full check runs once and stores what the check needs. Not at the start and not while anything else
// waits; the whole file is read, so it takes as long as the hash does (seconds for a large package).
static bool migrate_one(int i, HcLazy *out)
{
    // T271: a .cfw / .ue2 entry of before the patches has its size and mtime but not the bitstream's SHA-256: it is hashed once, here, while nothing else waits
    const bool need_bit = cfw_is_name(g_cfg.e[i].path) && g_cfg.e[i].mtime && strlen(g_cfg.e[i].hash) != 64 && g_ent[i].st == ES_OK;
    if ((g_cfg.e[i].mtime && !need_bit) || g_mig_tried[i] || g_ent[i].st == ES_MISSING || g_ent[i].st == ES_UNKNOWN) {
        return false;
    }
    g_mig_tried[i] = true;
    if (need_bit) {
        out->index = i;
        out->unit = HCL_MIGRATE;
        out->save = HCR_REFUSED;
        char sha[65];
        char b[200];
        snprintf(b, sizeof(b), "[host] boot.cfg entry %s has no stored bitstream hash: read once", g_cfg.e[i].path);
        say(b);
        if (bitsha_firmware(g_cfg.e[i].path, sha)) {
            snprintf(g_cfg.e[i].hash, sizeof(g_cfg.e[i].hash), "%s", sha);
            out->save = hc_cfg_save();
            g_edited = false;                           // the host's own rewrite, not an edit by the person
            hc_lazy_mark(i);
        }
        return true;
    }
    if (!hc_is_full(g_cfg.e[i].path)) {
        return false;                                // T284: a .cor that is no large core is a partial core of 0.3.x: nothing is stored for it, the row says so
    }
    out->index = i;
    out->unit = HCL_MIGRATE;
    out->save = HCR_REFUSED;
    CorSource *fsrc = g_plat.fs->open(g_cfg.e[i].path);
    bool bad = !fsrc || probe_full(*fsrc, g_ent[i].info) != ES_OK;
    delete fsrc;
    if (bad) {
        return true;                                 // not a usable firmware: hc_probe_state says so
    }
    char b[200];
    snprintf(b, sizeof(b), "[host] boot.cfg entry %s has no stored check: full check once", g_cfg.e[i].path);
    say(b);
    int r = hc_entry_migrate(i, *g_plat.fs);
    if (r != HCR_REFUSED) {
        out->save = r;
        hc_lazy_mark(i);
    }
    return true;
}

bool hc_lazy_step(bool quiet, int sel_hint, HcLazy *out)
{
    memset(out, 0, sizeof(*out));
    int i = hc_lazy_next(sel_hint);
    if (i < 0) {
        if (!quiet) {
            return false;
        }
        for (int k = 0; k < g_cfg.n; k++) {
            if (migrate_one(k, out)) {
                return true;
            }
        }
        return false;
    }
    out->index = i;
    if (g_pend[i] == 3) {                                // T229 D5: one stat against the cached directory entry; no open, no probe, no hash, no icon
        FileStat st;
        Ent &e = g_ent[i];
        bool have = g_plat.fs->stat(g_cfg.e[i].path, &st);
        bool same = have ? (e.st != ES_MISSING && st.size == e.dsize && st.mtime == e.dmtime) : e.st == ES_MISSING;
        out->unit = HCL_VERIFY;
        out->changed = !same;
        g_pend[i] = same ? 0 : 1;                        // different or gone: today's state unit, then the icon
        return true;
    }
    if (g_pend[i] == 1) {
        hc_probe_state(i);
        g_pend[i] = (g_ent[i].st == ES_OK || g_ent[i].st == ES_CHANGED || g_ent[i].st == ES_PARTIAL) ? 2 : 0;
        out->unit = HCL_STATE;
        out->icon_next = g_pend[i] == 2;
    } else {
        out->unit = HCL_ICON;                            // the screen loads the picture, then says so
    }
    return true;
}

// T229 D2: the settled row as the cache file holds it. Not an entry that is unread, waits for a unit or is the cache's own unverified copy.
bool hc_row_export(int i, MrRec *r)
{
    if (i < 0 || i >= g_cfg.n || g_pend[i] != 0 || g_ent[i].st == ES_UNKNOWN) {
        return false;
    }
    const BootEntry &b = g_cfg.e[i];
    const Ent &e = g_ent[i];
    memset(r, 0, sizeof(*r));
    snprintf(r->path, sizeof(r->path), "%s", b.path);
    snprintf(r->hash, sizeof(r->hash), "%s", b.hash);
    r->size = b.size;
    r->mtime = b.mtime;
    r->hdr = b.hdr;
    r->dsize = e.dsize;
    r->dmtime = e.dmtime;
    r->st = (uint8_t)e.st;
    r->full = e.full;
    r->large = e.info.large;
    r->origin = (uint8_t)e.info.origin;
    snprintf(r->name, sizeof(r->name), "%s", e.info.name);
    snprintf(r->shortn, sizeof(r->shortn), "%s", e.info.shortn);
    snprintf(r->version, sizeof(r->version), "%s", e.info.version);
    snprintf(r->id, sizeof(r->id), "%s", e.info.id);
    r->contract = e.info.contract;
    r->cfgn = -1;
    return true;
}

// T229 D4/D7: the record of an entry whose path and boot.cfg line are the ones it was made for becomes the entry's state; it waits for its stat.
bool hc_row_import(int i, const MrRec &r)
{
    if (i < 0 || i >= g_cfg.n || r.st == ES_UNKNOWN || r.st > ES_FWBAD) {
        return false;
    }
    const BootEntry &b = g_cfg.e[i];
    if (strcmp(b.path, r.path) || strcmp(b.hash, r.hash) || b.size != r.size || b.mtime != r.mtime || b.hdr != r.hdr) {
        return false;
    }
    Ent &e = g_ent[i];
    memset(&e.info, 0, sizeof(e.info));
    e.st = (EState)r.st;
    e.full = r.full != 0;
    e.dsize = r.dsize;
    e.dmtime = r.dmtime;
    e.info.large = r.large != 0;
    e.info.origin = r.origin;
    snprintf(e.info.name, sizeof(e.info.name), "%s", r.name);
    snprintf(e.info.shortn, sizeof(e.info.shortn), "%s", r.shortn);
    snprintf(e.info.version, sizeof(e.info.version), "%s", r.version);
    snprintf(e.info.id, sizeof(e.info.id), "%s", r.id);
    e.info.contract = r.contract;
    g_pend[i] = 3;
    return true;
}

void hc_lazy_icon_done(int i)
{
    if (i >= 0 && i < BOOT_MAX) {
        g_pend[i] = 0;
    }
}
