// SPDX-License-Identifier: GPL-3.0-or-later
// Made from the example core's file (cores/example/app/lib/example.cc). Owned by this core, yours to change; it is not part of the host contract.
// What this file fixes: a picture of W x H = 352 x 200 RGB565 pixels, rows of W x 2 bytes packed (the host's stride, the same numbers as app/desc.toml [video] w and h
// and the frame writer's COLS and LINES).
//
// The code of the @CORE_NAME@ core (the library `@CORE_ID@` of app/sdk.toml, the hooks desc.toml names): the core hooks, two operations and one state.
//   init, release    hold the machine and let it go (CTRL b0): the base's Reset and Restart Core hold and release with these two calls
//   start            the "Video system" in force once more at the start (the hooks below say why)
//   @CORE_ID@.save     the picture on the screen as a BMP file shot_NNN.bmp in the core's folder (cores/@CORE_ID@/ beside the .cor, on the USB stick
//                    or the SD card it was started from): file access through the base (svc fs), the frame buffer through the DDR2 window (svc io)
//   @CORE_ID@.set_system  the setting "Video system": the System Mode of the host's outputs and the 60 Hz raster (VMODE b0)
//   @CORE_ID@.frames   the frame counter of the gateware (INFO, 0x0A8): it rises while the picture runs and stands while the menu has it frozen
// Both are reachable over the network as every operation of the app is (the base's REST service: GET /v1/state, POST /v1/ops).
// The registers are named by the driver table the SDK generates from gateware.toml (DRV_<block>_<property>_ADDR), relative to the core window.
#include <stddef.h>
#include <stdint.h>
#include "libapi.h"
#include "libfmt.h"
#include "core_hooks.h"
#include "drvtab.h"
#include "bmp.h"

namespace {

const LibApi *g_api;

enum { W = 352, H = 200, ROW = W * 2, DDR_WINDOW = 0x01000000 };
uint8_t g_file[BMP565_HEADER + ROW * H];
char g_frames[16];

uint32_t reg(uint32_t addr) { return addr - DRV_ident_ADDR; }

uint32_t rd32(uint32_t addr)
{
    uint32_t v = 0;
    for (int i = 3; i >= 0; i--) {
        v = (v << 8) | g_api->io->rd(reg(addr) + (uint32_t)i);
    }
    return v;
}

int fail(OpOut &o, const char *why)
{
    int p = 0;
    str_add(o.msg, o.msglen, &p, why);
    return OPE_FAILED;
}

int save(CoreCtx *, const OpArgs &, OpOut &o)
{
    if (!g_api->io || !g_api->ctx || !g_api->fs) {
        return fail(o, "No register window or file service");
    }
    const uint8_t latest = g_api->io->rd(reg(DRV_video_fb_latest_ADDR));
    if (!(latest & 0x80)) {
        return fail(o, "No complete frame yet");
    }
    const uint32_t base = rd32(DRV_video_fb_base_ADDR), stride = rd32(DRV_video_fb_stride_ADDR);
    if (base < DDR_WINDOW) {
        return fail(o, "The frame buffer lies below the DDR2 window");
    }
    const uint32_t off = base - DDR_WINDOW + (latest & 3u) * stride;
    const uint32_t size = bmp565_header(g_file, W, H);
    for (int y = 0; y < H; y++) {
        g_api->io->ddr_read(off + (uint32_t)y * ROW, g_file + BMP565_HEADER + (H - 1 - y) * ROW, ROW);
    }
    char dir[200], path[240];
    if (!g_api->ctx->core_folder(nullptr, dir, sizeof dir)) {
        return fail(o, "Not started from a .cor: no core folder");
    }
    for (uint32_t n = 0; n < 1000; n++) {
        int p = 0;
        str_add(path, sizeof path, &p, dir);
        str_add(path, sizeof path, &p, "/shot_");
        str_num(path, sizeof path, &p, n, 3);
        str_add(path, sizeof path, &p, ".bmp");
        uint64_t sz;
        bool isdir;
        if (g_api->fs->stat(path, &sz, &isdir)) {
            continue;
        }
        if (!g_api->fs->save(path, g_file, size)) {
            return fail(o, "The medium refused the file");
        }
        int q = 0;
        str_add(o.msg, o.msglen, &q, "Saved ");
        str_add(o.msg, o.msglen, &q, path);
        return OPE_OK;
    }
    return fail(o, "shot_000.bmp to shot_999.bmp exist already");
}

// The System Mode of the host's outputs and the raster that goes with it (core-example #8, verified on the board with a Vectrex and an Intellivision
// core): board->video_set_system (the base's picture_set_system: the 50 or 60 Hz HDMI row, the System Mode the menu shows) and nothing else of the
// host. No io->video_format (C64_VIDEOFORMAT): that moves sys_clk, the reference of the HDMI synthesizer, and HDMI runs at 62 Hz (NTSC) or 52 Hz
// (PAL-60). Then VMODE b0, which the raster on pix_y follows (layer2_@CORE_ID@.v): the A/V port runs 60 Hz below 288 lines. VMODE is a register of its
// own: a reg_bind register is written whole from its settings at every commit, and a bit of another meaning in it would be cleared.
enum { SYS_PAL = 0, SYS_NTSC = 1, SYS_PAL60 = 2 };

void set_system(int sys)
{
    g_api->board->video_set_system(sys);
    g_api->io->wr(reg(DRV_machine_vmode_ADDR), sys == SYS_NTSC || sys == SYS_PAL60 ? 1 : 0);
}

int set_system_op(CoreCtx *, const OpArgs &a, OpOut &o)
{
    if (!g_api->io || !g_api->board) {
        return fail(o, "No register window or board service");
    }
    const int v = a.i(0);
    set_system(v < SYS_PAL || v > SYS_PAL60 ? SYS_PAL : v);
    return OPE_OK;
}

const char *frames(CoreCtx *)
{
    int p = 0;
    str_num(g_frames, sizeof g_frames, &p, g_api && g_api->io ? rd32(DRV_machine_frames_ADDR) : 0, 1);
    return g_frames;
}

const ArgSpec system_arg[] = { ARG_INT("value", SYS_PAL, SYS_PAL60) };
const LibOpDecl ops[] = { { "@CORE_ID@.save", nullptr, 0, save }, { "@CORE_ID@.set_system", system_arg, 1, set_system_op } };
const LibStateDecl states[] = { { "@CORE_ID@.frames", frames } };

// ---- the core hooks (core_hooks.h; their meaning is MultiCore's coreapp/src/desc.h, CoreDesc::init and release)
// init holds the machine, release lets it go. The base's Reset (the task "Reset", machine.cold_reset) is init, the reset-time settings, reset_ms of
// desc.toml, release. Restart Core (machine.restart) is the cold_start hook when a core has one (this one has none), then init, the ROMs, every
// setting, reset_ms, release (MultiCore coreapp/src/boot.cc, boot_restart and reload). A start is init, every setting, release, then start. With
// hooks that do nothing neither entry resets the machine (audit A34). The hold is CTRL b0, which holds the picture's raster and frame counter in
// reset (@CORE_ID@_video.v); the other bits of CTRL stay as they are.
int ctrl_hold(bool on, char *msg, int msglen)
{
    if (!g_api->io) {
        int p = 0;
        str_add(msg, msglen, &p, "No register window");
        return 1;
    }
    const uint32_t r = reg(DRV_machine_ctrl_ADDR);
    const uint8_t v = g_api->io->rd(r);
    g_api->io->wr(r, on ? (uint8_t)(v | 1u) : (uint8_t)(v & ~1u));
    return 0;
}
int hook_init(char *msg, int msglen) { return ctrl_hold(true, msg, msglen); }
int hook_release(char *msg, int msglen) { return ctrl_hold(false, msg, msglen); }

// start runs once, after the groups of the api exist and after the base applied every setting at the start (MultiCore coreapp/src/boot.cc
// boot_apply_settings, run.cc hooks_start), so @CORE_ID@.set_system has run by then and this call finds both already in force. It is the place
// for what a core sets once at its start: a core whose machine has one system and no such setting makes its video_set_system call and sets its
// raster bit here.
int hook_start(char *, int)
{
    const int ix = g_api->settings ? g_api->settings->find("Video system") : -1;
    if (ix >= 0) {
        g_api->settings->apply(ix);           // the operation @CORE_ID@.set_system with the value in force
    }
    return 0;
}

// The table reaches the member start (`size` and the size of the export end before menu_closed): the base calls init, release and start and no
// member after them.
const CoreHooks hooks = { offsetof(CoreHooks, menu_closed), hook_init, hook_release, 0, 0, 0, 0, hook_start };
const LibExportDecl exports[] = { { "corehooks", 1, &hooks, (uint32_t)offsetof(CoreHooks, menu_closed) } };

}  // namespace

extern "C" int @CORE_ID@_register(const LibApi *api, LibRecord *out)
{
    if (api->abi_major != U2A_ABI_MAJOR) {
        return 1;
    }
    g_api = api;
    out->ops = ops;
    out->nops = 2;
    out->states = states;
    out->nstates = 1;
    out->export_list = exports;
    out->nexport_list = 1;
    return 0;
}
