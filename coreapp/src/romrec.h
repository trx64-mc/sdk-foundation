// The ROM records the kernel knows (T354 step 2, the block "roms"): what a scan of a core's ROM files says, the file a scan found, and the marker of the settings row that holds a role's choice.
// The kernel (boot.cc, the menu, run.cc) reads these and calls the block only through the table "roms" (romapi.h); the block (romfind.h, romset.h, bootroms.h) fills them.
#ifndef COREAPP_ROMREC_H
#define COREAPP_ROMREC_H

#include "desc.h"
#include <string.h>

enum RomStatus {
    ROM_FOUND = 0,
    ROM_ABSENT,          // not required and no file of any of its names: fine
    ROM_MISSING,         // required, no file of any name in any root
    ROM_WRONG_SIZE,      // a file of the right name exists but not of an allowed size (required: judged; optional: only out[i] says so, T185 S3)
    ROM_BAD_CONTENT      // a file of the right name and size exists but the core's check refuses its content (same)
};

struct RomHit {
    char dir[96];
    char name[128];                      // a ROM set's member may be long (romsetspec.h ROMSET_NAME); a role's file comes from a listing that cuts at 55 characters
    uint32_t size;
};

struct RomResult {
    RomStatus status;
    RomHit hit;          // valid for ROM_FOUND
    bool composed;       // T258: a ROM found as the parts that name it (RomSpec::into), not as a file of its own; hit.dir is the first part's folder, hit.name is empty
    bool chosen;         // T311: the hit is the file the person chose for this role (the settings' "ROM <role>"), not Auto's pick
    char fell[100];      // T311: a file was chosen and not used: why ("chosen file missing, Auto used"); "" when none was chosen or it is in use
    char why[160];       // an optional ROM (not required, no set) whose file was refused (status ROM_WRONG_SIZE / ROM_BAD_CONTENT): the reason, as the summary would tell it; else ""
};

// T311 D1: the key of the setting that holds a role's choice ("ROM " and the role), the marker of its row, and the row of the role in the descriptor's list (-1: none).
#define ROM_CHOICE_PICK "rom.choice"
#define ROM_CHOICE_MAX 56                      // a role's chosen name, NUL included (a listing's FsEntryShort::name)
static inline bool rom_choice_is(const Setting &s) { return s.kind == 1 && s.pick && !strcmp(s.pick, ROM_CHOICE_PICK); }

#endif
