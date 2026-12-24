// What the File Browser reads about the selected file, and when (T348 D2). A move of the selection reads nothing; the screen draws the row first. When the keys have rested
// the reads come one step at a time (the boot menu's lazy reader does the same): the file's directory entry (the key of the kept result: path, size, date), the package's head
// (the panel), whether the file is a backup of this board (the foot), the folder of its configs (the foot). A result is kept per file, so the way back through a folder reads
// nothing again. An action that needs a read (A, S, R ...) asks for it itself (hc_brread_need). No LVGL, no FreeRTOS: the reads are the platform's (HcBrReadOps).
#ifndef HOST_HOSTCORE_BRREAD_H
#define HOST_HOSTCORE_BRREAD_H

#include <stdint.h>
#include "cor.h"
#include "cfw.h"

struct HcBrManifest {
    bool full;                                      // a .cfw/.ue2 or a large .cor
    CorInfo ci;
    int ci_res;                                     // cor_result_t
    CfwInfo cw;
    int cw_res;                                     // cfw_result_t
    bool apponly;                                   // a .cfw/.ue2 that holds an application and no bitstream (T292 P2)
    int origin;                                     // COR_ORIGIN_*
    char mver[24];                                  // a large .cor's manifest version, "" for a .cfw/.ue2
    char text[200];                                 // a .txu: the panel's text (the header read)
};

struct HcBrReadOps {
    bool (*stat)(const char *path, uint32_t *size, uint32_t *mtime);   // the directory entry of the file
    bool (*probe)(const char *path, HcBrManifest *m);                  // the package's head (or, for a .txu, its panel text); false when the file could not be read (not kept)
    int (*backup)(const char *path);                                   // 1 a large .cor that is a backup of this board, 0 not, -1 the file could not be read (not kept)
    int (*configs)(const char *path);                                  // lists the core's configs (the platform keeps the count: peek)
    bool (*peek)(const char *path, int *n);                            // the count when it is known now, no read
};

// What the selected file needs read: the bits of the `want` argument.
enum { HCBR_MANIFEST = 1, HCBR_BACKUP = 2, HCBR_CONFIGS = 4 };

void hc_brread_init(const HcBrReadOps *ops);
// Nothing of the selection is read any more (the list was read anew, the folder changed): the kept results stay, the next step looks at the file's entry again.
void hc_brread_forget(void);
// The kept results for the file the path names, as far as they are read; no read. NULL / -1 / false: not read yet, the selection is another file, the list was loaded again
// (`gen` differs from the generation the file was looked at in), or the read failed. A failed read is tried again at the next look (list loaded again, row selected again), not on every step.
const HcBrManifest *hc_brread_manifest(const char *path, uint32_t gen);
int hc_brread_backup(const char *path, uint32_t gen);          // -1 not read, 0 no, 1 yes
bool hc_brread_configs(const char *path, int *n);   // true when the count is known
// One step for the file the selection stands on, when the keys have rested. True when it read something (the screen draws the panel and the foot again), false when
// everything `want` names is read. `gen` is the browser's list generation.
bool hc_brread_step(const char *path, uint32_t gen, int want);
// An action's own read: the file's entry and the package's head, now. Never NULL.
const HcBrManifest *hc_brread_need(const char *path, uint32_t gen);
// The reads done so far (the unit counts them).
struct HcBrCounts { int stats, probes, backups, configs; };
HcBrCounts hc_brread_counts(void);

#endif
