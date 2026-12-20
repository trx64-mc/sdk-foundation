// The ROM manager (T93 D5, S2): where a core's ROM files are looked for, which file wins, what is said when none does, and
// how often it is looked again. Pure: the file system is a CoreFs, the clock is the caller's.
#ifndef COREAPP_ROMFIND_H
#define COREAPP_ROMFIND_H

#include "desc.h"
#include <string.h>

// The roots, in order: the flash first (the files a user keeps with the machine), then the sticks, then the card. Each
// root is searched under "<root>/roms/<folder>".
extern const char *const rom_roots[];      // "/flash", "/usb0" ... "/usb3", "/sd", null-terminated

enum RomStatus {
    ROM_FOUND = 0,
    ROM_ABSENT,          // not required and no file of any of its names: fine
    ROM_MISSING,         // required, no file of any name in any root
    ROM_WRONG_SIZE,      // a file of the right name exists but not of an allowed size (required: judged; optional: only out[i] says so, T185 S3)
    ROM_BAD_CONTENT      // a file of the right name and size exists but the core's check refuses its content (same)
};

struct RomHit {
    char dir[96];
    char name[56];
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

// One pass over all specs. out[i] for spec i. Returns the worst status among the required ROMs (ROM_FOUND when all are
// there). ROMs with a `set` (desc.h) are judged together: the result is ROM_FOUND when at least one set is complete, else the status of
// the first set's first ROM that is not found. summary gets one line for the first ROM that is not found, "" when all are. The roots are tried in the order of
// rom_roots, and within a root the names in the spec's order; the first file of an allowed size (and with an accepted content)
// wins. A file with the right name and a wrong size is remembered for the message only.
//
// first_dir (T104.2 D8): a directory searched before all the others, with the files in it as they are. The monolith has Gideon's layout
// there (/flash/roms/kernal.bin ...). The order is first_dir, then <root>/roms/<folder> of the roots in rom_roots - /flash first, so
// the files in the flash win over a stick, as on every other board. Null: only the roots.
//
// own_dir (T148 D2): the roms folder of the core's folder, "<dir>/<name>/roms" for "<dir>/<name>.cor" (rom_own_dir). When it is given the
// core reads ROMs from it ALONE: first_dir, the roots and the shared folders are not listed, and the message names this one folder (D4).
// Files elsewhere get there by rom_import. Null: the old search over first_dir and the roots (no .cor path: a developer start, the monolith
// without a hand-over).
//
// chosen (T311 D1-D3): per spec the file name the person chose for the role ("" or a null entry: Auto, the search above; a null array: no role has a choice). The chosen name is
// looked for first, in the same directories, case-insensitive, and must be of an allowed size and pass the spec's check like any hit. A chosen file that is gone, of another size or
// refused by the check never stops the scan: the search above runs (Auto) and RomResult::fell says why the choice was not used.
RomStatus rom_scan(CoreFs *fs, const char *folder, const RomSpec *specs, int n, RomResult *out, char *summary, int sumlen,
                   const char *first_dir = 0, const char *own_dir = 0, const char *const *chosen = 0);

// T311 D2: the files a person may choose for a role: every regular file of the directories rom_scan reads (the core folder alone, or first_dir and the roots) whose size is one of the
// role's sizes, under any name that fits RomHit::name; each name once (case-insensitive, the first directory's file), sorted by name. Returns the count (at most max).
struct RomCand {
    char name[56];
    uint32_t size;
};
int rom_candidates(CoreFs *fs, const char *folder, const RomSpec &spec, const char *first_dir, const char *own_dir, RomCand *out, int max);

// T311 D1: the key of the setting that holds a role's choice ("ROM " and the role), the marker of its row, and the row of the role in the descriptor's list (-1: none).
#define ROM_CHOICE_PICK "rom.choice"
#define ROM_CHOICE_MAX 56                      // the longest chosen name (RomHit::name)
static inline bool rom_choice_is(const Setting &s) { return s.kind == 1 && s.pick && !strcmp(s.pick, ROM_CHOICE_PICK); }
int rom_choice_spec(const CoreDesc *d, const Setting &s);
// The rows the application adds to the settings: one text setting per role that has a put operation and is not a part of an image (desc.h RomSpec::into), after the descriptor's own.
// out gets the descriptor with them (store holds the settings, SETTINGS_MAX); no change to a descriptor without such a role. Null or the reason.
const char *rom_choice_extend(const CoreDesc *d, CoreDesc *out, Setting *store);

// "<dir>/<name>.cor" -> "<dir>/<name>/roms" into out (corefolder.h). False (out empty) when the path is empty, relative, not a .cor, has no
// folder below a medium, or does not fit.
bool rom_own_dir(const char *cor_path, char *out, int outlen);

// T148 D2: the one-time copy into the core folder. For every spec that has no file of one of its names in own_dir, the old places are looked
// at in the old order - first_dir, <root>/roms/<folder> of every root, for a `shared` spec also <root>/roms, and old_roms (the roms folder
// beside the .cor, shared by every core there: only a file the spec NAMES, like everywhere) - and the first file of an allowed size and with an
// accepted content is copied to own_dir under its own name, verified by size and SHA-256 (corefolder_copy_verified), the original untouched.
// A name that already lies in own_dir (a wrong size too) is never overwritten. Returns the number of files copied.
int rom_import(CoreFs *fs, const char *folder, const RomSpec *specs, int n, const char *own_dir, const char *first_dir, const char *old_roms);

// The one buffer the ROM manager reads files into (512 KiB), lent to the ROM set's import so the application holds one.
uint8_t *rom_scratch(uint32_t *size);

// T258: the image of spec i made from its parts (res[i].composed): buf (at least sizes[0] bytes) is zero-filled, every part is read to its offset. False when a
// part cannot be read any more (stick pulled).
bool rom_compose(CoreFs *fs, const RomSpec *specs, int n, int i, const RomResult *res, uint8_t *buf);

// T258 D12: the text a ROM sentence carries behind its image's names when the image can be made from parts: this marker, then one "\n" and a file name per part.
#define ROM_PARTS_HINT " Or its parts:"
// The one-line form of such a sentence (the status row has one line): the line breaks behind ROM_PARTS_HINT become spaces. Every other line break stays (a core's own list
// of ROM files, one name to a line, is not touched).
void rom_parts_one_line(char *text);

// True when every file the scan will read is on /flash: a whole-file ROM, or the parts of an image made from parts. A part whose image is a whole file
// is not read, and the composed image has no file of its own, so neither counts.
bool rom_files_all_flash(const RomSpec *specs, int n, const RomResult *res);

// Reads the file of a hit into buf (at least hit.size bytes). False when it cannot be read any more (stick pulled).
bool rom_read(CoreFs *fs, const RomHit *hit, uint8_t *buf);

// The wait loop's policy. The caller scans, calls step(), shows the text when step() says so, sleeps delay_ms(), scans again.
class RomWait {
public:
    RomWait();
    // true: show msg now. A missing file is told after 10 s (the sticks have had their time), a file that is there but wrong
    // at once; the same text is not told twice. A pass with status ROM_FOUND resets everything.
    bool step(RomStatus worst, const char *msg);
    uint32_t delay_ms() const { return 500; }
    int tries() const { return tries_; }
    bool told() const { return told_; }
private:
    int tries_;
    bool told_;
    uint32_t last_;                  // hash of the text last told (the texts are longer than any buffer worth keeping)
};

#endif
