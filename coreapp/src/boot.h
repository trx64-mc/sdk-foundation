// The start sequence and the resets (T93 D4 steps 4-7). Pure: everything reaches the machine through CoreCtx's io and fs, and
// the screen through BootUi, so tests/coreapp/ runs the whole sequence against a model of the core and checks the register
// writes in order - and that the core is never released with a missing ROM (S2).
#ifndef COREAPP_BOOT_H
#define COREAPP_BOOT_H

#include "ctx.h"
#include "romfind.h"
#include <stdio.h>

class BootUi {
public:
    virtual ~BootUi() { }
    virtual void message(const char *title, const char *text, bool bad) = 0;
    virtual void clear() = 0;
    // The wait loop calls this between two passes: the board renders and reads keys here.
    virtual void tick() = 0;
    // The ROM wait asks this every 50 ms: did the person ask to leave (RUN/STOP, ESC)? Only asked where the board offers the way back.
    virtual bool leave_asked() { return false; }
    // T312 S3: the keys pressed since the last call, read once for both questions, so neither loses the other's key: *leave as leave_asked, *cancel for <- (the C64's
    // left arrow, the USB keyboard's ESC: boot_cancel_key) while the restore at the start loads a medium in steps. The default asks leave_asked and never cancels.
    virtual void keys(bool *leave, bool *cancel) { *leave = leave_asked(); *cancel = false; }
    // The host's own way back. False and a reason when it cannot (it does not come back otherwise).
    virtual bool return_to_host(char *msg, int n) { snprintf(msg, n, "no way back here"); return false; }
};

// The ROM wait offers the way back to the host where the profile is the MultiCore host's: the ICAP loader answers and the hand-over page is valid (board.can_return_host); a context without a board is the MultiCore host.
bool boot_offers_return(const CoreCtx *c);
// The keys that ask for it: the C64 matrix's RUN/STOP and the USB keyboard's ESC.
bool boot_leave_key(int key);
// T312 D4: the key that cancels a stepped load on the boot screen, as it cancels the menu's job: the C64's left arrow and the USB keyboard's ESC.
bool boot_cancel_key(int key);

enum BootResult {
    BOOT_RUNNING = 0,          // the core is released and runs
    BOOT_WAITING_PROGRAM       // everything is in place but the core needs a program first (the NES waits for a .nes)
};

// Steps 1-7 of D4 with the core held: descriptor init, ROM search and wait (never leaves without every required ROM), ROMs
// into the core, frame buffers and layer, settings into the registers, release. The settings object and the video object
// must be set in the context. Does not return while a required ROM is missing, except by the way back to the host (BootUi::return_to_host), which does not come back.
BootResult boot_start(CoreCtx *c, BootUi *ui);

// Writes every setting whose `when` is WHEN_RESET (the core must be held) or every one (all = true) into the core.
void boot_apply_settings(CoreCtx *c, bool all);

// The task hooks every core with ROMs shares. All return 0 or a reason in msg.
int boot_reload(CoreCtx *c, char *msg, int msglen);       // scan again, hold, put the ROMs, settings, release
// F8 "Restart core": boot_reload as a cold boot - the machine RAM cleared (desc->cold_ram_bytes), every setting written, not only the reset-time ones;
// the core runs desc->cold_start when it has one (T284 A1: no partial reload any more). Nothing leaves to the host.
int boot_restart(CoreCtx *c, char *msg, int msglen);
int boot_cold_reset(CoreCtx *c, char *msg, int msglen);   // hold, the reset-time settings, wait, release
int boot_warm_reset(CoreCtx *c, char *msg, int msglen);   // the descriptor's warm_reset, a cold one when it has none

// The end of every start: the picture's buffers (the first time), the settings into the registers, the reset wait, release. For a
// core that was held to load a program (the NES): the shared tail of the file hook. 0 or a reason.
int boot_finish(CoreCtx *c, char *msg, int msglen);

// T298: a hooks core that needs a program (CoreDesc::hooks_lib, needs_program) has program_loaded = what its program slot holds. Called after the stored mounts, after a
// config's mounts and after every operation (OpRegistry::run). A program arriving releases the machine (boot_finish); the slot emptied while it runs holds it. Any other core: nothing. Not on a task without the core lock (the next locked operation catches the change).
void program_sync(CoreCtx *c);
// The same, but a program arriving does not release (it still holds on filled -> empty): where the caller releases the machine itself (the start after the stored mounts, the config's reset).
void program_sync_flag(CoreCtx *c);

// One pass of D5's put loop: loads each found file and gives it to the spec's put operation. 0 or a reason.
int boot_put_roms(CoreCtx *c, const RomResult *res, char *msg, int msglen);

// The built-in file of one ROM (the spec whose put operation is put_op) goes into the machine again, as at the start. 0 or a reason.
int boot_put_builtin_rom(CoreCtx *c, const char *put_op, char *msg, int msglen);

// T311: the one scan of the core's ROM files with the person's choice per role (the settings' "ROM <role>" rows, romfind.h rom_choice_extend): what the start, a reload, the F8 status
// and the flash check all read. res[i].fell says why a choice was not used; rom_choice_note gives the last scan's sentence for a row ("" when none).
RomStatus rom_scan_chosen(CoreCtx *c, RomResult *res, char *msg, int msglen);
const char *rom_choice_note(const CoreDesc *d, const Setting &s);
// T311 D2: the rows the pick list of the settings row `setting` (a rom_choice_is row of the descriptor) shows: Auto, then the files of the core's roms folder of a size the role takes.
const char *rom_choice_list(CoreCtx *c, int setting, bool fresh);
// T311 D3: the sentence the status of the ROMs starts with when a role's chosen file was not used ("SuperCPU ROM: chosen file missing, Auto used"); false (out empty) when none.
bool rom_choice_warning(const CoreDesc *d, char *out, int n);
// Counts up with every put of the ROMs (the start, a reload, a new choice): what shows the ROMs in the machine changed.
uint32_t boot_rom_generation();
// T311 D4: a role's choice was changed while the core runs: the ROMs of the new choice go in through the roles' put operations and the machine is reset, as at the start but without
// loading the core again. 0 when nothing had to be done (not started, same choice) or the reset happened; else the reason in msg.
int boot_rom_choice_changed(CoreCtx *c, char *msg, int msglen);

// The shared resets as operations of the base contributor: machine.warm_reset, machine.cold_reset, machine.reload_roms.
void boot_register(OpRegistry &r);

#endif
