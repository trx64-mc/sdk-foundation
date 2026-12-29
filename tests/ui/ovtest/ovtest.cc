// The test library of the overlay service (T256 S3, S5, S10): it calls the SDK group api->overlay and api->ctx the way a library of TRX64-Ultimate's does, so the ue2emu features
// (tests/ui/features*/overlay_*.feature) prove the service without that library. It has no menu: the features call its operations over REST (POST /v1/ops/ovtest.NAME).
//   ovtest.show     paints the element "ovtest" (a red box with a white frame and the text OVT) and shows it
//   ovtest.remove   takes the element away
//   ovtest.pause    Pause on (api->ctx->set_paused), ovtest.resume Pause off
//   ovtest.hide     api->overlay->menu_hide, ovtest.show_menu api->overlay->menu_show
// The screen group (T335, api->screen) and the freeze hook:
//   ovtest.scr_take      take the picture (the machine has to be frozen: the menu is open); `lost` counts the times the base took it back
//   ovtest.scr_show      draw the pattern A (blue, a yellow box) into the first buffer and show it in the middle of the output at half its size, wait for the flip
//   ovtest.scr_flip      draw the other pattern (A: blue, B: green with a magenta box) into the buffer that is not shown, show it, wait for the flip: one flip per call
//   ovtest.scr_give      give the picture back
//   ovtest.scr_freeze    api->screen->freeze(0): a freeze the library starts, the menu shows; ovtest.scr_freeze_take the same with SCR_FREEZE_TAKE (the picture is the library's)
//   ovtest.scr_state     the answer says "held=H lost=N frozen=F": the state of the group for this library
//   ovtest.hooks         the answer says "start=N closed=M": the calls of the core's hooks freeze_start and menu_closed (build.sh makes the example's library export this library's table)
//   ovtest.put_rom       takes the image of the ROM role of ovtest.toml (T378): the menu names the version of the file
// The element's name, place and size are the UI TOML's (ovtest.toml, [[element]] "ovtest": 160 x 40 above the bottom edge); this library only holds the surface.
// Base 4.0 loads no library file (T239.3 D58): this is a register library, `int ovtest_register(const LibApi *, LibRecord *)`, which the test core's app links through its TOML B
// (library.toml, appended to the core's TOML B by build.sh; the base calls it at start through LibLoader::link).
#include "libapi.h"
#include "libfmt.h"

#define EL_W 160
#define EL_H 40
#define COL_RED   0xF800
#define COL_WHITE 0xFFFF

#include "core_hooks.h"
#include <stddef.h>

static const LibApi *g_api;
static uint16_t g_px[EL_W * EL_H];
static int g_el;                                      // the handle of the element, 0: none

static void say(OpOut &o, const char *s)
{
    int i = 0;
    while (s[i] && i < o.msglen - 1) {
        o.msg[i] = s[i];
        i++;
    }
    o.msg[i] = 0;
}

static bool have_service(OpOut &o)
{
    if (!LIB_API_COVERS(g_api, overlay) || !g_api->overlay) {
        say(o, "no overlay service");
        return false;
    }
    return true;
}

static int op_show(CoreCtx *, const OpArgs &, OpOut &o)
{
    if (!have_service(o)) {
        return OPE_FAILED;
    }
    for (int y = 0; y < EL_H; y++) {
        for (int x = 0; x < EL_W; x++) {
            const bool frame = x < 2 || y < 2 || x >= EL_W - 2 || y >= EL_H - 2;
            g_px[y * EL_W + x] = frame ? COL_WHITE : COL_RED;
        }
    }
    const SvcSurface sf = { g_px, (uint32_t)sizeof(g_px), EL_W, EL_H };
    g_api->overlay->text(&sf, 8, 12, "OVT", COL_WHITE);
    const int h = g_api->overlay->show("ovtest", &sf);
    if (h < 0) {
        say(o, g_api->overlay->error(h));
        return OPE_FAILED;
    }
    g_el = h;
    say(o, "shown");
    return OPE_OK;
}

static int op_remove(CoreCtx *, const OpArgs &, OpOut &o)
{
    if (!have_service(o)) {
        return OPE_FAILED;
    }
    const int r = g_el ? g_api->overlay->remove(g_el) : 0;
    g_el = 0;
    if (r < 0) {
        say(o, g_api->overlay->error(r));
        return OPE_FAILED;
    }
    say(o, "removed");
    return OPE_OK;
}

#define VC_W 376
#define VC_H 283
#define VC_OFF    0x00D00000u                   // VC20_FB_ADDR (0x01D00000) less the start of the core's DDR2 window (0x01000000)
#define VC_STRIDE 0x00100000u                   // VC20_FB_STRIDE_BYTES
#define VC_NBUF   4

static int op_paint(CoreCtx *, const OpArgs &, OpOut &o)
{
    static const uint16_t bars[8] = { 0xF800, 0x07E0, 0x001F, 0xFFE0, 0xF81F, 0xFFFF, 0x8410, 0x4208 };   // the two on the right are dim: the PAUSED tag is found by its bright pixels
    static uint16_t line[VC_W];
    for (int x = 0; x < VC_W; x++) {
        line[x] = bars[x * 8 / VC_W];
    }
    for (int b = 0; b < VC_NBUF; b++) {
        for (int y = 0; y < VC_H; y++) {
            g_api->io->ddr_write(VC_OFF + (uint32_t)b * VC_STRIDE + (uint32_t)y * VC_W * 2u, line, sizeof(line));
        }
    }
    say(o, "painted");
    return OPE_OK;
}

static int op_pause(CoreCtx *, const OpArgs &, OpOut &o)
{
    g_api->ctx->set_paused(true);
    say(o, "paused");
    return OPE_OK;
}

static int op_resume(CoreCtx *, const OpArgs &, OpOut &o)
{
    g_api->ctx->set_paused(false);
    say(o, "resumed");
    return OPE_OK;
}

static int op_hide(CoreCtx *, const OpArgs &, OpOut &o)
{
    if (!have_service(o)) {
        return OPE_FAILED;
    }
    g_api->overlay->menu_hide();
    say(o, "hide asked");
    return OPE_OK;
}

static int op_show_menu(CoreCtx *, const OpArgs &, OpOut &o)
{
    if (!have_service(o)) {
        return OPE_FAILED;
    }
    g_api->overlay->menu_show();
    say(o, "show asked");
    return OPE_OK;
}

// ---- the screen group (T335) -----------------------------------------------------------------------------------------------------------------------------------------------
#define SC_W 320
#define SC_H 180
static uint16_t *g_sbuf[2];                            // 16-byte aligned buffers of SC_W x SC_H, from api->mem
static void *g_sraw[2];
static int g_shown = -1;                               // the buffer on the layer, -1: none
static int g_lost, g_freeze_calls, g_closed_calls;
static int g_x, g_y, g_ow, g_oh;                       // where the picture lies in the output

static void scr_lost(void *) { g_lost++; }
static void hook_freeze_start(void) { g_freeze_calls++; }
static void hook_menu_closed(void) { g_closed_calls++; }
static int hook_done(char *, int) { return 0; }
// The hooks of the test core: build.sh makes the example's library export this table (it names no other)
extern "C" const CoreHooks ovtest_hooks = { (uint32_t)sizeof(CoreHooks), hook_done, hook_done, 0, 0, 0, 0, 0, hook_menu_closed, 0, 0, 0, 0, 0, 0, hook_freeze_start };

static bool have_screen(OpOut &o)
{
    if (!LIB_API_COVERS(g_api, screen) || !g_api->screen) {
        say(o, "no screen service");
        return false;
    }
    return true;
}

static int fail_scr(OpOut &o, int rc)
{
    say(o, g_api->screen->error(rc));
    return OPE_FAILED;
}

static void paint(uint16_t *px, bool b)
{
    const uint16_t bg = b ? 0x07E0 : 0x001F, box = b ? 0xF81F : 0xFFE0;           // A: blue with a yellow box, B: green with a magenta box; nothing white
    for (int y = 0; y < SC_H; y++) {
        for (int x = 0; x < SC_W; x++) {
            px[y * SC_W + x] = (x >= SC_W / 2 - 40 && x < SC_W / 2 + 40 && y >= SC_H / 2 - 22 && y < SC_H / 2 + 23) ? box : bg;
        }
    }
}

static bool buffers()
{
    for (int i = 0; i < 2; i++) {
        if (!g_sbuf[i]) {
            g_sraw[i] = g_api->mem->malloc(SC_W * SC_H * 2 + 15);
            if (!g_sraw[i]) {
                return false;
            }
            g_sbuf[i] = (uint16_t *)(((uintptr_t)g_sraw[i] + 15) & ~(uintptr_t)15);
        }
    }
    return true;
}

// The picture in the middle of the output at half the output's size (a layer with a free output size), else at the largest whole factor that fits half of it.
static bool layout()
{
    SvcScreenInfo i;
    i.size = sizeof(i);
    if (g_api->screen->info(&i) != SCR_OK || !i.out_w || !i.out_h) {
        return false;
    }
    if (i.caps & SCR_CAP_FREE_SIZE) {
        g_ow = i.out_w / 2;
        g_oh = i.out_h / 2;
    } else {
        int f = i.out_w / 2 / SC_W < i.out_h / 2 / SC_H ? i.out_w / 2 / SC_W : i.out_h / 2 / SC_H;
        f = f < 1 ? 1 : f > 3 ? 3 : f;
        g_ow = SC_W * f;
        g_oh = SC_H * f;
    }
    g_x = (i.out_w - g_ow) / 2;
    g_y = (i.out_h - g_oh) / 2;
    return true;
}

static int op_scr_take(CoreCtx *, const OpArgs &, OpOut &o)
{
    if (!have_screen(o)) {
        return OPE_FAILED;
    }
    const int rc = g_api->screen->take(scr_lost, 0);
    if (rc != SCR_OK) {
        return fail_scr(o, rc);
    }
    g_shown = -1;
    say(o, "taken");
    return OPE_OK;
}

static int op_scr_show(CoreCtx *, const OpArgs &, OpOut &o)
{
    if (!have_screen(o)) {
        return OPE_FAILED;
    }
    if (!buffers() || !layout()) {
        say(o, "no buffers or no output size");
        return OPE_FAILED;
    }
    paint(g_sbuf[0], false);
    const SvcSurface sf = { g_sbuf[0], (uint32_t)SC_W * SC_H * 2, SC_W, SC_H };
    int rc = g_api->screen->show(&sf, g_x, g_y, g_ow, g_oh);
    if (rc == SCR_OK) {
        rc = g_api->screen->wait_flip(200);
    }
    if (rc != SCR_OK) {
        return fail_scr(o, rc);
    }
    g_shown = 0;
    say(o, "shown");
    return OPE_OK;
}

static int op_scr_flip(CoreCtx *, const OpArgs &, OpOut &o)
{
    if (!have_screen(o)) {
        return OPE_FAILED;
    }
    if (!buffers() || !layout()) {
        say(o, "no buffers or no output size");
        return OPE_FAILED;
    }
    const int back = g_shown == 0 ? 1 : 0;                                         // never the one that is shown
    paint(g_sbuf[back], back == 1);
    const SvcSurface sf = { g_sbuf[back], (uint32_t)SC_W * SC_H * 2, SC_W, SC_H };
    int rc = g_api->screen->show(&sf, g_x, g_y, g_ow, g_oh);
    if (rc == SCR_OK) {
        rc = g_api->screen->wait_flip(200);
    }
    if (rc != SCR_OK) {
        return fail_scr(o, rc);
    }
    g_shown = back;
    say(o, back ? "flipped to B" : "flipped to A");
    return OPE_OK;
}

static int op_scr_give(CoreCtx *, const OpArgs &, OpOut &o)
{
    if (!have_screen(o)) {
        return OPE_FAILED;
    }
    const int rc = g_api->screen->give_back();
    if (rc != SCR_OK) {
        return fail_scr(o, rc);
    }
    g_shown = -1;
    say(o, "given back");
    return OPE_OK;
}

static int scr_freeze_with(OpOut &o, uint32_t flags)
{
    if (!have_screen(o)) {
        return OPE_FAILED;
    }
    const int rc = g_api->screen->freeze(flags, scr_lost, 0);
    if (rc != SCR_OK) {
        return fail_scr(o, rc);
    }
    g_shown = -1;
    say(o, "freeze asked");
    return OPE_OK;
}
static int op_scr_freeze(CoreCtx *, const OpArgs &, OpOut &o) { return scr_freeze_with(o, 0); }
static int op_scr_freeze_take(CoreCtx *, const OpArgs &, OpOut &o) { return scr_freeze_with(o, SCR_FREEZE_TAKE); }

static int op_scr_state(CoreCtx *, const OpArgs &, OpOut &o)
{
    if (!have_screen(o)) {
        return OPE_FAILED;
    }
    SvcScreenInfo i;
    i.size = sizeof(i);
    const int rc = g_api->screen->info(&i);
    if (rc != SCR_OK) {
        return fail_scr(o, rc);
    }
    char t[64];
    int n = 0;
    const char *k = "held=";
    for (; *k; k++) t[n++] = *k;
    t[n++] = (i.state & SCR_ST_HELD) ? '1' : '0';
    for (k = " frozen="; *k; k++) t[n++] = *k;
    t[n++] = (i.state & SCR_ST_FROZEN) ? '1' : '0';
    for (k = " lost="; *k; k++) t[n++] = *k;
    t[n++] = (char)('0' + (g_lost % 10));
    t[n] = 0;
    say(o, t);
    return OPE_OK;
}

static int op_hooks(CoreCtx *, const OpArgs &, OpOut &o)
{
    char t[48];
    int n = 0;
    const char *k = "start=";
    for (; *k; k++) t[n++] = *k;
    t[n++] = (char)('0' + (g_freeze_calls % 10));
    for (k = " closed="; *k; k++) t[n++] = *k;
    t[n++] = (char)('0' + (g_closed_calls % 10));
    t[n] = 0;
    say(o, t);
    return OPE_OK;
}

// T378 S4: the ROM role of ovtest.toml; the test core has no ROM memory, so the image is only counted
static int op_put_rom(CoreCtx *, const OpArgs &a, OpOut &o)
{
    say(o, a.len(0) == 8192 ? "taken" : "wrong size");
    return a.len(0) == 8192 ? OPE_OK : OPE_FAILED;
}
static const ArgSpec put_rom_args[] = { ARG_BLOB("data") };

static const char *status_text(CoreCtx *) { return g_el ? "ovtest shown" : "ovtest idle"; }

static const LibOpDecl ops[] = {
    { "ovtest.show", 0, 0, op_show },
    { "ovtest.remove", 0, 0, op_remove },
    { "ovtest.paint", 0, 0, op_paint },
    { "ovtest.pause", 0, 0, op_pause },
    { "ovtest.resume", 0, 0, op_resume },
    { "ovtest.hide", 0, 0, op_hide },
    { "ovtest.show_menu", 0, 0, op_show_menu },
    { "ovtest.scr_take", 0, 0, op_scr_take },
    { "ovtest.scr_show", 0, 0, op_scr_show },
    { "ovtest.scr_flip", 0, 0, op_scr_flip },
    { "ovtest.scr_give", 0, 0, op_scr_give },
    { "ovtest.scr_freeze", 0, 0, op_scr_freeze },
    { "ovtest.scr_freeze_take", 0, 0, op_scr_freeze_take },
    { "ovtest.scr_state", 0, 0, op_scr_state },
    { "ovtest.hooks", 0, 0, op_hooks },
    { "ovtest.put_rom", put_rom_args, 1, op_put_rom },
};
static const LibStateDecl states[] = { { "ovtest.status", status_text } };

extern "C" int ovtest_register(const LibApi *api, LibRecord *out)
{
    if (api->abi_major != U2A_ABI_MAJOR) {
        return 1;
    }
    g_api = api;
    out->ops = ops;
    out->nops = (int)(sizeof(ops) / sizeof(ops[0]));
    out->states = states;
    out->nstates = 1;
    return 0;
}
