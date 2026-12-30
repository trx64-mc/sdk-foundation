// T360: the files of the host that nobody overwrites, renames, moves or deletes from outside, by one test: the upload, the rename and the new folder of the page (webfile.cc, webfsops.cc),
// the copy, move and delete of the File Browser (host_core_flow_fileops.cc), which the page uses too, and a core's copy, move and delete by path (libfiles.cc). They are the boot menu (boot.cfg, menu.cfg and menu.new), the recovery copy of the host
// (hostrecovery.app, its stamp and its .new) and the secrets (setloc_secrets.h), where the settings lie now and in the flash. Reading and copying away is not refused here.
#ifndef COREAPP_HOSTOWN_H
#define COREAPP_HOSTOWN_H

#include "setloc.h"
#include "setloc_secrets.h"
#include <string.h>
#include <strings.h>

// One segment of a path against the real name. A FAT medium also opens a long name by its short one ("HOSTRE~1.APP"), whose number is not known here: a name with a '~' and the same first three
// characters behind the dot counts as the file.
static inline bool hostown_seg(const char *p, size_t n, const char *real, size_t rn)
{
    if (n == rn && !strncasecmp(p, real, n)) {
        return true;
    }
    if (n > 12 || !memchr(p, '~', n)) {
        return false;
    }
    const char *d = 0, *rd = 0;
    for (size_t i = 0; i < n; i++) if (p[i] == '.') d = p + i + 1;
    for (size_t i = 0; i < rn; i++) if (real[i] == '.') rd = real + i + 1;
    const size_t e = d ? (size_t)(p + n - d) : 0;
    size_t re = rd ? (size_t)(real + rn - rd) : 0;
    re = re > 3 ? 3 : re;
    return e == re && (!e || !strncasecmp(d, rd, e));
}

// 0: another path; 1: path is the file; 2: path is a folder the file lies in
static inline int hostown_match(const char *path, const char *file)
{
    const char *p = path, *f = file;
    for (;;) {
        while (*p == '/') p++;
        while (*f == '/') f++;
        if (!*p) {
            return *f ? 2 : 1;
        }
        if (!*f) {
            return 0;
        }
        const size_t pn = strcspn(p, "/"), fn = strcspn(f, "/");
        if (!hostown_seg(p, pn, f, fn)) {
            return 0;
        }
        p += pn;
        f += fn;
    }
}

// T360 D17: the access key and the secrets by name in every folder trx of every volume, also outside the settings path of now (the file manager's rule, setloc_secrets.h), and by a short name too
static inline bool hostown_named(const char *path)
{
    size_t n = strlen(path);
    while (n > 1 && path[n - 1] == '/') n--;
    size_t a = n;
    while (a && path[a - 1] != '/') a--;                 // the name starts at a
    size_t e = a, b;
    while (e && path[e - 1] == '/') e--;                 // its folder ends at e
    for (b = e; b && path[b - 1] != '/'; b--) { }
    if (e - b != strlen(SETLOC_TRX) || strncasecmp(path + b, SETLOC_TRX, e - b)) {
        return false;
    }
    for (int f = 0; f < SETF_COUNT; f++) {
        const SetFileRow *r = setloc_row((SetFile)f);
        if ((r->cls == SETC_SECRET || r->cls == SETC_GUARD) && hostown_seg(path + a, n - a, r->name, strlen(r->name))) {
            return true;
        }
    }
    return false;
}

// folder: a folder that holds one of the files counts too (a rename or a move would take them away)
static inline bool hostown(const char *path, bool folder)
{
    if (hostown_named(path)) {
        return true;
    }
    static const SetFile own[] = { SETF_BOOT_CFG, SETF_MENU_CFG, SETF_MENU_NEW, SETF_RECOVERY_APP, SETF_RECOVERY_NEW, SETF_RECOVERY_STAMP, SETF_TLS_SESSIONS, SETF_NETDRIVES_PW, SETF_API_TOKEN, SETF_API_TOKEN_NEW };
    for (unsigned i = 0; i < sizeof(own) / sizeof(own[0]); i++) {
        const SetFileRow *r = setloc_row(own[i]);
        char fl[64];
        snprintf(fl, sizeof(fl), "%s/%s", r->flash_dir, r->name);
        const SetPath now(own[i]);
        const int a = hostown_match(path, fl), b = strncmp(now.path, SETLOC_NOWHERE, 2) ? hostown_match(path, now.path) : 0;
        if (a == 1 || b == 1 || (folder && (a == 2 || b == 2))) {
            return true;
        }
    }
    return false;
}

#define HOSTOWN_WHY "That file belongs to the host (the boot menu, its recovery copy or its passwords) and is not changed here."

#endif
