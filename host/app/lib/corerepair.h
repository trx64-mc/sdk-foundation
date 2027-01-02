// T412: the version a core had before an update, as files beside its .cor, and the one rule that repairs what a power cut left of them.
//   <cores>/<id>.cor.old            the version before (D1)
//   <cores>/<id>/<id>.update        the record (D2): "key=value" lines. skip=<version> is the version the person went back from; other keys stay as they are
// F5 (apps/registry/src/regclient.cc) and the host's look at the core that is about to start (hostui.cc direct_phase) call the same function.
#ifndef HOST_COREREPAIR_H
#define HOST_COREREPAIR_H

#include "regclient.h"

struct CoreFiles {
    bool cor, old, part;       // <id>.cor, .cor.old and .cor.part are there, after the repair
    bool changed;              // a file took its name again, or the boot menu line followed the file
};

// D4. 1: `cor` is missing and .cor.old and .cor.part are there: .cor.old takes the name again. A missing .cor without a .cor.part was deleted by hand and stays so.
// 2: `cor` has a source record, and its boot menu line has the size and date of .cor.old or .cor.part and not of `cor`: the line follows the file. Without the record the
// files are the person's own, and the line of a changed file waits for their check (R). Nothing is read but directory entries, and the .cor's header when the line follows.
void core_repair(RcEnv &env, const char *cor, CoreFiles *out);

// Was a replace of `cor` cut: no .cor, but .cor.old and .cor.part? The next core_repair brings it back, so nothing offers its folder and nothing writes over its files.
static inline bool core_cut(FoFs &fs, const char *cor)
{
    char old[FO_PATH_MAX + 8], part[FO_PATH_MAX + 8];
    FoStat st;
    snprintf(old, sizeof(old), "%s.old", cor);
    snprintf(part, sizeof(part), "%s.part", cor);
    return !fs.stat(cor, &st) && fs.stat(old, &st) && !st.dir && fs.stat(part, &st) && !st.dir;
}

// D2: <cores>/<id>/<id>.update for <cores>/<id>.cor; false: `cor` is no path of a .cor, or the record's path is too long
bool core_update_path(const char *cor, char *out, int cap);

// Is there no line of this .cor, or one of this size and date? (a listing's, so the file is not asked)
bool core_line_fits(const BootCfg &cfg, const char *cor, uint32_t size, uint32_t mtime);

// The boot menu lines of `cor`: 0 there is none, 1 the line has the file's size and date now, -1 it could not be stored (why). The line's own spelling of the path is used.
int core_line_follow(RcEnv &env, const char *cor, char *why, int whylen);

// Does this path name a .cor with a version before beside it? (one directory entry)
bool core_has_before(FoFs &fs, const char *cor);

// `cor` was deleted by the person: the version before, the record and the rest of a cut go too. False: one of them is there and could not be deleted.
bool core_rests_remove(FoFs &fs, const char *cor);

#endif
