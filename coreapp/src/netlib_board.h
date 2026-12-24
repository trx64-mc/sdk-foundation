// T352 D1: the base's half of netdrives.u2a (host-app/software/netshare/netlib.h): the library with both back ends of the network drives, on the flash drive beside
// registry.u2a. It is loaded when the first back end is made and given back some seconds after the last one is dropped. The host application and every core application
// link this one file. A missing or damaged library is not an error of its own: the drive that needed it answers with a status (ST_LIB_*) that says what to do.
#ifndef NETLIB_BOARD_H
#define NETLIB_BOARD_H

#include "netshare.h"

namespace netshare {

// A back end for the drive: nothing is loaded until it connects. It takes the library while it is connected (or connecting) and gives it back when it disconnects.
Backend *netlib_backend(const Config &cfg);
void netlib_delete(Backend *b);

// The host application gives the way to write netdrives.u2a again from a .txu on the media (regfix.h); null in a core application. true = a file was written.
void netlib_set_repair(bool (*fn)(void));

// For the log and the tests: bytes of the heap the loaded library holds now (0: not loaded), and how many back ends hold it.
uint32_t netlib_held();
int netlib_uses();

}   // namespace netshare

#endif
