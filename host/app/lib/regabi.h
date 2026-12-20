// T239.4.2 D9: the stamp of the boundary between the host application and registry.u2a. The first 32 bits of the SHA-256 of the code of regapp.h and of every
// header it includes from this tree, as tests/hostapp/regabi.py makes it; run_regload.sh is red until it is the value here, so a change of a boundary header
// changes the stamp. RegHost and RegApp (regapp.h) carry it; the host refuses an app of another stamp, the app a host of another (both: F5's self-repair).
#ifndef HOST_REGABI_H
#define HOST_REGABI_H

#define REGAPP_ABI 0x9f5987acu

#endif
