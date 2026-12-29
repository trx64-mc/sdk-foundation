// T358 review F4, D5: the secret files of the settings block (class SECRET: netdrives.pw, tls.sessions) are private to the host's own code wherever they lie. Header only, over anything that has
// FileManager's add_private_file (the board's FileManager, the hosted one of tests/netshare/test_filemanager_remote.cc): the paths are the block's, however deep the folder of the settings is, and each is
// registered whole (a path that does not fit or a full list is refused by the file manager, never cut: that is counted and the caller says it in words). A medium that is not there gives no path: nothing to protect.
#ifndef COREAPP_SETLOC_SECRETS_H
#define COREAPP_SETLOC_SECRETS_H

#include "setloc.h"

// The rule beside the list: a secret's name in a folder `trx` is private on EVERY volume and in every folder. The list holds the paths of the settings medium in use; with two cards of one serial
// number, a card that belongs to another board or a medium that is not certain there is no such path, and the files would lie open to FTP, the web page and REST.
static inline bool setloc_name_of(SetClass cls, const char *p, size_t n)
{
    for (int f = 0; f < SETF_COUNT; f++) {
        const SetFileRow *r = setloc_row((SetFile)f);
        if (r->cls != cls) {
            continue;
        }
        const size_t k = strlen(r->name), t = strlen(SETLOC_TRX);
        if (n > k + t + 1 && !strncasecmp(p + n - k, r->name, k) && p[n - k - 1] == '/' && !strncasecmp(p + n - k - 1 - t, SETLOC_TRX, t) && p[n - k - 2 - t] == '/') {
            return true;
        }
    }
    return false;
}
// T327 D11: the backup of a flash drive rewrite holds netdrives.pw as well: while it lies in the root of a card or a stick (or is left there by a power cut) it is private like the file itself.
#define SETLOC_FLASH_BACKUP "/flashdrive.bak"
static inline bool setloc_secret_name(const char *p, size_t n)
{
    const size_t b = sizeof(SETLOC_FLASH_BACKUP) - 1;
    return setloc_name_of(SETC_SECRET, p, n) || (n > b && !strncasecmp(p + n - b, SETLOC_FLASH_BACKUP, b));
}
// T360 D17: the access key (class GUARD: ui.token, and ui.new while the host makes a new one), readable for everybody (FTP), changed only by the host's own code; the same rule by name, on every volume.
static inline bool setloc_guard_name(const char *p, size_t n) { return setloc_name_of(SETC_GUARD, p, n); }

// Returns how many secret files could not be registered (0: all are private, or have no path now). *first_bad: the path of the first.
template <class FM>
static inline int setloc_protect_secrets(FM *fm, const char **first_bad = 0)
{
    static char bad[SETLOC_PATH_MAX];
    fm->set_private_rule(setloc_secret_name);
    fm->set_guard_rule(setloc_guard_name);
    int refused = 0;
    for (int f = 0; f < SETF_COUNT; f++) {
        if (setloc_row((SetFile)f)->cls != SETC_SECRET) {
            continue;
        }
        const SetPath p((SetFile)f);
        if (!strncmp(p.path, SETLOC_NOWHERE, 2)) {
            continue;
        }
        if (!fm->add_private_file(p.path)) {
            if (!refused && first_bad) {
                snprintf(bad, sizeof(bad), "%s", p.path);
                *first_bad = bad;
            }
            refused++;
        }
    }
    return refused;
}

#endif
