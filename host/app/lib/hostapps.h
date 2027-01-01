// T324: the host runs `.u2a` applications with the base's own loader, index and application host (coreapp/src/libload, appindex, apphost), on the host's context hostops_ctx().
// Here is what the host adds: its empty descriptor, what the File Browser offers on a file, the pages of an application's questions, the keys of an application's
// screens (the base's ui.cc draws them, hostui.cc) and the rows of the page Apps (hc_apps_list, host_core_rows.h; hostui.cc draws it as a host page). Portable (no LVGL, no FreeRTOS):
// the machine is the environment's (hostapps_board.cc, or a test's). Every call on the UI task.
#ifndef HOST_HOSTAPPS_H
#define HOST_HOSTAPPS_H

#include "apphost.h"
#include "host_core_flow.h"

enum { HAPP_START = 1, HAPP_INSTALL };      // the host's own action on a file, offered before the applications' (.cor / .cfw / .ue2, .txu)

struct HostAppsEnv {
    CoreFs *fs;
    LibHost *lh;
    OsPort *os;
    CoreIo *io;                                                  // the clock
    const SvcNet *net;
    int (*flash_read)(uint32_t addr, void *buf, int len);
    void (*handover)(void);
    void (*note)(const char *text, bool bad);                    // the screen's note line
    void (*ended)(const char *file);                             // an application ended or did not open; file: what it was opened with, "" none
    void (*host_action)(const char *path, int what);             // HAPP_*: the person chose the host's own action
    void (*log)(const char *line);
    void (*text_screen)(bool on);                                // T324 D8: an application's text screen came or went (the keyboard's CTRL alone)
    class LocalSvc *local;                                       // T324 D10: what api->svc calls; null: it answers "not there"
};

void hostapps_init(const HostAppsEnv &env);
void hostapps_reset(void);                                       // the end of a test
bool hostapps_ready(void);
AppHost *hostapps_apphost(void);
LibLoader *hostapps_loader(void);

// One pass of the host's loop; may_open: a request to open may be taken up now (no job of the host's own runs). True: something changed.
bool hostapps_service(bool may_open);

// RETURN on a file in the File Browser: a .u2a starts, one action runs, several are asked for. False: nothing here takes it (RETURN does nothing, as before).
bool hostapps_browse(const char *path);
bool hostapps_rescan(void);                                      // the apps folders are looked at again (the loop's status pass); true: they changed since the page Apps last drew them

// T324 D7: the open application's screens, which have the picture and the keys, else null. The caller draws them with ui_menu_render.
MenuCtl *hostapps_screen(void);
void hostapps_open_page(void);                                   // F6: the folders are read for the page Apps
uint32_t hostapps_rev(void);                                     // counts the scans of the apps folders: a client's list is read again when it changes
// T324 D16: 0 no page Apps, 1 there is one (an application asks for it), 3 an application's screens are up
int hostapps_state(void);

// The page that is up (a question of the application, its progress bar or the question which action): false when there is none (also while the application has screens:
// its dialogs are drawn on them, ui_dialog_render). The page is zeroed first, so two
// calls that draw the same give the same bytes. A text question and the pickers are answered with a text by a client (hostapps_answer).
bool hostapps_page(HcPage *pg);
bool hostapps_key(int k);                                        // true: the key was the page's
bool hostapps_answer(const char *text, char *why, int n);        // a client's text or path; null: cancel

// T324 D6, before a core is started: false with the sentence while the application may be writing; else it is closed (4 s at most) and true.
bool hostapps_leave(char *why, int n);

#endif
