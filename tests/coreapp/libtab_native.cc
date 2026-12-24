// The library table of the native builds (tests/coreapp/run.sh, tools/menusim, the render bench): on the board libtab_table.cc is generated from the TOML B of the app (tools/libtab.py);
// here the export slots (libslot.h, base 4.0) name the table functions of the shared app's libraries. A library whose source a unit does not link has a null table: the generic code
// treats it as absent. Every definition here is weak: the library's own table function (mouse_exports.cc, pad_exports.cc, ...) wins where a unit links it, and a unit that needs other
// slots (a register library of its own, LibLoader::link) defines g_libslot, g_libslot_n, g_libslot_bound and the link order itself.
#include "libtab.h"

__attribute__((weak)) const void *c64cart_table(void) { return 0; }
__attribute__((weak)) const void *cbm1541_table(void) { return 0; }
__attribute__((weak)) const void *sid_table(void) { return 0; }
__attribute__((weak)) const void *tempdisk_table(void) { return 0; }
__attribute__((weak)) const void *cbmprg_table(void) { return 0; }
__attribute__((weak)) const void *mouse_table(void) { return 0; }
__attribute__((weak)) const void *pad_table(void) { return 0; }
__attribute__((weak)) const void *padkeys_table(void) { return 0; }

// T354 step 2: the sound block's entries (sound_block.cc), weak: a unit that does not link the file has a row with no entry, like an application built without the block.
__attribute__((weak)) void sound_base_ops(OpRegistry &, int);
__attribute__((weak)) const char *sound_extend(int, CoreDesc *, Setting *);
__attribute__((weak)) void sound_mute(CoreCtx *, int);
__attribute__((weak)) bool sound_muted(void);

// T354 step 2, the saves (save_block.cc, linked by the units with writeback.cc; the board's part save_hw.cc is not), weak like the others: the operations, what is pending and the flush.
__attribute__((weak)) void saves_base_ops(OpRegistry &, int);
__attribute__((weak)) bool saves_pending(void);
__attribute__((weak)) int saves_flush(CoreCtx *, int, char *, int);

// T354 step 2, the hotkeys (hotkeys_block.cc, linked by the units that link hotkeys.cc): the rows, the operation and the table "hotkeys" the loop and the menu ask.
__attribute__((weak)) void hotkeys_base_ops(OpRegistry &, int);
__attribute__((weak)) const char *hotkeys_extend(int, CoreDesc *, Setting *);
__attribute__((weak)) const void *hotkeys_table(void) { return 0; }

// T354 step 2, the ROMs (roms_block.cc, linked by the units that link boot.cc): the rows, the operations and the table "roms" the start, the resets and the menu ask.
__attribute__((weak)) void roms_base_ops(OpRegistry &, int);
__attribute__((weak)) const char *roms_extend(int, CoreDesc *, Setting *);
__attribute__((weak)) const void *roms_table(void) { return 0; }

// T354 step 2, the media (media_block.cc, linked by the units that link boot.cc): the row, the operations and the table "media" the start, the service, the menu and the exits ask.
__attribute__((weak)) void media_base_ops(OpRegistry &, int);
__attribute__((weak)) const char *media_extend(int, CoreDesc *, Setting *);
__attribute__((weak)) const void *media_table(void) { return 0; }

// T354 D16, the Ultimate's REST routes (restx.cc, linked by the units that link rest.cc beside it): the table "restx" rest.cc asks for them; a unit without the file has none, like a core with no_ultimate_rest.
__attribute__((weak)) const void *restx_table(void) { return 0; }

static void native_hold(CoreCtx *) {}      // a native unit's core has a machine to hold: the status chip says FROZEN as it does on the board

// the entries of the blocks, as tools/libtab.py writes them (libtab.h LibBlock): hold, frozen, release, base_ops, extend, mute, muted, files, save_attach, save_task, save_pending, save_flush
static const LibBlock blk_freeze = { native_hold };
static const LibBlock blk_media = { 0, 0, 0, media_base_ops, media_extend };
static const LibBlock blk_roms = { 0, 0, 0, roms_base_ops, roms_extend };
static const LibBlock blk_hotkeys = { 0, 0, 0, hotkeys_base_ops, hotkeys_extend };
static const LibBlock blk_saves = { 0, 0, 0, saves_base_ops, 0, 0, 0, 0, 0, 0, saves_pending, saves_flush };
static const LibBlock blk_sound = { 0, 0, 0, sound_base_ops, sound_extend, sound_mute, sound_muted };

__attribute__((weak)) extern const LibBlock *const g_libblk[] = { &blk_freeze, &blk_media, &blk_roms, &blk_hotkeys, &blk_saves, &blk_sound };
__attribute__((weak)) extern const unsigned g_libblk_n = 6;

__attribute__((weak)) extern const LibEntry g_libtab[] = {
    { "mouse", 0, 0, 0, 0, 0, 0, 0, 0, U2A3_BUDGET_NONE, U2A3_BUDGET_NONE },
    { "pad", 0, 0, 0, 0, 0, 0, 0, 0, U2A3_BUDGET_NONE, U2A3_BUDGET_NONE },
    { "padkeys", 0, 0, 0, 0, 0, 0, 0, 0, U2A3_BUDGET_NONE, U2A3_BUDGET_NONE },
};
__attribute__((weak)) extern const unsigned g_libtab_n = 3;
__attribute__((weak)) extern const unsigned g_libtab_link_order[] = { 0 };
__attribute__((weak)) extern const unsigned g_libtab_link_n = 0;

__attribute__((weak)) const void *g_libslot_bound[12];
__attribute__((weak)) extern const LibSlot g_libslot[] = {
    { "c64cart", "c64cart", 1, c64cart_table, 0 },
    { "cbm1541", "cbm1541", 1, cbm1541_table, 0 },
    { "sid", "sid", 1, sid_table, 0 },
    { "tempdisk", "tempdisk", 1, tempdisk_table, 0 },
    { "cbmprg", "cbmprg", 1, cbmprg_table, 0 },
    { "mouse", "mouse", 1, mouse_table, 0 },
    { "pad", "pad", 1, pad_table, 0 },
    { "padkeys", "padkeys", 1, padkeys_table, 0 },
    { "hotkeys", "hotkeys", 1, hotkeys_table, 0 },
    { "roms", "roms", 1, roms_table, 0 },
    { "media", "media", 1, media_table, 0 },
    { "restx", "restx", 1, restx_table, 0 },
};
__attribute__((weak)) extern const unsigned g_libslot_n = 12;
