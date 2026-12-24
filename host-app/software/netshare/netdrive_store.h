// T352: the list of network drives on the flash drive and the start of them. The host application and the core application call netdrive_start() once, after the init
// functions: both read the same two files (netdrive_cfg.h), so a drive that is set up once is there in every core.
#ifndef NETDRIVE_STORE_H
#define NETDRIVE_STORE_H

#include "netdrive_cfg.h"
#include "netdrive.h"

// Make the FileManager's private file the passwords' file, read the list, put every drive in the root; drives with connect_at_start connect on a task of their own.
void netdrive_start();
// The list as the menu shows it: no password in it (has_password says that there is one), whatever the store holds.
int netdrive_list(NetDriveCfg *out, int max);
// Replace the whole list: both files are written, then the drives are made to match (changed ones are taken out and put in again, new ones added, missing ones removed).
// A cfg whose password field is empty and has_password set keeps the password it has (the menu never knows it). false with the sentence in *why when a file cannot be written.
bool netdrive_save(const NetDriveCfg *d, int n, const char **why);

// A host that writes /Flash through a gate of its own (the flash drive's lock) gives its writer here; null = the FileManager directly. Returns false on a failure.
typedef bool (*NdWriteFn)(const char *path, const char *data, int n, bool priv);
void netdrive_set_writer(NdWriteFn w);

#endif
