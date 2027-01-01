// T414: what the search before a start (romimport.h ri_start, host_core.h HcPlatform::roms) says.
#ifndef HOST_ROMSTART_H
#define HOST_ROMSTART_H

enum { RI_GO = 0, RI_STOPPED, RI_FAILED };      // RI_GO: start (with or without the ROMs), RI_STOPPED: the person stopped, RI_FAILED: a copy failed, *why says it

#endif
