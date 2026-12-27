// T373 (#516): F8, Cores and ROMs, "Import ROMs from a folder", as one job: the folder is searched, a list says which core gets what and what is still missing, RETURN copies,
// the result is the same list. The sorting is romimport.cc's. No LVGL, no FreeRTOS.
#ifndef HOST_HOSTCORE_FLOW_ROMS_H
#define HOST_HOSTCORE_FLOW_ROMS_H

#include "host_core_flow_fileops.h"
#include "romimport.h"

class HcJob;
// `cm`: the cores (coretable.h host_cores()); `folder`: what is searched; `drop`: the folder was filled by the page and is removed at the end.
HcJob *hc_roms_job(const HcFoEnv &e, CmFs &cm, const char *folder, bool drop);

#endif
