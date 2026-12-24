// netdrives.u2a (T352 D1): lwIP's socket functions by their own names, as thin calls into the host's table. lwIP's headers (the same ones the host is built with) define the
// structures and the macros that turn socket() into lwip_socket(); libsmb2 (compat.h PICO_PLATFORM) and ns_sock.cc call these. errno is the host task's own (ndlibc.cc __errno).
#include "netlib.h"
#include "lwip/sockets.h"
#include "lwip/netdb.h"
#include <errno.h>

extern const NdHost *g_nd_host;

// The library's errno is the host task's (ndlibc.cc __errno): lwIP set it there already.
template <typename T> static inline T fin(T r) { return r; }

extern "C" {

int lwip_socket(int domain, int type, int protocol) { return fin(g_nd_host->s_socket(domain, type, protocol)); }
int lwip_connect(int s, const struct sockaddr *name, socklen_t namelen) { return fin(g_nd_host->s_connect(s, name, (uint32_t)namelen)); }
int lwip_bind(int s, const struct sockaddr *name, socklen_t namelen) { return fin(g_nd_host->s_bind(s, name, (uint32_t)namelen)); }
ssize_t lwip_send(int s, const void *dataptr, size_t size, int flags) { return fin(g_nd_host->s_send(s, dataptr, size, flags)); }
ssize_t lwip_recv(int s, void *mem, size_t len, int flags) { return fin(g_nd_host->s_recv(s, mem, len, flags)); }
int lwip_select(int maxfdp1, fd_set *readset, fd_set *writeset, fd_set *exceptset, struct timeval *timeout)
{
    return fin(g_nd_host->s_select(maxfdp1, readset, writeset, exceptset, timeout));
}
int lwip_close(int s) { return fin(g_nd_host->s_close(s)); }
int lwip_shutdown(int s, int how) { return fin(g_nd_host->s_shutdown(s, how)); }
int lwip_fcntl(int s, int cmd, int val) { return fin(g_nd_host->s_fcntl(s, cmd, val)); }
int lwip_ioctl(int s, long cmd, void *argp) { return fin(g_nd_host->s_ioctl(s, cmd, argp)); }
int lwip_setsockopt(int s, int level, int optname, const void *optval, socklen_t optlen)
{
    return fin(g_nd_host->s_setsockopt(s, level, optname, optval, (uint32_t)optlen));
}
int lwip_getsockopt(int s, int level, int optname, void *optval, socklen_t *optlen)
{
    uint32_t l = optlen ? (uint32_t)*optlen : 0;
    int r = fin(g_nd_host->s_getsockopt(s, level, optname, optval, &l));
    if (optlen) {
        *optlen = (socklen_t)l;
    }
    return r;
}
int lwip_getaddrinfo(const char *nodename, const char *servname, const struct addrinfo *hints, struct addrinfo **res)
{
    return g_nd_host->s_getaddrinfo(nodename, servname, hints, (void **)res);
}
void lwip_freeaddrinfo(struct addrinfo *ai) { g_nd_host->s_freeaddrinfo(ai); }

}  // extern "C"
