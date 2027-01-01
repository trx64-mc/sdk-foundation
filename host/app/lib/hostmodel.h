// What the declaration (hostdecl.h) and the domain (hostdomain.h) see of the host application (T192.1 MVP, T192 D21): a few accessors and one way to act.
// hostui.cc implements it over its own state (UiModel at the end of that file); a bench implements it over a fake. Pure C++11: no LVGL, no FreeRTOS.
//
// Everything the menu does is reachable through `key` (the board's own key path, on_key) and through the named fields (settings_change and the WiFi page);
// the model adds no behaviour of its own, except the arm of a destructive row action (arm / confirm / disarm below): there the screen owns the state between the two keys.
#ifndef HOST_HOSTMODEL_H
#define HOST_HOSTMODEL_H

#include <stdint.h>

enum HView { HVW_MENU = 0, HVW_BROWSE, HVW_DOWNLOAD, HVW_EDIT, HVW_SET, HVW_COLORS, HVW_APPS, HVW_N };   // the rail's order (T328 D1): F1, F3, F5, F7, F8
enum HMode { HMODE_NORMAL = 0, HMODE_PICK, HMODE_INSPECT };

// One row of a list source ("entry": the boot menu entries, "file": the File Browser's directory listing).
struct HRow {
    char ident[96];                       // what the row IS: the id is made from it
    char title[120], sub[140], badge[28], value[40];      // title: a line of the Cores and ROMs page (HC_CM_LINE) whole
    char ver[24];                         // T209 D16: an entry's version as the menu shows it (no leading v), "" while unknown
    bool dir, def, startable, enabled, marked;
    int configs;                          // T198 S13: an entry's configs (0 = none)
};

// One named field: a row of the settings page, of the WiFi page, or a line of the network page.
struct HField {
    char value[96];
    char help[240];
    bool enabled;                         // false: the row is greyed (it does nothing now)
    bool visible;                         // false: the page does not show it now
    bool on;                              // a toggle's state
};

// The destructive row actions whose keys are "key, same key" (entry.remove DEL DEL, browse.delete DEL DEL, wifi.forget F F): the screen owns the arm between the two
// keys (T192 D21). The API asks the screen to arm, and later to confirm or to drop the arm by the token the arm returned.
enum HArmAct { HARM_NONE = 0, HARM_ENTRY_REMOVE, HARM_FILE_DELETE, HARM_WIFI_FORGET };
enum HArmR { HARM_ARMED = 0, HARM_REFUSED, HARM_BUSY };
// How an arm ended on the screen's own account (hostapi_arm_end): the confirming key, another key at the board, or anything else (a page change, a reload, a remote key).
enum HArmEnd { HARM_END_YES = 1, HARM_END_NO, HARM_END_GONE };

// T360 D13: an overlay of the board that is not a page of the declaration (the search, the setup wizard, the picture question, the colour test), in ONE generic form: what the
// board draws, as data. The web page draws every one the same way; every row and key on it is the board's own key.
#define HOST_OVL_ROWS 12
struct HostOverlayRow {
    char name[72];
    char value[72];
    bool focused;
    bool enabled;
    bool heading;                         // a group heading: no value, the cursor never stands on it
    uint8_t act;                          // what the row takes: 0 nothing of its own, 1 LEFT/RIGHT step its value, 2 RETURN acts (go there, change a text, choose)
    char tag[16];                         // "saved", "default", "locked" (the settings overlay); "" for the other kinds
};
struct HostOverlay {
    char kind[12];                        // "search", "wizard", "picture", "colors", "picmodes", "settings"
    char title[80];
    char sub[96];                         // the line under the title (a path, a note)
    bool text;                            // a text field: the search query
    bool coach;                           // a step of a tour: the view behind it takes the keys
    char typed[48];
    int masked;                           // a password field: only the number of characters (never the characters)
    char lines[560];                      // the text of the page, '\n' between lines
    int nrows;
    HostOverlayRow row[HOST_OVL_ROWS];
    int first, total;                     // the window of the list
    char msg[200];                        // the board's message line under the list ("" none)
    int tone;                             // HcTone of msg (host_core_flow.h): 0 none, 2 muted, 3 ok, 4 warn, 5 bad
    char footer[200];                     // the board's key line
};

class HostModel {
public:
    virtual ~HostModel() { }
    virtual int view() = 0;               // HView
    virtual int mode() = 0;               // HMode: the browser's
    virtual bool wifi_page() = 0;         // the WiFi page is up over the settings
    virtual bool cores_page() = 0;        // the page "Cores and ROMs" is up over the settings
    virtual bool eth_page() { return false; }   // T328 D13: the Ethernet page is up over the settings
    virtual int set_tab() { return 0; }   // T328 D4: F8's tab, 0..3
    virtual bool picture_pending() = 0;   // a picture change waits for a key (Confirm time, T395)
    virtual bool dl_reading() { return false; }   // T239.4.2 D10: F5's read task is inside the registry client; nothing of a remote client reaches the app until it ends
    virtual bool find_open() { return false; }
    virtual bool overlay_open() { return find_open(); }                   // cheap: an overlay of the generic kind is up (it owns every key)
    virtual bool overlay(HostOverlay *o) { (void)o; return false; }   // the board shows an overlay of the generic kind now (HostOverlay)   // T192.4: the search overlay owns every key
    // The board's key path: the key is queued and handled by on_key in the next pass. Returns false when the queue is full.
    virtual bool key(int k) = 0;
    // List sources
    virtual int rows(const char *src) = 0;
    virtual bool row(const char *src, int i, HRow *r) = 0;
    virtual int cursor(const char *src) = 0;
    virtual void focus(const char *src, int i) = 0;
    // Named fields
    virtual bool field(const char *key, HField *f) = 0;
    virtual void field_focus(const char *key) = 0;
    // A value of the field set by name ("on", "off", "5", "720p", an address). 0 taken, else the reason in `why`.
    virtual int field_set(const char *key, const char *value, char *why, int n) = 0;
    // The same as the key the row takes: dir -1 LEFT, +1 RIGHT or RETURN, 2 RETURN (an action row of F8 tab 3 takes only this: T327 Q7). Runs settings_change for the settings page, the WiFi page's own handler for its rows.
    virtual int field_step(const char *key, int dir, char *why, int n) = 0;
    // Named texts: "path" (browser), "title", "crumb", "footer", "note" (the line at the bottom), "detail" (the right panel of the browser).
    virtual bool text(const char *what, char *out, int n) = 0;
    // The browser opens a folder (an absolute path of the host's file system view). 0 taken.
    virtual int browse_goto(const char *path, char *why, int n) = 0;
    // Arms `act` on row `row` of its list (the row's `ident` is checked, the list may have moved): the same code as the first local key, after the switch to the action's view.
    // The view is not left when the user is in a modal state or a typed entry. HARM_ARMED: *token names this arm. HARM_REFUSED: the screen's own words in `why` (what its
    // note says when the key bails). HARM_BUSY: not now, `why` says what holds the keys.
    virtual int arm(int act, int row, const char *ident, uint32_t *token, char *why, int n) = 0;
    // The question of the screen's own for this arm, when the declared one does not say what happens (T393: a list of marks, a folder with everything in it); false: the declared one.
    virtual bool arm_question(int act, int row, char *out, int n) { (void)act; (void)row; (void)out; (void)n; return false; }
    // The armed action runs, only while the screen is still armed with that token. False (reason in `why`): it is not armed any more, or the action cannot run now.
    virtual bool confirm(uint32_t token, char *why, int n) = 0;
    // The arm goes away (and its note), only while the screen is still armed with that token.
    virtual void disarm(uint32_t token) = 0;
    virtual bool armed(uint32_t token) = 0;
    // The screen's own arm (the board's first DEL / F): its token (0 = none), its note in `note`, its confirming key (HArmAct) in `*act`. The service shows it as a question both sides answer.
    virtual uint32_t arm_open(char *note, int n, int *act) { (void)note; (void)n; (void)act; return 0; }
};

#endif
