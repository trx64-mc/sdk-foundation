// The rescue from a crashing library (T104.1 5.5, Alex 2026-10-18: "a key for the worst case: C=, the Commodore key; a counter makes total
// sense too ... so both"). A library runs native code before the core starts, so one that crashes would take every start down. Two ways out,
// both of which register none of the libraries linked with `register` (base 4.0: no library is a file any more, T239.3 D58):
//   - the Commodore key is held while the core starts;
//   - the previous start never finished: a boot-attempt counter is set before the libraries load and cleared once the core has started.
// Pure: the mark is a file of a CoreFs, the key is a bool the board reads. T358 D10: the mark is the file `lib_attempt` in the core's own folder on the medium the
// core came from (corefolder_dir + "/lib_attempt"; the standalone profile: beside its boot.cfg in the flash). It is made just before the first library registers and
// removed after the start: two small writes of a file of its own, boot.cfg is not touched. A file that is there counts as an attempt whatever it holds. An empty
// path (no folder), a folder that cannot be made, a read only medium: the counter stays in memory, said in the log. A DDR2 marker would not do: the usual reaction to
// a hang is a power cycle and DDR2 does not survive one.
#ifndef COREAPP_LIBGUARD_H
#define COREAPP_LIBGUARD_H

#include "fsif.h"

#define LIBGUARD_PATH_MAX 96             // longest folder path of a mark file
#define LIBGUARD_LIST_MAX 64             // entries listed to prove that boot.cfg is absent

enum LibSkipReason { LIBSKIP_NONE = 0, LIBSKIP_KEY = 1, LIBSKIP_COUNTER = 2 };

struct LibGuardPlan {
    LibSkipReason skip;
    bool armed;                          // the counter was set by arm(): false before arm(), when no library loaded, or when it could not be written
    bool log_only;                       // why is for the log: the guard could not read or write its mark (the screen says it only when libraries were skipped)
    char why[200];                       // what the screen and the log say: the libraries were skipped and why, or that the guard could not be armed; "" otherwise
};

class LibGuard {
public:
    explicit LibGuard(CoreFs *fs, const char *mark_path) : fs_(fs), path_(mark_path), stored_(0), known_(false) { }

    // Before the libraries: reads the counter and decides; writes nothing.
    void begin(bool commodore_key_held, LibGuardPlan *out);
    // Just before the first library loads (skip == LIBSKIP_NONE): sets the counter to 1. A start without libraries never calls it.
    void arm(LibGuardPlan *out);
    // After the core has started: clears the counter if it is set. False when it could not be cleared (the next start then skips the libraries).
    bool finished();

private:
    CoreFs *fs_;
    const char *path_;
    int stored_;                         // what the file holds
    bool known_;
    bool read(int *v, bool *exists);
    bool write(int v);
};

#endif
