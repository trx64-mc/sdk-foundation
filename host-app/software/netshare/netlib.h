// T352 D1: the boundary between the base (the host application and every core application) and netdrives.u2a, the loadable library that holds both back ends of the
// network drives: the NFSv3 client (nfs3.cc), the SMB2/3 back end (smb2_backend.cc) and libsmb2. Both sides compile this header.
//   NdHost  the base to the library: the heap, the formatting, the clock, the random generator and lwIP's sockets, as function pointers. The library calls nothing else of the
//           machine and never the loader's services (api->*): its blocks are the base's heap's, taken and given back through this table, so a call from the Share's worker
//           task needs no loader state of its own.
//   NdApp   the library to the base: make a back end of a Config, drop it. app_main hands it over through NdHost::attach.
// The host gives the address of its NdHost to app_main as the text of ctx->file (eight hex digits): there is no export on the way, so the same file loads in the host
// application and in every core application. NDAPP_ABI changes with this header; a library of another stamp is refused with a line that says so.
#ifndef NETLIB_H
#define NETLIB_H

#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include "netshare.h"

#include "setloc_paths.h"
#define NDAPP_NAME   "netdrives"
#define NDAPP_MAJOR  1              // the major of the file's own version (apps/netdrives/Makefile APP_VERSION): the .txu's repair reads it from the member
#define NDAPP_ABI    0x4e440004u    // changes with every edit of NdHost, NdApp, netshare::Config, Entry, Attr, Status or Backend
#define NDAPP_FILE   SETLOC_NETDRIVES_APP

struct NdApp;

struct NdHost {
    uint32_t size;
    uint32_t abi;
    void *(*mem_alloc)(size_t n);
    void (*mem_free)(void *p);
    int (*vsnprintf)(char *buf, size_t n, const char *fmt, va_list ap);
    uint32_t (*now_ms)(void);
    uint32_t (*utc_seconds)(void);                 // 0: the clock is not set
    bool (*net_up)(void);                          // an interface with an address
    void (*random)(void *buf, size_t n);           // the true random generator when the host has it, else a mix of the clock
    // lwIP's sockets with the names of its own header; the structures are lwIP's (both sides compile its headers) and pass as pointers
    int (*s_socket)(int domain, int type, int proto);
    int (*s_connect)(int fd, const void *addr, uint32_t len);
    int (*s_bind)(int fd, const void *addr, uint32_t len);
    int (*s_send)(int fd, const void *buf, size_t n, int flags);
    int (*s_recv)(int fd, void *buf, size_t n, int flags);
    int (*s_select)(int maxfd, void *r, void *w, void *e, void *tv);
    int (*s_close)(int fd);
    int (*s_shutdown)(int fd, int how);
    int (*s_fcntl)(int fd, int cmd, int val);
    int (*s_ioctl)(int fd, long cmd, void *arg);
    int (*s_setsockopt)(int fd, int level, int opt, const void *val, uint32_t len);
    int (*s_getsockopt)(int fd, int level, int opt, void *val, uint32_t *len);
    int (*s_getaddrinfo)(const char *node, const char *service, const void *hints, void **res);
    void (*s_freeaddrinfo)(void *res);
    int *(*errno_ptr)(void);                       // the calling task's errno: the library's `errno` is this place, so lwIP's own error codes are the ones it reads
    void (*attach)(const NdApp *app);              // app_main hands its table over
    void (*log)(const char *line);                 // one line to the console ([NET] lib: ...): what a back end got wrong, never an address, a user or a password
};

struct NdApp {
    uint32_t size;
    uint32_t major;                                // NDAPP_MAJOR of the library's build
    uint32_t abi;                                  // NDAPP_ABI of the library's build
    uint32_t config_size;                          // sizeof(netshare::Config) of the library's build
    // A back end for the configuration (type NFS or SMB), null when there is no memory. The base deletes it with drop() only.
    netshare::Backend *(*make)(const netshare::Config *cfg);
    void (*drop)(netshare::Backend *b);
};

#endif
