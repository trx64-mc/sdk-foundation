// T352: the network drives of the board: a netshare::Share as a drive of the FileManager (a root entry like "sd" and "usb1"), the list of the drives that are set up,
// and the state the menus show. The file system class is private to netdrive.cc; everything the rest of the host needs is here.
#ifndef NETDRIVE_H
#define NETDRIVE_H

#include "netshare.h"

#define NETDRIVE_MAX 8

// What a menu shows about one drive. status is netshare::Status (ST_OK = connected).
struct NetDriveInfo {
    char name[24];
    int type;                       // netshare::Type
    bool read_only;
    int status;                     // netshare::Status of the last contact
    bool tried;                     // the first contact has happened
};

// Set a drive up and put it in the FileManager's root as cfg.name. Nothing is contacted: the first browse connects. false: the name is taken or empty, the table is full, SMB is
// not available, no memory (why in *why, a sentence for a person).
bool netdrive_add(const netshare::Config &cfg, const char **why);
// Whether `name` can be the name of a new network drive: not empty, no slash, not the name of another drive (SD, USB, Flash, a drive that is set up). *why says what is wrong.
bool netdrive_name_ok(const char *name, const char **why);
// Take it out of the root; files open on it are invalidated, a call still under way is waited for (at most a few seconds). Safe when the name is not there.
void netdrive_remove(const char *name);
int netdrive_count();
bool netdrive_info(int i, NetDriveInfo *out);
bool netdrive_find(const char *name, NetDriveInfo *out);
// Test a configuration without making a drive of it: connects, names the exact problem. Waits for the answer (a few seconds at most): call it from a task of its own.
netshare::Status netdrive_test(const netshare::Config &cfg);
// Forget the cached listings of a drive (the user asked for a fresh one)
void netdrive_refresh(const char *name);
// A test of a drive that is set up (F8 tab 5) found `status` (a netshare::Status): the drive's own state and words follow it, so a test that works clears "Offline".
void netdrive_note_test(const char *name, int status);
// A drive that is set up and reads only (the core application asks before it writes).
bool netdrive_read_only(const char *name);
// The configuration a drive runs with, password included: for the store only (it compares what runs against what the list says). Never for a menu.
bool netdrive_config(const char *name, netshare::Config *out);
// Connect now and wait for the answer (at most op_ms + net_ms): the drive's state afterwards says how it went.
void netdrive_connect(const char *name);
// The text of the last failure of a drive ("Login refused: ..."), "" when it is fine.
const char *netdrive_status_text(const char *name);
// The words for the last folder of a drive that could not be listed (what is wrong and what to do): "" when the name is no network drive. Never an empty sentence for a drive.
const char *netdrive_list_error(const char *name);
// Why a read or a write on `path` failed, when the path is on a network drive: "nas is read only: ..." for a write to a read only drive, else the words of the drive's last failure
// ("nas: Server not found ..."); false (out empty) for any other path or a drive that has not failed.
bool netdrive_why(const char *path, bool write, char *out, int n);

#endif
