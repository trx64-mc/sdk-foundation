// The library table (T239.3 D31): the libraries the app is linked with, as the TOML B of its core names them, and their exports (libslot.h). tools/libtab.py writes libtab_table.cc from the TOML B at build time;
// libtab.cc is the generic code that walks it. The generic application calls these functions and no function of a library: what a library does at the start, it does by
// the entries it names in the TOML B, and an app linked without a library has no code of it and no entry.
#ifndef COREAPP_LIBTAB_H
#define COREAPP_LIBTAB_H

#include "ctx.h"
#include "ops.h"
#include "board.h"
#include "libload.h"
#include "libslot.h"
#include <string.h>

class OsPort;
struct CoreDesc;
struct DescRecord;
struct Setting;

// T354 D6: the entries of the blocks (coreapp/libs/blocks.toml), which the build takes when an application uses them; the loop names none of them. Null: none. A row of the table that is a
// block with entries has one of these in g_libblk (the generated libtab_table.cc, below), a library none: a row of the library table has no column of them.
struct LibBlock {
    void (*hold)(CoreCtx *c);                           // the menu opens over a machine that runs: the block stops it (freeze)
    bool (*frozen)(void);                               // true while the block holds the machine for the menu
    void (*release)(CoreCtx *c, bool keep_stopped);     // the menu closes: the block gives the machine back (keep_stopped: Pause, the machine stands still under its own picture)
    // T354 step 2 (a block's operations and rows keep the place the base gave them: the REST list of operations and the order of the menu rows are what a person sees; BaseSlot names the places)
    void (*base_ops)(OpRegistry &r, int slot);          // the base registers its operations in a fixed order and asks the blocks at each place: the block registers its own when `slot` is its place
    const char *(*extend)(int slot, CoreDesc *d, Setting *store);   // the rows the block adds to the settings (d->settings, in place; store holds the merged array) when `slot` is its place; null or the reason
    void (*mute)(CoreCtx *c, int mode);                 // the freeze took the sound (MuteMode); the block keeps what it muted
    bool (*muted)(void);                                // true while the block holds the sound down (the register writes of the settings carry the lowest Volume)
    void (*files)(CoreCtx *c);                          // the core's bundle is known (run.cc, before the application scan): the block installs the files the bundle carries and gives the context its reader of the bundle's files (ctx.h cor_file)
    // T354 step 2, the saves (a changed cartridge or battery RAM goes back to the user's file): the kernel lets a medium go at one place (media_writeback) and starts the service at two (run.cc)
    void (*save_attach)(CoreCtx *c);                    // the service starts: the port, the mode from the setting "Save Changed Cartridge", api->wb for the libraries
    void (*save_task)(CoreCtx *c, OsPort *os, CoreLock *lock, bool ident_ok);   // after the core's start hook: the task that writes a change when it is due (writeback.poll)
    bool (*save_pending)(void);                         // a change the file does not have
    int (*save_flush)(CoreCtx *c, int why, char *msg, int msglen);   // a medium goes (WbWhy): with the setting Auto the file is written now; 0 or 1 (msg says why)
};

struct LibEntry {
    const char *name;
    void (*bind)(CoreCtx *c, LibLoader &ld);            // gives the library its context; once, when the loader is made. Null: none
    void (*register_ops)(OpRegistry &r);                // the operation groups of the library, for a core described by its record (ops_glue.h ops_record_groups). Null: none
    const char *const *capability;                      // register_ops runs only for a core whose description names one of these capabilities (desc_has_capability), a null-terminated list. Null: every core
    void (*init)(const BoardProfile &b);                // once, when the board is known (coreapp.cc), before the core runs. Null: none
    void (*start)(CoreCtx *c);                          // once, after the network settings are pushed (netsvc.cc). Null: none
    bool (*freeze_request)(void);                       // true once when the library asks for the menu (the command interface's FREEZE); read by the service loop. Null: none
    void (*core)(CoreCtx *c, const CoreDesc *d, const DescRecord *rec);   // the core's description is known (rec: the bundle's record, null before it is read and when the bundle has none; run.cc calls this again once it is read): the library takes what it needs from it. Null: none
    // Base 4.0: a library from outside this repository (TOML B `register`): the file interface of lib_register, called at start through LibLoader::link (libtab_link), which takes
    // its record with the checks of a loaded file. Null: none
    int (*reg)(const LibApi *api, LibRecord *out);
    uint32_t heap_keep, heap_peak;                      // TOML B heap_keep / heap_peak (U2A3_BUDGET_NONE: not declared); held against a library with `reg` as a file's budget was
};

// T354 step 2: the places in the base's order (menubuild.cc menu_build for the rows, ops_glue.cc ops_register_base for the operations) at which the blocks add theirs.
enum BaseSlot {
    BS_AUDIO,                      // after Picture / after the picture operations: Volume and Tone
    BS_SAVES,                      // after the settings' operations: writeback.mode, .poll, .flush, .open, .answer, .leave
    BS_KEYS,                       // the rows after the home rows (before the base set's look), the operation hotkeys.apply after the base set's: the hotkeys block
    BS_ROMS,                       // the rows of the ROM roles (first, before Picture), the operation machine.put_builtin_rom at the end of the shared resets: the ROM block
    BS_ROMSET,                     // the operation romset.put in the media contributor (engines_register): the ROM block
    BS_MEDIA,                      // window.mount, window.eject, sectors.mount, sectors.eject, sectors.mount_folder and the state sectors.folder.offer, where engines_register had them: the media block
    BS_MOUNTS,                     // the row "Persist medium mounts" (menu_build, before the home rows) and the operations media.persist_apply, config.save, config.load, config.load_job, the states config.count, config.active (ops_register_base, after engines_register): the media block
};
enum MuteMode {
    MUTE_BACK = 0,                 // the menu closes: the stored Volume goes back into the register (nothing muted: nothing happens)
    MUTE_ON = 1,                   // the menu opens over a running machine
    MUTE_RESET = 2,                // a core starts: no freeze is on, whatever the last core left
};

extern const LibEntry g_libtab[];                       // libtab_table.cc, generated
// Base 4.0: the libraries with `register` in the order libtab_link calls them: each after the libraries its `needs` name (a need may point to a library later in the
// TOML B; ties keep the order of the file; libtab.py refuses a cycle), as indexes into g_libtab. A library reaches through lib_slot only the exports of the libraries it
// needs, which are registered by then.
extern const unsigned g_libtab_link_order[];
extern const unsigned g_libtab_link_n;
extern const unsigned g_libtab_n;
extern const LibBlock *const g_libblk[];                // the blocks' entries, in the order of the table
extern const unsigned g_libblk_n;

void libtab_bind(CoreCtx *c, LibLoader &ld);
void libtab_register_ops(OpRegistry &r, const CoreDesc *d);
void libtab_init(const BoardProfile &b);
void libtab_start(CoreCtx *c);
bool libtab_freeze_request(void);
void libtab_core(CoreCtx *c, const CoreDesc *d, const DescRecord *rec);
// T354 D6: the menu over a running machine. An application without a block that holds the machine (freeze) stops nothing: hold does nothing, frozen is false and the menu close
// gives the layer back by itself (run.cc). Every block with a `hold` entry is asked in the order of the table, `release` in the reverse order.
void libtab_hold(CoreCtx *c);
bool libtab_frozen(void);
bool libtab_holds(void);    // the application has a block that holds the machine for the menu: what the status chip may call FROZEN
void libtab_release(CoreCtx *c, bool keep_stopped);
// The blocks' places (BaseSlot). libtab_base_ops: every block's operations for the slot; libtab_extend: every block's rows for the slot, in place, the first reason (each is printed with the core's name);
// libtab_mute / libtab_muted: the sound of the freeze. An application without the block has no such operation or row, and nothing is muted.
void libtab_base_ops(OpRegistry &r, int slot);
const char *libtab_extend(int slot, CoreDesc *d, Setting *store);
void libtab_mute(CoreCtx *c, int mode);
bool libtab_muted(void);
void libtab_files(CoreCtx *c);
// The saves (BaseSlot BS_SAVES for the operations). An application without the block starts no service and no task, has nothing pending, and a medium that goes needs no write: pending is false, flush is 0 (its operations
// are not there: writeback.* is "no operation", the menu's flow over writeback.open skips itself, a library asking api->wb gets SVCWB_E_NOSERVICE).
void libtab_save_attach(CoreCtx *c);
void libtab_save_task(CoreCtx *c, OsPort *os, CoreLock *lock, bool ident_ok);
bool libtab_save_pending(void);
int libtab_save_flush(CoreCtx *c, int why, char *msg, int msglen);

// Base 4.0 (libslot.h): the export `name` at exactly `major` of the libraries the app is linked with, and its size (the table's first word); null and 0 when the app has no
// such export or its table function answers null on this core. What a library's `table` entry gave in base 3.3. The generic code treats null as "no such function".
// One copy in the whole link (a vague-linkage inline function, never inlined or cloned for a constant name): every caller of an export passes its name and major to it. Measured: the
// VIC-20 -1,424 bytes and TRX64U -1,440, the host +112 (it asks for few exports and had them inlined).
inline __attribute__((noinline, noclone)) const void *libtab_export(const char *name, uint32_t major, uint32_t *size = 0)
{
    for (unsigned i = 0; i < g_libslot_n; i++) {
        if (g_libslot[i].major == major && !strcmp(g_libslot[i].name, name)) {
            return lib_slot(i, size);
        }
    }
    if (size) {
        *size = 0;
    }
    return 0;
}

// Base 4.0: the libraries with `register` (a library from outside this repository), in g_libtab_link_order, through LibLoader::link: menu(user, name, &rec, &bytes)
// gives the menu record the bundle carries for that library (false: none; the loader owns what it gives from the call on), done(user, name, rc, err) is told the
// loader's code and its sentence. Called once at the start, after libtab_bind (libscan.h lib_link_cor, which logs and counts).
void libtab_link(LibLoader &ld, bool (*menu)(void *user, const char *name, DescRecord **rec, uint8_t **bytes),
                 void (*done)(void *user, const char *name, int rc, const char *err), void *user);

#endif
