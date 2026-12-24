// The boot menu file Flash:/boot.cfg (T84): the boot behaviour, default entry and the cores the user added.
//
//   direct=1               T290 D8: 1 for the boot behaviours Auto and Last, 0 for Menu. This is all boot.cfg says about the behaviour: the file is rewritten by core
//                          applications through their own BootCfg (libguard.cc), and one built before T290 D8 drops lines it does not know. boot= and last= live in
//                          Flash:/trx/boot.state (bootstate_*), a file only the host writes. Without boot.state (the first start after the update, or after a
//                          downgrade and an upgrade), or when it contradicts direct= (a host from before changed the row), direct= decides: 1 = Auto, 0 = Menu.
//   countdown=0            kept for an older host and an old core application; always written as 0, never read.
//   default=0              index of the default entry, -1 = none
//   video=<system>,<hdmi>,<av>  the picture: system 0 PAL / 1 NTSC, hdmi 0 576p/480p, 1 720p, 2 1080p,
//                          3 800x600, 4 1024x768, 5 1280x1024. Missing or -1 = ask the screen (T105). av (T265 P4, D9; T259 P5): the A/V port,
//                          0 off, 1 RGB, 2 S-Video; absent or anything else = 1 (RGB on at power-on). An older host reads the first two and drops the third;
//                          one that knows only 0 and 1 reads 2 as RGB.
//   lib_attempt=1          T358 D10: no longer written by anybody (the crash guard's mark is the file lib_attempt in the core's folder, coreapp/src/libguard.h); an
//                          older core application may have left it: it is read and dropped, the host's next save leaves it out.
//   core=<path>|<name>|<sha256 of the partial>[|<file size>[|<mtime>[|<header digest hex>]]]
//   T347 D1, D3: the list lives in Flash:/trx/menu.cfg (`default=` and the `core=` lines, the format below), and boot.cfg has `default=-1` and no `core=` line: the cores read boot.cfg
//   for one field (video=, picture.cc) with a buffer of BOOT_CORE_MAX entries and must not see the list. `core=` lines in boot.cfg always win over menu.cfg: an installer or an older host
//   wrote them, and the host moves them to menu.cfg (written and read back first, boot.cfg without the lines after it).
//   Taken when the entry was added, after the one full check (T101 S10, T115 section 7). A start compares the directory
//   entry (size, mtime: FAT date<<16 | time) and the package header (startcheck.h) with these and reads no more of the file;
//   an entry without mtime (older boot.cfg) gets the full check once at the next start.
//   core=...|<header digest hex>|<default config>   T198 D8: the seventh field is the entry's default config (a name in <core folder>/configs/); Auto
//   starts the entry with it, and (T290 D8) RETURN on its row. Written only when there is one; an older host reads the line without it.
#ifndef HOST_BOOTCFG_H
#define HOST_BOOTCFG_H

#include "configlist.h"
#include "setloc.h"
#include <stddef.h>
#include <string.h>
#define BOOT_MAX 256                      // T347 D1 (Alex, 2026-12-22): 256 entries in the host's menu (T223 D1 had 32); the boot ROM does not read boot.cfg
#define BOOT_CORE_MAX 32                  // T347 D2: what the core application's reader takes of a boot.cfg an installer or an older host wrote (libguard.cc)
#define BOOT_LINE_MAX 278                 // the longest core= line the entry's fields can make: "core=" 5 + path 95 + name 47 + hash 64 + size 10 + mtime 10 + hdr 8 + config 32 + 6 bars and the line end (T347 review)
#define BOOT_TEXT_MAX (BOOT_CORE_MAX * 260 + 128)   // (a value of its own, the same 8448 as before: BOOT_LINE_MAX grew, the core application's buffer must not) the core application's buffer for boot.cfg (picture.cc, libguard.cc; FsIf::load fails for a file that does not fit its buffer); never grows with BOOT_MAX
#define BOOT_LIST_TEXT_MAX (BOOT_MAX * BOOT_LINE_MAX + 128)   // T347 D2: the host's buffer for the whole list (menu.cfg), or for a boot.cfg with every line (the whole text of the menu)
#define BOOT_AUTO 0                       // T290 D8: boot behaviour: the default entry starts at power-on
#define BOOT_LAST 1                       //   the core started last starts
#define BOOT_MENU 2                       //   the boot menu comes up
#define BOOT_BEHAVIOURS 3
#define BOOT_NAME_MAX 47                  // BootEntry::name without its terminator

struct BootEntry {
    char name[48];
    char path[96];
    char hash[65];
    unsigned size;            // bundle file size at the full check, 0 = unknown
    unsigned mtime;           // directory entry date<<16|time at the full check, 0 = never checked (older boot.cfg)
    unsigned hdr;             // digest of the package header at the full check (CorInfo::hdr_digest), 0 for a firmware image
    char defcfg[CONFIG_NAME_MAX + 1];   // T198 D8: the entry's default config, "" = none
};

struct BootCfg {
    int boot;                 // T290 D8: BOOT_AUTO, BOOT_LAST or BOOT_MENU
    char last_path[96];       // T290 D8: the core started last (an entry's path), "" = none yet
    char last_cfg[CONFIG_NAME_MAX + 1];   // the config it started with ("@<file>" a patch), "" = none
    int def;
    int vid_sys;              // -1 = not chosen
    int vid_hdmi;             // -1 = not chosen: the screen is asked
    int vid_av;               // T265 P4, T259 P5: the A/V port, 1 = RGB (default), 0 = off, 2 = S-Video
    int vid_avcol;            // T259 D32: the A/V colour system, 0 = Auto (default), 1 = NTSC, 2 = PAL: the fourth field of `video=`
    int n;
    int cap;                  // T347: entries e[] holds (0 = BOOT_MAX): the core application's reader makes a BootCfg of BOOT_CORE_MAX entries (bootcfg_init)
    BootEntry e[BOOT_MAX];
};

// T358 D4: where the files lie is the settings block's (setloc.h): the paths below are its answers, no literal.
#define BOOTCFG_PATH setloc_cpath(SETF_BOOT_CFG)
#define MENUCFG_PATH setloc_cpath(SETF_MENU_CFG)   // T347 D1: the list of the boot menu, in the folder of the files only the host uses (beside boot.state)

// cap: how many entries the object holds (a BootCfg the size of offsetof(BootCfg, e) + cap * sizeof(BootEntry) is enough).
void bootcfg_init(BootCfg *c, int cap = BOOT_MAX);
static inline int bootcfg_cap(const BootCfg *c) { return c->cap > 0 && c->cap <= BOOT_MAX ? c->cap : BOOT_MAX; }
// T358 review F4: does a path fit an entry (BootEntry::path, 95 characters): bootcfg_add refuses one that does not, a core= or last= line with one is dropped, nothing is cut. The callers say it in words (BOOT_PATH_MAX).
#define BOOT_PATH_MAX 95
bool bootcfg_path_fits(const char *path);
void bootcfg_parse(BootCfg *c, const char *text, int cap = BOOT_MAX);
// T347: the text of menu.cfg into c (the settings of c stay): `default=` and the `core=` lines replace the list.
void bootcfg_parse_list(BootCfg *c, const char *text);

// The A/V value (0 off, 1 RGB, 2 S-Video; T259 P5) of the text after the second comma of `video=`; null or unknown: 1. Inline: the core application reads boot.cfg with it and links no bootcfg.cc.
static inline int bootcfg_av_field(const char *comma2)
{
    if (comma2 && comma2[1] == '0') {
        return 0;
    }
    return (comma2 && comma2[1] == '2') ? 2 : 1;
}

// The A/V colour system (0 Auto, 1 NTSC, 2 PAL; T259 D32) of the text after the third comma of `video=`; null or unknown: 0.
static inline int bootcfg_avcol_field(const char *comma3)
{
    if (comma3 && comma3[1] == '1') {
        return 1;
    }
    return (comma3 && comma3[1] == '2') ? 2 : 0;
}

// The A/V value of the `video=` line of a whole boot.cfg text (null-terminated), 1 when there is none.
static inline int bootcfg_text_av(const char *text)
{
    const char *p = strstr(text, "video=");
    while (p && p != text && p[-1] != '\n') {
        p = strstr(p + 1, "video=");
    }
    if (!p) {
        return 1;
    }
    const char *c1 = strchr(p, ',');
    const char *nl = strchr(p, '\n');
    const char *c2 = c1 ? strchr(c1 + 1, ',') : 0;
    return bootcfg_av_field(c2 && (!nl || c2 < nl) ? c2 : 0);
}
int  bootcfg_format(const BootCfg *c, char *out, int max);   // length, -1 if it does not fit: the settings and every core= line (the whole menu as one text; what an older host and the core application's reader write)
// T347 D1: boot.cfg of this host: the settings, `default=-1` and no core= line (under 200 bytes).
int  bootcfg_format_settings(const BootCfg *c, char *out, int max);
// T347 D1: menu.cfg: `default=` and the core= lines.
int  bootcfg_format_list(const BootCfg *c, char *out, int max);   // ... and as its last line `end=<n>`, n = the number of core= lines: the proof that the whole list was written
// The text is a whole list: its last line is `end=<n>` and the text has n core= lines. A file a power cut or a full drive cut short has no such line.
bool bootcfg_list_complete(const char *text, int *n = 0);   // *n: the number of core= lines it proves
#define MENUNEW_PATH setloc_cpath(SETF_MENU_NEW)   // T347 review: the list is written here first, read back, and then takes the name menu.cfg
#define MENUBAK_PATH setloc_cpath(SETF_MENU_BAK)   // the list as it was before an installer's lines (or a damaged file) replaced it; one copy
// T290 D8: Flash:/trx/boot.state, written only by the host, only when its text changes: `boot=auto|last|menu` and `last=<path>|<config>` (the line only when a core was recorded).
//   with_last false: without the `last=` line (the menu picture's key does not change when a core starts).
#define BOOTSTATE_FILE setloc_name(SETF_BOOT_STATE)
#define BOOTSTATE_PATH setloc_cpath(SETF_BOOT_STATE)
#define BOOTSTATE_MAX  256
int  bootstate_format(const BootCfg *c, char *out, int max, bool with_last);
// Applies the text of boot.state to a BootCfg parsed from boot.cfg: the behaviour when it agrees with direct= (menu against not menu), the last record whenever it parses.
void bootstate_apply(BootCfg *c, const char *text);
bool bootcfg_add(BootCfg *c, const char *name, const char *path, const char *hash, unsigned size = 0, unsigned mtime = 0, unsigned hdr = 0);
void bootcfg_remove(BootCfg *c, int i);
// T139: a new display name for entry i; order, default and everything else of the entry stay. False (nothing changed) for a bad index, an
// empty or blank name, one longer than BOOT_NAME_MAX, or one with '|' or a line break in it.
bool bootcfg_rename(BootCfg *c, int i, const char *name);
// T198 D8: the default config of entry i ("" = none). False (nothing changed) for a bad index or a name config_name_ok refuses.
bool bootcfg_set_defcfg(BootCfg *c, int i, const char *name);
// T290 D8: the boot behaviour; a value out of range is ignored (false).
bool bootcfg_set_boot(BootCfg *c, int boot);
static inline const char *bootcfg_boot_name(int boot) { return boot == BOOT_LAST ? "Last" : boot == BOOT_MENU ? "Menu" : "Auto"; }   // inline: the web page and the bug report name it and link no bootcfg.cc
// T290 D8: record the core started last. True when the record changed (the caller writes boot.cfg then, and only then); an equal record, an
// empty or a '|'-carrying path, or a path that is no entry changes nothing.
bool bootcfg_set_last(BootCfg *c, const char *path, const char *cfgname);
// T290 D8: the entry the last record names, -1 when none was recorded or no entry has that path.
int  bootcfg_last_index(const BootCfg *c);
void bootcfg_move(BootCfg *c, int i, int dir);               // dir -1 up, +1 down; default follows

#endif
