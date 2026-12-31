// T360 E: the page's named configs and the settings editor of a core, on the UI task (hostdomain.h HostWebModel). The configs are the files of host_core_cfgov.h
// (<core folder>/configs/<name>.cfg); the settings are the rows of the core's own description record (host_core_webcset.h). Generic: nothing names a core.
#ifndef HOST_HOSTCORE_WEBCFG_H
#define HOST_HOSTCORE_WEBCFG_H

#include <stdint.h>

enum { HWC_CREATE = 1, HWC_RENAME, HWC_DELETE, HWC_AUTO, HWC_SET, HWC_EDIT };

// The changes (the answer is a status: 0 done, else 400 a bad value, 403 refused, 404 gone, 409 clash or limit, 413 no room, 500 not written; *why says why):
// HWC_CREATE a = new name, b = the config to copy ("" the saved settings of the core); HWC_RENAME a = name, b = new name; HWC_DELETE a = name (the page asked first); HWC_AUTO a = name
// ("" none; the entry at `entry` of the boot menu); HWC_SET a = key, b = value, c = the config ("" the saved settings); HWC_EDIT opens the settings overlay (a = the core's name, c = the config);
int hc_web_cfg_op(int op, const char *cor_path, int entry, const char *a, const char *b, const char *c, const char **why);

// T389: row `i` of the settings of a core (config "": its saved settings) as JSON {"name","value","choices":[..],"note"}. *n: how many there are. 0 written, else a status with *why; 507: no room.
// Every call opens the files anew; hc_web_cfg_rows keeps them open for a whole page of a list.
struct HcCfgRows { void *d, *v, *rec; int n; const char *ro; };
int hc_web_cfg_rows(const char *cor_path, const char *config, HcCfgRows *r, const char **why);
void hc_web_cfg_rows_end(HcCfgRows *r);
bool hc_web_cfg_put(const HcCfgRows &r, int i, char *out, int cap, int *p);
bool hc_web_cfg_value(const HcCfgRows &r, const char *key, char *out, int cap);      // the value as the two displays show it
void hc_web_cfg_settle(const char *cor_path);   // the core's own settings file, before the core starts: what a power cut left of a change is put right (cfgswap.h)
bool hc_web_cfg_has_settings(const char *cor_path);   // T389 D9: the core file describes settings
void hc_web_cfg_back(void);                     // the settings overlay closed: the config list it was opened from (if any) comes back

#include "host_core_setov.h"

#endif
