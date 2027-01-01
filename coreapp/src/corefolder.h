// The core folder (T148): every core has one folder beside its .cor, "<dir>/<name>/" for "<dir>/<name>.cor", holding its settings
// ("<name>.cfg"), its ROMs ("roms/") and its saves ("saves/"). Nothing in it is shared with another core. Pure: the file system is a CoreFs.
#ifndef COREAPP_COREFOLDER_H
#define COREAPP_COREFOLDER_H

#include "fsif.h"
#include <stdio.h>

// ---- the places a core copies its ROMs from (T148 D2) ----------------------------------------------------------------------------
// One list, read by the core (romfind.cc rom_import, romset.cc romset_import) and by the host before it searches the ROM folder (romimport.cc, T414).
#define ROM_FLASH_PLACE "/flash/roms"     // the place a standalone board names (board.h BOARD_MONOLITH_ROM_DIR)
#define ROM_FLASH_FOLDER "c64"            // the ROM folder of the machine whose ROMs the board's firmware keeps there
enum { ROMPLACE_BOARD, ROMPLACE_CORE, ROMPLACE_SHARED, ROMPLACE_BESIDE };

// Place number k, from 0: `board` (null: none), <root>/roms/<folder> of every root, <root>/roms of every root when `shared`, then `beside` (the old roms/ beside
// the .cor; null: none). False past the last. A ROM set takes the first two kinds only, a shared folder serves a shared device ROM only.
static inline bool rom_place(int k, const char *board, const char *const *roots, const char *folder, bool shared, const char *beside, char *out, int n, int *kind)
{
    int nr = 0;
    while (roots[nr]) {
        nr++;
    }
    if (board && board[0] && k-- == 0) {
        *kind = ROMPLACE_BOARD;
        snprintf(out, n, "%s", board);
    } else if (k < nr) {
        *kind = ROMPLACE_CORE;
        snprintf(out, n, "%s/roms/%s", roots[k], folder);
    } else if (shared && k < 2 * nr) {
        *kind = ROMPLACE_SHARED;
        snprintf(out, n, "%s/roms", roots[k - nr]);
    } else if (k == (shared ? 2 * nr : nr) && beside && beside[0]) {
        *kind = ROMPLACE_BESIDE;
        snprintf(out, n, "%s", beside);
    } else {
        return false;
    }
    return true;
}

// "<dir>/<name>.cor" -> "<dir>/<name>". False (out empty) when the path is empty, relative, has no ".cor" extension, has no folder below a
// medium ("/x.cor"), or does not fit (refused, never cut).
bool corefolder_dir(const char *cor_path, char *out, int outlen);
// "<dir>/<name>/<sub>" for sub = "roms", "saves" or "configs".
bool corefolder_sub(const char *cor_path, const char *sub, char *out, int outlen);
// "<dir>/<name>/<name>.cfg" (D1).
bool corefolder_cfg(const char *cor_path, char *out, int outlen);
// The old settings place, "<dir>/<name>.cfg" beside the .cor (T93 S6).
bool corefolder_old_cfg(const char *cor_path, char *out, int outlen);
// The old shared folder "<dir>/roms" beside the .cor: a source of copies for a file the core names, never a place a core reads.
bool corefolder_old_roms(const char *cor_path, char *out, int outlen);
// D5: the path of a save file of the core, "<dir>/<name>/saves/<file>" (battery RAM, .c64re snapshot, .c64ring). False when the file name
// is empty or holds a slash, or nothing fits.
bool corefolder_save_path(const char *cor_path, const char *file, char *out, int outlen);

// D1, D5, T198 D10: makes the folder, roms/, saves/ and configs/ (what exists stays). False when one of them cannot be made (a read only medium).
bool corefolder_ensure(CoreFs *fs, const char *cor_path);

// D1: the settings of an older layout move into the folder once: "<dir>/<name>.cfg" is copied to the new place, read back and compared,
// and only then removed. Nothing happens when the new file exists or the old one does not. True when it moved.
bool corefolder_move_cfg(CoreFs *fs, const char *cor_path);

// D2: one file copied from `src` to `dst`, verified: the copy is read back and its size and SHA-256 must equal the source's. A copy that
// does not verify is removed. Logs "[core] ROM <name>: copied from <src> to <dst>". False when the file does not fit `max` or on any error.
bool corefolder_copy_verified(CoreFs *fs, const char *src, const char *dst, uint8_t *buf, uint32_t max);

#endif
