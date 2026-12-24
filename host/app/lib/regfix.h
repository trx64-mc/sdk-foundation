// T239.4.2 D9: registry.u2a found again. When F5 finds REGAPP_FILE missing or not matching this host (regload.cc), reg_open (regaccess_board.cc) looks for a
// .txu that carries this host's registry app as its member (txu.h) before it refuses, and writes it. A host that writes no member (0.3.4 and older apply the
// parts only) leaves the new host without the file; the new host fixes itself at the first F5. Pure code over the environment below: tests/hostapp/test_txu.cc
// runs it on a fake card.
#ifndef HOST_REGFIX_H
#define HOST_REGFIX_H

#include "txu.h"
#include "hostfs.h"

struct RegFixEnv {
    virtual ~RegFixEnv() { }
    virtual int list(const char *dir, HostDirEntry *out, int max) = 0;   // as hostfs_list: "/" lists the media; -1 when it cannot be read
    virtual int txu_files(const char *dir, HostDirEntry *out, int max) = 0;   // as hostfs_list_files(dir, out, max, ".txu"): the .txu files only, no folder hides one
    virtual CorSource *open(const char *path) = 0;                       // null: cannot; the caller deletes it
    virtual FoFs &fs() = 0;                                              // where REGAPP_FILE is written
    virtual const char *host_version() = 0;                              // the running host's bundle version (txu_running_version)
    virtual void log(const char *line) { (void)line; }                   // "registry: ..."
};

// Does the member of the .txu `ci` (read from `src`) fit the running host: it is TXU_MEMBER_REGISTRY, the package's version is `host_version` (not empty),
// and the app's own header (U2a3Header) names REGAPP_NAME with major REGAPP_MAJOR and needs the export reghost with major REGHOST_MAJOR. false: *why says
// which does not, for the log.
bool regfix_fits(CorSource &src, const TxuInfo &ci, const char *host_version, const char **why);

// Looks for a .txu in <medium>/txu, then in the root of the medium (their .txu files only: a root of many folders hides none), for every medium but the
// flash drive, in the order "/" lists them; the first whose member
// fits is written to REGAPP_FILE (txu_member_write: a temporary name, read back against its SHA-256, then its name). true: REGAPP_FILE holds a member that
// fits, written now. false: no .txu had one, or every write failed; the log says what it found.
bool regfix_run(RegFixEnv &env);

// T352 D1: the same for netdrives.u2a, the second member of the .txu (TXU_MEMBER_NETDRIVES): an app named NDAPP_NAME with major NDAPP_MAJOR that needs the base only;
// the file is NDAPP_FILE. The host runs it when the first network drive finds the library missing or not matching (regaccess_board.cc, netlib_set_repair).
bool regfix_fits_netdrives(CorSource &src, const TxuInfo &ci, const char *host_version, const char **why);
bool regfix_run_netdrives(RegFixEnv &env);

#endif
