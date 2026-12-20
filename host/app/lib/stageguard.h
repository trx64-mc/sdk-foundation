// T327 review 2, finding 4: the DDR2 staging area (0x03000000-0x03C00000) is also the backup place of a rewrite of the flash drive. While the drive's marker names a DDR2 backup, that backup
// is the only copy of the drive's files: nothing may stage a core, a .txu, a firmware or a .ue2 over it. One check, called by every path that stages (legacy_stage,
// legacy_restage_app, the .txu update, the firmware restore - the direct start and the .ue2 updater go through legacy_stage). The board installs the check (flashhealth_board.cc
// fh_board_stage_guard); a bench or a build without a flash drive has none and nothing is refused.
#ifndef HOST_STAGEGUARD_H
#define HOST_STAGEGUARD_H

typedef const char *(*stage_guard_fn)(void);          // null: staging may go on; else the reason, in words for the screen

inline stage_guard_fn &stage_guard_slot()
{
    static stage_guard_fn fn;
    return fn;
}
inline void stage_guard_install(stage_guard_fn fn) { stage_guard_slot() = fn; }
inline const char *stage_guard(void)
{
    stage_guard_fn fn = stage_guard_slot();
    return fn ? fn() : 0;
}

#endif
