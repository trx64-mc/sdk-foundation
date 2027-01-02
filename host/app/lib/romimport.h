// T373 (#516): the ROM files of one folder and its subfolders, sorted to the installed cores: what each core takes, what it still misses, and the copy into <core>/roms/.
// What a core needs comes from its .cor (coremaint.h CmRows). A file is taken by its name and size, a Kickstart by its size and the version in its first bytes, as the Amiga
// cores take it. T378 (#517): a core that lists the SHA-1 of the known dumps of a ROM (record 11 of its .cor, romsum.h) gets such a dump whatever the file is called, under a name
// the core takes; a file with the right name and size that is not listed is taken as before. Nothing that is there is overwritten; the originals stay. Pure code over CmFs, FoFs and a page reader: tests/hostapp/test_romimport.cc runs it on a RAM disk.
#ifndef HOST_ROMIMPORT_H
#define HOST_ROMIMPORT_H

#include "coremaint.h"
#include "hostfs.h"
#include "romsum.h"
#include "romstart.h"

struct HostPageEntry;
typedef int (*RiPage)(const char *path, const char *after, bool after_dir, HostPageEntry *out, int n, int *total);      // hostfs_page

#define RI_FILES 256         // files that some core takes
#define RI_COPIES 512
#define RI_DEPTH 8           // folders below the one that was picked
#define RI_SET_MAX 8         // files of a ROM set the import brings per core (the core lists more, romsetspec.h ROMSET_MAX: more can be copied by hand)

struct RiFile {
    char path[CM_PATH];
    uint8_t name_at;         // the file name inside path
    bool head;               // a Kickstart's version is in ver / rev
    bool summed;             // sha holds the file's SHA-1 (T378: taken of a file whose size fits a ROM with listed dumps, else when two files are compared)
    uint16_t ver, rev;
    uint32_t size, mtime;
    uint8_t sha[20];
    const char *name(void) const { return path + name_at; }
};

struct RiCopy {
    short file, core;
    bool done;
    char as[48];             // the name it gets
    const char *role;        // T378: a listed dump: the ROM it is and its label in the core's list; null: taken by name and size
    const char *label;
    const char *why;         // after the copy: null = copied and checked, else what went wrong
};

struct RiCore {
    char label[56];          // "SD vic20": the medium and the .cor without its extension
    char dir[CM_PATH];       // the core's folder "/SD/cores/vic20"
    bool known;              // it states its ROM needs
    int need, have, after;   // ROM files it must have, there now, there after the copy
    int ncopy;
    char missing[CM_MISS];   // what is still missing after it (cm_miss_text's form)
    int left;                // files of a set that were left out: the core's Auto would start them instead of what it starts now
    char unsure[56];         // a name the folder holds more than once with different contents, "" none
    CmRows *rows;
    RomSum *sums;            // T378: the known dumps the core lists, null none
    int nsums;
    uint32_t elsewhere;      // T414: a bit per row whose ROM the core copies from a place of its own (corefolder.h rom_place): the search before a start leaves it
};

struct RiPlan {
    char root[CM_PATH];
    int ncores, nfiles, ncopies, seen;
    bool full;               // more files or copies than the plan holds
    bool unread;             // a folder could not be read
    bool start;              // T414: the search before a start: a row with listed dumps takes a listed one, or a file in a folder named as the core
    RiCore core[CM_CORES];
    RiFile file[RI_FILES];
    RiCopy copy[RI_COPIES];
    RiPlan() : ncores(0), nfiles(0), ncopies(0), seen(0), full(false), unread(false), start(false) { root[0] = 0; }
    ~RiPlan();
    RiPlan(const RiPlan &) = delete;
    RiPlan &operator=(const RiPlan &) = delete;
};

typedef bool (*RiTick)(void *ctx, const char *what, int files);       // called per folder and per core; true stops

// 1. the installed cores and their needs. 2. the files of `root`. 3. which core gets what. Each false when `tick` stopped it (or no memory for the rows).
bool ri_cores(CmFs &list, RiPlan *p, RiTick tick, void *ctx);
// T414: one core of the plan: the .cor at `cor`, its folder `dir`. False: no memory.
bool ri_core_one(CmFs &list, const char *cor, const char *dir, const char *label, RiPlan *p);
// A plan from malloc (null: no memory), and its end.
RiPlan *ri_plan_new(void);
void ri_plan_free(RiPlan *p);
bool ri_walk(RiPage page, FoFs &fs, const char *root, RiPlan *p, RiTick tick, void *ctx);
bool ri_sort(CmFs &list, FoFs &fs, RiPlan *p, RiTick tick, void *ctx);
// One copy: makes <core>/ and <core>/roms/ when they are not there, copies and reads back (fileops.cc). The result is in the entry's `why`; false: the person stopped it.
bool ri_copy(FoFs &fs, RiPlan *p, int i, uint8_t *buf, uint32_t cap, FoProgress cb, void *ctx);

// ---- T414: the folder set in F8 (host.cfg [ROMs] Folder) ----
// `set` as it is now: itself when `there`, else, for a folder on a USB drive, the same path on another USB volume that is there. False: nowhere (out holds `set`).
bool ri_folder(const char *set, bool (*there)(const char *path), char *out, int cap);
// A path for a line of the screen: itself up to `max` characters, else its start and its end with "..." between.
void ri_short(const char *path, char *out, int cap, int max);
// A list "a, b, c" for a line of the screen: itself up to `max` characters, else the whole names that fit and ", ...".
void ri_cut_names(const char *names, char *out, int cap, int max);

// The search before a start (D3-D6): `say` shows the line (a second row after '\n') and looks at the keys, true = the person stops the start.
struct RiStartIo {
    void *ctx;
    bool (*say)(void *ctx, const char *line);
    void (*wait)(void *ctx, int ms);
    void (*log)(void *ctx, const char *line);
    uint32_t (*now)(void *ctx);
};

// The core at `cor` that cannot start with what its folder has (a ROM it needs, or a complete set, is missing) gets it from `set` and below, by the import's rules (a row with listed
// dumps: a listed one, or a file in a folder named as the core). What the core copies at its own start from its old places counts as there. Nothing is read
// without a set folder, or when nothing is missing; no memory: no search. RI_GO: start (with or without the ROMs), RI_STOPPED: the person stopped, RI_FAILED: a copy failed and the core lacks a ROM, *why says it.
int ri_start(CmFs &list, FoFs &fs, RiPage page, bool (*there)(const char *path), const char *cor, const char *set, const RiStartIo &io, const char **why);

// ---- the folder the web page puts dropped files into ----
#define HC_ROMS_DROP "trx64-rom-drop"    // the folder on a medium the web page puts dropped files into; it goes when the import ends
#define HC_ROMS_MARK "trx64-rom-drop.id" // the file in it that says this host made the folder; a folder without it (a person's) is neither used nor emptied
#define HC_ROMS_MARK_TEXT "TRX64 MultiCore made this folder for ROM files sent by the web page. It is emptied and deleted after the import.\n"
// The page's side: makes <medium>/trx64-rom-drop, empty but for its mark. `medium` is the root of a volume, no folder. False with the reason: no such medium, the flash, not writable, a folder of that name that is not ours.
bool hc_roms_drop_root(const char *path);                       // "/SD", "/USB0", "/SD/Part2": the root of a volume that is there, and nothing else
bool hc_roms_drop_ours(FoFs &fs, const char *folder);          // it is there and has the mark
bool hc_roms_drop_open(FoFs &fs, CmFs &cm, const char *medium, char *folder, int cap, const char **why);
void hc_roms_drop_clear(FoFs &fs, CmFs &cm, const char *folder, bool whole);      // its files, and with `whole` the folder itself; a folder that is not ours: nothing

#endif
