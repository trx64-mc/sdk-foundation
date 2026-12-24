#include "libguard.h"
#include <stdio.h>
#include <string.h>
#include <strings.h>

// True when `path` is certainly not there: its folder lists and holds no entry of that name (case-insensitive, as FAT), or the folder
// itself is certainly not there. Never at a volume root: "/Flash" missing from "/" means the flash disk is not mounted yet, not that
// boot.cfg is absent. A folder too large to list in full is not certain.
static bool absent_for_sure(CoreFs *fs, const char *path)
{
    static FsEntryShort ents[LIBGUARD_LIST_MAX];
    const char *slash = strrchr(path, '/');
    if (!slash || slash == path) {
        return false;                    // "/x": a volume root, never certain
    }
    char dir[96];
    int dl = (int)(slash - path);
    if (dl >= (int)sizeof(dir)) {
        return false;
    }
    memcpy(dir, path, dl);
    dir[dl] = 0;
    int n = fs->list_short(dir, ents, LIBGUARD_LIST_MAX);
    if (n < 0) {
        return absent_for_sure(fs, dir); // the folder does not list: certain only if the folder itself is certainly absent
    }
    if (n >= LIBGUARD_LIST_MAX) {
        return false;
    }
    for (int i = 0; i < n; i++) {
        if (strcasecmp(ents[i].name, slash + 1) == 0) {
            return false;                // listed but not statable: not absent
        }
    }
    return true;
}

// The mark is the file itself (T358 D10): there = a start that loads libraries is under way and has not finished, not there = none. A file that is
// there counts as an attempt whatever it holds (a power cut mid-write may leave it empty). A file that is not there may be taken for absent only when its
// absence is certain: a stat() that fails while the medium is still mounting must not let a crashed start load the libraries again unguarded, so a
// failing stat() is "absent" only when the folder lists and the name is not in it; otherwise the mark is unknown (false).
bool LibGuard::read(int *v, bool *exists)
{
    if (!path_[0]) {                     // no folder to keep a mark in: the counter lives in memory
        *exists = false;
        *v = stored_;
        return true;
    }
    uint64_t size;
    bool dir;
    *exists = fs_->stat(path_, &size, &dir) && !dir;
    if (!*exists && !absent_for_sure(fs_, path_)) {
        return false;
    }
    *v = *exists ? 1 : 0;
    return true;
}

// Sets (1) or clears (0) the mark. A folder that is not there yet is made once (the core folder, as the core makes it a moment later); a medium that takes
// neither leaves the counter in memory: the caller says so.
bool LibGuard::write(int v)
{
    if (!path_[0]) {
        stored_ = v;
        return true;
    }
    if (v == 0) {
        if (!fs_->remove(path_)) {
            return false;
        }
        stored_ = 0;
        return true;
    }
    if (!fs_->save(path_, "1\n", 2)) {
        char dir[LIBGUARD_PATH_MAX];
        const char *slash = strrchr(path_, '/');
        size_t dl = slash ? (size_t)(slash - path_) : 0;
        if (dl == 0 || dl >= sizeof(dir)) {
            return false;
        }
        memcpy(dir, path_, dl);
        dir[dl] = 0;
        if (!fs_->mkdir(dir) || !fs_->save(path_, "1\n", 2)) {
            return false;
        }
    }
    stored_ = v;
    return true;
}

void LibGuard::begin(bool held, LibGuardPlan *out)
{
    memset(out, 0, sizeof(*out));
    out->armed = true;
    int v = 0;
    bool exists = false;
    known_ = read(&v, &exists);
    if (known_) {
        stored_ = v;
    }
    if (held) {
        out->skip = LIBSKIP_KEY;
        snprintf(out->why, sizeof(out->why), "The libraries were not loaded: the Commodore key was held while the core started.");
        return;
    }
    if (known_ && v > 0) {
        out->skip = LIBSKIP_COUNTER;
        snprintf(out->why, sizeof(out->why),
                 "The libraries were not loaded: the previous start did not finish, a library may have crashed it. They load again at the next start.");
        return;
    }
    if (!known_) {                       // unreadable, or not there without certainty (the medium is still mounting): the libraries load unguarded
        out->armed = false;
        out->log_only = true;
        snprintf(out->why, sizeof(out->why), "The crash guard could not read %s: libraries load without it.", path_);
        return;
    }
    out->armed = false;                  // armed by arm(), just before the first library loads
}

// Sets the counter to 1, only once a library is about to load: a start without libraries writes no flash.
void LibGuard::arm(LibGuardPlan *out)
{
    if (!known_ || out->skip || out->armed) {
        return;
    }
    if (!write(1)) {
        out->log_only = true;
        snprintf(out->why, sizeof(out->why), "The crash guard could not write %s: its mark stays in memory, so a start that hangs the machine is not caught by the next one (the Commodore key still is).", path_);
        return;
    }
    out->armed = true;
}

bool LibGuard::finished()
{
    if (!known_ || stored_ == 0) {
        return true;
    }
    return write(0);
}
