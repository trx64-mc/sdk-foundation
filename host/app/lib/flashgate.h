// T327 review 2, finding 2: the flash drive's lock round every write the host makes to a path under /Flash.
// The background boot check holds the drive's lock (guardnote.h fdrive_*) while it restores or compacts the drive, minutes long, with the menu live. A write of the host's own beside it - a menu
// picture, boot.cfg, a registry file, host.cfg - would land between the compaction's backup and its write-back (and be wiped, or make the write-back fail). So every writer of /Flash in the host
// goes through this gate: it takes the lock with fdrive_try - never a wait, the UI task does not stand still for a compaction - and a write that cannot get it fails through its caller's own
// failure path; flashgate_busy() names the holder. The lock is the task's and counted: the writes of the task that holds it (the guard's own recovery copy, run in the boot check's task) go
// through unchanged. Pure over FoFs and fdrive_*: tests/hostapp/test_flashhealth.cc runs it against guard_board.cc's real lock.
#ifndef HOST_FLASHGATE_H
#define HOST_FLASHGATE_H

#include "fileops.h"

// A path under /Flash (the volume's name, any case).
bool flashgate_on_flash(const char *path);
// The write to `path` may start. true: go on; when *held, this call took the lock and the caller gives it back (fdrive_give) when the write is done. false: refused, flashgate_busy() says who
// holds it. A path outside /Flash always passes (*held false). A refusal is logged, as a cache (menu.snap, menu.rows, registry.idx, tls.sessions: made again whenever they are
// needed, nothing more is made of it) or as a file.
bool flashgate_enter(const char *path, bool *held);
// "the flash drive is busy (<holder>)" after a refusal, empty after the next entry that passed.
const char *flashgate_busy(void);

// A FoFs that gates the writers of `inner` (open_write, open_slot, remove, rename, make_dir) as above; a write handle holds the lock from its open to its close. Reads pass through.
FoFs *flashgate_wrap(FoFs *inner);

#endif
