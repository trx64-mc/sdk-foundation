// Files for the host boot app on top of the FileManager (SD, USB, Flash): directory listing,
// whole-file load/save and a CorSource over a file.
#ifndef HOST_FS_H
#define HOST_FS_H

#include <stdint.h>
#include "cor.h"
#include "fileops.h"
#include "coremaint.h"

struct HostDirEntry {
    char name[56];
    bool dir;
    uint32_t size;           // saturated: a file of 4 GiB or more reads as 0xFFFFFFFF
    uint64_t size64;         // the real size (an exFAT file of 9 GB is 9 GB); only the File Browser's size column reads it
};

// Lists `path` ("/" = the mounted media). Folders first, then the files; with only_bundles only *.cor and *.cfw files (discover_is_bundle).
// Returns the number of entries (at most max), -1 if the path cannot be read.
int hostfs_list(const char *path, HostDirEntry *out, int max, bool only_bundles);
// The same, and *total (when not NULL) = how many entries the folder has that match, also the ones that did not fit max.
int hostfs_list_n(const char *path, HostDirEntry *out, int max, bool only_bundles, int *total);

// Only the files of `path` whose names end in `suffix` (case ignored; null or "" = every file), no folders, at most max: a folder of many folders hides none
// of them (T239.4.2 review A3, A5). Returns the number of entries, -1 if the path cannot be read.
int hostfs_list_files(const char *path, HostDirEntry *out, int max, const char *suffix);

// Whole file into buf (max bytes); returns the length, -1 if it cannot be read.
int hostfs_load(const char *path, char *buf, int max);

// Replaces dir/name with buf; false on any error.
bool hostfs_save(const char *dir, const char *name, const void *buf, int len);

// T327 review 2: put the flash drive's lock round the write of host.cfg (hostcfg.h's gate); the host calls it once at start, after hostcfg_install_board.
void hostfs_install_flash_gate(void);

bool hostfs_exists(const char *path);

// The directory entry of one file: size (saturated) and mtime = FAT date << 16 | time, never 0. One stat, no file opened, no listing.
bool hostfs_stat(const char *path, uint32_t *size, uint32_t *mtime);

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
