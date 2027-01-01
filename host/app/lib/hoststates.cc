// T389 H92: what is known about the board, as named values for GET /v1/state. They are read on the task that asks, from the snapshot of its request (webui.h web_request_snap) and from
// fields that are in memory; nothing here waits for the UI task or reads a medium.
#include "hostops.h"
#include "hostdomain.h"
#include "webui.h"
#include "host_core_fh.h"
#include "bootcfg.h"
#include "hostsetup.h"
#include "videomode.h"
#include <stdio.h>

static char g_b[320];                       // one value at a time: a getter's text is written out before the next one is called, and the answers are made one after the other

#define SNAP(name, expr) static const char *name(CoreCtx *) { const WebSnapshot *s = web_request_snap; return s ? (expr) : 0; }
#define TEXT(...) (snprintf(g_b, sizeof(g_b), __VA_ARGS__), g_b)

SNAP(st_app, s->app)
SNAP(st_host, s->host_ver)
SNAP(st_date, s->app_date)
SNAP(st_board, s->board)
SNAP(st_chips, s->chips)
SNAP(st_ip, s->net ? s->ip : "")
SNAP(st_media, s->media)
SNAP(st_sd, s->sd ? "in" : "")
SNAP(st_usb, s->usb ? "in" : "")
SNAP(st_picture, TEXT("%s, %s", video_sys_name(s->vid_sys), s->vid_hdmi < 0 ? "from the screen" : video_hdmi_name(s->vid_hdmi)))
SNAP(st_entries, TEXT("%d", s->n))
SNAP(st_auto, s->def >= 0 && s->def < s->n ? s->name[s->def] : "")
SNAP(st_boot, s->boot == BOOT_LAST ? "last" : s->boot == BOOT_MENU ? "menu" : "auto")

static const char *st_home(CoreCtx *) { return hs_home(); }                 // T403 D3: from memory
static const char *st_romdir(CoreCtx *) { return hs_romdir(); }              // T414 D7

static const char *st_flash(CoreCtx *)
{
    uint32_t total, run;
    if (!hc_fh_known(&total, &run)) {
        return "";                          // F8 > Flash was not opened since the start: reading the drive takes too long for here
    }
    return TEXT("%u of %u clusters of 4 KiB in one piece", (unsigned)run, (unsigned)total);
}

static const char *st_job(CoreCtx *)
{
    char q[4];
    hostapi_running(g_b, sizeof(g_b), q, sizeof(q));
    return g_b;
}

static const char *st_question(CoreCtx *)
{
    char j[4];
    hostapi_running(j, sizeof(j), g_b, sizeof(g_b));
    return g_b;
}

void hoststates_add(OpRegistry &r)
{
    static const struct { const char *name; state_fn get; } ST[] = {
        { "host.app", st_app }, { "host.version", st_host }, { "host.app_date", st_date }, { "board.name", st_board }, { "board.chips", st_chips },
        { "board.picture", st_picture }, { "net.ip", st_ip }, { "media.drives", st_media }, { "media.sd", st_sd }, { "media.usb", st_usb }, { "flash.free_run", st_flash },
        { "files.home", st_home }, { "roms.folder", st_romdir }, { "menu.entries", st_entries }, { "menu.auto", st_auto }, { "menu.boot", st_boot }, { "job.running", st_job }, { "question.open", st_question },
    };
    for (const auto &s : ST) {
        r.add_state(s.name, s.get);
    }
}
