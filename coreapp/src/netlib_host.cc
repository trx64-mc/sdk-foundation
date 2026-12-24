// T352 D1: the NdHost table (netlib.h) over the base's own heap, clock, random generator and lwIP's sockets.
#include "netlib_host.h"
#include "FreeRTOS.h"
#include "task.h"
#include "lwip/sockets.h"
#include "lwip/netdb.h"
#include "lwip/netif.h"
#include <errno.h>
#include <stdio.h>
#include <string.h>

// the host's true random generator: absent in a core application
extern bool trng_ok(void) __attribute__((weak));
extern int trng_read(uint8_t *buf, size_t n) __attribute__((weak));

namespace netshare {
namespace {

void *h_alloc(size_t n) { return pvPortMalloc(n ? n : 1); }
void h_free(void *p) { vPortFree(p); }
uint32_t h_now(void) { return (uint32_t)xTaskGetTickCount() * portTICK_PERIOD_MS; }
uint32_t h_utc(void) { return 1767225600u + h_now() / 1000u; }
bool h_up(void) { return netif_default && netif_is_up(netif_default) && !ip4_addr_isany_val(*netif_ip4_addr(netif_default)); }
void h_random(void *buf, size_t n)
{
    uint8_t *p = (uint8_t *)buf;
    if (trng_ok && trng_read && trng_ok() && trng_read(p, n) == (int)n) {
        return;
    }
    static uint32_t s;
    for (size_t i = 0; i < n; i++) {
        s = s * 1664525u + 1013904223u + h_now() + (uint32_t)i;
        p[i] = (uint8_t)(s >> 16);
    }
}
int h_socket(int d, int t, int p) { return lwip_socket(d, t, p); }
int h_connect(int s, const void *a, uint32_t l) { return lwip_connect(s, (const struct sockaddr *)a, l); }
int h_bind(int s, const void *a, uint32_t l) { return lwip_bind(s, (const struct sockaddr *)a, l); }
int h_send(int s, const void *b, size_t n, int f) { return lwip_send(s, b, n, f); }
int h_recv(int s, void *b, size_t n, int f) { return lwip_recv(s, b, n, f); }
int h_select(int m, void *r, void *w, void *e, void *tv) { return lwip_select(m, (fd_set *)r, (fd_set *)w, (fd_set *)e, (struct timeval *)tv); }
int h_close(int s) { return lwip_close(s); }
int h_shutdown(int s, int how) { return lwip_shutdown(s, how); }
int h_fcntl(int s, int c, int v) { return lwip_fcntl(s, c, v); }
int h_ioctl(int s, long c, void *a) { return lwip_ioctl(s, (long)c, a); }
int h_setsockopt(int s, int l, int o, const void *v, uint32_t n) { return lwip_setsockopt(s, l, o, v, n); }
int h_getsockopt(int s, int l, int o, void *v, uint32_t *n) { socklen_t k = (socklen_t)*n; int r = lwip_getsockopt(s, l, o, v, &k); *n = k; return r; }
int h_getaddrinfo(const char *n, const char *sv, const void *h, void **res) { return lwip_getaddrinfo(n, sv, (const struct addrinfo *)h, (struct addrinfo **)res); }
void h_freeaddrinfo(void *res) { lwip_freeaddrinfo((struct addrinfo *)res); }
int *h_errno_ptr(void) { return &errno; }

void h_attach(const NdApp *a) { netlib_attach(a); }
void h_log(const char *l) { char t[101]; snprintf(t, sizeof(t), "%s", l); printf("[NET] lib: %s\n", t); }       // by hand: the board's printf knows no string precision

const NdHost g_host = { sizeof(NdHost), NDAPP_ABI, h_alloc, h_free, vsnprintf, h_now, h_utc, h_up, h_random, h_socket, h_connect, h_bind, h_send, h_recv,
                        h_select, h_close, h_shutdown, h_fcntl, h_ioctl, h_setsockopt, h_getsockopt, h_getaddrinfo, h_freeaddrinfo, h_errno_ptr, h_attach, h_log };


}   // namespace

const NdHost *netlib_host_table() { return &g_host; }

}   // namespace netshare
