#include "ns_sock.h"
#include <string.h>
#include <stdio.h>
#include <errno.h>
#include <stdlib.h>

// Two ports of the same code: BSD sockets (Linux and macOS, the tests) and lwIP's sockets (the board, -DNS_LWIP). lwIP is built without the POSIX names
// (LWIP_POSIX_SOCKETS_IO_NAMES 0: no close(), no fcntl()), so the board's names are spelled out.
// NS_LIB is the build inside netdrives.u2a (T352 D1): lwIP's headers, but the clock and "the network is up" come from the host's table (ndapp.cc), and the socket calls
// are the library's own definitions of lwIP's names, which call the host's.
#if defined(RISCV) && !defined(NS_LWIP) && !defined(NS_LIB)
#define NS_LWIP 1
#endif
#ifdef NS_LIB
#define NS_LWIP 1
extern "C" uint32_t nd_now_ms(void);
extern "C" bool nd_net_up(void);
#endif
#ifdef NS_LWIP
#include "lwip/sockets.h"
#include "lwip/netdb.h"
#ifndef NS_LIB
#include "lwip/netif.h"
#include "FreeRTOS.h"
#include "task.h"
#endif
#define NS_SELECT lwip_select
#define NS_CLOSE lwip_close
#define NS_FCNTL lwip_fcntl
#define NS_GETADDRINFO lwip_getaddrinfo
#define NS_FREEADDRINFO lwip_freeaddrinfo
#else
#include <unistd.h>
#include <fcntl.h>
#include <time.h>
#include <sys/types.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <arpa/inet.h>
#include <netdb.h>
#define NS_SELECT select
#define NS_CLOSE close
#define NS_FCNTL fcntl
#define NS_GETADDRINFO getaddrinfo
#define NS_FREEADDRINFO freeaddrinfo
#endif

namespace netshare {

#ifdef NS_LIB
static bool lwip_up(void) { return nd_net_up(); }
static NetUpFn g_up = lwip_up;
#elif defined(NS_LWIP)
static bool lwip_up(void);
static NetUpFn g_up = lwip_up;
#else
static NetUpFn g_up;
#endif
void set_net_up(NetUpFn f) { g_up = f; }

uint32_t ns_now_ms()
{
#ifdef NS_LIB
    return nd_now_ms();
#elif defined(NS_LWIP)
    return (uint32_t)xTaskGetTickCount() * portTICK_PERIOD_MS;
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)(ts.tv_sec * 1000u + ts.tv_nsec / 1000000u);
#endif
}

#if defined(NS_LWIP) && !defined(NS_LIB)
// the default interface has an address: the cable is in and DHCP (or the fixed address) is done
static bool lwip_up(void)
{
    return netif_default && netif_is_up(netif_default) && !ip4_addr_isany_val(*netif_ip4_addr(netif_default));
}
#endif

static bool wait_fd(int fd, bool wr, uint32_t deadline)
{
    for (;;) {
        int32_t left = (int32_t)(deadline - ns_now_ms());
        if (left <= 0) {
            return false;
        }
        fd_set s;
        FD_ZERO(&s);
        FD_SET(fd, &s);
        struct timeval tv = { left / 1000, (left % 1000) * 1000 };
        int r = NS_SELECT(fd + 1, wr ? 0 : &s, wr ? &s : 0, 0, &tv);
        if (r > 0) {
            return true;
        }
        if (r < 0 && errno != EINTR) {
            return true;        // let the call report it
        }
    }
}

// An address can still be on its way (a core application that has just started asks its DHCP server now): wait for it, as long as the connect may take.
bool ns_wait_up(uint32_t ms)
{
    const uint32_t deadline = ns_now_ms() + ms;
    while (g_up && !g_up()) {
        const int32_t left = (int32_t)(deadline - ns_now_ms());
        if (left <= 0) {
            return false;
        }
        struct timeval tv = { 0, (left < 100 ? left : 100) * 1000 };
        NS_SELECT(0, 0, 0, 0, &tv);
    }
    return true;
}

static Status dial_once(const char *host, uint16_t port, uint32_t ms, bool priv, int *out)
{
    *out = -1;
    uint32_t deadline = ns_now_ms() + ms;
    if (!ns_wait_up(ms)) {
        return ST_NO_NETWORK;
    }
    struct addrinfo hints, *res = 0;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    char ps[8];
    snprintf(ps, sizeof(ps), "%u", port);
    if (NS_GETADDRINFO(host, ps, &hints, &res) != 0 || !res) {
        return ST_NO_SERVER;
    }
    Status st = ST_NO_SERVER;
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
        NS_FREEADDRINFO(res);
        return ST_NOMEM;
    }
    if (priv) {
        // a port below 1024: the next free one, so that a connection that is still on its old port (a server that went away, TIME_WAIT) never blocks the next one (the same four numbers
        // are one connection to lwIP: "Server not found" for minutes after a server restart); a system that does not allow it connects from any port
        static uint16_t next = 1023;
        for (int tries = 0; tries < 40; tries++) {
            struct sockaddr_in me;
            memset(&me, 0, sizeof(me));
            me.sin_family = AF_INET;
            me.sin_port = htons(next);
            next = next > 601 ? (uint16_t)(next - 1) : 1023;
            if (bind(fd, (struct sockaddr *)&me, sizeof(me)) == 0) {
                break;
            }
            if (errno == EACCES || errno == EPERM) {
                break;
            }
        }
    }
    int fl = NS_FCNTL(fd, F_GETFL, 0);
    NS_FCNTL(fd, F_SETFL, fl | O_NONBLOCK);
    int one = 1;
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
    int r = connect(fd, res->ai_addr, res->ai_addrlen);
    if (r != 0 && (errno == EINPROGRESS || errno == EWOULDBLOCK)) {
        if (!wait_fd(fd, true, deadline)) {
            st = ST_TIMEOUT;
            r = -1;
        } else {
            int err = 0;
            socklen_t el = sizeof(err);
            getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &el);
            r = err ? -1 : 0;
            if (err == ETIMEDOUT) {
                st = ST_TIMEOUT;
            }
        }
    } else if (r != 0) {
        r = -1;
    }
    NS_FREEADDRINFO(res);
    if (r != 0) {
        NS_CLOSE(fd);
        return st;
    }
    *out = fd;
    return ST_OK;
}

// A server that still holds the connection of a board that restarted answers the first SYN from the same port with a reset: one more try at once, from the next port
// (only when the first failed within a second: a server that does not answer is not asked twice)
Status ns_dial(const char *host, uint16_t port, uint32_t ms, bool priv, int *out)
{
    const uint32_t t0 = ns_now_ms();
    Status st = dial_once(host, port, ms, priv, out);
    if (st == ST_NO_SERVER && ns_now_ms() - t0 < 1000) {
        st = dial_once(host, port, ms, priv, out);
    }
    return st;
}

Status ns_send_all(int fd, const void *buf, size_t n, uint32_t deadline)
{
    const uint8_t *p = (const uint8_t *)buf;
    while (n) {
        ssize_t k = send(fd, p, n, 0);
        if (k > 0) {
            p += k;
            n -= (size_t)k;
            continue;
        }
        if (k < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) {
            if (!wait_fd(fd, true, deadline)) {
                return ST_TIMEOUT;
            }
            continue;
        }
        return ST_IO;
    }
    return ST_OK;
}

Status ns_recv_all(int fd, void *buf, size_t n, uint32_t deadline)
{
    uint8_t *p = (uint8_t *)buf;
    while (n) {
        ssize_t k = recv(fd, p, n, 0);
        if (k > 0) {
            p += k;
            n -= (size_t)k;
            continue;
        }
        if (k == 0) {
            return ST_IO;
        }
        if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) {
            if (!wait_fd(fd, false, deadline)) {
                return ST_TIMEOUT;
            }
            continue;
        }
        return ST_IO;
    }
    return ST_OK;
}

void ns_close(int fd)
{
    if (fd >= 0) {
        NS_CLOSE(fd);
    }
}

}   // namespace netshare
