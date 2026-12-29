// T304 (docs/specs/T304-gideon-settings-seesaw.md): every stock firmware keeps its settings in the one config store of the flash (flashfw.h FW_CONFIG_ADDR, 24 sectors).
// The host keeps a copy per core, one start behind (D1): at every core start it saves the store as the settings file of the stock firmware that started last, then
// writes the new core's file into the store when the new core is a stock firmware that has one (D2: one without a file reads the store as it is; D3: the start with
// default settings erases the store instead).
// A stock firmware is a start that writes the store: a large .cor whose manifest says origin foreign or backup, and every .cfw/.ue2 (D4), started by the legacy start
// (legacy.cc); the caller decides it (cfw_vendor), no core is named here (T192 D24). Its file is "<core folder>/settings/flash_config.bin" for a .cor (T148/T240 core
// folder, corefolder.h) and "<dir>/<name>.<ext>.settings.bin" beside a .cfw/.ue2 (D4: it has no core folder; the extension stays in the name, so a .cfw and a .ue2
// of the same name keep two files).
// The record of the stock firmware that started last is a file of its own, CS_REC_PATH: boot.state's last= names menu entries only (bootcfg_set_last), and a stock
// firmware started from the File Browser must move this record too, or the next start would save its store as the wrong core's file.
// Pure code over the Ultimate application's Flash class and a FoFs (the board: get_flash(), hostfs_fo(); tests/hostapp/test_cfgseesaw.cc: models that lose their power).
#ifndef HOST_CFGSEESAW_H
#define HOST_CFGSEESAW_H

#include <stdint.h>
#include "fileops.h"
#include "flashfw.h"

class Flash;

#define CS_BYTES      FW_CONFIG_LEN
#define CS_SUB        "settings"
#define CS_FILE       "flash_config.bin"
#define CS_TMP        "flash_config.tmp"            // the new file is written here, read back, and only then takes the name (S6)
#define CS_FW_FILE    ".settings.bin"               // D4: "<dir>/<name>.cfw" -> "<dir>/<name>.cfw.settings.bin"
#define CS_FW_TMP     ".settings.tmp"
#include "setloc.h"
#define CS_REC_DIR    SetPath(SETF_SEESAW_STATE).dir                 // T358: where it lies is the settings block's (setloc.h)
#define CS_REC_PATH   setloc_cpath(SETF_SEESAW_STATE)    // "last=<path of the firmware file>\n": the stock firmware that started last; absent = none
#define CS_PATH_MAX   200                           // a path this long or longer is no record (cs_rec_load) and is not written as one (cs_rec_save)

// The settings file of a stock firmware: "<core folder>/settings/flash_config.bin" for a .cor, "<dir>/<name>.<ext>.settings.bin" for a .cfw/.ue2 (D4). false for a
// path that has no place: no .cor/.cfw/.ue2, no folder below the medium ("/x.cor"), too long.
bool cs_file_path(const char *cor_path, char *out, int cap);

// The core's settings file into buf (CS_BYTES). A file that is not exactly CS_BYTES long is no file. A whole CS_TMP beside a missing file is the save a power cut
// stopped between the remove and the rename (S6): it takes the name first. false: the core has no settings file.
bool cs_load(FoFs *fs, const char *cor_path, uint8_t *buf);
// Writes buf as the core's settings file: the folders are made (a .cor's core folder and settings/; a .cfw's folder is its own), the temporary file is written and
// read back, the old file is removed, the temporary one takes the name. A cut at any point leaves the old file whole or the new one whole (S6). false: the old file,
// if any, is as it was; only when the last rename failed it is gone and cs_load finds buf in the whole temporary file.
bool cs_save(FoFs *fs, const char *cor_path, const uint8_t *buf);

// The record: the path of the stock firmware that started last ("" = none, also for a record that does not parse). cs_rec_save removes the record first, then
// writes the new one when path is not "" (a cut in between leaves none, which saves nothing at the next start). false: the record could not be removed, or the
// new one not written (a path of CS_PATH_MAX characters or more is refused after the removal: no record names the core before).
void cs_rec_load(FoFs *fs, char *path, int cap);
bool cs_rec_save(FoFs *fs, const char *path);

struct CsBuf {
    uint8_t store[CS_BYTES];                    // the config sectors as read
    uint8_t file[CS_BYTES];                     // a settings file
};

struct CsReport {
    char last[CS_PATH_MAX];                     // the stock firmware that started last ("" = none)
    bool saved;                                 // its store was saved (or its file held it already)
    bool save_same;                             // ... its file held it already: nothing was written
    bool save_failed;                           // the store could not be read or the file not written: its file is as it was (the start goes on)
    bool gone;                                  // ... because its firmware file is not there (deleted, moved, or its medium is missing): no folder is made, its record goes
    bool restored;                              // the new core's file is in the store now
    bool erased;                                // D3: the store was erased
    bool untouched;                             // the store was left as it was (not a stock firmware, D2, or the same core again)
    bool rec_failed;                            // the record could not be changed; the start goes on (cs_switch says when that is safe)
    uint32_t erases, programs;                  // what the store write did (both 0: no sector written)
    const char *why;                            // a refusal: the start must not go on
};

// The seesaw for the start of `cor_path`. gideon: it is a stock firmware (the legacy start of a .cor of origin foreign or backup, or of a .cfw/.ue2: cfw_vendor).
// defaults (D3, only with gideon): the store is erased instead of written from the file. Order (S6): the save of the last core's store; a stock firmware now: the
// record of another core removed (also when no sector is written: it would save this core's session as that core's file); the record of the same core removed
// before its sectors are written (D3); the sectors; the record names the new core last. false (r->why): the record could not be removed, or the sectors could not be
// written: the caller starts nothing, because the store may now hold what a record would save as the wrong core's settings, or a mix. A record that cannot be
// written at the end leaves none (r->rec_failed): the start goes on. buf: CS_BYTES twice, the caller's (the board's is static).
bool cs_switch(Flash *fl, FoFs *fs, const char *cor_path, bool gideon, bool defaults, CsBuf *buf, CsReport *r);

// T382: the settings of one stock firmware copied once into another one.
// cs_has: `path` has settings: `rec` (cs_rec_load) names it, so they are in the store, or its settings file is there (whole, or the whole CS_TMP a cut left).
bool cs_has(FoFs *fs, const char *rec, const char *path);
enum CsTake {
    CST_OK = 0,
    CST_NO_TARGET,                              // the firmware file of dst is not there (its medium is out): nothing changed
    CST_NO_SOURCE,                              // the settings of src cannot be read: nothing changed
    CST_NOT_WRITTEN,                            // the settings file of dst could not be written: its old settings stay
    CST_RECORD                                  // dst ran last and its record could not be removed: its next start saves the store over the file, so its old settings stay
};
// The settings of src become those of dst. src ran last: they are read from the store, which is newer than its file (and is there when its medium is out); a store that cannot be read is no
// reason to take the older file. dst ran last: after its new file is whole the record goes, so its next start writes that file into the store and saves nothing over it. This order: a cut
// before the record goes leaves the old settings (the store, saved again at the next start), never a loss of its last session. The store itself is not written, src is not touched.
CsTake cs_take_over(Flash *fl, FoFs *fs, const char *src, const char *dst, CsBuf *buf);

// The board (cfgseesaw_board.cc): cs_switch over get_flash() and hostfs_fo() with a static CsBuf, the console and start log line with the times. Plugged into the
// start sequence as HcPlatform::seesaw (host_core.h). say (may be null): the start's progress, given CS_SAY once when the store is involved (a record or a stock
// firmware now). While it waits for the medium of the recorded firmware file (at power-on) the line is "Waiting for <medium> to save the firmware settings - RUN/STOP skips", and
// a key the progress reports (RUN/STOP or ESC; C= or fire in a direct start) ends the wait: the file counts as gone. true: the start goes on; false: *why says why it
// must not.
#define CS_SAY "Saving the firmware settings..."
bool cs_board_switch(const char *cor_path, bool gideon, bool defaults, int (*say)(int step, int pct, const char *msg, void *ctx), void *ctx, const char **why);
// T382, the same place (the config list's hooks, host_core_cfgov.h HcTakeIo): the record; does a path have settings; the copy, false with a sentence for the person.
void cs_board_last(char *rec, int cap);
bool cs_board_has(const char *rec, const char *path);
bool cs_board_take(const char *src, const char *dst, const char **why);

#endif
