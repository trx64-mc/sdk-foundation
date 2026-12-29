// T358 D9, D14, D16 (#423): F8 "MultiCore folder" as one job: what is to move, where to, the question, the bar, the end, the old copy, the restart. The same job names a folder that is there already
// (F3, H "Use as MultiCore folder"). The work is mcmove.cc's. No LVGL, no FreeRTOS.
#ifndef HOST_HOSTCORE_FLOW_MOVE_H
#define HOST_HOSTCORE_FLOW_MOVE_H

#include "host_core_flow_fileops.h"
#include "host_core_flow_wifi.h"

class HcJob;
struct McEnv;
struct HcMoveOffer;
void hc_move_env(McEnv *e);                                              // the board's file system, volumes and pointer; the caller adds the buffer
// `arg`: "" the overlay; "settings" the settings into the MultiCore folder, asked already (host_core_wiz.h, D19), "settings+" with the word that settings there are replaced; "to:<path>" everything to that folder (picked in the File Browser); "use:<path>" that folder is MultiCore's. `we`: the pick list's panel.
struct HcMoveGate {
    bool (*uploads_stop)(void);                                     // no upload of the web page any more; false: one did not end
    void (*uploads_go)(void);
    bool (*hold)(const char *const *paths, int n);                  // hostfs_hold
    void (*decided)(void);                                          // the person moves the settings: D19's question is answered (written before the copy, so the copy has it, too)
};
HcJob *hc_move_job(const HcFoEnv &fe, const HcWifiEnv &we, const HcMoveGate &gate, const char *arg);
// T382: the settings of another stock firmware into the one the config overlay is open for: the list of the others (the same panel), the question, the copy. The overlay stays open under it
// and says the result; the screen draws it again when the job is gone.
HcJob *hc_take_job(const HcFlowEnv &env, const HcWifiEnv &we);
bool hc_move_wants_folder(HcJob *j);                                     // the job ended because the person picks the folder in the File Browser
// D19: would the move of the settings into the MultiCore folder be accepted now, and where to. Looks at the media (the names of the cores folders, the settings' sizes, the free space); writes nothing.
bool hc_move_offer(HcMoveOffer *o);
// The row of F8: "SD, settings in the flash"
void hc_move_row(char *out, int n);

#endif
