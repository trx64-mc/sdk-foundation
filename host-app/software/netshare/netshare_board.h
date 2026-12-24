// T352: the Os of the board: FreeRTOS tasks, mutexes and counting semaphores for the conditions. The core of the drive (netshare.cc) knows nothing else.
#ifndef NETSHARE_BOARD_H
#define NETSHARE_BOARD_H
#include "netshare.h"
namespace netshare {
Os *board_os();
}
#endif
