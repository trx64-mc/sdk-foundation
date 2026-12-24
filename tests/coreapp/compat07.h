// Compiled in front of every unit of a core (tests/coreapp/run.sh, units run with CORE_TESTS or CA_APP set). A core's test written for SDK 0.7 relies on headers that came with
// engines.h, descrec.h and boot.h until the base was split into blocks (SDK 0.8.0), and on the name HOSTSHARE_CFG_PATH. They are given here, for tests alone: an application's own
// source includes what it uses, because the build reads its includes to choose the blocks.
#ifndef TESTS_COREAPP_COMPAT07_H
#define TESTS_COREAPP_COMPAT07_H
#ifdef __cplusplus
#include "engines.h"
#include "winslot.h"
#include "sectors.h"
#include "romset.h"
#include "rawkeys.h"
#include "writeback.h"
#include "hotkeys.h"
#include "romfind.h"
#include "bootroms.h"
#include "mediamounts.h"
#include "configlist.h"
#include "libtab.h"
#include "padkeys_api.h"
#include "restx.h"
#include "setloc.h"
#ifndef HOSTSHARE_CFG_PATH
#define HOSTSHARE_CFG_PATH setloc_cpath(SETF_HOST_CFG)     // the host's settings file, wherever the settings live
#endif
#endif
#endif
