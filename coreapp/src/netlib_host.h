// T352 D1: the NdHost table of the base (netlib_host.cc), kept out of netlib_board.cc because lwIP's headers define socket names as macros.
#ifndef NETLIB_HOST_H
#define NETLIB_HOST_H
#include "netlib.h"
namespace netshare {
const NdHost *netlib_host_table();
void netlib_attach(const NdApp *a);      // netlib_board.cc
}
#endif
