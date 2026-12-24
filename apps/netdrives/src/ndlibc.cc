// netdrives.u2a (T352 D1): the C library calls of the NFS client, the SMB back end and libsmb2 that app/sdk/libc.c does not have. The heap, the formatting, the clock and the
// random generator are the host's, through NdHost (netlib.h): no call of the loader's services, so these work on any task the base's Share runs the back end on.
#include "netlib.h"
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>

extern const NdHost *g_nd_host;

namespace {
int lower(int c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }
int digit(int c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'z' ? c - 'a' + 10 : c >= 'A' && c <= 'Z' ? c - 'A' + 10 : 99; }
uint32_t g_rnd;
}  // namespace

extern "C" {

void *malloc(size_t n);
void free(void *p);

int *__errno(void) { return g_nd_host->errno_ptr(); }

// newlib's <ctype.h> macros index this table (its own flags: 01 upper, 02 lower, 04 digit, 010 space, 020 punctuation, 040 control, 0100 hex digit, 0200 blank)
extern const char _ctype_[257];
const char _ctype_[257] = {
    0,
    040, 040, 040, 040, 040, 040, 040, 040, 040, 010 | 040, 010 | 040, 010 | 040, 010 | 040, 010 | 040, 040, 040,
    040, 040, 040, 040, 040, 040, 040, 040, 040, 040, 040, 040, 040, 040, 040, 040,
    010 | 0200, 020, 020, 020, 020, 020, 020, 020, 020, 020, 020, 020, 020, 020, 020, 020,
    04 | 0100, 04 | 0100, 04 | 0100, 04 | 0100, 04 | 0100, 04 | 0100, 04 | 0100, 04 | 0100, 04 | 0100, 04 | 0100, 020, 020, 020, 020, 020, 020,
    020, 01 | 0100, 01 | 0100, 01 | 0100, 01 | 0100, 01 | 0100, 01 | 0100, 01, 01, 01, 01, 01, 01, 01, 01, 01,
    01, 01, 01, 01, 01, 01, 01, 01, 01, 01, 01, 020, 020, 020, 020, 020,
    020, 02 | 0100, 02 | 0100, 02 | 0100, 02 | 0100, 02 | 0100, 02 | 0100, 02, 02, 02, 02, 02, 02, 02, 02, 02,
    02, 02, 02, 02, 02, 02, 02, 02, 02, 02, 02, 020, 020, 020, 020, 040,
};   // 128 .. 255: zero

// lwIP's byte order functions (its htons() is a macro for these)
uint16_t lwip_htons(uint16_t x) { return (uint16_t)((x << 8) | (x >> 8)); }
uint16_t lwip_ntohs(uint16_t x) { return lwip_htons(x); }
uint32_t lwip_htonl(uint32_t x) { return (x >> 24) | ((x >> 8) & 0xFF00u) | ((x << 8) & 0xFF0000u) | (x << 24); }
uint32_t lwip_ntohl(uint32_t x) { return lwip_htonl(x); }

// the POSIX names libsmb2 calls: lwIP is built without them (LWIP_POSIX_SOCKETS_IO_NAMES 0)
int lwip_close(int s);
int lwip_fcntl(int s, int cmd, int val);
long lwip_recv(int s, void *mem, size_t len, int flags);
long lwip_send(int s, const void *dataptr, size_t size, int flags);
int close(int s) { return lwip_close(s); }
// newlib's O_NONBLOCK is 0x4000, lwIP's is 1 (its own header defines it only when none is there): passed on as it came, lwIP would not see the flag, the socket would stay
// blocking, and libsmb2's read loop (it reads until EAGAIN) would wait for ever on the first PDU after the last one it needed (measured in ue2emu, T352 first contact).
int fcntl(int s, int cmd, ...)
{
    va_list ap;
    va_start(ap, cmd);
    int v = va_arg(ap, int);
    va_end(ap);
    if (cmd == 4) {                                  // F_SETFL
        return lwip_fcntl(s, cmd, (v & 0x4000) ? 1 : 0);
    }
    int r = lwip_fcntl(s, cmd, v);
    return (cmd == 3 && r > 0 && (r & 1)) ? ((r & ~1) | 0x4000) : r;   // F_GETFL
}

struct nd_iovec {
    void *iov_base;
    size_t iov_len;
};
long readv(int s, const struct nd_iovec *iov, int n)
{
    long total = 0;
    for (int i = 0; i < n; i++) {
        if (!iov[i].iov_len) {
            continue;
        }
        long r = lwip_recv(s, iov[i].iov_base, iov[i].iov_len, 0);
        if (r < 0) {
            return total ? total : r;
        }
        total += r;
        if ((size_t)r < iov[i].iov_len) {
            break;
        }
    }
    return total;
}
long writev(int s, const struct nd_iovec *iov, int n)
{
    long total = 0;
    for (int i = 0; i < n; i++) {
        if (!iov[i].iov_len) {
            continue;
        }
        long r = lwip_send(s, iov[i].iov_base, iov[i].iov_len, 0);
        if (r < 0) {
            return total ? total : r;
        }
        total += r;
        if ((size_t)r < iov[i].iov_len) {
            break;
        }
    }
    return total;
}

// the password-from-file and environment paths of libsmb2, and the error texts: nothing of the machine is read, nothing is printed
char *getenv(const char *name) { (void)name; return 0; }
void *fopen(const char *p, const char *m) { (void)p; (void)m; return 0; }
char *fgets(char *s, int n, void *f) { (void)s; (void)n; (void)f; return 0; }
int fclose(void *f) { (void)f; return -1; }
char *strerror(int e) { (void)e; return (char *)"error"; }
// The board's vsnprintf (system/small_printf.cc) is not C99: it counts what it wrote, at most size - 1, and size 0 writes nothing and answers 0. So the length cannot be asked
// for first (measured in ue2emu: libsmb2's "\\\\server\\share" came out empty and the server answered STATUS_INVALID_PARAMETER); the text is formatted into a block that grows
// until it fits (a full block shows as a count of size - 1).
int asprintf(char **out, const char *fmt, ...)
{
    *out = 0;
    for (size_t cap = 256; cap <= 8192; cap *= 2) {
        char *p = (char *)malloc(cap);
        if (!p) {
            return -1;
        }
        va_list ap;
        va_start(ap, fmt);
        int n = g_nd_host->vsnprintf(p, cap, fmt, ap);
        va_end(ap);
        if (n >= 0 && (size_t)n < cap - 1) {
            *out = p;
            return n;
        }
        free(p);
    }
    return -1;
}

// every block carries its size in front (16 bytes keep the heap's alignment): realloc and calloc need it, the host's heap does not tell
void *malloc(size_t n)
{
    if (n > 0x7FFFFFF0u) {          // n + 16 would wrap on 32 bits and hand out a block that is smaller than asked
        return 0;
    }
    uint8_t *p = (uint8_t *)g_nd_host->mem_alloc(n + 16);
    if (!p) {
        return 0;
    }
    *(size_t *)p = n;
    return p + 16;
}
void free(void *p) { if (p) g_nd_host->mem_free((uint8_t *)p - 16); }
void *realloc(void *p, size_t n)
{
    if (!p) {
        return malloc(n);
    }
    size_t old = *(size_t *)((uint8_t *)p - 16);
    void *q = malloc(n);
    if (q) {
        const uint8_t *s = (const uint8_t *)p;
        uint8_t *d = (uint8_t *)q;
        for (size_t i = 0; i < (old < n ? old : n); i++) {
            d[i] = s[i];
        }
        free(p);
    }
    return q;
}

void *calloc(size_t n, size_t k)
{
    if (k && n > 0xFFFFFFFFu / k) {
        return 0;
    }
    uint8_t *p = (uint8_t *)malloc(n * k);
    for (size_t i = 0; p && i < n * k; i++) {
        p[i] = 0;
    }
    return p;
}

int vsnprintf(char *buf, size_t n, const char *fmt, va_list ap) { return g_nd_host->vsnprintf(buf, n, fmt, ap); }

int snprintf(char *buf, size_t n, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int r = g_nd_host->vsnprintf(buf, n, fmt, ap);
    va_end(ap);
    return r;
}

int sprintf(char *buf, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int r = g_nd_host->vsnprintf(buf, 0x7FFFFFFF, fmt, ap);
    va_end(ap);
    return r;
}

// Nothing of the library prints: the log of a back end would be a way for a password to leave the board (T352 D-g). The calls exist for libsmb2's debug paths, which are off.
int printf(const char *fmt, ...) { (void)fmt; return 0; }
int fprintf(void *f, const char *fmt, ...) { (void)f; (void)fmt; return 0; }
int puts(const char *s) { (void)s; return 0; }
int putchar(int c) { return c; }
int fputs(const char *s, void *f) { (void)s; (void)f; return 0; }
void abort(void) { for (;;) { } }

int strcasecmp(const char *a, const char *b)
{
    while (*a && lower((unsigned char)*a) == lower((unsigned char)*b)) {
        a++;
        b++;
    }
    return lower((unsigned char)*a) - lower((unsigned char)*b);
}

int strncasecmp(const char *a, const char *b, size_t n)
{
    for (; n; n--, a++, b++) {
        int d = lower((unsigned char)*a) - lower((unsigned char)*b);
        if (d || !*a) {
            return d;
        }
    }
    return 0;
}

char *strstr(const char *h, const char *n)
{
    if (!*n) {
        return (char *)h;
    }
    for (; *h; h++) {
        const char *a = h, *b = n;
        while (*a && *a == *b) {
            a++;
            b++;
        }
        if (!*b) {
            return (char *)h;
        }
    }
    return 0;
}

char *strpbrk(const char *s, const char *set)
{
    for (; *s; s++) {
        for (const char *p = set; *p; p++) {
            if (*s == *p) {
                return (char *)s;
            }
        }
    }
    return 0;
}

size_t strnlen(const char *s, size_t n)
{
    size_t i = 0;
    while (i < n && s[i]) {
        i++;
    }
    return i;
}

char *strncat(char *d, const char *s, size_t n)
{
    char *r = d;
    while (*d) {
        d++;
    }
    while (n-- && *s) {
        *d++ = *s++;
    }
    *d = 0;
    return r;
}

char *strdup(const char *s)
{
    size_t n = 0;
    while (s[n]) {
        n++;
    }
    char *p = (char *)malloc(n + 1);
    for (size_t i = 0; p && i <= n; i++) {
        p[i] = s[i];
    }
    return p;
}

char *strndup(const char *s, size_t k)
{
    size_t n = strnlen(s, k);
    char *p = (char *)malloc(n + 1);
    for (size_t i = 0; p && i < n; i++) {
        p[i] = s[i];
    }
    if (p) {
        p[n] = 0;
    }
    return p;
}

void *memchr(const void *s, int c, size_t n)
{
    const unsigned char *p = (const unsigned char *)s;
    for (; n; n--, p++) {
        if (*p == (unsigned char)c) {
            return (void *)p;
        }
    }
    return 0;
}

unsigned long long strtoull(const char *s, char **end, int base)
{
    const char *p = s;
    while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') {
        p++;
    }
    bool neg = false;
    if (*p == '+' || *p == '-') {
        neg = *p++ == '-';
    }
    if ((base == 0 || base == 16) && p[0] == '0' && (p[1] == 'x' || p[1] == 'X') && digit((unsigned char)p[2]) < 16) {
        p += 2;
        base = 16;
    } else if (base == 0) {
        base = p[0] == '0' ? 8 : 10;
    }
    unsigned long long v = 0;
    const char *first = p;
    for (int d; (d = digit((unsigned char)*p)) < base; p++) {
        v = v * base + d;
    }
    if (end) {
        *end = (char *)(p == first ? s : p);
    }
    return neg ? 0ull - v : v;
}

long long strtoll(const char *s, char **end, int base) { return (long long)strtoull(s, end, base); }
unsigned long strtoul(const char *s, char **end, int base) { return (unsigned long)strtoull(s, end, base); }
long strtol(const char *s, char **end, int base) { return (long)strtoull(s, end, base); }
int atoi(const char *s) { return (int)strtoull(s, 0, 10); }

int toupper(int c) { return c >= 'a' && c <= 'z' ? c - 32 : c; }
int tolower(int c) { return lower(c); }

// libsmb2 stamps requests and names its temporary files with the wall clock; the host's is the real one when it is set.
long long time(long long *t)
{
    long long now = g_nd_host->utc_seconds();
    if (t) {
        *t = now;
    }
    return now;
}

// The challenge of NTLMv2, the client GUID and the session nonces: the host's generator.
void srandom(unsigned int seed) { g_rnd = seed; }
int random(void)
{
    uint32_t v;
    g_nd_host->random(&v, sizeof(v));
    return (int)(v & 0x7FFFFFFF);
}
void srand(unsigned int seed) { g_rnd = seed; }
int rand(void) { return random(); }

int getpid(void) { return 1; }
int getlogin_r(char *buf, size_t size)
{
    if (size < 5) {
        return 1;
    }
    buf[0] = 't'; buf[1] = 'r'; buf[2] = 'x'; buf[3] = '6'; buf[4] = '4'; buf[5 < size ? 5 : 4] = 0;
    return 0;
}
long long int be64toh(long long int x) { return (long long)__builtin_bswap64((unsigned long long)x); }

// What libgcc gives the host's link and an app's link does not (rv32im has no bit manipulation).
uint32_t __bswapsi2(uint32_t x) { return (x >> 24) | ((x >> 8) & 0xFF00u) | ((x << 8) & 0xFF0000u) | (x << 24); }
uint64_t __bswapdi2(uint64_t x) { return ((uint64_t)__bswapsi2((uint32_t)x) << 32) | __bswapsi2((uint32_t)(x >> 32)); }

int __clzsi2(uint32_t x)
{
    int n = 0;
    for (uint32_t m = 0x80000000u; m && !(x & m); m >>= 1) {
        n++;
    }
    return n;
}

int __ctzsi2(uint32_t x)
{
    int n = 0;
    for (uint32_t m = 1; m && !(x & m); m <<= 1) {
        n++;
    }
    return n;
}

}  // extern "C"

// the C++ heap: the NFS client and the SMB back end are made with new, the library's classes have no constructors that run at load (the packer refuses those)
void *operator new(size_t n) { void *p = malloc(n); if (!p) __builtin_trap(); return p; }   // the back ends and the file handle are made with placement in a tested malloc block (netshare.h NsPlace); no other site: a null here would be taken as an object, so stop instead
void operator delete(void *p) { free(p); }
void operator delete(void *p, size_t) { free(p); }
