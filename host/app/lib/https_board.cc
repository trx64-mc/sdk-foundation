// host/app/lib/https_board.cc - the board's port of the registry app's https.cc (apps/registry/src; the app reaches it through RegHost::port, regapp.h, D9; https_port.h, T239.4.2 P1, P2): lwIP's sockets and DNS, the RTC of rtc_dummy.cc,
// lwIP's one SNTP client (the one sntp_time.cc starts when NTP is on), FreeRTOS. The board parts only; the logic is in https.cc.
#include "https_port.h"
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include "FreeRTOS.h"
#include "task.h"
#include "network_interface.h"
#include "network_config.h"
#include "lwip/sockets.h"
#include "lwip/netdb.h"
#include "lwip/tcpip.h"
extern "C" {
#include "lwip/apps/sntp.h"
}

extern "C" bool rtc_time_valid(void);                                                         // rtc_dummy.cc: set, and not before 2020
extern "C" void get_current_time(int &wd, int &year, int &month, int &day, int &hour, int &min, int &sec);   // rtc_dummy.cc: local time, calendar year

#define NTP_WAIT_MS 25000              // lwIP's SNTP: up to 5 s start delay (SNTP_STARTUP_DELAY), 15 s for a server before the next (SNTP_RECV_TIMEOUT)
#define CONNECT_MS 10000               // review D3: a connection that is not made in this is given up (a blocking connect waits through lwIP's SYN retries)
#define SEND_MS 20000                  // review D3: one send that the peer does not take in this fails (SO_SNDTIMEO)

static bool b_net_up(void)
{
    return NetworkInterface::DoWeHaveLink() != 0;               // an interface with its link up and an address
}

static bool b_clock_valid(void)
{
    return rtc_time_valid();
}

static int64_t b_ms_now(void)
{
    return (int64_t)xTaskGetTickCount() * 1000 / configTICK_RATE_HZ;
}

// The RTC keeps UTC seconds and hands out local time (localtime_r with TZ); mktime with the same TZ turns it back. In the hour a DST change
// repeats, the answer can be an hour off: nothing a certificate's validity of days or years notices.
static int64_t b_utc_seconds(void)
{
    int wd, y, mo, d, h, mi, s;
    get_current_time(wd, y, mo, d, h, mi, s);
    struct tm t;
    memset(&t, 0, sizeof(t));
    t.tm_year = y - 1900;
    t.tm_mon = mo - 1;
    t.tm_mday = d;
    t.tm_hour = h;
    t.tm_min = mi;
    t.tm_sec = s;
    t.tm_isdst = -1;
    return (int64_t)mktime(&t);
}

// T239.4 D5: NTP once, also when NTP is off in the settings. When NTP is on, sntp_time.cc's client already runs (start_sntp at link up): wait for
// it. When it is off, the same lwIP client is started with the servers of the Network settings, and stopped again after the answer or the wait.
static bool b_ntp_once(void)
{
    if (rtc_time_valid()) {
        return true;
    }
    LOCK_TCPIP_CORE();
    bool running = sntp_enabled() != 0;
    if (!running) {
        sntp_setoperatingmode(SNTP_OPMODE_POLL);
        sntp_setservername(0, networkConfig.cfg->get_string(CFG_NETWORK_NTP_SRV1));
        sntp_setservername(1, networkConfig.cfg->get_string(CFG_NETWORK_NTP_SRV2));
        sntp_setservername(2, networkConfig.cfg->get_string(CFG_NETWORK_NTP_SRV3));
        sntp_init();
    }
    UNLOCK_TCPIP_CORE();
    int64_t t0 = b_ms_now();
    while (!rtc_time_valid() && b_ms_now() - t0 < NTP_WAIT_MS) {
        vTaskDelay(100 * configTICK_RATE_HZ / 1000);
    }
    bool ok = rtc_time_valid();
    if (!running) {
        LOCK_TCPIP_CORE();
        sntp_stop();
        UNLOCK_TCPIP_CORE();
    }
    return ok;
}

static int b_connect(const char *host, int port, char *why, int whylen)
{
    struct hostent he, *res = 0;
    char buf[256];
    int err = 0;
    if (lwip_gethostbyname_r(host, &he, buf, sizeof(buf), &res, &err) != 0 || !res || !res->h_addr) {
        snprintf(why, whylen, "%s was not found", host);
        return -1;
    }
    int s = lwip_socket(AF_INET, SOCK_STREAM, 0);
    if (s < 0) {
        snprintf(why, whylen, "no socket free");
        return -1;
    }
    struct sockaddr_in a;
    memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET;
    a.sin_port = htons(port);
    memcpy(&a.sin_addr, res->h_addr, sizeof(a.sin_addr));
    const int fl = lwip_fcntl(s, F_GETFL, 0);                    // review D3: connect without blocking, wait CONNECT_MS for it, then block again
    if (fl < 0 || lwip_fcntl(s, F_SETFL, fl | O_NONBLOCK) < 0) {
        lwip_close(s);
        snprintf(why, whylen, "the socket cannot connect without blocking");
        return -1;
    }
    if (lwip_connect(s, (struct sockaddr *)&a, sizeof(a)) < 0) {
        if (errno != EINPROGRESS) {
            lwip_close(s);
            snprintf(why, whylen, "the connection was refused");
            return -1;
        }
        fd_set w, e;
        FD_ZERO(&w);
        FD_ZERO(&e);
        FD_SET(s, &w);
        FD_SET(s, &e);
        struct timeval tv;
        tv.tv_sec = CONNECT_MS / 1000;
        tv.tv_usec = (CONNECT_MS % 1000) * 1000;
        const int n = lwip_select(s + 1, 0, &w, &e, &tv);
        int err = 0;
        socklen_t el = sizeof(err);
        if (n == 0) {
            lwip_close(s);
            snprintf(why, whylen, "no answer in %d s", CONNECT_MS / 1000);
            return -1;
        }
        if (n < 0 || lwip_getsockopt(s, SOL_SOCKET, SO_ERROR, &err, &el) < 0 || err != 0) {
            lwip_close(s);
            snprintf(why, whylen, "the connection was refused");
            return -1;
        }
    }
    lwip_fcntl(s, F_SETFL, fl & ~O_NONBLOCK);
    struct timeval st;
    st.tv_sec = SEND_MS / 1000;
    st.tv_usec = 0;
    lwip_setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &st, sizeof(st));
    return s;
}

static int b_send(int h, const uint8_t *buf, size_t n)
{
    int r = lwip_send(h, buf, n, 0);
    return r > 0 ? r : -1;
}

static int b_recv(int h, uint8_t *buf, size_t n, int timeout_ms)
{
    struct timeval tv;
    tv.tv_sec = timeout_ms / 1000;
    tv.tv_usec = (timeout_ms % 1000) * 1000;
    lwip_setsockopt(h, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    int r = lwip_recv(h, buf, n, 0);
    if (r >= 0) {
        return r;
    }
    if (errno == EAGAIN || errno == EWOULDBLOCK) {
        return -2;
    }
    printf("https: recv failed, errno %d\n", errno);                // what ended the connection, for the log
    return -1;
}

static void b_close(int h)
{
    lwip_close(h);
}

static void b_log(const char *line)
{
    printf("%s\n", line);
}

static volatile bool b_busy;

static bool b_try_lock(void)
{
    portENTER_CRITICAL();
    bool mine = !b_busy;
    b_busy = true;
    portEXIT_CRITICAL();
    return mine;
}

static void b_unlock(void)
{
    b_busy = false;
}

static const HttpsPort board_port = {
    b_net_up, b_clock_valid, b_ntp_once, b_utc_seconds, b_ms_now, b_connect, b_send, b_recv, b_close, b_log, b_try_lock, b_unlock,
};

const HttpsPort *https_port(void)
{
    return &board_port;
}
