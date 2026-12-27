// T360 B/2: the page's file operations on the boot app's UI task: new folder and rename, over FoFs (fileops.h) - pure, so a test runs every rule on a RAM disk.
// Delete, copy and move are the board's own (browse.delete, browse.copy, browse.move); this adds what the board has no row action for: the page's path rules (webfile.h), the host's
// own files (boot.cfg, menu.cfg) that are never renamed, and one answer per operation: 0, or the status with a sentence for the person (`*why`).
#ifndef HOST_WEBFSOPS_H
#define HOST_WEBFSOPS_H

#include "fileops.h"

// 0 done. 400 not a name or path the page may use, 403 the host's own file, 404 not there, 409 something of that name is there, 423 busy, 507 no room, 500 the drive refused.
int webfs_mkdir(FoFs &fs, const char *path, const char **why);
int webfs_rename(FoFs &fs, const char *path, const char *name, char *newpath, int cap, const char **why);       // within its folder

#endif
