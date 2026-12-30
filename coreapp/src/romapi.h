// The kernel's side of the ROM block (T354 step 2): what the start, the resets, the menu, the settings and the status ask of the core's ROM files. The block (romfind.h, romset.h, bootroms.h; romfind.cc,
// romset.cc, roms_block.cc) exports ONE table, "roms" (RomsApi), and puts its rows (BS_ROMS) and its two operations (BS_ROMS machine.put_builtin_rom, BS_ROMSET romset.put) at the places the base gave them (libtab.h).
// The kernel reaches the block only through the functions below (names with rx_); an application built without it has no ROM to find, no wait screen and no ROM row: its start goes from the
// core's init to the settings, a reload finds nothing to put, a settings row never is a ROM role's. The record types (romrec.h) are the kernel's.
#ifndef COREAPP_ROMAPI_H
#define COREAPP_ROMAPI_H

#include <stdint.h>
#include "ctx.h"
#include "romrec.h"
#include "libtab.h"

class BootUi;

#define ROMS_API_NAME "roms"

struct RomsApi {
    uint32_t size;                                                                        // sizeof(RomsApi), the table's first word (libslot.h)
    void (*start)(CoreCtx *c, BootUi *ui);                                                // step 4 of the start: the ROMs found and put, as often as it takes; the wait screen
    bool (*reload_scan)(CoreCtx *c, bool rescan, RomResult *res, char *msg, int msglen); // a reload: the scan (and the ROM set's list when rescan); false: something is missing, msg says what
    void (*clear)(CoreCtx *c);                                                            // a cold start leaves nothing of the last run in the ROM set's RAM
    int (*put)(CoreCtx *c, const RomResult *res, char *msg, int msglen);                  // the found files into the machine through the roles' put operations; 0 or a reason
    bool (*stale)(CoreCtx *c);                                                            // what was chosen differs from what the machine holds (a role's file, the ROM set's member, desc->rom_key)
    int (*changed)(CoreCtx *c, char *msg, int msglen);                                    // a role's choice changed while the core runs
    RomStatus (*scan_chosen)(CoreCtx *c, RomResult *res, char *msg, int msglen);          // the one scan with the person's choice per role
    bool (*all_flash)(const RomSpec *specs, int n, const RomResult *res);
    const char *(*note)(const CoreDesc *d, const Setting &s);
    bool (*warning)(const CoreDesc *d, char *out, int n);
    const char *(*list)(CoreCtx *c, int setting, bool fresh);
    uint32_t (*generation)(void);
    const char *(*loaded)(CoreCtx *c);                                                    // the member of the ROM set now in the window, with its version (romset.h romset_in_use); "" when none
    void (*parts_one_line)(char *text);
    const char *(*version)(const CoreDesc *d, const Setting *s);                          // T378: the label of the known dump the machine holds for the role of `s`, null s: for the ROM set; "": none, or not a known one
    bool (*set_row)(const CoreCtx *c, const Setting &s, const char *value, char *right, int rn, char *sub, int sn);   // romset.h romset_row
};

// The table of the block, null in an application without it. One function (romsx.cc): the single places of the kernel ask it and test the pointer, the places that several files share go through the functions below.
const RomsApi *roms_api(void);

// What several places of the kernel ask; each is "nothing to do" in an application without the block (romsx.cc).
RomStatus rx_scan_chosen(CoreCtx *c, RomResult *res, char *msg, int msglen);              // ROM_MISSING with the reason
const char *rx_note(const CoreDesc *d, const Setting &s);                                 // ""
bool rx_warning(const CoreDesc *d, char *out, int n);                                     // false (out empty)
const char *rx_list(CoreCtx *c, int setting, bool fresh);                                 // ""
uint32_t rx_generation(void);                                                             // 0
const char *rx_version(const CoreDesc *d, const Setting *s);                              // ""
bool rx_set_row(const CoreCtx *c, const Setting &s, const char *value, char *right, int rn, char *sub, int sn);   // false

#endif
