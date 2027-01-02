// Cores and ROMs maintenance (T148 D7): what the media hold of the cores, what is missing, what belongs to no core, what is there twice -
// and the removal of what belongs to no core. Pure code over CmFs (the listing, the manifest name) and FoFs (stat, read, delete):
// hostui.cc's F8 page runs it on the FileManager, tests/hostapp/test_coremaint.cc on a RAM disk.
//
// A medium holds "<medium>/cores/<core>.cor" and, beside it, the core's folder "<medium>/cores/<core>/" with <core>.cfg, roms/ and saves/
// (spec T148 D1). The report is made by cm_scan; cm_delete removes the entries of the report that are marked deletable and nothing else.
#ifndef HOST_COREMAINT_H
#define HOST_COREMAINT_H
#include "setloc.h"

#include <stdint.h>
#include "fileops.h"

#define CM_PATH 200
#define CM_CORES 64
#define CM_DIR 256            // entries read of a medium's cores/ folder (a core is a .cor, a folder, often a .cfg and an icon)
#define CM_SUB 64             // entries read of any folder below it
#define CM_ORPHANS 80
#define CM_DUPS 16
#define CM_FILES 160          // ROM files looked at for duplicates

struct CmEntry {
    char name[56];
    bool dir;
    uint32_t mtime;           // T319: a file's directory date, FAT date << 16 | time (hostfs_stat's), 0 when the listing does not give it; in the padding before size
    uint64_t size;
};

struct CmRows;
struct CmCoreRead;
struct RomSum;

struct CmFs {
    virtual ~CmFs() { }
    virtual int list(const char *dir, CmEntry *out, int max) = 0;                    // "/" lists the media; -1 if it cannot be read
    virtual bool list_cut() { return false; }                                        // the last list() gave only the entries before a damaged one: what is not in it may be there. A layer in front passes it on
    virtual bool core_name(const char *cor_path, char *name, int n) = 0;             // the manifest's name of a .cor; false if it cannot be read
    // T358 D12: is this folder there (a listing of it is no error). A layer in front of a real CmFs passes it on without making a listing of its own.
    virtual bool dir_exists(const char *dir) { CmEntry one[1]; return list(dir, one, 1) >= 0; }
    // The ROM needs a core states in record 6 of its .cor (T239.3 P1-6): true and *out filled (cm_rows_from_record) when the .cor carries a record with the
    // core's data sections, false when it has none or it cannot be read - then the table of the descriptors compiled into the application is asked by the core's name.
    virtual bool core_roms(const char *cor_path, CmRows *out) { (void)cor_path; (void)out; return false; }
    // T414: the folder name of the record core_roms answers from (<root>/roms/<folder>: a place the core copies ROMs from). False: none.
    virtual bool core_folder(const char *cor_path, char *out, int len, bool *own_board) { (void)cor_path; (void)out; (void)len; (void)own_board; return false; }
    // T378: the known dumps of the core's ROMs (record 11 of its .cor, coreapp/src/romsum.h) in out (room for `max`); their count, 0 when it states none or the record cannot be read. Never kept:
    // only the ROM import asks, once per core.
    virtual int core_sums(const char *cor_path, RomSum *out, int max) { (void)cor_path; (void)out; (void)max; return 0; }
    // T294 D2: the choice setting `key` of the .cor's record 6 has `value` among its values: true, the record's settings store in `store` and the label of the
    // setting's default in `def` (cm_setting_from_record). False when the record has no such setting, has none of the core's data sections, or cannot be read.
    virtual bool core_setting(const char *cor_path, const char *key, const char *value, char *store, int scap, char *def, int dcap)
    {
        (void)cor_path; (void)key; (void)value; (void)store; (void)scap; (void)def; (void)dcap;
        return false;
    }
    // T319: what the three calls above answer, and the settings the host shares with the cores, out of one read of the .cor (the core table, coretable.h, keeps
    // it). True: *out may be kept. False: nothing of it may be kept (the file cannot be opened, its directory entry cannot be read, a read failed, no memory);
    // *out still holds what the read got (the name when the probe gave it), which answers this one ask. The default asks core_name and core_roms, leaves the
    // shared settings to core_setting and gives no size and date (a bench's file system: the table takes the next listing's, coretable.cc check).
    virtual bool core_read(const char *cor_path, CmCoreRead *out);
    // T319: the answers for this .cor are at hand without a read (the core table holds them): a scan counts and shows no "Reading cores" step for it. With `key`
    // (and `value`): core_setting(key, value) of it is answered without a read too (a setting the host does not share is read from the .cor). Default: never.
    virtual bool core_known(const char *cor_path, const char *key = 0, const char *value = 0) { (void)cor_path; (void)key; (void)value; return false; }
    // T419: the .cor's directory entry has this size and date; false: another one, or the file is not there. Default: nothing to compare with.
    virtual bool core_same(const char *cor_path, uint32_t size, uint32_t mtime) { (void)cor_path; (void)size; (void)mtime; return true; }
    // T419: for a part that asks for one .cor without listing its folder (the start of a core): what a table in front knows of another version of the file goes.
    virtual void core_fresh(const char *cor_path) { (void)cor_path; }
    // T239.6 S10: called before each step of the scan with what is being done ("Reading cores", "Comparing ROM files"), the step (from 1), the steps of the phase and the file;
    // true ends the scan (ESC on the board). The default does nothing, so a view that does not show the scan is not asked.
    virtual bool progress(const char *what, int done, int total, const char *file) { (void)what; (void)done; (void)total; (void)file; return false; }
};

// What a core needs. A core whose .cor carries record 6 with the core's data sections states it there (CmFs::core_roms, cm_rows_from_record); for a core
// without one, this is the table compiled into the application (romreq_table.inc: plain data for the cores that left the tree, T336 S9, plus the rows tests/coreapp/gen_romreq.cc writes for this tree).
struct CmReq {
    const char *core;         // the manifest name
    const char *folder;
    const char *role;
    const char *names;        // "a.rom|b.rom"; for a ROM set the extension
    uint32_t sizes[3];
    int flags;                // 1 required, 2 shared device ROM, 4 one file of the extension out of a set, 8 a part of another ROM's image (bits 4 and up: that ROM's number in the core's rows, from 1); with 4, bits 4 and up: the version the core's Auto takes first, 0 when the set states no version
    int set;                  // bit mask of the variants that need it (0: not in a set)
};

// The rows of one record core, with the text they point to (a CmReq holds pointers; the record they came from is gone once cm_rows_from_record returns).
#define CM_ROWS 16            // ROMS_MAX (coreapp/src/desc.h) and the ROM set
#define CM_ROW_NAMES 320      // the names of a row, separated by '|'
struct CmRows {
    CmReq req[CM_ROWS];
    char role[CM_ROWS][48];
    char names[CM_ROWS][CM_ROW_NAMES];
    int n;
    CmRows() : n(0) { }
    CmRows(const CmRows &) = delete;
    CmRows &operator=(const CmRows &) = delete;
};

// Reads the ROM needs out of a description record (coreapp/src/descrec.h parses it: section 3, the ROMs, then section 14, the ROM set as one row of a set of files of
// an extension). True when the record has the core's data sections (then *out is its answer, possibly with no rows), false for a record without them or one the reader refuses.
bool cm_rows_from_record(const uint8_t *rec, uint32_t n, CmRows *out);
bool cm_folder_from_record(const uint8_t *rec, uint32_t n, char *out, int len, bool *own_board);   // T414: the record's folder name; own_board: its flag board_caps (the firmware of a board of its own)

// T373: the rows of the .cor at `path`: its record's, else the table's for its name. False when neither states anything (the core's needs are not known).
bool cm_rows_of_core(CmFs &list, const char *cor_path, CmRows *out);
// T373: the row has its file among `e` (an accepted name with an allowed size, or a file of the set); the file name `name` of `size` bytes is one the row takes: its place
// in the row's names (0 for a set), -1 when it is none.
bool cm_row_present(const CmReq &r, const CmEntry *e, int n);
int cm_row_takes(const CmReq &r, const char *name, uint64_t size);
bool cm_row_size(const CmReq &r, uint64_t size);                             // the row takes a file of that size
bool cm_row_name(const CmReq &r, int k, char *out, int len);                 // its k-th accepted name (no ROM set); false past the last
bool cm_row_parts_present(const CmRows &rows, int image, const CmEntry *e, int n);      // every part of the image `image` (a row's number from 1) is there

// T294 D2: the core setting `key` of a description record (section 4, the core's own settings) is a choice whose values hold `value`: true, the store of the record's
// core section in `store` and the default's label in `def`. False for a record without the core's data sections or without such a setting.
bool cm_setting_from_record(const uint8_t *rec, uint32_t n, const char *key, const char *value, char *store, int scap, char *def, int dcap);

// T319: one read of a .cor (CmFs::core_read): its name, its ROM rows and the settings the host shares with the cores (coreapp/src/hostshare.h, T294 D7), which
// is all the host asks of a .cor. The shared settings are kept as the answers of cm_setting_from_record for each value the host's row maps, so the setup's
// question (a shared setting and one of its mapped values) is answered without the record.
#define CM_SHARE 1            // the rows of hostshare_table() a read answers (it has one, System Mode); a row past these is asked of the .cor each time
struct CmShare {
    uint8_t vals;             // bit i: cm_setting_from_record(key, the row's v[i].core) is true
    char def[24];             // the default's label of that setting (the setup's PicCore::now holds 24)
};
struct CmCoreRead {
    uint32_t size, mtime;     // the file's size and directory date as the listing gives them (CmEntry), 0 when not known
    bool large = false;       // T407: a core this host reads: version and bits are its manifest's
    char version[24] = "";    // T407: the manifest's version
    char bits[65] = "";       // T407: the bitstream's SHA-256 as the manifest names it
    bool named;               // core_name's answer, in name
    char name[48];
    bool roms;                // core_roms's answer, in rows
    CmRows rows;
    bool shared;              // store and share hold the answers; false: the reader does not give them (core_setting asks the .cor)
    char store[48];           // the record's core store ("" when the record has none: then no shared setting is true)
    CmShare share[CM_SHARE];
    CmCoreRead() : size(0), mtime(0), named(false), roms(false), shared(false) { name[0] = store[0] = 0; }
};
// The rows (cm_rows_from_record) and the shared settings of a description record, from one parse; out->roms and out->shared say what it found.
void cm_read_record(const uint8_t *rec, uint32_t n, CmCoreRead *out);

inline bool CmFs::core_read(const char *cor_path, CmCoreRead *out)
{
    out->size = out->mtime = 0;
    out->named = core_name(cor_path, out->name, sizeof(out->name));
    if (!out->named) {
        out->name[0] = 0;
    }
    out->roms = core_roms(cor_path, &out->rows);
    out->shared = false;
    return true;
}

struct CmCore {
    char medium[SETLOC_VOL_MAX];          // "SD"
    char pre[SETLOC_FOLDER_MAX];             // the folder in front of "/cores" on that medium: "" (root layout) or "/MultiCore" (T358 D12): the .cor is /<medium><pre>/cores/<file>
    char file[56];            // "apple2.cor"
    char name[48];            // the manifest's name, "" when the .cor could not be read
    bool folder;              // <core>/ exists beside the .cor
    int need, have;           // ROM files the core must have (a set of variants counts once), and how many of them are in <core>/roms/
    bool known;               // T318: the core states its ROM needs (a description record) or the table has rows for its name; false: need/have say nothing
    char missing[120];        // what is not there, "" when all are
    int saves;                // files in <core>/saves/
};

// T358 D12, D14: the cores folder(s) of a medium, from the settings block (setloc_cores_dirs): the pointer's folder when it names one, else each of /<medium>/cores and /<medium>/MultiCore/cores that is
// there, else /<medium>/cores. Returns 1 or 2; out[k] is the folder's whole path. cm_cores_path makes a core's own folder path: "/<medium><pre>/cores".
int cm_cores_dirs_fn(bool (*there)(void *ctx, const char *dir), void *ctx, const char *medium, char out[2][CM_PATH]);   // the same, for a caller that has no CmFs
int cm_cores_dirs(CmFs &list, const char *medium, char out[2][CM_PATH]);
// The folder part of a cores folder's path below its medium: "/SD/MultiCore/cores" -> "/MultiCore"
void cm_cores_pre(const char *medium, const char *cores, char *pre, int cap);
void cm_cores_path(const char *medium, const char *pre, char *out, int cap);

enum CmKind { CMK_FOLDER = 0, CMK_FILE, CMK_OLD_ROMS };

struct CmOrphan {
    char path[CM_PATH];
    uint8_t kind;             // CMK_*
    bool dir;
    bool deletable;           // listed for "delete files that belong to no core"
    uint64_t size;
    char why[40];
    char copy[CM_PATH];       // CMK_OLD_ROMS: the file in a core folder that holds the same (cm_delete compares the two), "" none
};

struct CmDup {
    char name[56];
    uint64_t size;
    int n;                    // places
    char where[3][CM_PATH];   // the first three
};

struct CmReport {
    int ncores, norph, ndups;
    int cores_found;          // the .cor files the folders hold (ncores of them are read: CM_CORES at most)
    CmCore core[CM_CORES];
    CmOrphan orph[CM_ORPHANS];
    CmDup dup[CM_DUPS];
    int ndelete;              // deletable entries
    uint64_t delete_bytes;
    bool truncated;           // a list was longer than the report holds
    bool incomplete;          // a folder or the core list was not read to its end: nothing is offered for deletion
};

// Reads every medium's cores/ folder (not /Flash: Gideon's firmware keeps its ROMs there). Fills *rep. False when CmFs::progress ended it (*rep is then partial: not to be shown).
bool cm_scan(CmFs &list, FoFs &fs, CmReport *rep);

// T294 D5: the cores of every medium's cores/ folder with their ROM state, for the setup wizard: what cm_scan reads per core, without the orphans and the
// hashing. `missing` holds the missing rows, a line each: "<role>\t<count of accepted names>\t<name>|<name>|...". Every row's role and first name are there
// (as many rows as CM_MISS holds); the other names follow, row by row, while they fit. cm_miss_text makes the text a person reads of it.
#define CM_MISS 240
#define CM_MISS_ROWS 24                         // the rows cm_miss_text reads
// The room that holds cm_miss_text(.., -1) whole: a row's text is its input less 1 character plus at most 18 (" (or another name)") and the "; " the row brings,
// so CM_MISS plus 20 for each of the CM_MISS_ROWS rows is the bound.
#define CM_MISS_TEXT (CM_MISS + CM_MISS_ROWS * 20)
struct CmRomCore {
    char medium[SETLOC_VOL_MAX];
    char pre[SETLOC_FOLDER_MAX];             // as CmCore::pre
    char file[56];
    char name[48];            // the manifest's name, "" when the .cor could not be read
    bool folder;              // <core>/ exists beside the .cor
    uint8_t need, have;
    bool known;               // T318: as CmCore::known
    char missing[CM_MISS];
};
struct CmRomList {
    int n, found;             // the cores read (at most CM_CORES) and the .cor files there are
    CmRomCore core[CM_CORES];
};
// False when CmFs::progress ended it (what was read so far is in *out; `found` counts every .cor there is all the same). A .cor the CmFs holds (core_known: the
// core table, T319) is no step.
bool cm_rom_list(CmFs &list, CmRomList *out);
// The text of CmRomCore::missing: "BASIC: basic-4.bin (+2 more names); Editor: edit-4.bin, edit4 or e.bin". Every role with its first name always; then, in order,
// a row shows all its names, and after that a row that shows one says how many more it takes, while the text stays within `budget` characters (0: no limit).
// A negative `budget` (the ROM tour): the first name of every row only, " (or another name)" after a row that takes more, never cut while `cap` is at least CM_MISS_TEXT + 1.
// Its length; out is cut at cap.
int cm_miss_text(const char *missing, char *out, int cap, int budget);

// The ROM files of one core against the table: need/have and the text of what is missing. entries = the files of <core>/roms/.
void cm_rom_status(const char *core_name, const CmEntry *entries, int n, int *need, int *have, char *missing, int missing_len);

// The same over the rows of a record core.
void cm_rom_status_rows(const CmRows &rows, const CmEntry *entries, int n, int *need, int *have, char *missing, int missing_len);

// T373: the same with `missing` in the form of CmRomCore::missing (role, names), for cm_miss_text.
void cm_rom_missing_rows(const CmRows &rows, const CmEntry *entries, int n, int *need, int *have, char *missing, int missing_len);

// True when `path` may be removed by "delete files that belong to no core": never a .cor or .cfw, never anything inside the folder of a .cor
// that is there (checked against the card now, not against the report).
bool cm_may_delete(FoFs &fs, const char *path);

struct CmDelete {
    int deleted, failed, refused;
    uint64_t bytes;
};

// Removes the deletable entries of the report, files first, then the folders that are empty by then. Only entries the report lists, each one
// through fo_delete after cm_may_delete.
void cm_delete(FoFs &fs, const CmReport &rep, CmDelete *out);

#endif
