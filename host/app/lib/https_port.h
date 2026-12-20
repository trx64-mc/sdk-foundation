// host/app/lib/https_port.h - what the registry app's https.cc (apps/registry/src, T239.4.2 D9) needs of the machine it runs on (T239.4.2 P1, P2): the network, the clock, NTP, a TCP socket, the log.
// The board's is https_board.cc (lwIP, the RTC, lwIP's SNTP, FreeRTOS); a test links its own (tests/hostapp/https/).
#ifndef HTTPS_PORT_H
#define HTTPS_PORT_H
#include <stdint.h>
#include <stddef.h>

struct HttpsPort {
    bool (*net_up)(void);                         // an interface has a link and an address
    bool (*clock_valid)(void);                    // the wall clock was set (by NTP, the menu or the hand-over)
    bool (*ntp_once)(void);                       // asks NTP once, also when NTP is off in the settings, and waits for the answer: true when the clock is valid after
    int64_t (*utc_seconds)(void);                 // the wall clock, seconds since 1970-01-01 00:00 UTC
    int64_t (*ms_now)(void);                      // a millisecond count that only goes up
    int (*connect)(const char *host, int port, char *why, int whylen);   // a TCP connection: a handle >= 0, or -1 with why
    int (*send)(int h, const uint8_t *buf, size_t n);                    // bytes sent (> 0), or -1
    int (*recv)(int h, uint8_t *buf, size_t n, int timeout_ms);          // bytes read (> 0), 0 when the peer closed, -1 on an error, -2 when timeout_ms passed
    void (*close)(int h);
    void (*log)(const char *line);                // one line of the host log, without a line end
    bool (*try_lock)(void);                       // one transfer at a time: true when this caller holds it now, false at once when another does
    void (*unlock)(void);
};

const HttpsPort *https_port(void);                // the board's (https_board.cc) or the test's
bool trng_present(void);                          // the host gateware has the random generator (its ID answers); trng_ok() false with it there is a failed health
                                                  // test, without it a gateware older than the app (review D6). The app's: RegHost::trng_present

#endif
