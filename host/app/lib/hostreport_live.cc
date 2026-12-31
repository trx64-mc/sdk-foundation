#include "hostreport_live.h"
#include "hostreport.h"
#include "bugreport.h"
#include "hostfs.h"
#include "setloc.h"
#include "startfile.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern "C" uint32_t get_fattime(void);
extern "C" bool rtc_time_valid(void);

// ---- the one work area (the text and the log's tail); the menu and REST run in two tasks, so a second user is told "busy" ------------------
static char *g_text;                    // T347 D6: HOST_REPORT_MAX holds 256 entries of the menu (~110 KB): from the heap at the first report
static char g_tail[BR_LOG_BYTES];
static char g_slog[HOST_STARTLOG_MAX + 1];
static volatile bool g_busy;
static int (*g_sdstat)(char *, int);
static int (*g_usbstat)(char *, int);

void hostreport_set_usb_stats(int (*fn)(char *, int))
{
    g_usbstat = fn;
}

void hostreport_set_sd_stats(int (*fn)(char *, int))
{
    g_sdstat = fn;
}

uint32_t hostreport_fattime(bool *valid)
{
    *valid = rtc_time_valid();
    return *valid ? get_fattime() : 0;
}

// T383 D9: the folders a log can lie in, in their order: report/ of the MultiCore folder (without one that is there: of the SD card), of the SD card, of a USB medium. An empty SD slot can be
// listed as a card (#539), so what counts is that the medium takes the file. False: no more.
static bool log_dir(int k, char *out, int n)
{
    if (k == 0) {
        return snprintf(out, (size_t)n, "%s", setloc_own_sub("report")) < n;
    }
    if (k == 1) {
        return snprintf(out, (size_t)n, "%s", setloc_sd_sub("report")) < n;
    }
    if (k > 5) {
        return false;
    }
    char dr[8], root[SETLOC_VOL_MAX + 2];
    snprintf(dr, sizeof(dr), "Usb%d", k - 2);
    if (!setloc_drive_root(dr, root, sizeof(root))) {
        snprintf(root, sizeof(root), "/%s", dr);
    }
    return snprintf(out, (size_t)n, "%s/report", root) < n;
}
static char g_logdir[SETLOC_PATH_MAX];              // where this start's log went ("": nowhere yet)
const char *hostreport_log_dir(void) { return g_logdir[0] ? g_logdir : setloc_own_sub("report"); }

const char *hostreport_make(const WebSnapshot *s, int *len)
{
    if (g_busy) {
        return 0;
    }
    if (!g_text) {
        g_text = (char *)malloc(HOST_REPORT_MAX);
    }
    if (!g_text) {
        return 0;
    }
    g_busy = true;
    bool valid;
    uint32_t ft = hostreport_fattime(&valid);
    int tn = hostlog_tail(g_tail, sizeof(g_tail));
    char lp[SETLOC_PATH_MAX + 16];
    snprintf(lp, sizeof(lp), "%s/" STARTFILE_NAME, hostreport_log_dir());
    int sn = hostfs_load(lp, g_slog, HOST_STARTLOG_MAX);          // T203: the start log
    g_slog[sn > 0 ? sn : 0] = 0;
    char sdl[832]; /* SD_STATS_TEXT_MAX of sd_card.h: the counters and the streaming block's line */
    sdl[0] = 0;
    if (g_sdstat) {
        g_sdstat(sdl, sizeof(sdl));
    }
    char usb[160];
    usb[0] = 0;
    if (g_usbstat) {
        g_usbstat(usb, sizeof(usb));
    }
    *len = host_report_build(s, ft, valid, g_tail, tn, g_text, HOST_REPORT_MAX, g_slog, sdl, usb);
    return g_text;
}

void hostreport_release(void)
{
    g_busy = false;
}

static char g_dir[SETLOC_PATH_MAX] = HOST_REPORT_DIR;

const char *hostreport_dir(void)
{
    return g_dir;
}

// T383: report/ in the MultiCore folder; without one that is there D5: /SD/report on the SD card, else report/ on the first USB medium that takes a folder. A medium that is listed but takes no folder (an empty slot
// the board still lists, emulator screenshot 2026-10-30) counts as absent.
static bool pick_dir(const WebSnapshot *s, char *why, int whylen)
{
    char home[SETLOC_VOL_MAX + SETLOC_FOLDER_MAX + 2];
    if (setloc_home(home, sizeof(home))) {
        snprintf(g_dir, sizeof(g_dir), "%s/report", home);
        if (hostfs_fo()->make_dir(g_dir)) {
            return true;
        }
    }
    if (s->sd) {
        snprintf(g_dir, sizeof(g_dir), "%s", setloc_sd_sub("report"));   // the card's volume (T358 D15)
        if (hostfs_fo()->make_dir(g_dir)) {
            return true;
        }
    }
    if (s->usb) {
        for (int u = 0; u < 4; u++) {
            char dr[8], root[SETLOC_VOL_MAX + 2];
            snprintf(dr, sizeof(dr), "Usb%d", u);
            if (!setloc_drive_root(dr, root, sizeof(root))) {
                snprintf(root, sizeof(root), "/%s", dr);
            }
            snprintf(g_dir, sizeof(g_dir), "%s/report", root);
            if (hostfs_fo()->make_dir(g_dir)) {
                return true;
            }
        }
    }
    snprintf(why, whylen, "no SD card or USB stick%s", s->sd || s->usb ? " takes a folder" : "");
    return false;
}

bool hostreport_write(const WebSnapshot *s, char *name, int namelen, char *why, int whylen)
{
    why[0] = 0;
    int len = 0;
    const char *text = hostreport_make(s, &len);
    if (!text) {
        snprintf(why, whylen, "another report is being made");
        return false;
    }
    bool valid;
    uint32_t ft = hostreport_fattime(&valid);
    char stamp[BR_STAMP_LEN];
    br_stamp(stamp, ft, valid);
    bool ok = false;
    if (pick_dir(s, why, whylen)) {
        // two reports in one second (or with the clock not set) must not replace each other
        for (int k = valid ? 0 : 1; k < 100 && !ok; k++) {
            if (!valid) {
                snprintf(name, namelen, "nodate-%d.txt", k);
            } else if (k) {
                snprintf(name, namelen, "%s-%d.txt", stamp, k);
            } else {
                snprintf(name, namelen, "%s.txt", stamp);
            }
            char path[SETLOC_PATH_MAX + 40];
            snprintf(path, sizeof(path), "%s/%s", g_dir, name);
            if (hostfs_exists(path)) {
                continue;
            }
            ok = hostfs_save(g_dir, name, text, len);
            if (!ok) {
                snprintf(why, whylen, "the medium did not take the file");
                break;
            }
        }
        if (!ok && !why[0]) {
            snprintf(why, whylen, "no free name");
        }
    }
    hostreport_release();
    return ok;
}

// ---- T203: the start log goes to the SD card through the same file layer as the reports ----------------------------------------------
static bool sf_make_dir(void *, const char *d) { return hostfs_fo()->make_dir(d); }
static int sf_load(void *, const char *p, char *b, int m) { return hostfs_load(p, b, m); }
static bool sf_save(void *, const char *d, const char *n, const void *b, int l) { return hostfs_save(d, n, b, l); }

bool hostreport_startlog_store(const char *app, const char *built)
{
    static const StartLogFs fs = { sf_make_dir, sf_load, sf_save, 0 };
    bool valid;
    uint32_t ft = hostreport_fattime(&valid);
    char clk[32];
    br_date(clk, sizeof(clk), ft, valid);
    char d[SETLOC_PATH_MAX];
    for (int k = 0; log_dir(k, d, sizeof(d)); k++) {
        if (startfile_store(&fs, app, built, clk, d)) {
            snprintf(g_logdir, sizeof(g_logdir), "%s", d);
            return true;
        }
    }
    return false;
}
