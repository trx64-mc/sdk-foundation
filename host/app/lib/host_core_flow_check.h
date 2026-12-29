// T372 (#380): SHIFT R in the boot menu: what R does for one entry (host_core_flow_fileops.h hc_fo_recheck), for all that are not green (hc_est), as one job with a bar; at the end a page
// says how many are ready and names the others with the reason. The menu is written once, at the end, and only when an entry changed. No LVGL, no FreeRTOS.
#ifndef HOST_HOSTCORE_FLOW_CHECK_H
#define HOST_HOSTCORE_FLOW_CHECK_H

#include "host_core_flow_fileops.h"

class HcJob;
HcJob *hc_checkall_job(const HcFoEnv &e);

// A page of lines longer than HcPage holds: the window is `rows` lines from `first`; UP / DOWN move it by one line, + / - and PGDN / PGUP by a page (the list keys of the menus).
struct HcLines {
    enum { MAX = 320, ROWS = 7 };
    char t[MAX][124];
    uint8_t tone[MAX];
    int n, first;
    void clear(void) { n = first = 0; }
    void add(int tone, const char *text);                    // past MAX the last line says that there are more
    void draw(const HcFlowEnv &e, int border, const char *title, const char *keys, const char *yes = "");   // the window, the position in the line below the title's rows, the keys in the footer
    bool key(int k);                                         // true when the window's key was taken: draw again
};

#endif
