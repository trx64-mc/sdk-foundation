// T352: the Os of a hosted system (Linux, macOS): pthreads. For the tests and the container runs; the board's is netshare_board.cc.
#ifndef NETSHARE_POSIX_H
#define NETSHARE_POSIX_H
#include "netshare.h"
namespace netshare {
Os *posix_os();
}
#endif
