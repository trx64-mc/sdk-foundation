// T327: the board's half of the flash drive's health (flashhealth.h): the drive /Flash as FhIo, the application slot setting, the backup places, the boot check and the update's
// room. The F8 page (UI-2) is built on these and on flashhealth.h.
#ifndef HOST_FLASHHEALTH_BOARD_H
#define HOST_FLASHHEALTH_BOARD_H

#include "flashhealth.h"

class File;

// The drive /Flash as FhIo (the volume's bytes from the SPI flash, the file operations of its FatFS volume); false: no flash drive. Valid for the life of the program.
bool fh_board_io(FhIo *io);
// The slot sizes now: the bitstream slot of the FPGA (fh_board_bit_clusters), the application slot setting (512 by default, D6), the recovery copy of the host application in
// the flash.
FhConfig fh_board_config(void);
// D6: the bitstream slot of the running FPGA: 536 clusters on the XC7A50T, 935 on the XC7A100T.
uint32_t fh_board_bit_clusters(void);
// D6: the application slot setting in clusters (the page sets it; the caller keeps it in host.cfg and sets it again at every start). 0 or below 64: the default.
void fh_board_set_app_clusters(uint32_t clusters);
uint32_t fh_board_app_clusters(void);

// D7: the backup places. DDR2 is the staging area (4 + 8 MiB); the medium is the SD card, else the first USB stick. A page offers both and names the medium. delete the sink after use.
FhSink *fh_board_sink_ddr2(void);
FhSink *fh_board_sink_medium(char *name, int max);     // null: no medium in; name: "SD card" or "USB stick"
// The backup of this drive's cut rewrite wherever it is (DDR2, the SD card, any USB stick); null: none. delete it after use.
FhSink *fh_board_find_backup(const FhIo &io);

// D3: the check every boot runs (called by the guard's background job, which holds the drive's lock, before it provisions): completes a cut compaction from its backup (DDR2,
// else the medium, waited for), makes the slots (room is made where a medium - the SD card or a USB stick - is in), logs the summary line. The result of the last check is kept for the page's note.
void fh_board_boot_check(void);
// The last boot check's note (empty when nothing needs saying); the toast of the boot.
const char *fh_board_note(void);

// D5, D8: the update's check before the recovery copy of `rec_bytes` is written: every slot exists in one run or is made; where no run is free the core copy goes, then the drive is
// rewritten with the backup on the medium. false: no room could be made (the copy is written the old way, or reports it).
bool fh_board_update_room(uint32_t rec_bytes);

// Review 2, finding 4: a note while the drive's marker names a DDR2 backup (its only copy of the files), else null. Installed as the staging guard (stageguard.h): nothing that stages
// into DDR2 - a core, a .txu, a firmware, a .ue2 - may start over it.
const char *fh_board_stage_guard(void);

// Finding 3 of the review: one lock for every writer of /Flash (guardnote.h fdrive_*). Who keeps the F8 actions from starting: the holder of the lock in another task, or
// "an FTP upload" while a file of /Flash is open for writing (the FTP server cannot take the lock); null: nobody.
const char *fh_board_busy(void);
bool fh_board_try_hold(const char *who);              // the F8 actions: at once or not at all
void fh_board_release(void);

// D1: the start writes a slot in place (legacy.cc). Same as fh_write_slot on /Flash.
bool fh_board_write_slot(const char *vpath, uint32_t want_bytes, const uint8_t *data, uint32_t len, fh_wprogress_t prog, void *pctx, bool *no_run, const char **why);

// An open file of /Flash for FoFs::open_slot (hostfs.cc): its clusters kept, size set to len when len is not 0, positioned at `at`. null: not possible.
File *fh_board_open_slot(const char *path, uint32_t len, uint32_t at);

// T358 (D18): a file of /Flash that the host can make again (a cache). It has a fixed size, `reserve` bytes in whole sectors; a save writes only its data sectors that differ, and neither the
// FAT nor a directory: those are erased and written in place, there is one copy of each, and a power cut inside one loses files that nobody was writing (the boot menu among them).
// Only the first save, or one over a file that is too small, makes the file. The file's own header has to say how long its content is. false: not saved (no room, a sector that did not take it).
bool fh_board_cache_save(const char *path, const void *buf, uint32_t len, uint32_t reserve);

#endif
