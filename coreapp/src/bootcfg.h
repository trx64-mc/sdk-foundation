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
//   lib_attempt=1          written by a core application (coreapp/src/libguard.h): a start that loads libraries is under way and has not
//                          finished; absent when 0. The host keeps it across its own saves.
//   core=<path>|<name>|<sha256 of the partial>[|<file size>[|<mtime>[|<header digest hex>]]]
//   Taken when the entry was added, after the one full check (T101 S10, T115 section 7). A start compares the directory
//   entry (size, mtime: FAT date<<16 | time) and the package header (startcheck.h) with these and reads no more of the file;
//   an entry without mtime (older boot.cfg) gets the full check once at the next start.
//   core=...|<header digest hex>|<default config>   T198 D8: the seventh field is the entry's default config (a name in <core folder>/configs/); Auto
//   starts the entry with it, and (T290 D8) RETURN on its row. Written only when there is one; an older host reads the line without it.
#ifndef HOST_BOOTCFG_H
#define HOST_BOOTCFG_H

#include "configlist.h"
#include <string.h>
#define BOOT_MAX 32                       // T223 D1 (Alex, 2026-11-15): 32 entries; the boot ROM does not read boot.cfg
#define BOOT_TEXT_MAX (BOOT_MAX * 260 + 128)  // the biggest boot.cfg the host writes: its own text buffers are this size (FsIf::load fails for a file that does not fit its buffer)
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
    int lib_attempt;          // 0 = none under way
    int n;
    BootEntry e[BOOT_MAX];
};

#define BOOTCFG_DIR  "/Flash"
#define BOOTCFG_FILE "boot.cfg"
#define BOOTCFG_PATH BOOTCFG_DIR "/" BOOTCFG_FILE

void bootcfg_init(BootCfg *c);
void bootcfg_parse(BootCfg *c, const char *text);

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
int  bootcfg_format(const BootCfg *c, char *out, int max);   // length, -1 if it does not fit
// T290 D8: Flash:/trx/boot.state, written only by the host, only when its text changes: `boot=auto|last|menu` and `last=<path>|<config>` (the line only when a core was recorded).
//   with_last false: without the `last=` line (the menu picture's key does not change when a core starts).
#define BOOTSTATE_DIR  "/Flash/trx"
#define BOOTSTATE_FILE "boot.state"
#define BOOTSTATE_PATH BOOTSTATE_DIR "/" BOOTSTATE_FILE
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
