// T265: what the host application's UI asks of the guard's board half (guard_board.cc). Kept apart from guard.h, which is pure.
#ifndef HOST_GUARDNOTE_H
#define HOST_GUARDNOTE_H

#define GUARD_NOTE_MAX 200

// Creates the background job when this application was started from the flash (verdict no record or match). Once; call it after the first menu frame.
void guard_start_background(void);
// The job runs: a flash writer (update, restore) waits and says so.
bool guard_busy(void);
// Waits (at most two minutes) until the job is done (the settings' seesaw, which writes /Flash/trx/seesaw.state and its settings files: it waits for the job, it does not take the
// lock - its writes go through the gate, which does).
void guard_wait_idle(void);
// T327 (finding 3 of the review): ONE lock for every writer of the flash drive /Flash - the guard's job (the boot check, the recovery copy), the F8 actions, the update's
// room, the format, a large core start, and (review 2, finding 2) every write of the host's own through flashgate.h (a save, a cache, host.cfg: fdrive_try, never a wait). Held by a task,
// taken again by the same task (counted). The FTP server cannot take it: the F8 actions refuse while a file of /Flash is open for writing (flashhealth_board.h fh_board_busy).
#define FDRIVE_BOOT_WHO "the boot check"   // who the provisioning task is (a core start asks)
bool fdrive_try(const char *who);           // take it at once; false: another task holds it
void fdrive_take(const char *who);          // wait for it as long as it takes (a writer beside another corrupts the drive; a time limit would let it)
void fdrive_give(void);
const char *fdrive_holder(void);            // who holds it when another task does; null: free or this task's
struct FdriveHold {                         // held for a scope
    explicit FdriveHold(const char *who) { fdrive_take(who); }
    ~FdriveHold() { fdrive_give(); }
};
void guard_sleep_ms(int ms);
// A line the job left for the screen (something it could not write), once; *tone is an HcTone.
bool guard_take_note(char *text, int max, int *tone);
// The file layer for the writers that run in the UI task (the .txu update, the repair).
void guard_board_install(void);

#endif
