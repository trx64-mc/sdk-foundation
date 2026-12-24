// T352: the network drives as they are kept on the flash drive. Two files, both in the settings folder (setloc.h):
//   netdrives.cfg  one block per drive: name, kind, server, path, user, domain, mode, start, ids and the word "password=set" when there is one. Plain text, a person may read it,
//                  FTP and the file browser may show it: it holds no secret.
//   netdrives.pw   the passwords, one line per drive. The FileManager refuses every caller but the drive code (FileManager::set_private_file): FTP, the web server, REST, the
//                  file browser's copy and the bug report cannot open it, list it or ask for its size.
// This part is pure text in, text out (tests/netshare/test_netdrive_cfg.cc); netdrive_store.cc does the files.
#ifndef NETDRIVE_CFG_H
#define NETDRIVE_CFG_H

#include "netshare.h"

struct NetDriveCfg {
    netshare::Config c;         // c.password is in memory only, between the files and the Share
    bool connect_at_start;
    bool has_password;
};

// Read the blocks of `cfg_text` and put the passwords of `pw_text` into them. Returns how many drives; a block without a name, with a name that is taken or with an
// unknown kind is skipped. pw_text may be null.
// A name a network drive may have (no local device's, no separator, colon, wildcard or control character): the settings file, the F8 page and netdrive_add all ask this.
bool ndcfg_name_ok(const char *name);
int ndcfg_parse(const char *cfg_text, const char *pw_text, NetDriveCfg *out, int max);
// Text of the two files. false: the buffer is too small.
bool ndcfg_format_cfg(const NetDriveCfg *d, int n, char *buf, int cap);
bool ndcfg_format_pw(const NetDriveCfg *d, int n, char *buf, int cap);

#endif
