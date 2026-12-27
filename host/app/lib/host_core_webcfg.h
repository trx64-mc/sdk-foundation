// T360 E: the page's named configs and the settings editor of a core, on the UI task (hostdomain.h HostWebModel). The configs are the files of host_core_cfgov.h
// (<core folder>/configs/<name>.cfg); the settings are the rows of the core's own description record (host_core_webcset.h). Generic: nothing names a core.
#ifndef HOST_HOSTCORE_WEBCFG_H
#define HOST_HOSTCORE_WEBCFG_H

#include <stdint.h>

enum { HWC_CREATE = 1, HWC_RENAME, HWC_DELETE, HWC_AUTO, HWC_SET, HWC_EDIT, HWC_EDITTEXT };

// The changes (the answer is a status: 0 done, else 400 a bad value, 403 refused, 404 gone, 409 clash or limit, 413 no room, 500 not written; *why says why):
// HWC_CREATE a = new name, b = the config to copy ("" the saved settings of the core); HWC_RENAME a = name, b = new name; HWC_DELETE a = name (the page asked first); HWC_AUTO a = name
// ("" none; the entry at `entry` of the boot menu); HWC_SET a = key, b = value, c = the config ("" the saved settings); HWC_EDIT opens the settings overlay (a = the core's name, c = the config); HWC_EDITTEXT a = the text of the row the overlay is on.
int hc_web_cfg_op(int op, const char *cor_path, int entry, const char *a, const char *b, const char *c, const char **why);

void hc_web_cfg_settle(const char *cor_path);   // the core's own settings file, before the core starts: what a power cut left of a change is put right (cfgswap.h)
void hc_web_cfg_back(void);                     // the settings overlay closed: the config list it was opened from (if any) comes back

#include "host_core_setov.h"

#endif
