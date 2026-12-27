// The window-slot media kind (T104 5.1, 5.2 `media_slot: window`): a raw image lives in a slot of the core's DDR2 window, the core reads and
// writes it there as a floppy, and the base writes the changed tracks back into the file. The Amiga's DF0-DF3 are four of these; any core
// whose drive is a window of memory with a dirty-track log can use the same record.
//
// Mount: the file goes into the slot (zero-filled over the whole stride), then the mount register announces the drive. Write-back: the
// core logs every track it wrote (track number + drive) in a FIFO; the base pops the log, marks the tracks, and writes a drive's marked
// tracks to the file when a burst of writes is over (idle_flush_ms without a new entry) or the drive has been dirty for max_dirty_ms. A log
// that overflowed has lost entries: every track of every writable drive is then suspect and written. Pure: CoreIo and CoreFs only.
#ifndef COREAPP_WINSLOT_H
#define COREAPP_WINSLOT_H

#include "ctx.h"
#include "winrec.h"
#include "sectors.h"                  // one block: a library that includes one of the two headers has the other, as it had them through engines.h

struct WinSlot {
    CoreFile *file;
    bool mounted, writable, err_told;
    bool unsynced;                        // tracks went to the file and the sync after them failed: the file does not have them yet (T180 D4)
    uint8_t dirty[WIN_TRACKS_MAX / 8];
    int ndirty;
    uint32_t first_ms, last_ms;
    uint32_t size;
    char name[48];                        // the file's name, for the status line
    char spec[200];                       // what the .cfg and a media set say about it: the file's path (T180 D2, D5); empty: nothing stored for it
    bool own;                             // win_mount_ro: a disk of the core itself, empty after a restart (mounts_keep)
};

struct WinState {
    WinSlot slot[WIN_SLOTS_MAX];
};

// The state of the slots of this run: the block owns it (T354 step 2; it was Engines::win). One object for the application's one core, zero before the first mount, no constructor.
WinState &win_all(void);

// ---- operations (the base registers them as window.mount / window.eject / media.poll's share) ----
// Mounts the file at `path` in slot n. 0 or a reason in msg. A mounted slot is ejected first (flushed, then replaced).
int win_mount(CoreCtx *c, int n, const char *path, char *msg, int msglen);
// The same for a disk that belongs to the core (a driver disk beside its .cor): the file is opened read only, so what the machine writes stays in the window and is gone at the eject, and
// the slot is not stored (after a restart it is empty).
#define WIN_MOUNT_RO 1
int win_mount_ro(CoreCtx *c, int n, const char *path, char *msg, int msglen);
// Writes this drive's marked tracks back first, then tells the core and closes the file. A write-back that fails keeps the disk mounted: 5 and the
// reason in msg (T180 D4).
int win_eject(CoreCtx *c, int n, char *msg, int msglen);
// Writes the marked tracks of every drive; true when all went to their files, else false with the first drive's reason in msg (T180 D4).
bool win_flush_all(CoreCtx *c, char *msg = 0, int msglen = 0);
// A writable drive holds tracks its file does not have.
bool win_pending(CoreCtx *c);
// Announces every mounted slot to the core again (after a reset).
void win_reannounce(CoreCtx *c);
// One pass of the poll: pops the log, flushes by the policy.
void win_service(CoreCtx *c);
// What is in slot n (the file's name), null when empty. For the status state values.
const char *win_name(CoreCtx *c, int n);

// The state values of the slots, one function per index (a state getter has no argument); the core's contributor registers
// win_state<0> .. win_state<nslots-1> under its own names.
template <int N> const char *win_state(CoreCtx *c) { return win_name(c, N); }

// For the bench: marks a track by hand, as a log entry would.
void win_mark_dirty(CoreCtx *c, int n, int track);

#endif
