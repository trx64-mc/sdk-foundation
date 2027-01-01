// T239.4.2 D9: the boundary between the host application and registry.u2a, the app that holds the registry client (regclient.cc), HTTPS (https.cc) and
// mbedTLS (apps/registry). Both sides compile this header. Two tables, each with its size first and the stamp REGAPP_ABI (regabi.h) at a place that stays
// in every build (RegHost's second word, RegApp's fourth): the stamp is made of this header and every header it includes (RcEnv's and FoFs's vtables,
// BootCfg, HttpsPort, RegClient's layout), so a host and an app agree on all of them only when their stamps are equal.
//   RegHost  the host to the app: what only the host has. The export "reghost" of the host's library install (host/app/sdk.toml), bound by the loader to the
//            app's needs entry REGHOST_NEED (apps/registry/Makefile APP_NEEDS); an app that needs another major is refused before its image is placed, and
//            app_main (regapp.cc) refuses a host of another stamp before it calls the table.
//   RegApp   the app to the host: the client. app_main hands it over through RegHost::attach; regload.cc refuses a table of another major, a smaller size,
//            another stamp or a RegClient of another size (the screens read count(), row() and entry() of the object inline).
// The files, the boot menu, host.cfg, the core table's touch and the log reach the app as the RcEnv the host passes to open() (regclient_board.cc); the network,
// the clock and NTP as the HttpsPort (https_board.cc); the random generator as trng_ok / trng_read (trng_board.cc) and trng_present (regaccess_board.cc). The app's heap is the host's, through the
// loader's api->mem, on the app's account: what it still holds when the screen closes goes with its image (regload.cc). Its stack is the caller's.
#ifndef HOST_REGAPP_H
#define HOST_REGAPP_H

#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include "regclient.h"
#include "https_port.h"
#include "regabi.h"

#define REGHOST_EXPORT  "reghost"
#define REGHOST_MAJOR   1           // host/app/sdk.toml (library install, exports) and apps/registry/Makefile (APP_NEEDS reghost>=1.0) say the same
#define REGHOST_NEED    1           // the entry of APP_NEEDS that names reghost: base is 0
#include "setloc_paths.h"
#define REGAPP_MAJOR    1           // also the major of the app's own version (apps/registry/Makefile APP_VERSION): regfix.cc reads it from a .txu's member
#define REGAPP_NAME     "registry"  // apps/registry/Makefile APP_NAME (tools/txu_pack.py selftest compares both)
#define REGAPP_FILE     SETLOC_REGISTRY_APP // txu.h TXU_MEMBER_DIR "/" TXU_MEMBER_REGISTRY: the .txu and the first installer write it

struct RegApp;

struct RegHost {
    uint32_t size;
    uint32_t abi;                                                         // REGAPP_ABI of the host's build
    const HttpsPort *(*port)(void);                                       // lwIP's sockets and DNS, the RTC, NTP once, the log, the one-transfer lock
    bool (*trng_ok)(void);                                                // trng.h
    int (*trng_read)(uint8_t *buf, size_t n);
    bool (*trng_present)(void);                                           // the generator's ID answers (review D6: absent is not a failed health test)
    int (*vsnprintf)(char *buf, size_t n, const char *fmt, va_list ap);   // the host's (small_printf.cc): no "%.*s", no "%ld" or "%lld", returns what it wrote
    void (*attach)(const RegApp *app);                                    // app_main hands its table over (regload.cc)
};

// The client's public methods that are not inline in regclient.h, one call each with the object first; open makes the object on the app's heap.
struct RegApp {
    uint32_t size;
    uint32_t major;                                                       // REGAPP_MAJOR of the app's build
    uint32_t client_size;                                                 // sizeof(RegClient) of the app's build
    uint32_t abi;                                                         // REGAPP_ABI of the app's build
    RegClient *(*open)(RcEnv *env);                                       // null: no heap for it
    void (*close)(RegClient *c);
    RcResult (*source_add)(RegClient *c, const char *typed);
    RcResult (*source_remove)(RegClient *c, int i);
    RcResult (*set_show_test)(RegClient *c, bool on);
    bool (*gate)(RegClient *c, HttpsGate *g);
    RcResult (*load)(RegClient *c);
    void (*refresh)(RegClient *c);
    RcResult (*home)(RegClient *c, char *medium, int cap);
    void (*set_home)(RegClient *c, const char *medium);
    RcResult (*install)(RegClient *c, int row, RcOutcome *o);
    RcResult (*download)(RegClient *c, int row, RcOutcome *o);
    RcResult (*remove)(RegClient *c, int row, RcOutcome *o);
    RcResult (*install_host)(RegClient *c, int row, RcOutcome *o);
    int (*update_count)(const RegClient *c);
    RcResult (*update_all)(RegClient *c, RcAllOutcome *o);
    const char *(*result_str)(int r);                                     // the free functions of regclient.h
    bool (*home_medium)(const BootCfg *cfg, char *out, int cap);
    bool (*source_url)(const char *typed, char *out, int cap, char *name, int ncap);
    bool (*index_kept)(RegClient *c);                                     // T239.4.2 D10
    RcResult (*index_read)(RegClient *c, HttpsGate *g);                   // on a task of its own: the screen calls nothing else of the table until it returned
    RcResult (*index_take)(RegClient *c);
    int (*link_step)(RegClient *c);                                       // T347 D9
    void (*park)(RegClient *c);                                           // T407
    bool (*resume)(RegClient *c);
    RcResult (*previous)(RegClient *c, int row, RcOutcome *o);            // T412 D3
};

#endif
