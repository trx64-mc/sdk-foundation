// The .txp app patches in the host (T271 D12, D5, D14, D16): the registry in /SD/patches/, which core entries offer which patch, the check at the start, the
// ESP32 question and the pair it remembers. The state is here; the Config overlay (host_core_cfgov.h) lists the rows, the file browser registers (host_core_flow_fileops.h),
// hostui.cc draws the question and asks the module. No LVGL, no FreeRTOS. A patch is a default config of an entry named "@<file name>": the seventh field of boot.cfg's
// `core=` line (bootcfg.h) holds it like a config's name, so an older host reads the line and finds no config of that name.
#ifndef HOST_HOSTCORE_TXP_H
#define HOST_HOSTCORE_TXP_H

#include "txp.h"
#include "coremaint.h"
#include "fileops.h"
#include "configlist.h"

#define HC_TXP_DIR        (setloc_own_sub("patches"))    // T383: in the MultiCore folder ("/SD/MultiCore/patches", "/USB0/MultiCore/patches"); a new patch goes there
#define HC_TXP_DIR_OLD    (setloc_sd_sub("patches"))     // before T383, in the root of the SD card: its patches are offered, too
// Is `path` below a patches folder?
static inline bool hc_txp_in(const char *path, const char *d) { return !strncasecmp(path, d, strlen(d)) && path[strlen(d)] == '/'; }
static inline bool hc_txp_under(const char *path) { return hc_txp_in(path, HC_TXP_DIR) || hc_txp_in(path, HC_TXP_DIR_OLD); }
#define HC_TXP_MAX        16                       // registered patches the host lists
#define HC_TXP_FILE_MAX   (CONFIG_NAME_MAX - 1)    // a patch's file name: it is the default config "@<file>", so at most 31 characters
#include "setloc.h"
#define HC_TXP_ACK_DIR    SetPath(SETF_TXP_CFG).dir // the host's own folder (D11, D15): the pairs "patch + module version" the person answered yes to (D16)
#define HC_TXP_ACK_FILE   setloc_name(SETF_TXP_CFG)
#define HC_TXP_ROWS       8                        // patch rows one entry's Config overlay lists

struct HcTxp {
    char file[CONFIG_NAME_MAX + 1];                // the file name in the patches folder
    bool old;                                      // it lies in HC_TXP_DIR_OLD
    TxpInfo ti;
};

// The listing of /SD/patches and the SD card's presence: the board's (hostfs_cm / hostfs_fo) or a bench's. hc_cfgov_io() hands the same two over.
void hc_txp_io(CmFs *cm, FoFs *fo);
void hc_txp_forget(void);                          // a new generation: the folder is listed and the manifests read again at the next question (called by hc_cfgov_forget)
bool hc_txp_changed(void);                         // T392 D1: a .txp came or went since the folders were read (FTP, a PC)
bool hc_txp_place(void);                           // there is a place for patches: the MultiCore folder, or an SD card
bool hc_txp_media_there(bool sd_waited);           // T408 D1: the patches folder's medium answers, and the SD card (the patches from before T383) does or had its time to (sd_waited: a board without a card)
int hc_txp_n(void);                                // the patches that parse (a file that does not is not offered), sorted by file name, case-insensitively
const HcTxp &hc_txp(int i);
int hc_txp_find(const char *file);                 // by file name (case-insensitive), -1
bool hc_txp_path(const char *file, char *out, int cap);   // "<patches folder>/<file>": the folder that holds it, else the one a new patch goes to
void hc_txp_gone(const char *file);                // the patch was deleted (F3, F5): every entry that had it as its default starts plain (S8)
bool hc_txp_name(const char *name);               // a file name ending in .txp (any case)
bool hc_txp_defcfg(const char *defcfg);            // the name is a patch's ("@<file>")
const char *hc_txp_defcfg_file(const char *defcfg);   // the file name inside it, "" for a config's name

// ---- which entry offers which patch --------------------------------------------------------------------------------------------------------------
struct HcPatchRow {
    int reg;                                        // index into the registry
    bool grey;                                      // the entry's firmware does not fit any more (D5): the row is the entry's default and says why it is not usable
    char why[64];
};
// The rows of entry i: every registered patch whose `bits` has the SHA-256 of the entry's bitstream (a full-firmware entry that is read and unchanged: hc_ebitsha),
// and the patch that is the entry's default but no longer fits, greyed (S5). Sorted as the registry. Returns the count (at most max).
int hc_entry_patches(int i, HcPatchRow *rows, int max);
int hc_entry_patch_count(int i);                    // the same count, cheap (the badge, RIGHT on the row)
// The start config an entry's default gives (T198 D8 and S5, S8): the default config as it is, or "" when the default is a patch that is not registered any more or
// does not fit the entry's firmware now (Auto and RETURN start with it).
void hc_entry_start_config(int i, char *out, int cap);
void hc_entry_start_config_known(int i, char *out, int cap);   // T290 D10: the same from the known patch rows only (no file read, no hash)
// T290 D8: `def` (a config name, "" = none, "@<file>" a patch) as entry i can start with it now: the name when it is a plain config or a patch that fits, else "".
void hc_entry_config_resolve(int i, const char *def, char *out, int cap);
// T290 D8: what a power-on starts. BOOT_AUTO: the default entry with its auto config; BOOT_LAST: the entry recorded last with the config it started with;
// BOOT_MENU: nothing. The entry index, -1 for none (Last: nothing recorded or no entry of that path), cfgout the config to start with.
int hc_boot_target(char *cfgout, int cap);
const char *hc_boot_wanted_config(void);                // the config hc_boot_target starts with before it is checked against the files ("@<file>" a patch)

// ---- the base of a new patch (T292 P2) ------------------------------------------------------------------------------------------------------------
// P on a .ue2/.cfw that holds an application only writes a .txp; the patch names the bitstream of the core the person picks. The firmware entries of the boot menu a patch can be
// made for (hc_efull: a .cfw/.ue2, or a large .cor that is a converted or backed-up vendor firmware), at most max entry indexes, returns the count.
int hc_patch_cores(int *entries, int max);
// What entry `entry` gives the patch: the IDCODE and SHA-256 of its bitstream (bit), and the product and version the firmware names itself ("Commodore", "1.2.1"; "" when it says none).
// False when the entry cannot be read or its bitstream cannot be hashed (*why says what).
bool hc_patch_base(int entry, TxpBit *bit, char *product, int pcap, char *version, int vcap, const char **why);
// The file name a patch made from `source_path` is registered under in HC_TXP_DIR: its stem, plain ASCII, at most HC_TXP_FILE_MAX characters with ".txp".
void hc_patch_file_name(const char *source_path, char *out, int cap);
// The name and version a file name gives ("prkl-1.2.1s2p19.ue2" -> "prkl", "1.2.1s2p19"; no digit after a '-' or '_': the whole stem is the name, the version is empty).
void hc_patch_name_version(const char *source_path, char *name, int ncap, char *version, int vcap);

// ---- the start --------------------------------------------------------------------------------------------------------------------------------
// What a start with the patch `file` on entry `path` needs, checked from the files as they are now: the patch file parses, the entry is a full firmware and its
// bitstream is one the patch names (the stored hash while the file is unchanged since adding, else the file is hashed). *why says what is wrong (the start refuses).
// The application's own SHA-256 was checked when the patch was registered; a start does not hash it again (T297 D14).
bool hc_patch_prepare(const char *entry_path, const char *file, TxpInfo *ti, char *path, int pcap, const char **why);

// ---- the ESP32 (D2, D8, D16) ----------------------------------------------------------------------------------------------------------------------
// The platform: the module's version (false = not read), and the file the remembered pairs are kept in (hostui.cc: wifi_detect, /Flash/trx/txp.cfg).
struct HcTxpIo {
    bool (*esp_version)(uint16_t *major, uint16_t *minor);
    int (*load)(char *buf, int cap);                // the file's length, -1 when it does not exist, -2 when it cannot be read
    bool (*save)(const char *text, int n);
};
void hc_txp_install(const HcTxpIo *io);
const HcTxpIo *hc_txp_board_io(void);             // the board's (host_core_txp_io.cc): the module through CMD_IDENTIFY, the pair file (setloc.h SETF_TXP_CFG)

struct HcEspAsk {
    bool ask;                                       // the question "Boot anyway?" is due
    bool known;                                     // the module's version was read
    uint16_t major, minor;                          // ... and is this
    char needs[TXP_TEXT], tested[TXP_TEXT];         // what the patch needs / was tested with
    char name[TXP_TEXT * 2];                        // "prkl 1.2.1s2p19"
};
// D2/D16: the same or a newer module: no question; older or not read: due, unless the pair (this application, this module version) was answered yes before.
// `file` is the registered patch's file name; an unreadable patch asks nothing (the start refuses it with its reason).
void hc_patch_esp(const char *file, HcEspAsk *out);
// The answer: yes remembers the pair and writes it (HCR_OK / HCR_SAVE_FAILED of host_core.h as 0 / 2; 1 is for a refusal); no remembers nothing.
int hc_patch_esp_answer(const char *file, bool yes);
// The page of the question (T271 D2, D8): the screen draws it, Y boots and N goes back; hostui.cc runs the key loop, so the direct boot and RETURN ask the same.
struct HcPage;
void hc_patch_esp_page(HcPage *pg, const HcEspAsk &q);
// An entry's default config is a patch: whether the question is due before the start (the direct boot goes through the menu then). False for any other default.
bool hc_entry_default_asks(int i);
bool hc_config_asks(const char *cfg);                  // T290 D8: the same for a resolved config name (the entry Last starts)

#endif
