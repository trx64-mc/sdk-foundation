// The setup wizard's pure parts (T294): the flow file (D3), one item read from a core's .cfg (the picture step's value in force), the core folders (folder
// step), the cores of every medium. No LVGL, no FreeRTOS: the files come through FoFs (fileops.h), the cores through CmFs (coremaint.h). host_core_wiz.cc runs
// the pages; tests/hostapp/test_wizard.cc runs this.
#ifndef HOST_WIZARD_H
#define HOST_WIZARD_H

#include <stdint.h>
#include "fileops.h"
#include "coremaint.h"
#include "tour.h"

// ---- the flow (D3, D4; T299: the reader and the step types are the shared player's, coreapp/src/tour.h) ----------------------------------------------------------
#include "setloc.h"
#define WZ_FLOW_PATH setloc_cpath(SETF_WIZ_FLOW)     // the flow of a new installation and of F8 > Setup (its `occasion` may say otherwise, T299 P1)
#define WZ_UPDATE_PATH setloc_cpath(SETF_WIZ_UPDATE) // T299 P2: the flow of the first start after an update
// the tours: setloc_tour_dir / setloc_tour_path (setloc.h)           // T299 D13: one file per tour, <name>.toml; a file replaces the built-in tour of that name
#define WZ_FLOW_MAX TOUR_FILE_MAX                   // the file is read whole (8192 bytes at most); a longer one does not parse
#define WZ_STEPS TOUR_STEPS
#define WZ_LINES TOUR_LINES
#define WZ_LINE TOUR_LINE

typedef TourStep WzStep;
typedef TourFlow WzFlow;
enum { WZT_INFO = TT_INFO, WZT_PICTURE = TT_PICTURE, WZT_FOLDERS = TT_FOLDERS, WZT_ROMS = TT_ROMS, WZT_TOUR = TT_TOUR, WZT_MARK = TT_MARK, WZT_DO = TT_DO,
       WZT_SETMOVE = TT_N };   // T358 D19: the question whether the settings leave the flash: the host adds it to the update flow itself, no flow file names it

// T299 P11, S17: what the host knows - its intents (host_core.h HC_ACT_LIST) without the ones that cost data or start a machine, its views and declared
// rows (hostdecl.cc) as `goto`, its anchor names. Every step type plays (TOUR_TYPES_HOST).
const TourApp &wz_host_app(void);
// tour_parse with the host's names.
bool wz_flow_parse(const char *text, int len, WzFlow *out, char *why, int whylen);
// The built-in flows (host/app/wizardFlow.toml, host/app/updateFlow.toml, compiled in as wizflow_default.inc) and tours (host/app/tours/<name>.toml).
enum { WZO_NEW = TO_NEW, WZO_UPDATE = TO_UPDATE, WZO_HAND = TO_HAND };
void wz_flow_default(WzFlow *out);                  // the new installation's
void wz_flow_builtin(int occasion, WzFlow *out);    // the built-in flow of that occasion
bool wz_tour_builtin(const char *name, WzFlow *out);    // false: no built-in tour of that name
int wz_tour_builtin_count(void);
const char *wz_tour_builtin_name(int i);
// A flow file through `load` (its length, -1 when there is none, -2 when it is there but cannot be read; at most cap bytes): WZF_FILE its steps are in *out;
// WZF_NONE no file; WZF_BROKEN it cannot be read (T294 second review nit 8), does not parse or is longer than WZ_FLOW_MAX (why says so); WZF_NOMEM no buffer.
enum { WZF_NONE = TFR_NONE, WZF_FILE = TFR_FILE, WZF_BROKEN = TFR_BROKEN, WZF_NOMEM = TFR_NOMEM };
int wz_flow_read(int (*load)(char *buf, int cap), WzFlow *out, char *why, int whylen);
// P1: the flow of an occasion: the first of the files (`load` by path: WZ_FLOW_PATH, WZ_UPDATE_PATH) whose `occasion` holds it, else the built-in one. *from:
// the path it came from ("" built-in); a file that is there and does not parse is named in why (its flow is skipped) and the next one is tried.
int wz_flow_pick(int (*load)(void *ctx, const char *path, char *buf, int cap), void *ctx, int occasion, WzFlow *out, const char **from, char *why, int whylen);
// D13: the tour `name`: WZ_TOURS_DIR/<name>.toml when it is there and parses, else the built-in tour; false when neither (why says so).
bool wz_tour_load(int (*load)(void *ctx, const char *path, char *buf, int cap), void *ctx, const char *name, WzFlow *out, char *why, int whylen);

// ---- a core's .cfg (the picture step reads the value in force; the wizard never writes a core's .cfg, D7) -------------------------------------------
// The value of `key` in [store] of the text (keys and stores compared as the core's reader does: case-blind, outer spaces ignored). False when it is not there.
bool wz_cfg_get(const char *in, int n, const char *store, const char *key, char *out, int cap);

#define WZ_CFG_MAX 16384                            // the core application reads a .cfg of at most this many bytes (settings.cc)

// The value the core's .cfg holds for key in [store]; false when the file or the item is not there.
bool wz_cfg_read(FoFs &fs, const char *cor_path, const char *store, const char *key, char *out, int cap);

// ---- the core folders (folder step) ------------------------------------------------------------------------------------------------------
// True when the core folder of the .cor or one of roms/, saves/, configs/ is not there (corefolder.cc's layout).
bool wz_folder_missing(FoFs &fs, const char *cor_path);
// Makes what is missing of them (what exists stays). False and the first path that could not be made in `failed`.
bool wz_folder_make(FoFs &fs, const char *cor_path, char *failed, int fcap);

// ---- the cores (every medium's cores/, as cm_scan reads them) --------------------------------------------------------------------------------
#define WZ_CORES CM_CORES
struct WzCore {
    char medium[SETLOC_VOL_MAX];                                // "SD"
    char pre[SETLOC_FOLDER_MAX];                                   // "" or "/MultiCore": the folder in front of "/cores" (T358 D12)
    char file[56];                                  // "c128.cor"
};
// The .cor files of every medium's cores/ folder but the flash's, in listing order; at most max. *found (when given): how many there are. The listing buffer is
// on the heap for the call (0 cores when it cannot be had).
int wz_cores(CmFs &fs, WzCore *out, int max, int *found);
// "/<medium><pre>/cores/<file>"
void wz_core_path(const WzCore &c, char *out, int cap);

// ---- T299 S24: a coach step's text with the facts of the live ROM list -------------------------------------------------------------------------
// The first core of the list (cm_rom_list) that misses a ROM file and has its folder (its line says "missing ...", not "no folder yet"), -1 when none does.
int wz_rom_first_missing(const CmRomList &rl);
// `in` with $romcore (that core's name, else its file), $rommissing (what it misses, cm_miss_text with the first name of each ROM and "(or another name)"
// where it takes more: never cut), $romdir (its roms/ folder, "/SD/cores/c128/roms/"), $romcount ("3 ROM files are missing for VIC-20.": the list's red numbers
// in one sentence), $romnofolder (a sentence on "no folder yet", empty while no core's line says it) and $romother (empty unless $rommissing says "(or another
// name)") filled in. A text that names $romcore or $rommissing while no core with a folder misses a ROM is "No core misses a ROM file now." (S25; with a core that
// has no folder: says so, S14); $romdir alone is then "the core's roms/ folder". Empty placeholders at the end leave no blank line (the built-in tours put them last; one in the middle leaves an empty line). Text without
// a placeholder is copied.
void wz_rom_text(const char *in, const CmRomList &rl, char *out, int cap);

#endif
