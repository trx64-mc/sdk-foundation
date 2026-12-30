// T327 D4, D6, D7, S7 (T328 S17): F8 tab 3 Flash, the page "Flash Health & Maintenance", as the core runs it: the check of the drive (flashhealth.h, through
// flashhealth_board.h), its map in cells, the numbers, the application slot setting (host.cfg [Flash], hostsetup.h), the backup place of a compaction and the
// actions (free lost clusters, compact, delete the core copy). The page is data (HcFhView), drawn by the screen. A long action is synchronous and reports
// through HcFhEnv (the screen paints, <- stops a compaction before it deletes). No LVGL, no FreeRTOS.
#ifndef HOST_HOSTCORE_FH_H
#define HOST_HOSTCORE_FH_H

#include <stdint.h>

struct HcFhEnv {
    void (*progress)(void *ctx, int pct, const char *what);      // a long action runs: the note says what and how far (the screen paints at once)
    bool (*abort_key)(void *ctx);                                 // <- is pressed
    void *ctx;
};
void hc_fh_init(const HcFhEnv *e);

#define HC_FH_CELLS 160                                           // the map: one bar of at most 160 cells, each a group of clusters (Q9)
enum { HFC_FREE = 0, HFC_SLOT, HFC_FILE, HFC_LOST, HFC_N };      // what a cell shows (D4: slots, files, free, lost; a bad cluster counts as lost)
#define HC_FH_LINES 4
struct HcFhView {
    bool ok;                                                      // the drive was read
    int ncell;                                                    // cells used (0: no map)
    uint32_t per_cell;                                            // clusters a cell stands for
    uint8_t cell[HC_FH_CELLS];                                    // HFC_*
    char lab[HC_FH_LINES][24];
    char val[HC_FH_LINES][120];
    uint8_t tone[HC_FH_LINES];                                    // HcTone
};
struct FhHealth;                                                  // flashhealth.h
void hc_fh_texts(const FhHealth &h, HcFhView *v, char *note, int ncap);   // the four lines and the note of a core larger than the setting, from a check (the bench builds every variant); each fits one line at 480p
void hc_fh_view(HcFhView *v, int cells);                          // the map in `cells` cells (at most HC_FH_CELLS); the drive is read when the page has not read it since hc_fh_invalidate
int hc_fh_report_text(char *out, int cap, bool fresh);            // T383 D9: the page's lines for the bug report, "Flash <label>: <text>"; fresh: the drive is read now, else as last read
void hc_fh_invalidate(void);                                      // the tab opens, an action ended: read it again
bool hc_fh_known(uint32_t *total, uint32_t *free_run);            // clusters as last read, never a read of the drive; any task; false: not read since the start
const char *hc_fh_note(void);                                     // D6: a core larger than the application slot setting, in a whole sentence ("" when none)
const char *hc_fh_legend(int cls);                                // "free", "slots", "files", "lost"

uint32_t hc_fh_app_slot(void);                                    // D6: the application slot setting in clusters
bool hc_fh_app_slot_set(uint32_t clusters, char *why, int n);     // 256 .. 1024 in steps of 64; false: why, "" for a value that is none
uint32_t hc_fh_app_slot_next(int dir);                            // LEFT / RIGHT, RETURN: 64 clusters a step, 256 .. 1024
void hc_fh_app_slot_text(char *note, int n);                      // the sentence for the value that is set
bool hc_fh_backup_medium(void);                                   // D7: the backup of a compaction goes to the medium (else DDR2)
const char *hc_fh_backup_text(void);                              // "DDR2" or "SD card" / "USB stick" ("DDR2" when no medium is in)
void hc_fh_backup_step(char *note, int n);
// T327 review 2: the text of a save that failed. While another task holds the flash drive's lock (the boot check rewrites the drive for minutes) the host's writes to /Flash are refused
// (flashgate.h): then it says "Not saved: the flash drive is busy (<holder>)"; else `fallback`. `out` holds the text (n bytes).
const char *hc_save_failed_text(char *out, int n, const char *fallback);
void hc_save_busy_text(const char *who, char *out, int n);        // the text for a holder `who` (the bench builds it for every holder of the drive's lock)
void hc_fh_busy_text(const char *who, char *t, int n);            // the refusal of an action while `who` holds the drive
bool hc_fh_stoppable(void);                                       // a long action runs and <- stops it (only while a compaction backs up, before it deletes); else it runs to its end
bool hc_fh_busy(void);                                            // a long action runs: nothing else starts
const char *hc_fh_blocked(void);                                  // why an action cannot start now (a flash job, the drive's lock in another task, an FTP upload); null: it can
void hc_fh_compact_ask(char *q, int n);                           // the question of Compact (D7: it names the backup place)
struct FhResult;                                                  // flashhealth.h
void hc_fh_compact_question(bool cut, const char *medium, char *q, int n);   // medium: the backup medium's name ("" or null: DDR2)
void hc_fh_note_free(const FhResult &r, bool ok, char *note, int n);         // the one-line notes after the actions, as the actions say them (the bench builds every case)
void hc_fh_note_restore(const FhResult &r, bool ok, char *note, int n);
void hc_fh_note_compact(const FhResult &r, bool ok, bool medium, char *note, int n);
// T327 Q8 (Alex 2026-12-19): Free lost clusters and Compact say it BEFORE the question when there is nothing to do or they cannot run; nothing runs, no backup starts. Decided from the
// check the page holds. The reason functions are pure (the bench builds every case): true with the one-line text in `out`, `tone` an HcTone (muted: nothing to do, warn: cannot run, bad: damaged).
// A cut rewrite or a backup waiting on the backup place is never refused: Compact writes it back.
bool hc_fh_free_reason(const FhHealth &h, char *out, int n, int *tone);
bool hc_fh_compact_reason(const FhHealth &h, bool backup_pending, char *out, int n, int *tone);
const char *hc_fh_free_why(int *tone);                            // from the page's own check (read when the page has not read the drive since hc_fh_invalidate): null when Free lost can run
const char *hc_fh_compact_why(int *tone);                         // null when Compact can run
bool hc_fh_has_copy(void);                                        // T327 Q10: a core copy is on the drive: only then the page shows "Delete the core copy"
bool hc_fh_free_lost(char *note, int n);
bool hc_fh_compact(char *note, int n);
bool hc_fh_delete_copy(char *note, int n);

#endif
