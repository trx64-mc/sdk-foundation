// The ROM part of the start sequence (T93 D4 step 4, T311): the block "roms" (roms_block.cc). The kernel reaches it through romapi.h; a native unit and a core's library that include this header take the block.
#ifndef COREAPP_BOOTROMS_H
#define COREAPP_BOOTROMS_H

#include "boot.h"
#include "romfind.h"

// One pass of D5's put loop: loads each found file and gives it to the spec's put operation. 0 or a reason.
int boot_put_roms(CoreCtx *c, const RomResult *res, char *msg, int msglen);

// The built-in file of one ROM (the spec whose put operation is put_op) goes into the machine again, as at the start. 0 or a reason.
int boot_put_builtin_rom(CoreCtx *c, const char *put_op, char *msg, int msglen);

// T378: the version (romsum.h, the label of a known dump) of the file the machine holds for the role of the settings row `s`, null: of the ROM set's member; "" when it is not a known dump.
const char *rom_version(const CoreDesc *d, const Setting *s);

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

#endif
