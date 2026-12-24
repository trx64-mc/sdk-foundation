// T352: the few socket calls the NFS client needs, with a deadline on each. BSD sockets: Linux, macOS and lwIP (the board) share them.
#ifndef NS_SOCK_H
#define NS_SOCK_H
#include "netshare.h"
namespace netshare {
// The board's network state (an interface with an address); null on a hosted system = always up.
typedef bool (*NetUpFn)(void);
void set_net_up(NetUpFn f);
// A TCP connection to host:port in at most ms. priv: the local port is below 1024 (a NAS that exports "secure" insists on it). 
Status ns_dial(const char *host, uint16_t port, uint32_t ms, bool priv, int *fd);
Status ns_send_all(int fd, const void *buf, size_t n, uint32_t deadline_ms);
// exactly n bytes, or ST_TIMEOUT / ST_IO (closed)
Status ns_recv_all(int fd, void *buf, size_t n, uint32_t deadline_ms);
void ns_close(int fd);
uint32_t ns_now_ms();
bool ns_wait_up(uint32_t ms);                     // the network has an address (waits for one up to ms)
}
#endif
