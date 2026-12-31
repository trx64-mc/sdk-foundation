// T358 D9, D14, D16 (#423): where MultiCore lies (the folder with cores/ and trx/) and where its settings lie, changed: copied to another medium, renamed on the same one, or only named. One rule
// for every way: the new place is complete and read back before the pointer in the flash (setloc.h) names it, and the old place is touched after that only. A cut at any point leaves the
// old place or the new one, whole. What a cut leaves half done is written in a small file in the flash (MC_JOURNAL); mc_resume finishes it at the next start, before any settings file is read
// again. No LVGL, no FreeRTOS: the file system is FoFs, the pointer goes through SetIo.
#ifndef HOST_MCMOVE_H
#define HOST_MCMOVE_H

#include "bootcfg.h"
#include "fileops.h"
#include "hostfs.h"
#include "setloc.h"

#define MC_JOURNAL  "settings.move"            // in SETLOC_FLASH_TRX, beside the pointer
#define MC_NAMED    "settings.moved"           // beside it: the copy is complete and gets (or has) the name cores, so a folder of that name at the new place is this move's own
#define MC_COPYING  "cores.new"                // the cores folder of a copy until it is complete: no search finds it by this name
#define MC_FOLDER   "/MultiCore"               // D12: the one folder of a new layout

typedef int (*McPageFn)(const char *path, const char *after, bool after_dir, HostPageEntry *out, int n, int *total);      // hostfs_page

struct McEnv {
    FoFs *fs;
    McPageFn page;
    McPageFn all;                              // hostfs_page_all (T393): the cores folder's walks take the hidden files along; null: `page`
    SetIo *io;                                 // the pointer and the journal in the flash (read, write, remove, rename)
    int (*volumes)(SetVolume *v, int max);
    void (*wait_ms)(uint32_t ms);              // null: mc_resume looks for its media once
    uint8_t *buf;
    uint32_t buf_size;
    bool (*tick)(void *ctx, const char *what, uint64_t done, uint64_t total);      // true: stop (asked only while stopping changes nothing)
    void *ctx;
    // T383 D10: what has no bytes to count (a move on the same medium): `done` of `total` in one of three phases, `total` 0 in MCP_TIDY (mc_tidy's count says it). Null: nobody looks.
    void (*step)(void *ctx, int phase, const char *what, int done, int total);
};
enum McPhase { MCP_SETTINGS = 0, MCP_PATHS, MCP_TIDY };                 // the settings' copies; the paths in the cores' config files; patches, reports and updates

struct McPlace {
    char vol[SETLOC_VOL_MAX];                  // "SD", "USB0", "SD/Part2"
    char folder[SETLOC_FOLDER_MAX];            // "" = the root of the volume
    uint32_t serial, mib;
};

enum McWhat { MCW_ALL = 1, MCW_TO_FOLDER, MCW_TO_FLASH, MCW_USE };       // everything to `to`; the settings into the MultiCore folder; the settings into the flash; `to` is named, nothing moves but the settings

struct McSeen { uint64_t path; uint64_t size; uint32_t mtime; };          // a source file as it was when it was copied (path: a hash of it)

struct McPlan {
    int what;
    McPlace from, to;
    bool settings_in_mc;                       // now
    bool settings_after;                       // ... and afterwards
    bool rename;                               // the same volume: the cores folder gets its new place by a rename
    uint64_t bytes, room, room_need;
    int files;
    bool again;                                // the same move was cut just before the pointer: its copy is there and is written over
    bool over;                                 // settings that lie at the new place are replaced
    bool begun;                                // the cores folder has its new name already: not "nothing was moved", also when the pointer could not be written
    McSeen *seen = 0;                           // what was copied, for mc_delete_old (malloc; mc_plan_free). A file that is not in it is kept.
    int nseen = 0, cseen = 0;
    bool switched;                             // after mc_run: the pointer names the new place (also when mc_run says false: the next start finishes the rest)
    int kept;                                  // files of the old place that were not deleted (mc_delete_old)
    char err[124];                             // why not, in words
};

// Where MultiCore lies now: the pointer's medium, else every volume that holds a cores folder. Returns how many. 0 with a pointer: its medium is not there.
int mc_places(const McEnv &e, McPlace *out, int max);
bool mc_volume(const McEnv &e, const char *path, McPlace *out);          // the volume of a path; folder = the rest of it
void mc_path(const McPlace &p, const char *sub, char *out, int n);       // "/SD/MultiCore/cores"
bool mc_old_layout(const McEnv &e, const McPlace &p);                    // cores or trx lie in the root of the volume

// Checks everything a person can be told before a byte is written: false with pl->err.
bool mc_plan(const McEnv &e, int what, const McPlace &from, const McPlace &to, McPlan *pl);
// Does it. False: pl->err, and the old place counts as before (or, after the pointer was written, the next start finishes: err says it).
bool mc_run(const McEnv &e, McPlan *pl);
// The old place goes: only files whose copy is at the new one and that did not change since they were copied. After mc_run.
void mc_delete_old(const McEnv &e, McPlan *pl);
void mc_plan_free(McPlan *pl);
// The folders of a plan (or of a move that is about to be planned) nobody else may write to while it runs; returns how many. T383: patches, report and txu
// beside the cores and in the root of both volumes and of the card, too: mc_tidy brings them in.
#define MC_FOLDERS_MAX 18
int mc_folders(const McPlace &from, const McPlace &to, bool settings_flash, char out[MC_FOLDERS_MAX][SETLOC_PATH_MAX]);
// A copy to another medium that was cut before the pointer: 0 none, 1 its medium is there, -1 it is not. *to: where it went.
int mc_unfinished(const McEnv &e, McPlace *to);
// The copy that is not complete goes (cores.new, when its medium is there), and the note about it. Whatever has the name cores there stays.
bool mc_drop_copy(const McEnv &e);
// At the start of the host: 0 nothing to do, 1 finished (the pointer is read again by the caller), 2 a copy was cut before the pointer (the old place counts), -1 it could not be finished now,
// 3 the pointer names the new place (the caller reads it again), but some paths in it are still the old ones: the next start goes on.
int mc_resume(const McEnv &e);

// T383: what of MultiCore lies outside its folder: patches, bug reports and host updates in the root of the SD card, of the folder's own volume and at `from` (the place a move just left, null: none), and
// the registry app in the flash. Only files that are certainly ours (.txp, .source, .txu, the reports' and logs' own names) are counted or moved; the rest of such a folder stays. Each file on its own: a cut
// leaves it at one place, whole, and the rest is found again. `run` false: only counted.
struct McTidy {
    int files;                                 // that can go into the folder (run: that went)
    uint64_t bytes;                            // ... of them on another medium or in the flash, so copied
    int kept;                                  // another file of that name is in the folder already, or it could not be moved
    bool flash;                                // one of them is in the flash
    char err[124];                             // the first one that could not be moved, in words
};
bool mc_tidy(const McEnv &e, const McPlace *from, const McPlace &to, bool run, McTidy *t);      // false: a folder could not be read, or a file not be moved (err)

// The text with every path below `from` moved below `to` ("/SD/cores" -> "/USB0/MultiCore/cores"); the new length, -1 when it does not fit. *hits: how many.
int mc_text(const char *in, int n, const char *from, const char *to, char *out, int cap, int *hits);

#endif
