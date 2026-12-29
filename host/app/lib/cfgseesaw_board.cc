// T304: the settings seesaw on the board (cfgseesaw.h): the flash the host runs on and the FileManager's files.
#include "cfgseesaw.h"
#include "coreboot.h"
#include "directboot.h"
#include "guardnote.h"
#include "hostfs.h"
#include "setloc.h"
#include "startfile.h"
#include "flash.h"
#include "FreeRTOS.h"
#include "task.h"
#include <stdio.h>
#include <string.h>
#include <strings.h>

// The record's firmware file may lie on a medium that is not mounted yet at power-on (a USB stick takes seconds; directboot_look waits only for the medium of the
// core it starts). It is waited for the way directboot_look waits for that one: until it is there, or its medium has been listed for DB_GRACE_MS without it, or
// DB_MEDIUM_WAIT_MS ran out - counted from the power-on, so a start from the menu later does not wait for a medium that was taken out - or a key ends the wait.
// The start's progress (say) shows what is waited for and answers the key: RUN/STOP or ESC on the start panel, C= or fire in a direct start (it has no panel: the
// line is not shown there). A wait a key ended leaves the file missing, so cs_switch finds it gone: its record goes, the start log says the session was not saved.
struct CsWait {
    const char *rec;                                             // the recorded firmware file
    int (*say)(int step, int pct, const char *msg, void *ctx);   // the start's progress (null: nothing shown, no key)
    void *ctx;
    const char *line;                                            // what the panel shows now: CS_SAY or `wait`
    char wait[72];                                               // "Waiting for <medium> to save the firmware settings - RUN/STOP skips" (the start panel's line holds 71)
    bool stopped;                                                // a key ended the wait
};
static uint32_t up_ms(void) { return xTaskGetTickCount() * portTICK_PERIOD_MS; }
static uint32_t env_now(void *) { return up_ms(); }
static void env_sleep(void *, uint32_t ms) { vTaskDelay(pdMS_TO_TICKS(ms)); }
static DbDefault env_look(void *ctx)
{
    FoStat st;
    return hostfs_fo()->stat(((CsWait *)ctx)->rec, &st) ? DD_OK : DD_MISSING;
}
static bool env_root(void *ctx)
{
    const char *p = ((CsWait *)ctx)->rec;
    if (*p == '/') {
        p++;
    }
    const size_t l = (size_t)setloc_volume_len(p);                 // "SD/Part2" is one medium (T358 D15)
    HostDirEntry r[16];
    const int n = hostfs_media(r, 16);
    for (int i = 0; i < n; i++) {
        if (strlen(r[i].name) == l && !strncasecmp(r[i].name, p, l)) {
            return true;
        }
    }
    return false;
}
static bool env_key(void *ctx)
{
    CsWait *w = (CsWait *)ctx;
    w->stopped = w->stopped || (w->say && w->say(STEP_JUMP, PROGRESS_NONE, w->line, w->ctx) != 0);   // the line as it stands: the poll does not take the wait's line down
    return w->stopped;
}
static void env_waiting(void *ctx, bool on)
{
    CsWait *w = (CsWait *)ctx;
    w->line = on ? w->wait : CS_SAY;
    const bool key = w->say && w->say(STEP_JUMP, PROGRESS_NONE, w->line, w->ctx) != 0;
    w->stopped = w->stopped || (on && key);                      // a key read while the line goes up ends the wait (the progress took it from the queue)
}

static CsBuf buf;                                                // the UI task's: a start and a take-over (T382) are never in it at the same time

bool cs_board_switch(const char *cor_path, bool gideon, bool defaults, int (*say)(int step, int pct, const char *msg, void *ctx), void *ctx, const char **why)
{
    static char reason[160];
    static char rec[CS_PATH_MAX];
    *why = "";
    FoFs *fs = hostfs_fo();
    cs_rec_load(fs, rec, (int)sizeof(rec));
    if (!rec[0] && !gideon) {
        return true;                                             // S5: no stock firmware before or now: one read of the small record, nothing else
    }
    if (say) {
        say(STEP_JUMP, PROGRESS_NONE, CS_SAY, ctx);                          // UX review: the panel says what the start waits for (its answer is not read: the start is past its last
                                                                 // point to stop; a key ends only the medium wait below)
    }
    Flash *fl = get_flash();
    if (!fl) {
        if (!gideon) {
            return true;                                         // nothing of the store is needed for this start
        }
        *why = "no flash: the firmware's settings cannot be put in place";
        return false;
    }
    guard_wait_idle();                                           // the flash has one big writer at a time (the recovery copy after an update)
    uint32_t waited = 0;
    static CsWait w;
    memset(&w, 0, sizeof(w));
    if (rec[0] && strncasecmp(rec, "/Flash", 6)) {               // a removable medium (directboot_look's rule)
        w.rec = rec;
        w.say = say;
        w.ctx = ctx;
        w.line = CS_SAY;
        char medium[24] = "";                                    // the first part of the path, as directboot names the medium it waits for
        const char *p = rec + (rec[0] == '/');
        for (size_t i = 0; *p && *p != '/' && i < sizeof(medium) - 1; i++) {
            medium[i] = *p++;
        }
        // T304 (UX re-review 2026-12-14, R6): the line names the key that ends the wait, else a wait of seconds reads as a hang; a medium name too long for the
        // panel's 71 characters (more than 12) keeps the short line
        if (snprintf(w.wait, sizeof(w.wait), "Waiting for %s to save the firmware settings - RUN/STOP skips", medium) > 71) {
            snprintf(w.wait, sizeof(w.wait), "Waiting for %s to save the firmware settings...", medium);
        }
        const uint32_t up = up_ms();
        DbEnv env = { env_now, env_sleep, env_look, env_root, env_key, env_waiting, &w };
        directboot_look(env, true, up < DB_MEDIUM_WAIT_MS ? DB_MEDIUM_WAIT_MS - up : 0, DB_GRACE_MS);
        waited = up_ms() - up;
    }
    const uint32_t t0 = core_cycles();
    CsReport r;
    const bool ok = cs_switch(fl, fs, cor_path, gideon, defaults, &buf, &r);
    const uint32_t ms = (core_cycles() - t0) / CORE_CYC_PER_MS;
    // The figures and the outcome come before the paths: the start log keeps the first 199 characters of a line (startrec_event), the paths may fill the rest
    static char line[480];
    if (r.gone) {
        snprintf(line, sizeof(line), "settings seesaw: medium wait %u ms%s; its last session was not saved: %s is not there (deleted, moved or its medium missing)",
                 (unsigned)waited, w.stopped ? " (ended by RUN/STOP or ESC)" : "", r.last);
        printf("[host] %s\n", line);
        startrec_event("%s", line);
    }
    if (!r.untouched || r.saved || r.save_failed || !ok) {
        snprintf(line, sizeof(line), "settings seesaw: %u erases, %u pages, %u ms, medium wait %u ms; store: %s%s; last: %s%s; %s %s", (unsigned)r.erases,
                 (unsigned)r.programs, (unsigned)ms, (unsigned)waited,
                 !ok ? "refused" : r.erased ? "defaults (store erased)" : r.restored ? "its settings restored" : "as it is", r.rec_failed ? ", the record could not be written" : "",
                 !r.last[0] ? "" : r.save_failed ? "NOT saved, " : r.save_same ? "saved (file unchanged), " : r.saved ? "saved, " : "", r.last[0] ? r.last : "(none)",
                 gideon ? "stock firmware" : "core", cor_path);
        printf("[host] %s\n", line);
        startrec_event("%s", line);                              // the start log carries the time for the board step (a large core's start writes it before the power cycle)
    }
    if (!ok) {
        snprintf(reason, sizeof(reason), "the firmware's settings could not be put in place (%s); nothing was started", r.why);
        *why = reason;
    }
    return ok;
}

void cs_board_last(char *rec, int cap) { cs_rec_load(hostfs_fo(), rec, cap); }
bool cs_board_has(const char *rec, const char *path) { return cs_has(hostfs_fo(), rec, path); }

bool cs_board_take(const char *src, const char *dst, const char **why)
{
    static const char *const words[] = { "", "This firmware's file is not there. Nothing was changed.", "Those settings could not be read. Nothing was changed.",
                                         "The settings could not be written. The old ones stay.", "The settings could not be put in place. The old ones stay." };
    *why = "";
    Flash *fl = get_flash();
    if (!fl || guard_busy()) {                                   // the recovery copy writes for up to two minutes: the person is not held that long
        *why = fl ? "The recovery copy is being written. Try again in a minute." : words[CST_NO_SOURCE];
        return false;
    }
    const CsTake r = cs_take_over(fl, hostfs_fo(), src, dst, &buf);
    printf("[host] settings taken over from %s into %s: %s\n", src, dst, r == CST_OK ? "done" : words[r]);
    *why = words[r];
    return r == CST_OK;
}
