// T358 D2, D4: where the settings files lie, and how they are read and written. ONE place for the host, for every core and for the apps the host loads: no other code names
// a path below /Flash/trx (tools/check_settings_paths.py, lint, is red for one; its short list says why a file may stay outside).
//
// Header only: no object file of its own, so a released core's link, a native test and a .u2a take it the same way (the SDK package carries the header with the sources that include
// it). Two parts. The PURE part (the table, the pointer, the path of a file, the states) has no file access and no global but the one pointer. The ACCESS part (setloc_load,
// setloc_save, setloc_probe) works on a SetIo, the five calls a host or a core application gives it (setloc_corefs.h for a core, host/app/lib/hostfs.cc for the host).
//
// A file has a class (D3, Alex's decision of the spec):
//   MOVE    a setting the person may keep on the SD card or the stick: its path follows the pointer;
//   SECRET  moves like MOVE (Alex, T358 D5: the keys and passwords go through the block too); the class only says "never in a report, a backup or a copy";
//   STAY    must stay in the flash whatever the pointer says: what the rescue and the start need before any medium is up (hostrecovery.*, the pointer, the core slots), and the
//           place of registry.u2a and netdrives.u2a from before T383: they live in the MultiCore folder (setloc_app_dir); the flash is read when the folder has none.
// A STAY file has its path here as a string literal macro (SETLOC_<NAME>), so a log line may be built from it; a MOVE or SECRET file has none: its path is asked of SetPath.
//
// The pointer (D2, D6, D8): a small file in the flash, settings.ptr: the medium of the MultiCore folder (sd|usb, by its volume serial; absent: today's search for the cores) and where the settings
// lie (flash or the MultiCore folder). Absent means flash. In this step NOTHING reads it at start (the file is never opened) and no
// code sets it: setloc_medium() is flash for every caller, and every path is what the code named before. The state of the medium: unknown (not asked yet, or the medium may not be mounted yet),
// there, missing (the pointer names a medium whose root is not there once it should be). A save to a missing medium writes nothing (D2: no second truth).
#ifndef COREAPP_SETLOC_H
#define COREAPP_SETLOC_H

#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>

enum SetMedium { SETM_FLASH = 0, SETM_SD = 1, SETM_USB = 2 };
enum SetState { SETS_UNKNOWN = 0, SETS_THERE = 1, SETS_MISSING = 2, SETS_AMBIGUOUS = 3 };   // ambiguous: two media answer to the pointer's serial (D13): treated like missing, never written
enum SetClass { SETC_MOVE = 0, SETC_STAY = 1, SETC_SECRET = 2, SETC_GUARD = 3, SETC_CACHE = 4 };   // SECRET: hidden from every caller but the host's own code; GUARD: read by everybody, changed only by the host's own code (setloc_secrets.h);
// CACHE (T407): made again when it is gone: <MultiCore folder>/caches whatever the settings' choice, its flash folder while no medium is named; a move does not copy it

#include "setloc_paths.h"
#define SETLOC_PATH_MAX    160
#define SETLOC_VOL_MAX     16          // a volume's name: "USB0/Part9" (D15)
#define SETLOC_FOLDER_MAX  96          // "/MultiCore" (D12): the one folder of a new installation on its medium; "" = the root, where /cores and /trx lie in an existing one

// X(id, file name, folder in the flash, class). The folder of a MOVE file on another medium is always SETLOC_TRX under its root.
#define SETLOC_FILES(X) \
    X(HOST_CFG,       "host.cfg",        SETLOC_FLASH_TRX, MOVE)   \
    X(BOOT_CFG,       "boot.cfg",        SETLOC_FLASH,     MOVE)   \
    X(BOOT_STATE,     "boot.state",      SETLOC_FLASH_TRX, MOVE)   \
    X(MENU_CFG,       "menu.cfg",        SETLOC_FLASH_TRX, MOVE)   \
    X(MENU_NEW,       "menu.new",        SETLOC_FLASH_TRX, MOVE)   \
    X(MENU_BAK,       "menu.bak",        SETLOC_FLASH_TRX, MOVE)   \
    X(MENU_ROWS,      "menu.rows",       SETLOC_FLASH,     MOVE)   \
    X(MENU_SNAP,      "menu.snap",       SETLOC_FLASH,     MOVE)   \
    X(NETDRIVES_CFG,  "netdrives.cfg",   SETLOC_FLASH_TRX, MOVE)   \
    X(REG_SOURCES,    "registries.txt",  SETLOC_FLASH_TRX, MOVE)   \
    X(REG_INDEX,      "registry.idx",    SETLOC_FLASH_TRX, CACHE)  \
    X(CORE_TABLE,     "cores.tbl",       SETLOC_FLASH_TRX, CACHE)  \
    X(TXP_CFG,        "txp.cfg",         SETLOC_FLASH_TRX, MOVE)   \
    X(SEESAW_STATE,   "seesaw.state",    SETLOC_FLASH_TRX, MOVE)   \
    X(WIZ_FLOW,       "wizardFlow.toml", SETLOC_FLASH_TRX, MOVE)   \
    X(WIZ_UPDATE,     "updateFlow.toml", SETLOC_FLASH_TRX, MOVE)   \
    X(RECOVERY_APP,   "hostrecovery.app", SETLOC_FLASH_TRX, STAY)  \
    X(RECOVERY_NEW,   "hostrecovery.new", SETLOC_FLASH_TRX, STAY)  \
    X(RECOVERY_STAMP, "hostrecovery.stm", SETLOC_FLASH_TRX, STAY)  \
    X(REGISTRY_APP,   "registry.u2a",    SETLOC_FLASH_TRX, STAY)   \
    X(NETDRIVES_APP,  "netdrives.u2a",   SETLOC_FLASH_TRX, STAY)   \
    X(TLS_SESSIONS,   "tls.sessions",    SETLOC_FLASH_TRX, SECRET) \
    X(NETDRIVES_PW,   "netdrives.pw",    SETLOC_FLASH_TRX, SECRET) \
    X(API_TOKEN,      "ui.token",        SETLOC_FLASH_TRX, GUARD)  \
    X(API_TOKEN_NEW,  "ui.new",          SETLOC_FLASH_TRX, GUARD)  \
    X(POINTER,        SETLOC_POINTER,    SETLOC_FLASH_TRX, STAY)

enum SetFile {
#define X(id, name, dir, cls) SETF_##id,
    SETLOC_FILES(X)
#undef X
    SETF_COUNT
};

struct SetFileRow { const char *name; const char *flash_dir; SetClass cls; };

static inline const SetFileRow *setloc_row(SetFile f)
{
    static const SetFileRow t[] = {
#define X(id, name, dir, cls) { name, dir, SETC_##cls },
        SETLOC_FILES(X)
#undef X
    };
    return (unsigned)f < (unsigned)SETF_COUNT ? &t[f] : 0;
}

// ---- the pointer and the state of the medium (one object across translation units, like fs_flash_rw()) ----
// D6 (Alex): the settings lie either in the flash (/Flash/trx) or in the MultiCore folder, nowhere else. The pointer therefore names ONE medium, the one that holds the MultiCore folder
// (`mc`: SD or USB; FLASH = none named, today's search for the cores), and one choice, `settings_in_mc`. D8: the medium is known by its volume serial number (`serial`, 0 = none), the drive
// name (sd, usb) only a hint where to look first.
// `root` is the drive the serial was found on ("/SD", "/USB1"), empty while it is not found; `folder` the layout of the medium ("" root layout, "/MultiCore"); `folder_set`: the pointer named it (else it may have been read from the medium, setloc_resolve_layout).
// `pick`/`pick_mib`: which of two media with the same serial the person chose (D13): the drive's name and its size in MiB, both must match ("" = none chosen). `namb` media answered to the serial at the last
// look (up to two are kept for the question): their drive names and sizes.
struct SetLocState { SetMedium mc; bool settings_in_mc; uint32_t serial; SetState state; char root[SETLOC_VOL_MAX + 1]; char folder[SETLOC_FOLDER_MAX]; bool folder_set; char pick[SETLOC_VOL_MAX]; uint32_t pick_mib; int namb; char amb_name[2][SETLOC_VOL_MAX]; uint32_t amb_mib[2]; bool picked; bool ptr_bad; bool was_there; };   // was_there: found at least once since the start
// NOT `static inline`: a static function has a copy of its local in every translation unit, and the host.cfg reader, the start and the notice would each see a pointer of their own (found in ue2emu, T358 B step 2).
inline SetLocState &setloc_global()
{
    static SetLocState s = { SETM_FLASH, false, 0, SETS_UNKNOWN, "", "", false, "", 0, 0, { "", "" }, { 0, 0 }, false, false, false };
    return s;
}
// The medium the settings files lie on now: the MultiCore folder's when the choice says so and a medium is named, else the flash.
static inline SetMedium setloc_medium(void) { const SetLocState &s = setloc_global(); return s.settings_in_mc && s.mc != SETM_FLASH ? s.mc : SETM_FLASH; }
static inline SetState setloc_state(void) { return setloc_global().state; }
static inline SetMedium setloc_mc_medium(void) { return setloc_global().mc; }
static inline uint32_t setloc_serial(void) { return setloc_global().serial; }
// What the pointer says: set once from the pointer's file (setloc_read_pointer); nothing does so in this step. A changed place starts as "not known yet".
static inline void setloc_set_pointer(SetMedium mc, bool settings_in_mc, uint32_t serial, const char *folder = "", const char *pick = "", uint32_t pick_mib = 0)
{
    SetLocState &s = setloc_global();
    if (s.mc != mc || s.settings_in_mc != settings_in_mc || s.serial != serial || strcmp(s.folder_set ? s.folder : "", folder) || strcmp(s.pick, pick) || s.pick_mib != pick_mib) {
        snprintf(s.pick, sizeof(s.pick), "%s", pick);
        s.pick_mib = pick_mib;
        s.namb = 0;
        s.picked = false;
        s.was_there = false;
        s.mc = mc;
        s.settings_in_mc = settings_in_mc;
        s.serial = serial;
        snprintf(s.folder, sizeof(s.folder), "%s", folder);
        s.folder_set = folder[0] != 0;
        s.root[0] = 0;
        s.state = SETS_UNKNOWN;
    }
}
static inline const char *setloc_folder(void) { return setloc_global().folder; }
static inline void setloc_set_state(SetState st) { setloc_global().state = st; }

static inline const char *setloc_medium_name(SetMedium m) { return m == SETM_SD ? "sd" : m == SETM_USB ? "usb" : "flash"; }
// The root of a medium, whose presence is the medium's. The flash's is "/Flash". Which stick (USB0, USB1) is for the serial to decide (setloc_find_medium): until it has found one, a USB root names no drive.
static inline const char *setloc_root(SetMedium m)
{
    const SetLocState &s = setloc_global();
    if (m != SETM_FLASH && m == s.mc && s.root[0]) {
        return s.root;                                  // the drive the serial was found on (D8): any of SD, USB0, USB1 ...
    }
    return m == SETM_SD ? "/SD" : m == SETM_USB ? "/USB" : SETLOC_FLASH;   // "/USB" is no drive: a stick not found yet is not USB0
}

// The pointer's text (D6, D8): `multicore=sd|usb` (the medium of the MultiCore folder), `settings=flash|multicore`, `serial=<8 hex digits>`, `folder=/MultiCore` (D12: absent = the root, where an existing installation keeps /cores and /trx) (any order, spaces and CR/LF ignored, any case, unknown lines
// ignored). A value that does not parse leaves its place as it was: a pointer that does not parse is no pointer, which means flash for the settings and today's search for the cores.
static inline bool setloc_line_value(const char *text, int len, const char *key, const char **v, int *vl)
{
    int kl = (int)strlen(key);
    while (len > 0 && (*text == ' ' || *text == '\t')) { text++; len--; }
    if (len < kl || strncasecmp(text, key, (size_t)kl)) {
        return false;
    }
    text += kl;
    len -= kl;
    while (len > 0 && (text[len - 1] == ' ' || text[len - 1] == '\t' || text[len - 1] == '\r')) { len--; }
    *v = text;
    *vl = len;
    return true;
}
// D16: the folder of MultiCore in a volume, any depth: "/" and a name, more of them after slashes. 0 = fine; else the reason in words (setloc_folder_why): 1 not a path, 2 does not fit (SETLOC_FOLDER_MAX), 3 a part that is
// empty, "." or "..", 4 a character no file name has (\ : * ? " < > | or a control character). Spaces and long names are fine.
static inline int setloc_folder_ok(const char *v, int vl)
{
    if (vl < 2 || v[0] != '/') { return 1; }
    if (vl >= SETLOC_FOLDER_MAX) { return 2; }
    int start = 1;
    for (int k = 1; k <= vl; k++) {
        if (k == vl || v[k] == '/') {
            const int pl = k - start;
            if (pl == 0 || (pl == 1 && v[start] == '.') || (pl == 2 && v[start] == '.' && v[start + 1] == '.')) { return 3; }
            if (v[k - 1] == ' ' || v[start] == ' ') { return 3; }
            start = k + 1;
        } else if (strchr("\\:*?\"<>|", v[k]) || (unsigned char)v[k] < 0x20) {
            return 4;
        }
    }
    return 0;
}
static inline const char *setloc_folder_why(int r)
{
    return r == 1 ? "A folder starts with / and has a name" : r == 2 ? "The folder name is too long" : r == 3 ? "A folder name is empty, . or .., or starts or ends with a space" : r == 4 ? "A folder name has a character that files cannot have" : "";
}
static inline bool setloc_parse_pointer(const char *text, int len, SetMedium *mc, bool *in_mc, uint32_t *serial, char *folder = 0, char *pick = 0, uint32_t *pick_mib = 0)
{
    bool any = false;
    for (int i = 0; i < len;) {
        int e = i;
        while (e < len && text[e] != '\n') { e++; }
        const char *v;
        int vl;
        if (setloc_line_value(text + i, e - i, "multicore=", &v, &vl)) {
            for (int k = 1; k < 3; k++) {
                const char *n = setloc_medium_name((SetMedium)k);
                if ((int)strlen(n) == vl && !strncasecmp(v, n, (size_t)vl)) { *mc = (SetMedium)k; any = true; }
            }
        } else if (setloc_line_value(text + i, e - i, "settings=", &v, &vl)) {
            if (vl == 5 && !strncasecmp(v, "flash", 5)) { *in_mc = false; any = true; }
            if (vl == 9 && !strncasecmp(v, "multicore", 9)) { *in_mc = true; any = true; }
        } else if (folder && setloc_line_value(text + i, e - i, "folder=", &v, &vl)) {
            // D12, D16: a folder of the volume, one level or several ("/MultiCore", "/TRX64/cores-set"); setloc_folder_ok says what is not one
            if (setloc_folder_ok(v, vl) == 0) { memcpy(folder, v, (size_t)vl); folder[vl] = 0; any = true; }
        } else if (pick && pick_mib && setloc_line_value(text + i, e - i, "pick=", &v, &vl)) {
            // D13: which of two media with the same serial: "USB1:3A00" = the drive and its size in MiB (hex). Both must match when the pointer is read.
            int c = 0;
            while (c < vl && v[c] != ':') { c++; }
            bool ok = c >= 1 && c < SETLOC_VOL_MAX && c + 1 < vl && vl - c - 1 <= 8;
            uint32_t x = 0;
            for (int k = c + 1; ok && k < vl; k++) {
                char ch = v[k];
                int d = ch >= '0' && ch <= '9' ? ch - '0' : ch >= 'a' && ch <= 'f' ? ch - 'a' + 10 : ch >= 'A' && ch <= 'F' ? ch - 'A' + 10 : -1;
                ok = d >= 0;
                x = (x << 4) | (uint32_t)(d < 0 ? 0 : d);
            }
            if (ok) { memcpy(pick, v, (size_t)c); pick[c] = 0; *pick_mib = x; any = true; }
        } else if (setloc_line_value(text + i, e - i, "serial=", &v, &vl)) {
            uint32_t x = 0;
            bool ok = vl > 0 && vl <= 8;
            for (int k = 0; ok && k < vl; k++) {
                char c = v[k];
                int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
                ok = d >= 0;
                x = (x << 4) | (uint32_t)(d < 0 ? 0 : d);
            }
            if (ok) { *serial = x; any = true; }
        }
        i = e + 1;
    }
    return any;
}
static inline int setloc_format_pointer(SetMedium mc, bool in_mc, uint32_t serial, char *out, int n, const char *folder = "", const char *pick = "", uint32_t pick_mib = 0)
{
    if (mc == SETM_FLASH) {
        return snprintf(out, (size_t)n, "settings=flash\n");
    }
    int a = snprintf(out, (size_t)n, "multicore=%s\nsettings=%s\nserial=%08X\n", setloc_medium_name(mc), in_mc ? "multicore" : "flash", (unsigned)serial);
    if (folder && folder[0] && a > 0 && a < n) {
        a += snprintf(out + a, (size_t)(n - a), "folder=%s\n", folder);
    }
    if (pick && pick[0] && a > 0 && a < n) {
        a += snprintf(out + a, (size_t)(n - a), "pick=%s:%X\n", pick, (unsigned)pick_mib);
    }
    return a;
}

// T358 review F5: the end mark. The pointer decides where every settings file lies, and a cut file (a write the power took) parsed to a wrong serial, a wrong folder or no serial, which then accepted any medium. The text
// ends with a last line `check=<8 hex digits>`: the CRC-32 (the usual one, zlib's) of every byte before that line. A pointer without it, or whose check is not the text's, does not check out: it counts as none
// (the flash, today's search for the cores), with a notice, and nothing is written elsewhere to make up for it.
static inline uint32_t setloc_crc32(const void *data, int n)
{
    uint32_t c = 0xFFFFFFFFu;
    const uint8_t *p = (const uint8_t *)data;
    for (int i = 0; i < n; i++) {
        c ^= p[i];
        for (int k = 0; k < 8; k++) {
            c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u)));
        }
    }
    return ~c;
}
// body + the check line into out; the length, -1 when it does not fit
static inline int setloc_pointer_seal(const char *body, int bn, char *out, int n)
{
    if (bn < 0 || bn + 16 > n) {
        return -1;
    }
    memcpy(out, body, (size_t)bn);
    return bn + snprintf(out + bn, (size_t)(n - bn), "check=%08X\n", (unsigned)setloc_crc32(body, bn));
}
// Does the text end with its own check line: *body_len = the length of what the check covers.
static inline bool setloc_pointer_unseal(const char *text, int len, int *body_len)
{
    int e = len;
    while (e > 0 && (text[e - 1] == '\n' || text[e - 1] == '\r' || text[e - 1] == ' ')) { e--; }
    int b = e;
    while (b > 0 && text[b - 1] != '\n') { b--; }          // the last line: [b, e)
    if (e - b != 14 || strncasecmp(text + b, "check=", 6)) {
        return false;
    }
    uint32_t want = 0;
    for (int k = 6; k < 14; k++) {
        const char c = text[b + k];
        const int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
        if (d < 0) { return false; }
        want = (want << 4) | (uint32_t)d;
    }
    if (want != setloc_crc32(text, b)) {
        return false;
    }
    *body_len = b;
    return true;
}

// The state a medium is in, from the one thing a caller can see: its root answers or not. `settled`: the medium has had its time to mount (the caller's judgement: a stick is slower than a card).
// The flash is never "missing": no answer from /Flash is the flash drive not mounted yet. A card or stick that does not answer is missing once settled, unknown before.
static inline SetState setloc_state_of(SetMedium m, bool root_there, bool settled)
{
    if (root_there) {
        return SETS_THERE;
    }
    return m == SETM_FLASH || !settled ? SETS_UNKNOWN : SETS_MISSING;
}

// The folder a MOVE or SECRET file gets while its medium is not there (missing, unknown, ambiguous, or a card that is not the one named): a name with a character that FAT and exFAT forbid and that is no drive, so a read finds
// nothing and a write is refused by the file manager's root, whatever the caller did or did not ask first (T358 review F2).
#define SETLOC_NOWHERE "/?no-medium"
static inline bool setloc_medium_ok(void);

// The folder and the whole path of a file on a medium. A MOVE file follows the medium (<root>/trx/<name>); a STAY file is where its row says, whatever the medium.
// False when it does not fit.
static inline bool setloc_resolve_on(SetFile f, SetMedium m, char *dir, int dn, char *path, int pn)
{
    const SetFileRow *r = setloc_row(f);
    if (!r) {
        return false;
    }
    int a, b;
    if (r->cls == SETC_CACHE) {                                          // T407: the MultiCore folder's medium, not the settings'
        const SetMedium c = setloc_global().mc;
        if (c == SETM_FLASH) {
            a = snprintf(dir, (size_t)dn, "%s", r->flash_dir);
        } else if (setloc_global().state != SETS_THERE) {
            a = snprintf(dir, (size_t)dn, "%s", SETLOC_NOWHERE);
        } else {
            a = snprintf(dir, (size_t)dn, "%s%s/%s", setloc_root(c), setloc_global().folder, SETLOC_CACHES);
        }
    } else if (r->cls != SETC_STAY && m != SETM_FLASH) {
        if (m == setloc_global().mc && setloc_global().state != SETS_THERE) {
            a = snprintf(dir, (size_t)dn, "%s", SETLOC_NOWHERE);         // T358 review F2: the medium is not there: the path is no path (no file system has a name like this), whoever forgets to ask the state
        } else {
            a = snprintf(dir, (size_t)dn, "%s%s/%s", setloc_root(m), m == setloc_global().mc ? setloc_global().folder : "", SETLOC_TRX);
        }
    } else {
        a = snprintf(dir, (size_t)dn, "%s", r->flash_dir);
    }
    b = snprintf(path, (size_t)pn, "%s/%s", dir, r->name);
    return a > 0 && a < dn && b > 0 && b < pn;
}

// A file's folder, name and path now (the pointer as it is). Temporaries live to the end of the statement: hostfs_load(SetPath(SETF_HOST_CFG), buf, n).
struct SetPath {
    char dir[SETLOC_PATH_MAX];
    char path[SETLOC_PATH_MAX];
    const char *name;
    explicit SetPath(SetFile f)
    {
        dir[0] = path[0] = 0;
        if (setloc_medium() != SETM_FLASH || (setloc_row(f) && setloc_row(f)->cls == SETC_CACHE && setloc_global().mc != SETM_FLASH)) {
            setloc_medium_ok();                                          // F2: the card that was there may be another one now: the answer is looked up again (a kept list: cheap) before the path is made
        }
        if (!setloc_resolve_on(f, setloc_medium(), dir, (int)sizeof(dir), path, (int)sizeof(path))) {
            snprintf(dir, sizeof(dir), "%s", SETLOC_NOWHERE);            // T358 review F4: it does not fit: never a path cut short (that would be another file), no path at all
            snprintf(path, sizeof(path), "%s/%s", SETLOC_NOWHERE, setloc_row(f) ? setloc_row(f)->name : "");
        }
        const SetFileRow *r = setloc_row(f);
        name = r ? r->name : "";
    }
    operator const char *() const { return path; }
};

// The same as a string that outlives the statement (for a path kept in a table, a macro of the old name): one buffer per file, valid until the pointer changes. A path never changes under a caller:
// the pointer is set once, at start. The buffers cost SETF_COUNT * SETLOC_PATH_MAX bytes of the image that calls this at all.
static inline const char *setloc_cpath(SetFile f)
{
    static char t[SETF_COUNT][SETLOC_PATH_MAX];
    SetPath p(f);
    memcpy(t[f], p.path, sizeof(t[f]));
    return t[f];
}
static inline const char *setloc_name(SetFile f) { const SetFileRow *r = setloc_row(f); return r ? r->name : ""; }

// A tour's file (SETLOC_TOUR_DIR/<name>.toml) and the folder of the tours; they follow the pointer like host.cfg does.
static inline bool setloc_tour_dir(char *dir, int dn)
{
    SetPath h(SETF_HOST_CFG);
    return snprintf(dir, (size_t)dn, "%s/%s", h.dir, SETLOC_TOUR_DIR) < dn;
}
static inline bool setloc_tour_path(const char *name, char *path, int pn)
{
    SetPath h(SETF_HOST_CFG);
    return snprintf(path, (size_t)pn, "%s/%s/%s.toml", h.dir, SETLOC_TOUR_DIR, name) < pn;
}

// A path as text is the same file as a row (any case, as FAT): the File Browser's guards ask this (menu.cfg is not copied or moved).
static inline bool setloc_is(SetFile f, const char *path)
{
    SetPath p(f);
    return !strcasecmp(path, p.path);
}
#define SETLOC_DRIVE_COUNT 5
#define SETLOC_VOLS_MAX    12            // volumes one look keeps: five drives, several partitions each
#define SETLOC_DRIVE_COUNT_ SETLOC_DRIVE_COUNT
static const char *const SETLOC_DRIVE_NAMES_[SETLOC_DRIVE_COUNT] = { "SD", "USB0", "USB1", "USB2", "USB3" };
// ---- the access: five calls the application gives ----
struct SetVolume { char name[SETLOC_VOL_MAX]; uint32_t serial; uint32_t mib; bool fat; };      // fat: FAT12/16/32, a file ends at 4 GiB - 1
struct SetIo {
    virtual ~SetIo() { }
    virtual int read(const char *path, char *buf, int max) = 0;                 // the file's length; -1 it is not there; -2 it cannot be read (a medium that is not mounted: do not take over, do not write)
    virtual int read_at(const char *path, uint32_t off, void *buf, int n) = 0;  // up to n bytes from off, the count; -1 on error (the read back)
    virtual bool write(const char *dir, const char *name, const void *buf, int len) = 0;   // makes the folder, replaces the file; false when it did not land
    virtual bool exists(const char *path) = 0;                                  // a file or a folder (the root of a medium)
    virtual bool remove(const char *path) = 0;
    virtual bool rename(const char *from, const char *to) { (void)from; (void)to; return false; }   // within one volume; the target is not there (the safe pointer write: settings.new -> settings.ptr)
    // T358 D8: is a medium in the drive `drive` ("SD", "USB0", "USB1" ...) and what is its volume serial number (0 = none). False: no medium, or none the host can mount.
    virtual bool drive_ready(const char *drive, uint32_t *serial) { (void)drive; (void)serial; return false; }
    // The size of the medium in the drive in MiB (0 = not known): with the serial it tells two media apart that have the same serial number (D13).
    virtual uint32_t drive_mib(const char *drive) { (void)drive; return 0; }
    // D15: the volumes the file manager mounts, in drive order: a drive that is one volume ("SD", "USB1"), or one entry per usable partition of a drive that has several ("SD/Part2"); `serial` is the volume's own, `mib` its size.
    // A partition with no FAT or exFAT file system, or none that can be read, is not listed (quietly). The default is one volume per ready drive.
    virtual int volumes(struct SetVolume *v, int max);
    // The caller's wait (a task delay on the board): setloc_start sleeps between two looks for the medium. The default does not wait.
    virtual void wait_ms(uint32_t ms) { (void)ms; }
};

static inline int setloc_default_volumes(SetIo &io, SetVolume *v, int max)
{
    int n = 0;
    for (int i = 0; i < SETLOC_DRIVE_COUNT_ && n < max; i++) {
        uint32_t ser = 0;
        const char *d = SETLOC_DRIVE_NAMES_[i];
        if (io.drive_ready(d, &ser)) {
            snprintf(v[n].name, sizeof(v[n].name), "%s", d);
            v[n].serial = ser;
            v[n].mib = io.drive_mib(d);
            v[n].fat = false;
            n++;
        }
    }
    return n;
}
inline int SetIo::volumes(SetVolume *v, int max) { return setloc_default_volumes(*this, v, max); }

// Is the medium there: asks the root once and keeps the answer in the state. `settled` as setloc_state_of. Flash: "/Flash" answers.
static inline SetState setloc_probe(SetIo &io, bool settled)
{
    SetState st = setloc_state_of(setloc_medium(), io.exists(setloc_root(setloc_medium())), settled);
    setloc_set_state(st);
    return st;
}

// Can the file be read and written now: a STAY file, a file in the flash, or a file of the settings medium that is there and is still the one the pointer names. The one question a program with a state of its own to ask
// (an app image has none, so the host asks for it) uses.
static inline bool setloc_file_ready(SetFile f)
{
    const SetFileRow *r = setloc_row(f);
    if (r && r->cls == SETC_CACHE) {
        return setloc_global().mc == SETM_FLASH || setloc_medium_ok();
    }
    return r && (r->cls == SETC_STAY || setloc_medium() == SETM_FLASH || setloc_medium_ok());
}

// The file whole into buf: its length, -1 not there, -2 not readable. A file that lies on a missing or not yet known medium is "not readable" (-2), never "not there": the first start must not be believed.
static inline int setloc_load(SetIo &io, SetFile f, char *buf, int max)
{
    SetPath p(f);
    if (setloc_row(f) && setloc_row(f)->cls != SETC_STAY && setloc_medium() != SETM_FLASH && setloc_state() != SETS_THERE) {
        return -2;
    }
    return io.read(p.path, buf, max);
}

// The safe save: the file is written, read back and compared; false when anything failed. Nothing is written to a medium that is not there (state missing or unknown for a card or stick).
static inline bool setloc_save(SetIo &io, SetFile f, const void *buf, int len)
{
    const SetFileRow *r = setloc_row(f);
    if (!r || len < 0) {
        return false;
    }
    SetPath p(f);                                        // first: it looks the card up again, so the state below is the state now
    if (r->cls != SETC_STAY && setloc_medium() != SETM_FLASH && setloc_state() != SETS_THERE) {
        return false;
    }
    if (!io.write(p.dir, p.name, buf, len)) {
        return false;
    }
    uint8_t chunk[256];
    const uint8_t *want = (const uint8_t *)buf;
    for (int off = 0; off < len; off += (int)sizeof(chunk)) {
        int n = len - off < (int)sizeof(chunk) ? len - off : (int)sizeof(chunk);
        if (io.read_at(p.path, (uint32_t)off, chunk, n) != n || memcmp(chunk, want + off, (size_t)n)) {
            return false;
        }
    }
    if (len == 0 && io.read(p.path, (char *)chunk, 1) != 0) {
        return false;
    }
    return true;
}

// The pointer from its file (settings.ptr in the flash): absent, unreadable or not parseable leaves flash / today's search. T358 review F5: only a text that ends with its own check line is taken (setloc_pointer_unseal);
// a file that is there but does not check out is `*bad` and counts as none. A pointer write that was cut after the old file went (settings.new whole, settings.ptr gone) is taken from settings.new.
#define SETLOC_POINTER_NEW "settings.new"
static inline void setloc_read_pointer(SetIo &io, SetMedium *mc, bool *in_mc, uint32_t *serial, char *folder = 0, char *pick = 0, uint32_t *pick_mib = 0, bool *bad = 0)
{
    char t[SETLOC_FOLDER_MAX + 200];
    *mc = SETM_FLASH;
    *in_mc = false;
    *serial = 0;
    if (bad) {
        *bad = false;
    }
    if (folder) {
        folder[0] = 0;
    }
    if (pick && pick_mib) {
        pick[0] = 0;
        *pick_mib = 0;
    }
    int n = io.read(SETLOC_FLASH_TRX "/" SETLOC_POINTER, t, (int)sizeof(t));
    if (n == -1) {
        n = io.read(SETLOC_FLASH_TRX "/" SETLOC_POINTER_NEW, t, (int)sizeof(t));   // the file is not there: the write that was cut between the old file's removal and the new one's name
    }
    if (n == -1 || n == -2) {
        return;
    }
    int bl = 0;
    if (n <= 0 || !setloc_pointer_unseal(t, n, &bl)) {
        if (bad) {
            *bad = true;
        }
        return;
    }
    setloc_parse_pointer(t, bl, mc, in_mc, serial, folder, pick, pick_mib);
}

// ---- finding the medium by its serial number (D8, D13) ----
// The drives a medium may sit in. The serial decides which one holds the MultiCore folder, not the name: a stick moved to the other port is the same stick.
static inline const char *setloc_drive_name(int i) { return SETLOC_DRIVE_NAMES_[i]; }
// How long a start waits for a medium that may not have mounted yet (to be measured on the board): a card is there at power on, a stick enumerates in the background (D13: auto start waits up
// to 15 s for it, with a countdown; the host's own settings wait less, there is no picture yet).
#define SETLOC_WAIT_SD_MS   2000
#define SETLOC_WAIT_USB_MS  6000
#define SETLOC_WAIT_AUTO_MS 15000          // D13: the host at power-on, with a picture and a countdown (setloc_start_wait_ui): all the time it waits for the stick, in all
#define SETLOC_WAIT_STEP_MS 100
#define SETLOC_TWIN_GRACE_MS 1000          // D13: after a stick that came late, a second one with the same serial number is looked for this long
static inline uint32_t setloc_wait_limit_ms(SetMedium m) { return m == SETM_SD ? SETLOC_WAIT_SD_MS : m == SETM_USB ? SETLOC_WAIT_USB_MS : 0; }

// The layout of the medium (D12, D14): the pointer's folder when it has one; without, the root, but a medium whose /trx is not in the root and whose /MultiCore/trx is (an existing installation
// half renamed to the new layout, D14) is read as the new one. The medium is never "missing" because of a folder: that is only the drive's own answer.
static inline void setloc_resolve_layout(SetIo &io)
{
    SetLocState &s = setloc_global();
    if (s.folder_set || !s.root[0]) {
        return;
    }
    char p[SETLOC_PATH_MAX];
    snprintf(p, sizeof(p), "%s/%s", s.root, SETLOC_TRX);
    if (s.folder[0] == 0 && !io.exists(p)) {
        snprintf(p, sizeof(p), "%s/MultiCore/%s", s.root, SETLOC_TRX);
        if (io.exists(p)) {
            snprintf(s.folder, sizeof(s.folder), "/MultiCore");
        }
    }
}

// One look for the pointer's medium. A serial names the volume wherever it sits (SD, USB0, USB1 ...); with serial 0 the pointer's kind decides (the card, or a USB drive). One answer: there; two: ambiguous
// (nothing is written, the person decides, D13); none: unknown until `settled`, then missing. Does nothing for the flash.
static inline SetState setloc_find_medium(SetIo &io, bool settled)
{
    SetLocState &s = setloc_global();
    if (s.mc == SETM_FLASH) {
        return s.state;
    }
    SetVolume vol[SETLOC_VOLS_MAX];
    const int nv = io.volumes(vol, SETLOC_VOLS_MAX);
    int found = -1, count = 0;
    s.namb = 0;
    for (int i = 0; i < nv; i++) {
        const bool usb = vol[i].name[0] == 'U' || vol[i].name[0] == 'u';
        if (s.serial ? vol[i].serial == s.serial : (s.mc == SETM_USB) == usb) {
            if (s.namb < 2) {
                snprintf(s.amb_name[s.namb], sizeof(s.amb_name[0]), "%s", vol[i].name);
                s.amb_mib[s.namb] = vol[i].mib;
                s.namb++;
            }
            found = i;
            count++;
        }
    }
    if (count > 1 && s.pick[0]) {                          // D13: the person chose once: the volume and the size must both be the same as then; any other combination asks again
        int match = -1, nm = 0;
        for (int i = 0; i < nv; i++) {
            const bool usb = vol[i].name[0] == 'U' || vol[i].name[0] == 'u';
            if ((s.serial ? vol[i].serial == s.serial : (s.mc == SETM_USB) == usb) && !strcasecmp(vol[i].name, s.pick) && (!s.pick_mib || vol[i].mib == s.pick_mib)) {
                match = i;
                nm++;
            }
        }
        if (nm == 1) {
            found = match;
            count = 1;
        }
    }
    s.root[0] = 0;
    if (count == 1) {
        snprintf(s.root, sizeof(s.root), "/%s", vol[found].name);
        if (io.exists(s.root)) {                         // the drive answers: its volume is mounted (a medium in the drive is not yet a volume)
            setloc_resolve_layout(io);
            s.state = SETS_THERE;
            s.was_there = true;
        } else {
            s.root[0] = 0;
            s.state = settled ? SETS_MISSING : SETS_UNKNOWN;
        }
    } else if (count > 1) {
        s.state = SETS_AMBIGUOUS;
    } else {
        s.state = settled ? SETS_MISSING : SETS_UNKNOWN;
    }
    return s.state;
}

// The start of the host and of a core, once, before the first settings file, in two steps so that the caller may do something between them (the host brings up the USB hardware when the pointer names a stick).
// setloc_start_pointer: reads the pointer (one open of a file that is mostly absent). No pointer: the flash, and that is all that is asked. Returns the medium the MultiCore folder is on.
static inline SetMedium setloc_start_pointer(SetIo &io)
{
    SetMedium mc;
    bool in_mc;
    uint32_t serial;
    char folder[SETLOC_FOLDER_MAX], pick[SETLOC_VOL_MAX];
    uint32_t pick_mib;
    bool bad = false;
    setloc_read_pointer(io, &mc, &in_mc, &serial, folder, pick, &pick_mib, &bad);
    setloc_set_pointer(mc, in_mc, serial, folder, pick, pick_mib);
    setloc_global().ptr_bad = bad;
    if (mc == SETM_FLASH) {
        setloc_probe(io, true);
    }
    return mc;
}
// setloc_start_wait: looks for the pointer's medium until it is there or the limit is spent (`limit_ms` < 0: the block's own limit for the medium named). The state afterwards is there, missing or ambiguous.
static inline SetState setloc_start_wait(SetIo &io, int limit_ms = -1)
{
    const SetMedium mc = setloc_mc_medium();
    if (mc == SETM_FLASH) {
        return setloc_state();
    }
    uint32_t limit = limit_ms < 0 ? setloc_wait_limit_ms(mc) : (uint32_t)limit_ms;
    SetState st = setloc_find_medium(io, false);
    for (uint32_t t = 0; st == SETS_UNKNOWN && t < limit; t += SETLOC_WAIT_STEP_MS) {
        io.wait_ms(SETLOC_WAIT_STEP_MS);
        st = setloc_find_medium(io, false);
    }
    return st == SETS_UNKNOWN ? setloc_find_medium(io, true) : st;
}
// D13, S9: the wait of the host at power-on, which must not look like a dead board: the first look for the medium costs nothing; only when it is not there yet the caller's `begin` puts a picture and a
// line up (the host: the video mode and one line in the text layer), `tick(ms left)` is called at every step (it draws the countdown and returns true to end the wait now; the host: a press of
// C= or fire, T411), `end` takes the line down. A key or the limit end the wait the same way: the medium is missing now (the menu comes with the notice; nothing starts, nothing is written). Never taken for a card: it is
// there at power-on (SD: the plain wait of setloc_start_wait, SETLOC_WAIT_SD_MS at most, no picture).
struct SetWaitUi {
    virtual ~SetWaitUi() { }
    virtual void begin(uint32_t limit_ms) { (void)limit_ms; }
    virtual bool tick(uint32_t left_ms) { (void)left_ms; return false; }
    virtual void end() { }
};
static inline SetState setloc_start_wait_ui(SetIo &io, SetWaitUi *ui, int limit_ms = SETLOC_WAIT_AUTO_MS)
{
    const SetMedium mc = setloc_mc_medium();
    if (mc != SETM_USB || !ui) {
        return setloc_start_wait(io);
    }
    SetState st = setloc_find_medium(io, false);
    if (st != SETS_UNKNOWN) {
        return st;                                         // there at once: no picture, no time added
    }
    ui->begin((uint32_t)limit_ms);
    int t = 0;
    for (; st == SETS_UNKNOWN && t < limit_ms; t += SETLOC_WAIT_STEP_MS) {
        if (ui->tick((uint32_t)(limit_ms - t))) {
            break;
        }
        io.wait_ms(SETLOC_WAIT_STEP_MS);
        st = setloc_find_medium(io, false);
    }
    // A stick that came while the bus was still enumerating may have a twin with the same serial number that has not come yet (the sticks enumerate one after the other): a short grace after the first;
    // two media found at once are ambiguous at the first look anyway.
    // With a pick the person already answered: the sticks of that answer are two; the one found alone may be the other of the two, so the grace lasts (longer) until the picked one is there.
    {
        const SetLocState &g0 = setloc_global();
        const int grace = g0.pick[0] ? SETLOC_TWIN_GRACE_MS * 4 : SETLOC_TWIN_GRACE_MS;
        for (int g = 0; st == SETS_THERE && g < grace && ui != 0; g += SETLOC_WAIT_STEP_MS) {
            if (g0.pick[0] && !strcasecmp(g0.root + 1, g0.pick)) {
                break;                                     // the picked one is the one that was found
            }
            if (ui->tick((uint32_t)(limit_ms > t ? limit_ms - t : 0))) {
                break;
            }
            io.wait_ms(SETLOC_WAIT_STEP_MS);
            st = setloc_find_medium(io, false);
        }
    }
    ui->end();
    return st == SETS_UNKNOWN ? setloc_find_medium(io, true) : st;
}
static inline SetState setloc_start(SetIo &io, int limit_ms = -1)
{
    setloc_start_pointer(io);
    return setloc_start_wait(io, limit_ms);
}

// A medium that was not there at the start, looked for again (the UI task calls it now and then): true when it is there now and was not, i.e. the files on it have not been read. What reads
// them again and what only says "restart" is the caller's (the host's own host.cfg is applied once, at start: a network that came up on defaults is not taken apart under the person).
static inline bool setloc_poll(SetIo &io)
{
    SetLocState &s = setloc_global();
    if (s.mc == SETM_FLASH || s.state == SETS_THERE || s.picked) {      // picked: the answer is in the pointer, the next start takes it
        return false;
    }
    return setloc_find_medium(io, true) == SETS_THERE;
}

static inline const char *setloc_menu_text(char sep);
// What a person is told when the medium is not there (plain words: what is missing, what to do); empty when there is nothing to say. `kind`: the settings live on it, or only the MultiCore folder does.
static inline const char *setloc_notice(void)
{
    const SetLocState &s = setloc_global();
    if (s.ptr_bad && s.mc == SETM_FLASH) {
        return "The settings pointer is damaged and is ignored: settings and cores are read as before it. Set the MultiCore folder again.";
    }
    if (s.mc == SETM_FLASH) {
        return "";
    }
    const bool sd = s.mc == SETM_SD;
    if (s.state == SETS_AMBIGUOUS) {
        return s.namb == 2 ? setloc_menu_text(' ') : "Two media have the same serial number. Take one out and restart.";
    }
    if (s.state != SETS_MISSING) {
        return "";
    }
    if (s.settings_in_mc) {
        return sd ? "SD card with your settings is missing: defaults, nothing saved. Put it in and restart."
                  : "USB stick with your settings is missing: defaults, nothing saved. Put it in and restart.";
    }
    return sd ? "SD card with the MultiCore folder is missing. Put it in and restart." : "USB stick with the MultiCore folder is missing. Put it in and restart.";
}

// The medium was not there at the start and is now (setloc_poll said so). Nothing that was read at the start is read again under the person (the network came up on defaults, the menu list is built): so the words say restart.
static inline const char *setloc_late_notice(void)
{
    if (!setloc_global().settings_in_mc) {               // only the MultiCore folder is on it: the settings were read from the flash, the cores are found from now on
        return setloc_mc_medium() == SETM_SD ? "The SD card with the MultiCore folder is there now." : "The USB stick with the MultiCore folder is there now.";
    }
    return setloc_mc_medium() == SETM_SD ? "The SD card is back. Restart to use its settings and cores." : "The USB stick is back. Restart to use its settings and cores.";
}

// True while a missing medium is no news yet: it holds only the MultiCore folder, so the start did not wait for it, and a stick needs some seconds after power-on. `up_ms`: since the start.
static const uint32_t SETLOC_FOLDER_GRACE_MS = 15000;
static inline bool setloc_notice_early(uint32_t up_ms)
{
    const SetLocState &s = setloc_global();
    return s.mc != SETM_FLASH && s.state == SETS_MISSING && !s.settings_in_mc && up_ms < SETLOC_FOLDER_GRACE_MS;
}

// "7.4 GB" of a size in MiB (decimal, as the packaging says)
static inline void setloc_size_text(uint32_t mib, char *out, int n)
{
    const unsigned t10 = (unsigned)((uint64_t)mib * 1048576ull / 100000000ull);
    snprintf(out, (size_t)n, "%u.%u GB", t10 / 10, t10 % 10);
}

// What the boot menu page says in place of "No cores yet" when the medium of the settings (or of the cores) is not there, and what every place that cannot save says with the same words (D13, S8). `sep` is
// '\n' for the page's hint (lines), ' ' for a one-line note. "" when there is nothing to say. Two media with one serial number: the question and its two answers (setloc_pick answers it).
static inline const char *setloc_menu_text(char sep)
{
    const SetLocState &s = setloc_global();
    static char t[200];
    if (s.mc == SETM_FLASH) {
        return "";
    }
    const bool sd = s.mc == SETM_SD;
    if (s.state == SETS_AMBIGUOUS && s.picked) {
        snprintf(t, sizeof(t), "Your answer is remembered.%cRestart to use it.", sep);       // nothing was read at this start: the files of that medium are read at the next
        return t;
    }
    if (s.state == SETS_AMBIGUOUS && s.namb == 2) {
        char a[16], b[16];
        setloc_size_text(s.amb_mib[0], a, sizeof(a));
        setloc_size_text(s.amb_mib[1], b, sizeof(b));
        if (sep == ' ') {
            snprintf(t, sizeof(t), "Two media have your serial number: press 1 for %s (%s) or 2 for %s (%s).", s.amb_name[0], a, s.amb_name[1], b);
        } else {
            snprintf(t, sizeof(t), "Two media have the serial number of your settings.%cWhich one is it? Press 1 or 2.%c1  %s, %s    2  %s, %s", sep, sep, s.amb_name[0], a, s.amb_name[1], b);
        }
        return t;
    }
    if (s.state != SETS_MISSING && s.state != SETS_AMBIGUOUS) {
        return "";
    }
    snprintf(t, sizeof(t), "The %s is on the %s, and the %s is missing.%cPut it in and restart.", s.settings_in_mc ? "boot menu" : "MultiCore folder", sd ? "SD card" : "USB stick", sd ? "card" : "stick", sep);
    return t;
}

// The pointer with the answer was written to the flash: the page says so (setloc_menu_text) until the restart.
static inline void setloc_set_picked(void) { setloc_global().picked = true; }

// The person picked answer `idx` (0 or 1) of setloc_menu_text for two media with one serial: the pointer's new text is made (the caller writes it to the flash: nothing here writes, and NOTHING IN MEMORY CHANGES, T358 review F5:
// a write that did not land leaves the question open). setloc_pick_commit(idx) then remembers the answer in the state once the write succeeded. False when there is no such question or answer.
static inline bool setloc_pick(int idx, char *ptr_text, int n)
{
    const SetLocState &s = setloc_global();
    if (s.state != SETS_AMBIGUOUS || idx < 0 || idx >= s.namb) {
        return false;
    }
    return setloc_format_pointer(s.mc, s.settings_in_mc, s.serial, ptr_text, n, s.folder_set ? s.folder : "", s.amb_name[idx], s.amb_mib[idx]) > 0;
}
static inline void setloc_pick_commit(int idx)
{
    SetLocState &s = setloc_global();
    if (s.state != SETS_AMBIGUOUS || idx < 0 || idx >= s.namb) {
        return;
    }
    snprintf(s.pick, sizeof(s.pick), "%s", s.amb_name[idx]);
    s.pick_mib = s.amb_mib[idx];
    s.picked = true;
}

// ---- the cores folder (D12, D14): the one place that says where the cores lie on a drive ----
// `root` is a drive's root ("/SD"). The pointer's own medium with a folder in it: that folder's cores, and only that (the pointer decides). Every other drive, and the pointer's medium when it has no folder: the root
// layout's /cores and the new layout's /MultiCore/cores, each that exists (nothing is hidden; between the two renames of a move both can be there); none exists: the root layout's, which a start makes.
// Returns the count (1 or 2) and the folders in out.
static inline int setloc_cores_dirs(SetIo &io, const char *root, char out[2][SETLOC_PATH_MAX])
{
    const SetLocState &s = setloc_global();
    if (s.mc != SETM_FLASH && s.state == SETS_THERE && !strcasecmp(root, s.root) && s.folder_set) {
        snprintf(out[0], SETLOC_PATH_MAX, "%s%s/cores", root, s.folder);
        return 1;
    }
    int n = 0;
    snprintf(out[n], SETLOC_PATH_MAX, "%s/cores", root);
    if (io.exists(out[n])) { n++; }
    snprintf(out[n], SETLOC_PATH_MAX, "%s/MultiCore/cores", root);
    if (io.exists(out[n])) { n++; }
    if (n == 0) {
        snprintf(out[0], SETLOC_PATH_MAX, "%s/cores", root);
        n = 1;
    }
    return n;
}

// The folder part in front of "/cores" in a path below a drive: `rest` is the text after the drive's name ("/cores/x.cor", "/MultiCore/cores", "/Games/cores/x.cor" with that folder in the pointer). The length of the folder part
// (0 = the root layout, 10 = "/MultiCore", the pointer's own folder), or -1 when `rest` does not begin with a cores folder of either layout (D12). Text only: it asks no medium. "/cores" itself must end there or go on with a slash.
static inline int setloc_cores_prefix(const char *rest)
{
    const char *fold[2] = { "/MultiCore", setloc_folder() };
    for (int k = -1; k < 2; k++) {
        const int pl = k < 0 ? 0 : (int)strlen(fold[k]);
        if (k >= 0 && pl == 0) {
            continue;
        }
        if (!strncasecmp(rest, fold[k < 0 ? 0 : k] , (size_t)pl) && !strncasecmp(rest + pl, "/cores", 6) && (rest[pl + 6] == 0 || rest[pl + 6] == '/')) {
            return pl;
        }
    }
    return -1;
}

// ---- the volumes behind a root listing (D15) ----
// The listing of "/" names drives. The application that has the file manager sets where the volumes come from (fm_setio.cc); one without (a bench) leaves it unset and the listing stays as it is.
typedef int (*SetVolumesFn)(SetVolume *v, int max);
inline SetVolumesFn &setloc_volumes_fn() { static SetVolumesFn f = 0; return f; }
// T358 review F2: is the medium of the settings still the one the pointer names. The state says "there" from the last look; a card or stick can be taken out or swapped while the host runs. The list of volumes (kept by the
// application, volist.h: cheap) is asked: the volume at the root found must still be in it and, when the pointer names a serial, have it. A stranger's medium is never the settings medium: the state goes to missing and
// the paths of the settings files stop being paths (setloc_resolve_on) until setloc_poll finds the right one again. A program with no list (a bench) keeps its state.
static inline bool setloc_medium_ok(void)
{
    SetLocState &s = setloc_global();
    if (s.mc == SETM_FLASH) {
        return true;
    }
    if (s.state != SETS_THERE) {
        return false;
    }
    SetVolumesFn fn = setloc_volumes_fn();
    if (!fn || !s.root[0]) {
        return true;
    }
    SetVolume v[SETLOC_VOLS_MAX];
    const int nv = fn(v, SETLOC_VOLS_MAX);
    for (int i = 0; i < nv; i++) {
        if (!strcasecmp(v[i].name, s.root + 1) && (!s.serial || v[i].serial == s.serial)) {
            return true;
        }
    }
    s.state = SETS_MISSING;
    s.root[0] = 0;
    return false;
}

static inline bool setloc_is_drive(const char *name)
{
    return !strcasecmp(name, "SD") || (!strncasecmp(name, "USB", 3) && name[3] >= '0' && name[3] <= '9' && !name[4]);
}
// For the entry `name` of the root listing: -1 = not a drive (or nothing to ask): keep the entry. Otherwise the volumes of that drive, named in the case of the entry ("Usb0", "Usb0/Part2"): one for a medium that is
// one volume, one per usable partition for a medium with several, and none for a drive with no usable volume (skipped quietly, a person sees it in the file browser). At most `max` names of SETLOC_VOL_MAX.
static inline int setloc_root_volumes(const char *name, char out[][SETLOC_VOL_MAX], int max)
{
    SetVolumesFn fn = setloc_volumes_fn();
    if (!fn || !setloc_is_drive(name)) {
        return -1;
    }
    SetVolume v[SETLOC_VOLS_MAX];
    const int nv = fn(v, SETLOC_VOLS_MAX);
    const size_t dl = strlen(name);
    int k = 0;
    for (int i = 0; i < nv && k < max; i++) {
        const char *sl = strchr(v[i].name, '/');
        const size_t vl = sl ? (size_t)(sl - v[i].name) : strlen(v[i].name);
        if (vl == dl && !strncasecmp(v[i].name, name, dl)) {
            snprintf(out[k], SETLOC_VOL_MAX, "%s%s", name, v[i].name + vl);
            k++;
        }
    }
    return k;
}

// ---- volumes in paths (D15) ----
// The length of the volume's name at the start of `rest` (the path without its first slash: "SD/Part2/cores/x.cor", "USB1/cores"): a drive and, below an SD or USB drive, a "PartN" folder name the file manager
// makes for a medium with several partitions, else the first name alone. Text only: it asks no medium. A folder of a plain card that is called Part2 reads as a partition: the file manager lists no volume of that name
// then, so nothing is ever found under it by this block, which is the same as the file manager's own view.
static inline int setloc_volume_len(const char *rest)
{
    const char *sl = strchr(rest, '/');
    const int dl = sl ? (int)(sl - rest) : (int)strlen(rest);
    const bool drive = (dl == 2 && !strncasecmp(rest, "SD", 2)) || (dl == 4 && !strncasecmp(rest, "USB", 3) && rest[3] >= '0' && rest[3] <= '9');
    if (drive && sl && !strncasecmp(sl + 1, "Part", 4) && sl[5] >= '0' && sl[5] <= '9' && (sl[6] == 0 || sl[6] == '/')) {
        return dl + 6;
    }
    return dl;
}
// The root of the volume a path lies on ("/SD/Part2/cores/x.cor" -> "/SD/Part2"); false for a path with no volume.
static inline bool setloc_volume_root(const char *path, char *out, int n)
{
    if (!path || path[0] != '/' || !path[1]) {
        return false;
    }
    const int l = setloc_volume_len(path + 1);
    if (l <= 0 || l + 2 > n) {
        return false;
    }
    out[0] = '/';
    memcpy(out + 1, path + 1, (size_t)l);
    out[l + 1] = 0;
    return true;
}

// The root of the SD card's volume: "/SD", or "/SD/Part2" when the card has several partitions and one of them is usable (D15). The first usable one when there are two. Places that name the card (reports, the start file,
// patches, the backup of the flash drive) ask here. Kept after the first answer; setloc_sd_forget() when the media changed. No answer (no volume source, no card): "/SD", which is what the drive is called.
// The root of the first usable volume of the drive `drive` ("USB1" -> "/USB1" or "/USB1/Part2"); false when there is none (nothing to ask, no card or stick, no usable partition). Case of the drive name is kept.
static inline bool setloc_drive_root(const char *drive, char *out, int n)
{
    SetVolumesFn fn = setloc_volumes_fn();
    if (!fn) {
        return false;
    }
    SetVolume v[SETLOC_VOLS_MAX];
    const int nv = fn(v, SETLOC_VOLS_MAX);
    const size_t dl = strlen(drive);
    for (int i = 0; i < nv; i++) {
        if (!strncasecmp(v[i].name, drive, dl) && (v[i].name[dl] == 0 || v[i].name[dl] == '/')) {
            return snprintf(out, (size_t)n, "/%s%s", drive, v[i].name + dl) < n;
        }
    }
    return false;
}
// The roots of all volumes that are there, "/SD", "/USB0/Part2" ...: the card first (sd_first) or the sticks first. With no volume source (a bench) the five drive names, as they were before volumes. These are
// the places that search every medium: ROMs, applications, libraries.
#define SETLOC_ROOT_MAX (SETLOC_VOL_MAX + 2)
static inline int setloc_roots(char out[][SETLOC_ROOT_MAX], int max, bool sd_first)
{
    SetVolume v[SETLOC_VOLS_MAX];
    SetVolumesFn fn = setloc_volumes_fn();
    int nv = fn ? fn(v, SETLOC_VOLS_MAX) : 0;
    if (!fn) {
        for (; nv < SETLOC_DRIVE_COUNT; nv++) {
            snprintf(v[nv].name, sizeof(v[nv].name), "%s", setloc_drive_name(nv));
            for (char *c = v[nv].name; *c; c++) {
                *c = (char)tolower((unsigned char)*c);                   // as the places that search the media always spelt them
            }
        }
    }
    int n = 0;
    for (int pass = 0; pass < 2; pass++) {
        for (int i = 0; i < nv && n < max; i++) {
            const bool sd = !strncasecmp(v[i].name, "SD", 2);
            if ((sd == (pass == 0)) == sd_first) {
                snprintf(out[n++], SETLOC_ROOT_MAX, "/%s", v[i].name);
            }
        }
    }
    return n;
}
inline char *setloc_sd_cache() { static char c[SETLOC_VOL_MAX + 2] = ""; return c; }
static inline void setloc_sd_forget(void) { setloc_sd_cache()[0] = 0; }
static inline const char *setloc_sd(void)
{
    char *c = setloc_sd_cache();
    if (!c[0]) {
        if (!setloc_drive_root("SD", c, SETLOC_VOL_MAX + 2)) {
            c[0] = 0;
            return "/SD";                                   // not cached: the card may come
        }
    }
    return c;
}
// "<SD root>/<sub>" in one of four buffers that live until the fifth call.
static inline const char *setloc_sd_sub(const char *sub)
{
    static char b[4][SETLOC_VOL_MAX + 40];
    static int k;
    char *o = b[k++ & 3];
    snprintf(o, SETLOC_VOL_MAX + 40, "%s/%s", setloc_sd(), sub);
    return o;
}

// T383: the MultiCore folder itself, "/SD/MultiCore" or "/USB0" (the root layout): what the pointer names, once its medium is there. False: no pointer, or its medium is not there.
static inline bool setloc_home(char *out, int n)
{
    const SetLocState &s = setloc_global();
    if (s.mc == SETM_FLASH || s.state != SETS_THERE || !s.root[0]) {
        return false;
    }
    return snprintf(out, (size_t)n, "%s%s", s.root, s.folder) < n;
}

// T404 D6: where menu.cfg is, as the boot menu's editor says it.
static inline void setloc_menu_where(char *out, int n)
{
    char home[SETLOC_PATH_MAX];
    if (setloc_medium() == SETM_FLASH) {
        snprintf(out, (size_t)n, "Menu: on the flash disk");
    } else if (setloc_medium_ok() && setloc_home(home, (int)sizeof(home))) {
        snprintf(out, (size_t)n, "Menu: in the MultiCore folder %s", home);
    } else {
        snprintf(out, (size_t)n, "Menu: in the MultiCore folder, %s missing", setloc_medium() == SETM_SD ? "SD card" : "USB stick");
    }
}
// "<MultiCore folder>/<sub>" (patches, report, txu, cores/apps/...) in one of four buffers that live until the fifth call; without a known folder the SD card's root, as before T383.
static inline const char *setloc_own_sub(const char *sub)
{
    static char b[4][SETLOC_PATH_MAX];
    static int k;
    char h[SETLOC_VOL_MAX + SETLOC_FOLDER_MAX + 2];
    char *o = b[k++ & 3];
    snprintf(o, SETLOC_PATH_MAX, "%s/%s", setloc_home(h, (int)sizeof(h)) ? h : setloc_sd(), sub);
    return o;
}

// T383: where a program the host loads (registry.u2a, netdrives.u2a) lies. k 0: "<MultiCore folder>/cores/apps", false without a known folder; k 1: the flash, where it lay before.
#define SETLOC_APPS_SUB "cores/apps"
static inline bool setloc_app_dir(int k, char *out, int n)
{
    char h[SETLOC_VOL_MAX + SETLOC_FOLDER_MAX + 2];
    if (k == 1) {
        return snprintf(out, (size_t)n, "%s", SETLOC_FLASH_TRX) < n;
    }
    return k == 0 && setloc_home(h, (int)sizeof(h)) && snprintf(out, (size_t)n, "%s/" SETLOC_APPS_SUB, h) < n;
}

// ---- the pointer, written (D16, S15: "Use as MultiCore folder" and F8's moves call this) ----
// T358 review F5: written new and renamed, never in place. The text gets its check line (setloc_pointer_seal), goes to settings.new, is read back, the old file goes, settings.new takes its name and the result is read back once more.
// A cut anywhere leaves the old pointer, or no pointer with a whole settings.new (setloc_read_pointer takes that), or a settings.new that is cut and no one reads. Nothing is changed in memory here.
static inline bool setloc_write_pointer(SetIo &io, const char *body, int bn, const char **why = 0)
{
    char t[SETLOC_FOLDER_MAX + 200], back[sizeof(t)];
    const int n = setloc_pointer_seal(body, bn, t, (int)sizeof(t));
    const char *w = "The pointer could not be written";
    bool ok = n > 0 && io.write(SETLOC_FLASH_TRX, SETLOC_POINTER_NEW, t, n);
    ok = ok && io.read(SETLOC_FLASH_TRX "/" SETLOC_POINTER_NEW, back, (int)sizeof(back)) == n && !memcmp(back, t, (size_t)n);
    if (ok && io.exists(SETLOC_FLASH_TRX "/" SETLOC_POINTER)) {
        ok = io.remove(SETLOC_FLASH_TRX "/" SETLOC_POINTER);
    }
    ok = ok && io.rename(SETLOC_FLASH_TRX "/" SETLOC_POINTER_NEW, SETLOC_FLASH_TRX "/" SETLOC_POINTER);
    if (!ok) {
        if (why) { *why = w; }
        return false;
    }
    if (io.read(SETLOC_FLASH_TRX "/" SETLOC_POINTER, back, (int)sizeof(back)) != n || memcmp(back, t, (size_t)n)) {
        if (why) { *why = "The pointer was written but does not read back"; }
        return false;
    }
    return true;
}

// Sets the pointer in the state and writes it to the flash's settings.ptr, read back. Nothing is changed when the folder is none (`*why` says it in words) or the file did not land. The caller holds the flash lock
// where the base needs one (the host: hostfs_save, flashgate.h; the SetIo it hands over writes through it).
static inline bool setloc_save_pointer(SetIo &io, SetMedium mc, bool in_mc, uint32_t serial, const char *folder, const char **why, const char *pick = "", uint32_t pick_mib = 0)
{
    const char *w = "";
    if (folder && folder[0]) {
        w = setloc_folder_why(setloc_folder_ok(folder, (int)strlen(folder)));
    }
    if (w[0]) {
        if (why) { *why = w; }
        return false;
    }
    char t[SETLOC_FOLDER_MAX + 120];
    const int n = setloc_format_pointer(mc, in_mc, serial, t, (int)sizeof(t), folder ? folder : "", pick, pick_mib);
    if (n <= 0 || n >= (int)sizeof(t) || !setloc_write_pointer(io, t, n, why)) {
        if (why && !*why) { *why = "The pointer could not be written"; }
        return false;
    }
    setloc_set_pointer(mc, in_mc, serial, folder ? folder : "", pick, pick_mib);
    setloc_global().ptr_bad = false;
    return true;
}

#endif
