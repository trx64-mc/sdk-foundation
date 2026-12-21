// SPDX-License-Identifier: GPL-3.0-or-later
// Made from the example core's file (cores/example/app/tests/test_example.cc). Owned by this core, yours to change; it is not part of the host contract.
//
// The host test of the @CORE_NAME@ core's library (lib/@CORE_ID@.cc), built with the host's C++ compiler against the pinned SDK's include/ and the driver
// table of app/gateware.toml (the SDK's tools/descrec.py drivers). `bash tools/test.sh` builds and runs it with the host C++ compiler against the SDK restored by `trx64mc-cli restore` (`--require-sdk` fails without the SDK). A fake LibApi stands in for the base: the core's register window as an array, the board's System Mode, the settings.
//   L1  the library registers: its operations, its state, the export corehooks at major 1 reaching the member start
//   L2  init sets CTRL b0 (the hold) and release clears it, the other bits of CTRL stay: Reset and Restart Core hold and release the machine
//   L3  @CORE_ID@.set_system: the System Mode goes to the board (picture_set_system), VMODE b0 is set for NTSC and PAL-60 and cleared for PAL, and the
//       app never writes C64_VIDEOFORMAT (io->video_format)
//   L4  start applies the stored "Video system" through the settings (the operation @CORE_ID@.set_system with the value in force)
//   L5  a base of another major is refused
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include "libapi.h"
#include "libfmt.h"
#include "core_hooks.h"
#include "drvtab.h"

extern "C" int @CORE_ID@_register(const LibApi *api, LibRecord *out);

static int fails;
#define CHECK(c) do { const bool ok_ = (c); printf("%s line %d: %s\n", ok_ ? "ok  " : "FAIL", __LINE__, #c); fails += !ok_; } while (0)

// ---- the base, as far as the library uses it
static uint8_t regs[0x10000];                // the core's window, offsets from 0x101A0000
static int board_sys = -1, video_format_calls = 0;
static uint8_t io_rd(uint32_t r) { return r < sizeof regs ? regs[r] : 0; }
static void io_wr(uint32_t r, uint8_t v) { if (r < sizeof regs) regs[r] = v; }
static void io_video_format(uint8_t) { video_format_calls++; }
static void board_video_set_system(int sys) { board_sys = sys; }

static LibRecord rec;
static int stored_system = 0;                // the value of "Video system" in force
static int settings_find(const char *key) { return strcmp(key, "Video system") == 0 ? 7 : -1; }
static int settings_value(int ix) { return ix == 7 ? stored_system : -1; }
static void settings_apply(int ix)           // the base: the setting's apply operation with the value in force
{
    for (int i = 0; ix == 7 && i < rec.nops; i++) {
        if (strcmp(rec.ops[i].name, "@CORE_ID@.set_system") == 0) {
            OpArgs a;
            OpOut o;
            char msg[80] = "";
            memset(&a, 0, sizeof a);
            memset(&o, 0, sizeof o);
            a.n = 1;
            a.iv[0] = stored_system;
            o.msg = msg;
            o.msglen = sizeof msg;
            rec.ops[i].fn(0, a, o);
        }
    }
}

static uint32_t off(uint32_t addr) { return addr - DRV_ident_ADDR; }

static int set_system(int v)
{
    char msg[80] = "";
    OpArgs a;
    OpOut o;
    memset(&a, 0, sizeof a);
    memset(&o, 0, sizeof o);
    a.n = 1;
    a.iv[0] = v;
    o.msg = msg;
    o.msglen = sizeof msg;
    for (int i = 0; i < rec.nops; i++) {
        if (strcmp(rec.ops[i].name, "@CORE_ID@.set_system") == 0) {
            return rec.ops[i].fn(0, a, o);
        }
    }
    return -1000;
}

int main()
{
    SvcIo io;
    SvcBoard board;
    SvcSettings settings;
    LibApi api;
    memset(&io, 0, sizeof io);
    memset(&board, 0, sizeof board);
    memset(&settings, 0, sizeof settings);
    memset(&api, 0, sizeof api);
    memset(&rec, 0, sizeof rec);
    io.size = sizeof io;
    io.rd = io_rd;
    io.wr = io_wr;
    io.video_format = io_video_format;
    board.size = sizeof board;
    board.video_set_system = board_video_set_system;
    settings.size = sizeof settings;
    settings.find = settings_find;
    settings.value = settings_value;
    settings.apply = settings_apply;
    api.struct_size = sizeof api;
    api.abi_major = U2A_ABI_MAJOR;
    api.abi_minor = U2A_BASE_MINOR;
    api.io = &io;
    api.board = &board;
    api.settings = &settings;

    // L1
    CHECK(@CORE_ID@_register(&api, &rec) == 0);
    bool save = false, sys = false;
    for (int i = 0; i < rec.nops; i++) {
        save = save || strcmp(rec.ops[i].name, "@CORE_ID@.save") == 0;
        sys = sys || (strcmp(rec.ops[i].name, "@CORE_ID@.set_system") == 0 && rec.ops[i].nargs == 1);
    }
    CHECK(rec.nops == 2 && save && sys);
    CHECK(rec.nstates == 1 && strcmp(rec.states[0].name, "@CORE_ID@.frames") == 0);
    CHECK(rec.nexport_list == 1 && strcmp(rec.export_list[0].name, "corehooks") == 0 && rec.export_list[0].major == 1);
    const CoreHooks *h = (const CoreHooks *)rec.export_list[0].table;
    CHECK(h && h->size == rec.export_list[0].size && h->size == offsetof(CoreHooks, menu_closed));
    CHECK(h && h->init && h->release && h->start && !h->warm_reset && !h->cold_start);
    if (!h || !h->init || !h->release || !h->start) {
        printf("test_@CORE_ID@: FAILED\n");
        return 1;
    }

    // L2
    char msg[80] = "";
    const uint32_t ctrl = off(DRV_machine_ctrl_ADDR), vmode = off(DRV_machine_vmode_ADDR);
    regs[ctrl] = 0x02;
    CHECK(h->init(msg, sizeof msg) == 0 && regs[ctrl] == 0x03);
    CHECK(h->release(msg, sizeof msg) == 0 && regs[ctrl] == 0x02);

    // L3
    CHECK(set_system(1) == OPE_OK && board_sys == 1 && regs[vmode] == 1);
    CHECK(set_system(0) == OPE_OK && board_sys == 0 && regs[vmode] == 0);
    CHECK(set_system(2) == OPE_OK && board_sys == 2 && regs[vmode] == 1);
    CHECK(video_format_calls == 0);

    // L4
    set_system(0);
    stored_system = 1;
    CHECK(h->start(msg, sizeof msg) == 0 && board_sys == 1 && regs[vmode] == 1 && video_format_calls == 0);

    // L5
    api.abi_major = U2A_ABI_MAJOR + 1;
    CHECK(@CORE_ID@_register(&api, &rec) != 0);

    printf(fails ? "test_@CORE_ID@: FAILED\n" : "test_@CORE_ID@: ok\n");
    return fails ? 1 : 0;
}
