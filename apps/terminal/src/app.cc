// terminal.u2a (T386 W4): the application's entry. The screens (app.toml) are one tab with the layout "terminal"; the base draws the grid this file hands over (textgrid.h) and gives
// every key to terminal.key (api.md 9.6). app_main is the terminal's own task: it reads the board through api->svc, which the menu's task must not (SVCL_E_TASK), and runs until the
// base asks the application to end. It is no job: a job that runs would keep a core from being started (T324 D6).
#include "libapi.h"
#include "libfmt.h"
#include "textgrid.h"
#include "svc_sync.h"
#include "svc_screen.h"
#include "term.h"

#define VISIBLE extern "C" __attribute__((visibility("default")))

static const LibApi *g_api;
static Term *g_term;
static struct SvcMutex *g_lock;

static int p_request(void *, const char *method, const char *address, const char *body, char *out, int cap, int *status) { return g_api->svc->request(method, address, body, out, cap, status); }
static int p_event(void *, char *out, int cap) { return g_api->svc->event(out, cap); }
static uint32_t p_ms(void *) { return g_api->sys->ms(); }
static void p_sleep(void *, uint32_t ms) { g_api->sys->sleep_ms(ms); }
static void p_lock(void *) { g_api->sync->mutex_lock(g_lock, SYNC_FOREVER); }
static void p_unlock(void *) { g_api->sync->mutex_unlock(g_lock); }
static bool p_stop(void *) { return g_api->job->stop_requested(); }
static void *p_alloc(void *, uint32_t n) { return g_api->mem->malloc(n); }
static void p_release(void *, void *p) { g_api->mem->free(p); }
static void p_close(void *)
{
    OpResult r;
    g_api->ops->call("app.close", 0, 0, &r);
}

static int key(CoreCtx *, const OpArgs &a, OpOut &o)
{
    o.msg[0] = 0;
    if (g_term) {
        term_key(g_term, a.i(0));
    }
    return OPE_OK;
}

static void render(void) { if (g_term) term_render(g_term); }
static int cols(void) { return TERM_COLS; }
static int rows(void) { return g_term ? term_rows(g_term) : 0; }
static const char *line(int r) { return g_term ? term_line(g_term, r) : ""; }
static int attr(int r) { return g_term ? term_attr(g_term, r) : 0; }
static int blank_rows(void) { return 0; }
static void cursor(int *x, int *y)
{
    *x = *y = 0;
    if (g_term) term_cursor(g_term, x, y);
}
static uint32_t g_drawn;
static uint32_t sig(void) { return g_drawn = g_term ? term_sig(g_term) : 0; }
static bool tick(void) { return g_term && term_sig(g_term) != g_drawn; }

static const TextGrid g_grid = { sizeof(TextGrid), render, cols, rows, line, attr, blank_rows, cursor, sig, 0, tick };

static const ArgSpec key_args[] = { ARG_INT("key", 0, 0xFFFF) };
static const LibOpDecl g_ops[] = { { "terminal.key", key_args, 1, key } };
static const LibExportDecl g_exports[] = { { "textgrid", 1, &g_grid, sizeof(g_grid) } };

// the text rows of the canvas: 13 pixels a row, 10 above (screens.cc build_terminal). The host gives no picture service; there it is 40 rows, which the base draws closer at 480p.
static int canvas_rows()
{
    const SvcScreen *s = LIB_API_COVERS(g_api, screen) ? g_api->screen : 0;
    SvcScreenInfo i;
    memset(&i, 0, sizeof(i));
    i.size = sizeof(i);
    return s && s->info && s->info(&i) == SCR_OK && i.canvas_h > 10 ? (i.canvas_h - 10) / 13 : TERM_ROWS_MAX;
}

VISIBLE int lib_register(const LibApi *api, LibRecord *out)
{
    if (api->abi_major != U2A_ABI_MAJOR) {
        return 1;
    }
    g_api = api;
    out->ops = g_ops;
    out->nops = 1;
    out->export_list = g_exports;
    out->nexport_list = 1;
    return 0;
}

VISIBLE int app_main(const LibApi *api, AppCtx *)
{
    g_api = api;
    if (!LIB_API_COVERS(api, svc) || !api->svc || !api->sync || !api->sys || !api->job || !api->mem || !api->ops) {
        if (api->dlg) api->dlg->message("Terminal", "This board cannot run the terminal.");
        return 1;
    }
    static const TermPort port = { 0, p_request, p_event, p_ms, p_sleep, p_lock, p_unlock, p_stop, p_alloc, p_release, p_close };
    g_lock = api->sync->mutex_new();
    Term *t = g_lock ? term_new(&port, canvas_rows()) : 0;
    if (!t) {
        if (api->dlg) api->dlg->message("Terminal", "Not enough memory for the terminal.");
        p_close(0);                                      // no empty screen stays behind
        return 1;
    }
    g_term = t;
    while (!api->job->stop_requested()) {
        term_step(t);
        api->sys->sleep_ms(50);
    }
    return 0;                                            // the base frees the image with everything it took from api->mem
}
