// The registry client (T239.4.2): the logic behind F5 Download and F8 tab 4 Registries; since D9 the app registry.u2a (apps/registry/src/regclient.cc),
// which the host reaches through regaccess.h (regload.cc: each method below that is not inline is one call into the app). It reads the index of the board's FPGA part from each source,
// filters it, marks every row, and installs, updates, removes and binds cores. It draws nothing and speaks no TLS itself: the transfer is https.h's, the
// files are FoFs (fileops.h), the boot menu is the BootCfg the host keeps (bootcfg.h), and everything the board supplies comes through RcEnv, so
// tests/hostapp/test_regclient.cc runs every rule on a RAM disk with a fake https_get. The client names no core (T192 D24).
//
// Files (T239.4.2 §3, the two PROPOSAL lines, built as proposed):
//   <medium>/cores/<id>.cor                      the core
//   <medium>/cores/<id>/<id>.source              the source record: "url=<source url>\nname=<owner/name>\n"
//   <medium>/cores/<id>.cor.part                 the download, until its size and SHA-256 equal the entry; a body that breaks off keeps it for the next try (D13)
//   <medium>/cores/<id>.cor.old                  T412: the version before the last update (corerepair.h); of a maker's firmware only for the instant of a replace
//   <medium>/cores/<id>/<id>.update              T412: "skip=<version>", the version the person went back from, beside keys of others
//   <medium>/cores/<id>.fwz, <id>.fwb            T374: a maker's firmware on its way to <id>.cor: the zip as downloaded, the file for this machine out of it; both go at the end
//   <medium>/txu/<id>-<version>.txu              a host entry (kind host), handed to the existing .txu update
//   RcEnv::keep_file()                           D10, T407: the index of every source as last read, with the time it was read and the server's mark of each
//   RcEnv::sessions_file()                       D11: the kept TLS sessions (https.h); it holds keys: the settings block's class SECRET, in no report or backup
//   Both paths are the host's answer (the settings block, setloc.h): the app is an image of its own with a settings state of its own that nothing sets, so it never asks the block (T358 review F1). Null: no medium for
//   the settings is there: the client keeps the index and the sessions in memory only.
#ifndef HOST_REGCLIENT_H
#define HOST_REGCLIENT_H

#include <stdint.h>
#include <stdio.h>
#include "bootcfg.h"
#include "fileops.h"
#include "https.h"
#include "rccor.h"

#define RC_ID_MAX      40          // the registry's id rule: [a-z0-9][a-z0-9_-]{0,39}
#define RC_NAME_MAX    65
#define RC_VER_MAX     24
#define RC_URL_MAX     256
#define RC_ENTRIES     96          // entries kept over all sources (the rest of an index is skipped with a named reason)
#define RC_SOURCES     8           // the official registry and seven the user added
#define RC_MEDIUM_MAX  12
#define RC_CDIR_MAX    128         // a cores folder's path: "/Usb0/MultiCore/cores"
#define RC_MEDIA       6
#define RC_SKIPS       12          // skipped entries kept with their reason
#define RC_WHY         96
#define RC_INDEX_MAX   (96 * 1024) // the biggest index file read
#define RC_LOOSE       16          // T328 D19: installed cores no index lists, kept as rows (the rest have none; the log says so)
#define RC_DIRS        96          // T328 D19: the folders of a medium's cores folder looked at for them
#define RC_FILE_MAX    56          // a file name RcEnv::files hands over (hostfs.h HostDirEntry::name)
#define RC_PARTS       16          // the .txu.part files of one medium's txu folder load() cleans in one go
#define RC_LINK_SLICE  16384       // T347 D9: bytes of a file one link_step reads
#define RC_OLDER       8           // T512 D2: earlier files of one entry kept (size and SHA-256 of each, from the entry's "older" list; more are ignored)
#define RC_SITE_MAX    32          // T374: the maker's site a firmware comes from ("commodore.net")
#define RC_FW_MAX      (32u * 1024 * 1024)   // T374: the biggest firmware file unpacked
#define RC_TRIES       4           // T239.4.2 D13: a download that breaks off is resumed at most 3 times after the first try

#define RC_KEEP_MAX      (128 * 1024)                // the biggest kept file read back
#define RC_OFFICIAL_URL "https://github.com/trx64-mc/registry"   // T239.4 D17, D19: the one source the package ships; the default; not removable (T239.4.2 D1)

enum RcListed { RCL_STABLE = 0, RCL_TEST, RCL_HIDDEN };          // T239.4.6 D1: "stable", "test", "hidden"; a missing field is stable (S29)
enum RcKind { RCK_CORE = 0, RCK_HOST, RCK_PATCH };              // T379: an app patch (.txp) on a maker's firmware, from the index's list "patches"
// T379: does the firmware a patch belongs to stand in the boot menu? Decided by the SHA-256 of the bitstream, never by a name or a version.
enum RcFit { RCP_FITS = 0, RCP_NOFW, RCP_NOMENU, RCP_OTHER };   // yes; that maker's firmware is not installed; it is on a medium without a boot menu line; another version of it is installed

// The mark at the right of a row (T328 D17, S10). The maintainer and the maintenance state (T239.4 D14) are not kept.
enum RcMark {
    RCM_NONE = 0,
    RCM_TEST,                      // a test entry that is not installed (shown only with "Show test entries")
    RCM_HOST,                      // an entry of the kind host: a host update
    RCM_INSTALLED,                 // installed from this source, at this version or newer
    RCM_UPDATE,                    // installed from this source, the entry is newer
    RCM_NOSOURCE,                  // a core of this id is installed and has no source record (or its source is not in the list): I binds it (D4);
                                   // also a row without an entry (T328 D19): a core whose record names a source that lists it no more
    RCM_NEEDFW,                    // T379: a patch whose firmware is not installed, or has no boot menu line (RCP_NOFW, RCP_NOMENU)
    RCM_NOFIT,                     // T379: a patch whose firmware is installed in another version (RCP_OTHER)
    RCM_SKIPPED                    // T412 D3: the entry is newer than the installed core, and the person went back from it (or from a newer one): U leaves it out, install takes it
};
// RcRow::flags
#define RCF_INSTALLED     1        // a <id>.cor is on a medium (RcRow::installed, ::medium)
#define RCF_TEST          2        // the entry is a test entry
#define RCF_HOST_NEWER    4        // a host entry newer than the running host (or one whose version cannot be compared)
#define RCF_OTHER_SOURCE  8        // the id is installed from another source: this entry is not offered as an update and does not replace it (S22)
#define RCF_IN_MENU       16       // the installed .cor has a boot menu line
#define RCF_NEWER         32       // T379: a patch: the entry is another, newer version than the installed file
#define RCF_HOLDS         64       // T379: a patch: the installed file fits a firmware of the boot menu; an entry that does not fit never replaces it
#define RCF_PENDING       128      // T407 E5: the installed file has not been read yet: no mark, no version, and no action on it until a step (link_step) has
#define RC_PATCH_ID_MAX   27       // T379: <id>.txp is a default config's name "@<id>.txp" (host_core_txp.h HC_TXP_FILE_MAX: 31 characters)

// What the board (or a test) supplies.
struct RcEnv {
    virtual ~RcEnv() { }
    virtual FoFs &fs() = 0;
    virtual int fpga_type() = 0;                                   // capability bits 29:28 of the running host: 2 = XC7A50T (index-t50.json), 3 = XC7A100T (index-t100.json); anything else: no index
    virtual int media(char out[][RC_MEDIUM_MAX], int max) = 0;     // the media a core can be installed on, in the order they are searched: "SD", "Usb0", ... never Flash
    virtual const BootCfg &boot() = 0;                             // the host's boot menu as it is now
    virtual int boot_add(const char *path, char *why, int whylen) = 0;   // the .cor's header checks (its parts are not hashed again: the caller checked the whole file's SHA-256, T331 P2), then the menu line (added, or refreshed when there is one); 0 = done
    // T374: makes the .cor `cor` (a new one is written beside it, read back and only then takes the name) of the firmware file `fw`, by P's converter. prog: the bytes done of all the work, non-zero cancels.
    // RcResult: RCR_OK, RCR_NOT_COR (not a firmware for this machine), RCR_NO_ROOM, RCR_DOWNLOAD with why "cancelled", RCR_WRITE.
    virtual int fw_make(const char *fw, const char *cor, int (*prog)(void *ctx, uint32_t done, uint32_t total), void *ctx, char *why, int whylen) { (void)fw; (void)cor; (void)prog; (void)ctx; snprintf(why, (size_t)whylen, "this host makes no .cor of a firmware"); return 5; }
    virtual int boot_remove(int index) = 0;                        // drops entry `index` and saves boot.cfg; 0 = done
    virtual bool cor_info(const char *path, char *version, int vcap, int *hooks) = 0;   // probes a .cor (cor_probe: well formed, large or not); its manifest version; the number of hook records it carries (0, 1 or 2); false: not a usable .cor
    virtual const char *host_version() = 0;                        // the running host's bundle version (txu_running_version)
    virtual bool show_test() = 0;                                  // S30: "Show test entries", the stored setting, off in a new installation
    virtual bool set_show_test(bool on) = 0;                       // stores it; false when it did not land
    virtual int sources_load(char *buf, int cap) = 0;              // the sources the user added: one URL a line; its length, -1 when there is none, -2 when it cannot be read (then it is not written)
    virtual bool sources_save(const char *text, int n) = 0;
    // T358 review F1, D5: where the kept index (T239.4.2 D10) and the kept TLS sessions (D11, "stored for 7 days") lie, as the host's settings block resolves them now; null: the settings medium is not there (nothing is
    // read or written). The default is the flash drive's own place, which a bench without a block uses.
    virtual const char *keep_file() { return SETLOC_FLASH_TRX "/registry.idx"; }
    virtual const char *sessions_file() { return SETLOC_FLASH_TRX "/tls.sessions"; }
    virtual void touched(const char *path) { (void)path; }         // a .cor was written or deleted: the core table hears it (core_touched)
    virtual void log(const char *line) { (void)line; }             // "[host] ..." without the prefix
    virtual uint32_t ms() { return 0; }                           // T407: a millisecond count, for the times the log names
    // T358 D12, D14: the cores folder(s) of a medium (the settings block's answer): 1 or 2 paths, the first is where a new .cor goes. The default is the root layout's /<medium>/cores.
    virtual int cores_dirs(const char *medium, char out[2][RC_CDIR_MAX]) { snprintf(out[0], RC_CDIR_MAX, "/%s/cores", medium); return 1; }
    // T328 D19: what the rows of the cores no index lists need; an env without them shows no such row
    virtual int dirs(const char *path, char out[][RC_ID_MAX], int max) { (void)path; (void)out; (void)max; return -1; }   // the folders in `path` whose names fit, at most max; -1: not readable
    virtual bool cor_name(const char *path, char *name, int ncap) { (void)path; (void)name; (void)ncap; return false; }   // the name in a .cor's manifest (cor_probe); false: not a usable .cor
    virtual int files(const char *dir, const char *suffix, char out[][RC_FILE_MAX], int max) { (void)dir; (void)suffix; (void)out; (void)max; return -1; }   // the files (no folders) in `dir` whose names end in `suffix` (case ignored) and fit, at most max; -1: not readable
    // T347 D9: what the link of a core that came another way needs. An env without file_date links nothing.
    virtual bool file_date(const char *path, uint64_t *size, uint32_t *mtime) { (void)path; (void)size; (void)mtime; return false; }   // a file's size and its directory date (FAT date<<16 | time): what a result of the comparison is kept for
    virtual bool link_seen(const char *path, uint64_t size, uint32_t mtime) { (void)path; (void)size; (void)mtime; return false; }     // this file (this size and date) was compared before and is not the entry's: it is not read again
    virtual void link_remember(const char *path, uint64_t size, uint32_t mtime) { (void)path; (void)size; (void)mtime; }              // ... kept by the host while it runs: the client lives only while F5 is up
    // T379: what the patches need; an env without them installs none
    virtual bool patches_dir(char *out, int cap, const char *id) { (void)out; (void)cap; (void)id; return false; }   // the patches folder that holds <id>.txp, else the one a new patch goes to (T383); false: no place
    virtual bool txp_info(const char *path, char *version, int vcap, char bits[65]) { (void)path; (void)version; (void)vcap; (void)bits; return false; }   // a .txp's version and the SHA-256 of the bitstream it names for this FPGA ("" when none); false: not a usable .txp
    virtual bool bits_in_menu(const char *bits) { (void)bits; return false; }               // a boot menu entry has the bitstream of this SHA-256
    virtual bool cor_bits(const char *path, char bits[65]) { (void)path; (void)bits; return false; }   // the same SHA-256 of a .cor on a medium
    virtual void patch_changed(const char *file, bool gone) { (void)file; (void)gone; }     // a .txp of that folder was written or (gone) deleted: the boot menu reads the folder anew; an entry that started with a deleted one starts plain
    // T407: what F5 needs to open from the card. The client lists every cores folder and patches folder once (scan) and asks about files in those lists; what a
    // .cor says comes from the host's core table (coretable.h), which is kept on the card.
    // Every entry of `dir`, one pass: 0 all of it (a folder that is not there is empty), -2 the listing broke off, -1 it cannot be read.
    virtual int scan(const char *dir, void (*put)(void *ctx, const RcFile &f), void *ctx) { (void)dir; (void)put; (void)ctx; return -1; }
    // What is kept of the .cor at `path`, whose size and date a listing gave: without `read` only what is kept. False: nothing (not read yet, or it cannot be read).
    // An env without a table reads it every time and keeps nothing.
    virtual bool cor_row(const char *path, uint32_t size, uint32_t mtime, bool read, RcCor *out)
    {
        (void)size; (void)mtime; (void)read;
        *out = RcCor();
        int hooks = 0;
        out->ok = cor_info(path, out->version, sizeof(out->version), &hooks);
        if (!out->ok) {
            out->version[0] = 0;
        }
        if (!cor_name(path, out->name, sizeof(out->name))) {
            out->name[0] = 0;
        }
        if (!cor_bits(path, out->bits)) {
            out->bits[0] = 0;
        }
        return true;
    }
    virtual void cor_note(const char *path, const char *source, const char *sha) { (void)path; (void)source; (void)sha; }   // the record's text and the file's SHA-256 (null: as it is)
    virtual void cor_before(const char *path, const RcCor &c) { (void)path; (void)c; }   // T412: the version before and the skipped one of RcCor
    virtual void cor_seen(const char *dir, const RcFile *f, int n, bool whole) { (void)dir; (void)f; (void)n; (void)whole; }   // the listing of a cores folder, for the table
    virtual void cor_known(const char *dir, void (*put)(void *ctx, const RcFile &f), void *ctx) { (void)dir; (void)put; (void)ctx; }   // E6: what the table knows of a folder whose listing did not come whole
    virtual void cor_save() { }                                    // the table to the card, when it changed
    virtual int patch_folders(char out[2][RC_CDIR_MAX]) { (void)out; return 0; }   // the patches folders: the one a new patch goes to, then the old one
    virtual const char *keep_old() { return 0; }                   // where the index was kept before T407: removed when keep_file() is written
    // T404 D10: the medium of the MultiCore folder, where every new file goes. 0: no folder is named (the boot menu decides, rc_home_medium); 1: `out` is its
    // medium ("SD", "USB1"); 2: it is named and does not answer, `out` is what to call it
    virtual int folder_medium(char *out, int cap) { (void)out; (void)cap; return 0; }
};

struct RcOlder {                   // T512 D2: an earlier file of an entry (the index lists it as "older": version, size, sha256)
    uint32_t size;
    uint8_t sha[32];               // the SHA-256 as bytes
};

struct RcEntry {
    char id[RC_ID_MAX];
    char name[RC_NAME_MAX];
    int kind;                      // RcKind
    int listed;                    // RcListed
    char version[RC_VER_MAX];
    char url[RC_URL_MAX];
    uint32_t size;
    char sha256[65];               // lower case hex
    uint32_t idcode;               // 0 when the entry has none
    int src;                       // index into the source list
    bool fw;                       // T374: a maker's firmware (the index's list "firmware"): kind core, its file is a zip, the host makes the .cor of it
    char site[RC_SITE_MAX];        // T374: the maker's site
    char fwid[RC_ID_MAX], fwname[RC_SITE_MAX], fwver[RC_VER_MAX], bits[65];   // T379: a patch: the maker's firmware it belongs to (its id in the list "firmware", its name, its version) and the SHA-256 of that one's bitstream
    uint32_t offset, packed, unpacked;   // T374: where in the zip the file for this machine lies (deflate), its packed and its real size
    int nolder;                    // T512 D2: how many earlier files the entry names (RegClient::older, 0 to RC_OLDER)
};

struct RcRow {
    int entry;                     // index into RegClient::entry(); -1: an installed core no index lists (T328 D19, RegClient::has_entry)
    int loose;                     // with entry -1: index into the client's list of those cores (RegClient::loose_of)
    int mark;                      // RcMark
    unsigned flags;                // RCF_*
    char installed[RC_VER_MAX];    // the installed .cor's version ("" when not installed or not readable)
    char medium[RC_MEDIUM_MAX];    // the medium it is installed on ("" when not installed)
    char origin[48];               // an installed core's origin: the registry its .source record names ("" when it has no record, or is not installed)
    int fit;                       // T379: a patch: RcFit
    char fwhave[RC_VER_MAX];       // T379: a patch: the installed version of that maker's firmware ("" when none is)
    char before[RC_VER_MAX];       // T412: an installed core: its version before ("" when there is none to go back to)
    char skipped[RC_VER_MAX];      // T412: and the version the person went back from ("" when none)
};

// T328 D19: an installed core whose source record names a source that lists it no more (a removed registry, or an id every index dropped). It stays
// installed and starts as before; its row has no entry, the mark no source, its version in RcRow::installed. DEL removes it; install, download and
// update do not apply (RCR_BAD_ROW).
struct RcLoose {
    char id[RC_ID_MAX];
    char name[RC_NAME_MAX];        // the name in its .cor (the id when the .cor cannot be read)
    char source[48];               // the name in its source record (its url when the record has no name)
};

struct RcSource {
    char url[RC_URL_MAX];          // https://github.com/<owner>/<repo>
    char name[48];                 // <owner>/<repo>
    bool official;                 // the first one: the default, not removable
    bool ok;                       // its index was read at the last load
    char why[RC_WHY];              // when not ok: what went wrong
};

struct RcSkip {                    // an entry of an index the client could not take, and why (S9)
    int src;
    char id[RC_ID_MAX];
    char why[RC_WHY];
};

enum RcResult {
    RCR_OK = 0,
    RCR_GATE,                      // network, clock, TLS or random generator missing: gate() says which; nothing was written (S25)
    RCR_NO_INDEX,                  // no source gave an index (S9)
    RCR_BAD_ROW,                   // no such row, or the action does not apply to it
    RCR_HOME_ASK,                  // the home medium is not known: ask the user, set_home(), repeat (D6)
    RCR_MENU_FULL,                 // BOOT_MAX entries in the boot menu: nothing was written (S13)
    RCR_NO_ROOM,                   // the medium cannot hold the file
    RCR_DOWNLOAD,                  // the transfer failed or was cancelled
    RCR_SIZE,                      // the file is not the size of the entry
    RCR_HASH,                      // the file's SHA-256 is not the entry's: the old .cor is as it was, no .part (S17)
    RCR_NOT_COR,                   // the file is not a .cor this host reads
    RCR_WRITE,                     // a file operation failed
    RCR_OTHER_SOURCE,              // installed from another source (S22)
    RCR_CURRENT,                   // already installed at this version from this source: nothing to do
    RCR_NOT_INSTALLED,
    RCR_MENU,                      // the boot menu line could not be added or removed or saved
    RCR_RECORD,                    // the .cor is in place, its source record could not be written
    RCR_BAD_URL,                   // not https://github.com/<owner>/<repo>
    RCR_DUPLICATE,                 // the source is there already
    RCR_FIXED,                     // the official source is not removed
    RCR_FULL,                      // RC_SOURCES sources
    RCR_SAVE,                      // the source list or the setting could not be stored
    RCR_HOME_GONE,                 // T404 D5: the medium the boot menu names does not answer: nothing is done, no question for another one
    RCR_NO_FIT,                    // T379: the entry's patch needs another firmware than the installed one, which fits and stays
    RCR_READING,                   // T407 E5: the installed file has not been read yet
    RCR_NO_BEFORE                  // T412: there is no version before to go back to
};
const char *rc_result_str(int r);

// What update_all did (D8, S32): the cores whose update ran, and each core that failed with the reason.
#define RC_FAILS 16                // failed cores kept by name; `failed` counts them all
struct RcAllOutcome {
    int total;                     // the cores the run set out to update (update_count() at its start)
    int updated;
    int failed;
    bool cancelled;                // the run was stopped by a cancel (the progress callback or the core hook); the core in flight is not counted as failed
    int nfail;                     // entries of fail[] filled (at most RC_FAILS)
    struct {
        char id[RC_ID_MAX];
        int result;                // RcResult
        char why[RC_WHY];          // RcOutcome::why of that core
    } fail[RC_FAILS];
};

// T239.4.2 D10: what a read of the indexes or a download is doing now, for the screen's overlay. The screen owns it (RegClient::set_watch); the task that runs
// the transfer writes it: `seq` is odd while it writes, so the screen copies it when `seq` is even and the same before and after. `cancel` is the screen's: the
// transfer ends at its next read or write ("Cancelled"), and a read keeps the list that was shown.
enum RcStep { RCS_NONE = 0, RCS_CHECKS, RCS_CONNECT, RCS_INDEX, RCS_FILE, RCS_UNPACK, RCS_MAKE };   // T374: the last two: a firmware's file out of its zip, and the .cor of it
struct RcWatch {
    volatile uint32_t seq;
    int step;                      // RcStep: the four checks (network, clock, TLS, random generator), a connection, the index of a source, the bytes of a file
    int src, nsrc;                 // a read: the source k (from 0) of n
    char name[48];                 // a read: that source's name (owner/repo)
    char host[64];                 // RCS_CONNECT: the host the connection goes to
    uint32_t done, total;          // RCS_INDEX, RCS_FILE: bytes so far; total 0 while the size is not known
    int attempt, attempts;         // D13, a download: its try k (from 1) of RC_TRIES; a try after the first resumes
    uint32_t from;                 // D13: the byte that try asks from (0: the whole file)
    uint32_t base, all;            // T374: a firmware: what the steps before this one and all three steps together count (one bar over the three); all 0: any other download
    volatile bool cancel;          // set by the screen
    volatile bool over;            // the read is over (index_read returned): the screen calls index_take on its own task
};

// T347 D9: what link_step did.
enum { RCLK_IDLE = 0, RCLK_WORK, RCLK_LINKED, RCLK_ROW };   // T407: ROW: a file was read, the rows are made again

// What an action did, for the note UI-2 shows.
struct RcOutcome {
    char path[160];                // the .cor written, or the .txu of a host entry (hand it to the .txu update with its confirmation, S24)
    char why[RC_WHY];              // a detail: the gate's words, the https error, what the menu said
    bool bound;                    // the core had no source and now has one (D4)
    bool replaced;                 // an installed .cor was replaced (an update, or a bind)
    bool added;                    // a boot menu line was added
    int hooks;                     // hook records in the .cor, not run (D7)
};

// The home medium (T239.4 D6, S16): the medium of the default boot entry; without a default the medium most entries are on; an empty menu: unknown.
// /Flash never counts (a core is not installed there). True and `out` filled when the rule gives one.
bool rc_home_medium(const BootCfg &cfg, char *out, int cap);

// "https://github.com/<owner>/<repo>" from what the user typed (a trailing "/" or ".git" is dropped); false when it is anything else (T239.4 D3: GitHub only).
bool rc_source_url(const char *typed, char *out, int cap, char *name, int ncap);

// The board's RcEnv (regclient_board.cc): the FileManager, the host's boot menu, host.cfg and the source file.
RcEnv &rc_board_env(void);

class RegClient {
public:
    explicit RegClient(RcEnv &env);
    ~RegClient();

    // ---- the sources (S21, F8 tab 4) ---------------------------------------------------------------------------------------------------------------
    int source_count() const { return nsrc_; }
    const RcSource &source(int i) const { return src_[i]; }                 // 0 is the official registry
    RcResult source_add(const char *typed);                                 // RCR_BAD_URL, RCR_DUPLICATE, RCR_FULL, RCR_SAVE; the list is stored
    RcResult source_remove(int i);                                          // RCR_FIXED for 0, RCR_BAD_ROW; its installed cores stay and show as no source (T328 D18)

    // ---- "Show test entries" (S30, F8 tab 4) -------------------------------------------------------------------------------------------------------
    bool show_test() { return env_.show_test(); }
    RcResult set_show_test(bool on);                                        // stored; the rows are filtered again; RCR_SAVE when it did not land

    // ---- the list (F5 Download, S9, S10, S27-S29) --------------------------------------------------------------------------------------------------
    bool gate(HttpsGate *g);                                                // https_gate: the box of four checks (T328 D20); true when all four are there
    RcResult load();                                                        // reads the index of every source; RCR_GATE (nothing fetched), RCR_NO_INDEX (no source answered), else RCR_OK
                                                                            // (index_read and index_take in one, on one task)
    // T239.4.2 D10: F5 shows the kept list at once and reads anew behind it
    bool index_kept();                                                      // the kept file (and D11's sessions): true when it is there, decodes, and is of this build, this part and
                                                                            // this list of sources; the list and its rows are then the kept one, read_time() says when it was read
    RcResult index_read(HttpsGate *g);                                      // the network half of load(): the gate (g), then every source's index into memory. It writes no file and
                                                                            // nothing count(), row(), entry() or source() show, so it may run on a task of its own while the screen
                                                                            // shows the list; it reports through the watch. RCR_GATE, RCR_NO_INDEX, RCR_DOWNLOAD (cancelled), RCR_OK
    RcResult index_take();                                                  // on the screen's task after index_read: an index read becomes the list (as load()), the kept file and the
                                                                            // sessions are written; a read that got none changes no row (its result again; index_why() says why)
    uint32_t read_time() const { return read_utc_; }                        // the wall-clock second the list was read (0: no list)
    const char *index_why() const { return iwhy_; }                         // why the last read gave no list ("" when it did)
    void set_watch(RcWatch *w) { watch_ = w; }
    void park();                                                            // T407: F5 is left, the client stays: no step or connection runs on, the table is written
    bool resume();                                                          // T407: the next opening: folders and rows only; false: make a new client (other registries, another kept file, no list)
    void refresh();                                                         // the folders listed again, every file not kept read, the rows made from that and boot.cfg (when the media changed)
    int pending() const { return npend_; }                                  // T407: .cor files the rows wait for; link_step reads one a call
    int pending_total() const { return tpend_; }                            // how many there were since the folders were listed ("core k of n")
    int count() const { return nrows_; }
    const RcRow &row(int i) const { return rows_[i]; }
    const RcEntry &entry(int e) const { return ent_[e]; }
    const RcOlder &older(int e, int k) const { return old_[e * RC_OLDER + k]; }   // k < entry(e).nolder
    const RcEntry &entry_of(int row) const { return ent_[rows_[row].entry]; }          // only for a row with an entry (has_entry)
    bool has_entry(int row) const { return rows_[row].entry >= 0; }                       // false: an installed core no index lists (T328 D19)
    const RcLoose &loose_of(int row) const { return loose_[rows_[row].loose]; }           // only for a row without an entry
    int skip_count() const { return nskip_; }
    const RcSkip &skip(int i) const { return skip_[i]; }
    int entry_total() const { return nent_; }                               // every entry read, before the filter

    // ---- the actions (S11-S13, S15-S17, S19, S22-S24, S31) -----------------------------------------------------------------------------------------
    RcResult home(char *medium, int cap);                                   // the medium an install goes to now; RCR_HOME_ASK when it is not known, RCR_HOME_GONE with its name when it does not answer
    void set_home(const char *medium);                                      // the user's answer for this session (used only while the rule gives none)
    RcResult install(int row, RcOutcome *o);                                // RETURN, I: download, check, name, source record, boot menu line; an installed core is updated or bound (D4) in place
    RcResult download(int row, RcOutcome *o);                               // D: as I, without a boot menu line; a patch (T379) has none: both put <id>.txp into the patches folder
    RcResult remove(int row, RcOutcome *o);                                 // DEL: the .cor, its version before, both records and its boot menu line go; <id>.cfg, roms/, saves/ and configs/ stay (S15)
    RcResult previous(int row, RcOutcome *o);                               // T412 D3: an installed core and its version before (<id>.cor.old) change places; the version left is skipped when it is the newer one; the menu line follows. RCR_NO_BEFORE, RCR_RECORD (the skip cannot be stored): no core file changed
    RcResult install_host(int row, RcOutcome *o);                           // a host entry: downloaded to <home>/txu/, checked, o->path is the .txu for the existing update flow (S24)
    void set_progress(int (*cb)(void *ctx, uint32_t done, uint32_t total), void *ctx) { prog_ = cb; prog_ctx_ = ctx; }   // called per chunk with the bytes so far and the entry's size (S33); non-zero cancels the download and leaves no .part

    // ---- T347 D9, T512 D3: a core that came by ZIP, package, FTP or by hand has no source record; one whose id is in an index and whose size is the entry's, or one of the earlier files it names, is compared with it ----
    // One slice (RC_LINK_SLICE bytes) of the SHA-256 of the next such core per call, the screen calls it when no key is near. When the file is the entry's, or one of its earlier files (same size and SHA-256), the record is written (as install writes
    // it) and the rows are made again: RCLK_LINKED. A file that is not the entry's is remembered by its size and date (RcEnv::link_seen) and not read again. RCLK_WORK: more to do, RCLK_IDLE: nothing.
    // Any action, refresh() and the destructor end the comparison in flight; nothing is written for a file that changed meanwhile.
    int link_step();

    // ---- update all (D8, S32) ----------------------------------------------------------------------------------------------------------------------
    int update_count() const;                                               // the rows U would update: mark update, a core, the host never
    RcResult update_all(RcAllOutcome *o);                                   // install() on each of them in list order; a failure is recorded and the next runs; a cancel stops; refresh() once at the end
    void set_all_progress(int (*cb)(void *ctx, int k, int n, int row), void *ctx) { aprog_ = cb; aprog_ctx_ = ctx; }   // before core k (1-based) of n, the row it is (valid during the run); non-zero cancels the run

private:
    RcEnv &env_;
    int nsrc_, nent_, nrows_, nskip_;
    RcSource src_[RC_SOURCES];
    RcEntry ent_[RC_ENTRIES];
    RcRow rows_[RC_ENTRIES + RC_LOOSE];
    RcLoose loose_[RC_LOOSE];
    int nloose_;
    RcSkip skip_[RC_SKIPS];
    char home_[RC_MEDIUM_MAX];
    int (*prog_)(void *, uint32_t, uint32_t);
    void *prog_ctx_;
    int (*aprog_)(void *, int, int, int);
    void *aprog_ctx_;
    bool batch_;                   // update_all: act() leaves refresh() to the end of the run
    RcWatch *watch_;               // D10: the screen's (null: none)
    struct RcRead *read_;          // D10: what index_read got, until index_take
    uint32_t read_utc_;            // D10: when the list was read
    int wstep_;                    // D10: what the body of the transfer that runs is: RCS_INDEX or RCS_FILE
    bool sess_in_;                 // D11: the sessions file was taken by this client
    char iwhy_[RC_WHY];
    void sessions_in();
    void sessions_out();
    void keep_save(const struct RcRead *rd);
    bool repair_core(const char *cor);
    void repair_cut();            // T412 D4: core_repair for every .cor with a .cor.old or .cor.part beside it; it deletes nothing
    void clean_cut();
    static int watch_cb(void *ctx, int what, const char *host, int64_t n);
    // T407
    struct RcSnap *snap_;          // the cores and patches folders as last listed (heap)
    int npend_, tpend_;
    struct RcPatchSeen *seen_;     // F12: installed patches as read (heap)
    int nseen_;
    struct RcExtra *extra_;        // F15: cores a step read that the full table did not keep (heap, this opening)
    int nextra_;
    bool noted_;                   // F11: the table has rows that are not written yet
    bool relist_;                  // F7: the added registries changed since the kept file was written
    uint8_t srcsum_[32];           // of the file of the added registries as read or written (resume)
    char kfpath_[FO_PATH_MAX];     // the kept file as read or written: path, size, date (resume)
    uint64_t kfsize_;
    uint32_t kfmtime_;
    void stamp_take(const char *kf);
    void row_fill(RcRow &r, int i, bool read);
    void patch_seen(const char *txp, const char *dir, const char *id, char *ver, char *bits, char *url, char *name);
    void seen_drop(const char *txp);
    char *kbody_[RC_SOURCES];      // the index of each source as the kept file holds it, with the server's mark of it
    int klen_[RC_SOURCES];
    char ketag_[RC_SOURCES][RC_ETAG_MAX];
    void kept_drop(int i);
    void snap_free();
    void scan();
    RcFile *snap_file(const char *path, int *dir) const;
    bool has_file(const char *path);
    bool has_dir(const char *path);
    void snap_put(const char *path, bool dir);
    void snap_del(const char *path);
    bool patch_dir(char *out, int cap, const char *id);
    int core_info(const char *cdir, const char *id, bool read, RcCor *c, char *text, int cap);
    void rows_make(bool read);
    int read_step();
    int link_bind(const char *cor, int ent, uint64_t size, uint32_t mtime, const char *hex);
    struct RcLink *link_;          // T347 D9: the comparison in flight (heap, made at the first step)
    RcOlder *old_;                 // T512 D2: RC_OLDER rows per entry, heap, made when an index names an earlier file
    bool size_known(int ent, uint64_t size) const;
    bool known_file(int ent, uint64_t size, const char *hex, const uint8_t dig[32]) const;
    void link_stop();
    void load_sources();
    bool save_sources();
    int parse_index(int src, const char *text, int n, const char *part);
    void skipped(int src, const char *id, const char *why);
    RcResult act(int row, bool menu, RcOutcome *o);
    RcResult fetch_fw(const RcEntry &e, const char *dir, const char *cor, RcOutcome *o);   // T374
    RcResult fetch(const RcEntry &e, const char *dir, const char *part_path, const char *final_path, RcOutcome *o, bool is_cor);
    int find_cor(const char *id, char *medium);
    void patch_row(RcRow &r, const RcEntry &e, bool read);                  // T379
    void patch_clean(const RcEntry &e);
    RcResult patch_act(int row, RcOutcome *o);
    RcResult patch_remove(int row, RcOutcome *o);
    void txu_dir(const char *medium, char *dir, int cap);                     // T383: the txu folder beside the cores folder
    void cores_dir(const char *medium, const char *id, char *dir, int cap);   // T358: the cores folder of `medium` that holds <id>.cor, else the one a new file goes to
    void list_loose(bool read);
    friend struct RcTestPeek;
};

#endif
