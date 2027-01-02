// Files for the host boot app on top of the FileManager (SD, USB, Flash): directory listing,
// whole-file load/save and a CorSource over a file.
#ifndef HOST_FS_H
#define HOST_FS_H

#include <stdint.h>
#include "cor.h"
#include "fileops.h"
#include "coremaint.h"
#include "rccor.h"

#define HOSTFS_NAME_CUT "The name is longer than 55 characters."
struct HostDirEntry {
    char name[56];
    bool cut;                // T393: the name is longer than name[] holds: `name` is not the file's name, no path is made of it
    bool dir;
    uint32_t size;           // saturated: a file of 4 GiB or more reads as 0xFFFFFFFF
    uint64_t size64;         // the real size (an exFAT file of 9 GB is 9 GB); only the File Browser's size column reads it
};

// T407: the clock of the log line a listing of a cores folder writes (none set: no line)
void hostfs_set_clock(uint32_t (*ms)(void));

// Lists `path` ("/" = the mounted media). Folders first, then the files; with only_bundles only *.cor and *.cfw files (discover_is_bundle).
// Returns the number of entries (at most max), -1 if the path cannot be read.
int hostfs_list(const char *path, HostDirEntry *out, int max, bool only_bundles);
// The media a MultiCore folder, a core, an update or a report can lie on: the root listing as volumes (T358 D15). A medium that is one volume is its drive ("SD", "USB1"); a medium with several partitions is one entry
// "SD/Part2" per usable partition (the file manager's own names); a drive with none that can be used is not listed. The flash and the network drives stay as they are.
int hostfs_media(HostDirEntry *out, int max);
// The same, and *total (when not NULL) = how many entries the folder has that match, also the ones that did not fit max.
// T352: the sentence for a folder hostfs_list could not read: what is wrong and what to do ("Login refused: check the user and the password"). The network drives
// register their own words (hostfs_set_why); any other drive gets the general one. Always writes something.
void hostfs_why(const char *path, char *out, int n);
typedef const char *(*HostfsWhy)(const char *drive);      // the words of a drive that knows its trouble, "" when it does not
void hostfs_set_why(HostfsWhy f);
int hostfs_list_n(const char *path, HostDirEntry *out, int max, bool only_bundles, int *total, bool *cut = 0);      // *cut: read in part (a damaged entry): the answer is what was read before it

// T407: every entry of `path` to `put`, in one pass, without a limit: 0 all of it, -2 the listing broke off (what was read was given), -1 it cannot be read.
int hostfs_visit(const char *path, void (*put)(void *ctx, const RcFile &f), void *ctx);

// Only the files of `path` whose names end in `suffix` (case ignored; null or "" = every file), no folders, at most max: a folder of many folders hides none
// of them (T239.4.2 review A3, A5). Returns the number of entries, -1 if the path cannot be read.
int hostfs_list_files(const char *path, HostDirEntry *out, int max, const char *suffix);

// Whole file into buf (max bytes); returns the length, -1 if it cannot be read.
int hostfs_load(const char *path, char *buf, int max);
// The same for a file that is written again as a whole: -1 only when it is certainly not there, -2 when it is there or may be and cannot be read now (nothing may be written over it then).
int hostfs_load_sure(const char *path, char *buf, int max);

// Replaces dir/name with buf; false on any error.
bool hostfs_save(const char *dir, const char *name, const void *buf, int len);
// The same for a file the host can make again (a cache). On the flash drive it has the fixed size `reserve` and is written in place (fh_board_cache_save): the reader takes the length from the
// file's own header. On a card or a stick it is a file like any other.
bool hostfs_save_cache(const char *dir, const char *name, const void *buf, int len, int reserve);
// T358 D13: the settings pointer, always in the flash (HcPlatform::pointer_save)
bool hostfs_pointer_save(const char *text, int n);
struct SetIo;
SetIo &hostfs_setio(void);                 // the settings block's file access over the host's own writers (the pointer, the journal of a move: mcmove.h)

// T327 review 2: put the flash drive's lock round the write of host.cfg (hostcfg.h's gate); the host calls it once at start, after hostcfg_install_board.
void hostfs_install_flash_gate(void);

bool hostfs_exists(const char *path);

// The directory entry of one file: size (saturated) and mtime = FAT date << 16 | time, never 0. One stat, no file opened, no listing.
bool hostfs_stat(const char *path, uint32_t *size, uint32_t *mtime);

// T360: one page of a folder in constant memory, in the order of the host's own listings (folders first, then by name, case ignored). The page starts after the entry (after, after_dir) -
// "" starts at the top - and holds at most n entries; a folder of any size is read once per page and nothing else is kept. *total = the entries of the folder. -1: it cannot be read.
struct HostPageEntry {
    char name[256];
    bool dir;
    uint32_t mtime;           // T419: a file's directory date as hostfs_stat gives it, 0 for a folder (it lies in what was padding: the struct is no bigger)
    uint64_t size;
};
static_assert(sizeof(HostPageEntry) == 272, "webapi.cc counts on 272 bytes an entry");
// The folders only the calling task may change from now on (FileManager::hold_paths: FTP, REST and the page are refused); n 0: none. False: a file in one of them is being written, or no room; then none is held.
bool hostfs_hold(const char *const *paths, int n);
int hostfs_page(const char *path, const char *after, bool after_dir, HostPageEntry *out, int n, int *total);
// T393: the same with everything the folder holds: hidden files (a name starting with '.', the hidden attribute) and the host's private files too. For a walk that copies, moves or
// deletes a folder and for "is it empty"; never for a list somebody reads.
int hostfs_page_all(const char *path, const char *after, bool after_dir, HostPageEntry *out, int n, int *total);
// A folder that cannot be read to its end answers below 0, also here: -1 nothing was read, -1 - k: k entries were read and are in `out`. So a caller that must know everything
// (a move, a delete) sees an error, and one that shows a list takes it through this: the entries, and *cut.
static inline int hostpage_part(int r, bool *cut)
{
    *cut = r < 0;
    return r < -1 ? -1 - r : r;
}

// T139: the file layer fileops.cc works on, over the FileManager (delete, copy and move in the File Browser).
FoFs *hostfs_fo(void);

// T148: the listing and the reads of a .cor (coremaint.h CmFs) over the FileManager. F8 > Cores and ROMs and the setup read the cores through the core table in
// front of it (coretable.h host_cores(), T319); the Config overlay's patch list lists folders with it directly.
CmFs *hostfs_cm(void);

struct File;
class FileSource : public CorSource {
    void *file;
    uint32_t sz;
public:
    explicit FileSource(const char *path);
    ~FileSource();
    bool ok() { return file != 0; }
    uint32_t size() { return sz; }
    bool read(uint32_t off, void *buf, uint32_t len);
};

#endif
