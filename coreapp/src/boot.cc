#include "boot.h"
#include "romapi.h"
#include "ops_glue.h"
#include "video.h"
#include "regset.h"
#include "engines.h"
#include "mediaapi.h"
#include "picture.h"
#include "wbwhy.h"
#include "exec.h"
#include <stdio.h>
#include <string.h>
#include "keyboard.h"
#include "restinput.h"

void boot_apply_settings(CoreCtx *c, bool all)
{
    picture_auto(true);                           // T288 D5: a Picture change in here is the start's, not the person's (the menu, REST and the web call regset_apply_setting directly)
    regset_apply(c, all);
    picture_auto(false);
}

// The one release of the machine at the end of every start (start, reload, restart, cold reset, the media set): a bitstream that run.cc found not to be this core's (P1-4,
// CoreCtx::identity_refused) is never released, whatever asks; the answer is the reason of the start notice.
static int release_core(CoreCtx *c, char *msg, int msglen)
{
    if (c->identity_refused) {
        snprintf(msg, msglen, "%s", c->identity_why);
        return 1;
    }
    c->desc->release(c, msg, msglen);
    c->started = true;
    return 0;
}

int boot_finish(CoreCtx *c, char *msg, int msglen)
{
    const CoreDesc *d = c->desc;
    if (c->video && !c->video->ready()) {
        c->video->init();
    }
    boot_apply_settings(c, true);
    if (c->media_restoring) {
        return 0;                                 // T180 D2: the start (or the media set) releases the machine once, after the media are in; the settings that depend on the program are in
    }
    c->io->delay_ms(d->reset_ms);
    return release_core(c, msg, msglen);
}

// T298: the program slot of a hooks core (CoreDesc::hooks_lib) that needs a program. Names compare as mount_notify does: no colon at the end, case ignored.
static bool slot_name_is(const char *a, const char *b)
{
    size_t la = strlen(a), lb = strlen(b);
    la -= la && a[la - 1] == ':';
    lb -= lb && b[lb - 1] == ':';
    return la == lb && !strncasecmp(a, b, la);
}

static bool ext_listed(const char *exts, const char *ext)
{
    if (!exts || !ext) {
        return false;
    }
    const size_t n = strlen(ext) - (ext[0] == '.');
    ext += ext[0] == '.';
    for (const char *p = exts; *p;) {
        while (*p == ',' || *p == ' ' || *p == '.') {
            p++;
        }
        size_t l = 0;
        while (p[l] && p[l] != ',' && p[l] != ' ') {
            l++;
        }
        if (l == n && !strncasecmp(p, ext, n)) {
            return true;
        }
        p += l;
    }
    return false;
}

// The [mount] slot the program file type mounts into: the one whose name a [[media]] entry takes that lists program_ext; with exactly one slot and no such entry, slot 0.
static int program_slot(const CoreDesc *d)
{
    const MountSlots *ms = d->mount_slots;
    for (int m = 0; m < d->nmedia; m++) {
        if (!ext_listed(d->media[m].exts, d->program_ext)) {
            continue;
        }
        for (int i = 0; i < ms->n; i++) {
            if (slot_name_is(ms->names[i], d->media[m].name)) {
                return i;
            }
        }
    }
    return ms->n == 1 ? 0 : -1;
}

// `release`: this call may release the machine when a program arrives (the after-operation sync); false where the caller releases itself (the start, a config load).
static void sync_program(CoreCtx *c, bool release)
{
    static bool busy;
    const CoreDesc *d = c->desc;
    if (busy || !d || !d->hooks_lib || !d->needs_program) {
        return;                                   // a core with its own code sets program_loaded itself (the NES): never overridden
    }
    if (c->lock && !c->lock->mine()) {
        return;                                   // an operation on the menu task without the core lock (a direct key row): slot_spec and init are "Task: lock"; the next locked operation catches the change
    }
    const int s = d->mount_slots && d->mount_slots->n > 0 ? program_slot(d) : -1;
    if (s < 0) {
        if (!c->program_slot_told) {
            c->program_slot_told = true;
            printf("[core] needs_program: no [mount] slot takes %s (a [[media]] entry that lists it, or one slot): the core waits as the record says\n", d->program_ext);
        }
        return;
    }
    const char *spec = d->mount_slots->spec(c, s);
    const bool have = spec && spec[0];
    if (have == c->program_loaded) {
        return;
    }
    if (c->media_restoring) {
        return;                                   // a restore or a config's mounts (a nested eject too): the flag is set after them, by the start or the config load; they release once
    }
    c->program_loaded = have;
    char msg[160];
    msg[0] = 0;
    busy = true;
    if (!have) {
        if (c->started) {
            d->init(c, msg, sizeof(msg));         // the hold, as the NES's eject holds: the menu cannot close until the next program
            printf("[core] program slot emptied: the machine is held\n");
        }
    } else if (release) {                         // not at the start or in a config load: they release
        printf("[core] program slot filled: starting\n");
        if (boot_finish(c, msg, sizeof(msg))) {
            snprintf(c->notice, sizeof(c->notice), "%s", msg);
            c->notice_pending = true;
        }
    }
    busy = false;
}

void program_sync(CoreCtx *c) { sync_program(c, true); }
void program_sync_flag(CoreCtx *c) { sync_program(c, false); }

static int need_program(CoreCtx *c, char *msg, int msglen)
{
    if (c->desc->needs_program && !c->program_loaded) {
        snprintf(msg, msglen, "%s first.", c->desc->needs_program);
        return 1;
    }
    return 0;
}

bool boot_offers_return(const CoreCtx *c)
{
    return !c->board || c->board->can_return_host;
}

bool boot_leave_key(int key)
{
    return key == KEY_BREAK || key == KEY_ESCAPE;
}

bool boot_cancel_key(int key)
{
    const int left_arrow = 0x60;                  // the C64 matrix's left arrow (the menu aliases it to ESC, its job's cancel)
    return key == KEY_ESCAPE || key == left_arrow;
}

BootResult boot_start(CoreCtx *c, BootUi *ui)
{
    const CoreDesc *d = c->desc;
    char msg[400];                              // the sentence of an image that can also be made from its parts names them (T258): longer than an operation's message (OP_MSG_MAX)
    if (d->romset || d->window_media || d->sector_media || d->mouse) {
        engines_of(c);                            // made here, on the one task there is, before any other task asks for it
    }
    if (d->init) {
        d->init(c, msg, sizeof(msg));
    }
    // step 4: the ROMs (the block "roms", romapi.h): as often as it takes. The core is never released with a required ROM missing or a file that did not go in; inserting the medium is all it takes to go on.
    // A core whose record names no ROM has no wait screen.
    if (const RomsApi *rx = roms_api()) {
        rx->start(c, ui);
    } else if (d->nroms || d->romset) {
        for (;;) {                                // the record names ROMs and the application has no block for them: never released without them
            ui->message("ROM files", "This application was built without the ROM block.", true);
            ui->tick();
            c->io->delay_ms(500);
        }
    }
    // steps 5 and 6: the window (the layer is the run loop's to hand over), the settings
    if (c->video) {
        c->video->init();
    }
    boot_apply_settings(c, true);
    mx_restore(c, ui);                            // T180 D2: with "Persist medium mounts" the media of the last run, so that the core sees them from its first cycle
    c->after_op = program_sync;                   // T298: from here a mount or an eject of a hooks core's program slot, by whatever operation, is seen
    c->op_gate = media_api() ? media_api()->op_gate : 0;   // T312 (final review A5): an operation that changes a slot is refused while the menu's config job waits
    program_sync_flag(c);                         // a hooks core's program is what its slot holds
    if (d->needs_program && !c->program_loaded) {
        return BOOT_WAITING_PROGRAM;
    }
    // step 7
    if (release_core(c, msg, sizeof(msg))) {
        return BOOT_WAITING_PROGRAM;              // a bitstream that is not this core's: held
    }
    return BOOT_RUNNING;
}

static int reload(CoreCtx *c, char *msg, int msglen, bool rescan, bool cold = false);

// T154, T180 D4: a reset, a reload and a restart come after the media: everything pending for a writable medium is written back first (media_writeback).
// A write-back that fails stops the action, the medium stays mounted and the reason is the answer (no silent loss).
static int flush_first(CoreCtx *c, WbWhy why, char *msg, int msglen)
{
    if (media_writeback(c, why, msg, msglen)) {
        printf("[core] write-back failed, the action stops: %s\n", msg);
        return 1;
    }
    return 0;
}

int boot_cold_reset(CoreCtx *c, char *msg, int msglen)
{
    if (c->media_restoring) {
        boot_apply_settings(c, false);            // T180 D2: a mount that wants a reset gets its reset-time items; the machine is held and released once by the caller
        return 0;
    }
    if (flush_first(c, WB_WHY_RESET, msg, msglen)) {
        return 1;
    }
    const CoreDesc *d = c->desc;
    if (need_program(c, msg, msglen)) {
        return 1;                                 // nothing to run yet: the machine stays as it is
    }
    const RomsApi *rx = roms_api();
    if (rx && rx->stale(c)) {
        return reload(c, msg, msglen, false);     // the choice names another file than the machine holds (reload_on_change, T311 D4, T216 D16): the ROMs of the new choice go in, the core is not loaded again
    }
    printf("[core] cold reset\n");
    c->paused = false;                            // a reset runs the machine
    d->init(c, msg, msglen);                      // hold
    boot_apply_settings(c, false);                // the reset-time items go in while the core is held
    c->io->delay_ms(d->reset_ms);
    return release_core(c, msg, msglen);
}

int boot_reload(CoreCtx *c, char *msg, int msglen)
{
    if (flush_first(c, WB_WHY_RESET, msg, msglen)) {
        return 1;
    }
    return reload(c, msg, msglen, true);
}

int boot_restart(CoreCtx *c, char *msg, int msglen)
{
    if (flush_first(c, WB_WHY_CORE, msg, msglen)) {
        return 1;
    }
    // T366 D1, D3, D5: the host starts this core again, bitstream, program, ROMs and settings, with the config of this run; what is in the slots goes in again. It does not come back.
    if (c->restart_core) {
        char why[160];
        why[0] = 0;
        if (mx_keep(c, true, why, sizeof(why))) {
            const int rc = c->restart_core(c, c->config, msg, msglen);
            mx_keep(c, false, why, sizeof(why));       // still here: it did not leave
            return rc;
        }
        printf("[core] restart: %s: the ROMs are loaded again and the machine is reset, the gateware is not\n", why);
        snprintf(c->notice, sizeof(c->notice), "Restarted without loading the core itself again, so that your media stay in. %s", why);
        c->notice_pending = true;
    }
    if (need_program(c, msg, msglen)) {
        return 1;                                 // nothing to restart yet: the machine stays as it is
    }
    if (c->desc->cold_start) {
        int rc = c->desc->cold_start(c, msg, msglen);      // a flat build: the core's own cold start, then the same sequence
        if (rc) {
            return rc;
        }
    }
    return reload(c, msg, msglen, true, true);
}

// The machine RAM to zero, through the RAM window (the machine is held); in the window's memory-only mode when the core asks for it (T228 R17).
static void clear_machine_ram(CoreCtx *c)
{
    static const uint8_t zero[4096] = { 0 };
    if (c->desc->cold_ram_only) {
        c->io->ram_memonly(true);
    }
    for (uint32_t a = 0; a < c->desc->cold_ram_bytes; a += sizeof(zero)) {
        uint32_t n = c->desc->cold_ram_bytes - a;
        c->io->ram_write(a, zero, n < sizeof(zero) ? n : (uint32_t)sizeof(zero));
    }
    if (c->desc->cold_ram_only) {
        c->io->ram_memonly(false);
    }
}

static bool reg_has_after_roms(CoreCtx *c)
{
    OpRegistry *reg = ops_of(c);
    return reg && reg->find_op("machine.after_roms");
}

static int reload(CoreCtx *c, char *msg, int msglen, bool rescan, bool cold)
{
    const CoreDesc *d = c->desc;
    RomResult res[ROMS_MAX];
    const RomsApi *rx = roms_api();
    if (rx && !rx->reload_scan(c, rescan, res, msg, msglen)) {
        return 1;                                 // the machine keeps running; msg says what is missing
    }
    d->init(c, msg, msglen);                      // hold
    if (rx && d->romset && c->started) {
        rx->clear(c);                              // a cold start: no leftovers in chip, slow and fast RAM
    }
    if (cold && d->cold_ram_bytes) {
        clear_machine_ram(c);
    }
    int rc = rx ? rx->put(c, res, msg, msglen) : 0;
    if (rc) {
        return rc;                                // held, with the ROMs half in: the menu stays up and says so
    }
    if (reg_has_after_roms(c)) {
        OpResult ar;
        ops_call(c, "machine.after_roms", 0, 0, &ar);   // the ROM files the person chose go over the built-in ones
    }
    boot_apply_settings(c, cold);                 // a restart writes every setting, the live ones too, as the start does
    c->io->delay_ms(d->reset_ms);
    return release_core(c, msg, msglen);
}

int boot_warm_reset(CoreCtx *c, char *msg, int msglen)
{
    if (c->media_restoring) {
        return boot_cold_reset(c, msg, msglen);
    }
    if (flush_first(c, WB_WHY_RESET, msg, msglen)) {
        return 1;
    }
    if (need_program(c, msg, msglen)) {
        return 1;
    }
    if (c->desc->warm_reset) {
        c->desc->warm_reset(c, msg, msglen);
        return 0;
    }
    return boot_cold_reset(c, msg, msglen);
}

// T333 D7, T354 D16: a reset lets go of every key, joystick line and mouse button REST or a library holds (restinput_release_all), once, at the operation: the menu's Reset, the hotkey,
// the RPC, the command interface and the REST aliases all call machine.warm_reset or machine.cold_reset, so no way of a reset needs the routes (a core may leave them out). A reset that fails lets go of nothing.
template <int (*H)(CoreCtx *, char *, int)>
static int op_reset(CoreCtx *c, const OpArgs &a, OpOut &o)
{
    const int rc = op_hook<H>(c, a, o);
    if (rc == OPE_OK) {
        restinput_release_all();
    }
    return rc;
}

void boot_register(OpRegistry &r)
{
    r.add_op("machine.warm_reset", 0, 0, op_reset<boot_warm_reset>);
    r.add_op("machine.cold_reset", 0, 0, op_reset<boot_cold_reset>);
    r.add_op("machine.reload_roms", 0, 0, op_hook<boot_reload>);
    r.add_op("machine.restart", 0, 0, op_hook<boot_restart>);
    libtab_base_ops(r, BS_ROMS);                  // machine.put_builtin_rom: a library puts back the ROM of one role (the ROM block)
}
