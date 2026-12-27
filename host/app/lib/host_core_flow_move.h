// T358 D9, D14, D16 (#423): F8 "MultiCore folder" as one job: what is to move, where to, the question, the bar, the end, the old copy, the restart. The same job names a folder that is there already
// (F3, H "Use as MultiCore folder"). The work is mcmove.cc's. No LVGL, no FreeRTOS.
#ifndef HOST_HOSTCORE_FLOW_MOVE_H
#define HOST_HOSTCORE_FLOW_MOVE_H

#include "host_core_flow_fileops.h"
#include "host_core_flow_wifi.h"

class HcJob;
struct McEnv;
void hc_move_env(McEnv *e);                                              // the board's file system, volumes and pointer; the caller adds the buffer
// `arg`: "" the overlay; "to:<path>" everything to that folder (picked in the File Browser); "use:<path>" that folder is MultiCore's. `we`: the pick list's panel.
struct HcMoveGate {
    bool (*uploads_stop)(void);                                     // no upload of the web page any more; false: one did not end
    void (*uploads_go)(void);
    bool (*hold)(const char *const *paths, int n);                  // hostfs_hold
};
HcJob *hc_move_job(const HcFoEnv &fe, const HcWifiEnv &we, const HcMoveGate &gate, const char *arg);
bool hc_move_wants_folder(HcJob *j);                                     // the job ended because the person picks the folder in the File Browser
// The row of F8: "SD, settings in the flash"
void hc_move_row(char *out, int n);

#endif
