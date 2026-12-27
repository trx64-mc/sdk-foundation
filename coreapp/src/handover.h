// The hand-over from the host app to a core application (T93 D11): one 4 KiB page in the DDR2 that the host app fills before
// the start (legacy_stage; the fast start's record carries it, the boot ROM copies it) and the application reads first. Pure code: the host app and the blueprint
// (coreapp/) both include it, and tests/coreapp/ runs it natively. Nothing here knows a machine.
#ifndef HOST_HANDOVER_H
#define HOST_HANDOVER_H

#include <stdint.h>

// Outside the application's load range (0x30000..0xE80000), the staging areas (0x03000000..0x03C00000), the trampoline
// (0x03F00000) and every core window (the Amiga's is 0x1000000..0x1FFFFFF). T93 5.3 re-measured this against coreboot.h.
#define HANDOVER_ADDR     0x03EFF000u
#define HANDOVER_MAGIC    0x48585254u        // "TRXH", little endian
#define HANDOVER_VERSION  1u
#define HANDOVER_PATH_MAX 256

struct Handover {
    uint32_t magic;
    uint32_t version;
    uint32_t sum;                 // handover_sum() over everything below
    uint32_t video;               // the picture the host put up, video_pack(); 0 = it chose none (T105)
    char path[HANDOVER_PATH_MAX]; // the .cor path as the host opened it
    char core_name[48];           // the manifest's name
    char core_version[24];        // the manifest's version
    char host_build[16];          // the host key, 8 hex digits, or "" when the bitstream names none
    // ---- after the version-1 bytes (T115 7, 2026-10-26): handover_sum() and handover_valid() stop at id_sum, so a reader built before this
    // field accepts the block, and a block of an older host (which leaves what lies behind its size untouched) has no id. Read it with
    // handover_core_id() only.
    uint32_t id_sum;              // handover_id_sum(): the id's hash mixed with `sum`; 0 = no id
    char core_id[24];             // the core's id (core.toml id, the manifest's "id" of a large .cor), or ""
    // ---- after the id (T191, 2026-11-07): the host's wall-clock time at the jump, so a core application (which has no SNTP and no clock of its
    // own) can set its software clock. Outside handover_sum() and id_sum like the id: older readers stay valid, an older host's block has none.
    // Read it with handover_time() only.
    uint32_t time_sum;            // handover_time_sum(): date and time mixed with `sum`; 0 = no time
    uint32_t time_date;           // local calendar year << 16 | month << 8 | day
    uint32_t time_time;           // hour << 16 | minute << 8 | second
    // ---- after the time (T198 D7, 2026-11-10): "start with this config" - the name of a config of the core (<core folder>/configs/<name>.cfg, without the extension).
    // Outside handover_sum() and every earlier check word like the id and the time: older readers ignore it (plain start), a block of an older host has none.
    // Read it with handover_config() only.
    uint32_t config_sum;          // handover_config_sum(): the name mixed with `sum` and `id_sum`; 0 = no config
    char config[48];              // the config's name, "" = plain start (HANDOVER_CONFIG_MAX characters at most)
    // ---- after the config (T224 D2, 2026-11-15): "start with safe graphics" - the core application takes Picture Auto, Scale Integer, Smoothing Off for this start and writes none of
    // them. Outside handover_sum() and every earlier check word like the config: older readers ignore it, a block of an older host has none. Read it with handover_safe() only.
    uint32_t safe_sum;            // handover_safe_sum(): mixed with `sum` and `id_sum`; 0 = not asked
    // ---- after the config (T221, 2026-11-15): the host gateware's SemVer, so the core application can name the host in its bug report and REST info. Outside
    // handover_sum() and every earlier check word like the config: older readers ignore it, a block of an older host has none. Read it with handover_host_version().
    uint32_t hostver_sum;         // handover_hostver_sum(): the string mixed with `sum` and `id_sum`; 0 = none
    char host_version[24];        // "0.2.0" or "0.2.0-dev+1a2b3c4d"
    // ---- after the host version (T287 D3, 2026-12-15): the host's F8 setting "Joystick in menus" - 1 lets a joystick move the core's menus, 0 (the default) keeps them keyboard-only.
    // Outside handover_sum() and every earlier check word like the safe flag: older readers ignore it, a block of an older host has none and reads as Off. Read it with handover_joymenu() only.
    uint32_t joymenu_sum;         // handover_joymenu_sum(): mixed with `sum` and `id_sum`; 0 = Off / not asked
};
#define HANDOVER_CONFIG_MAX 32    // T198 D11: a config name is at most 32 characters; the field holds 47

uint32_t handover_sum(const Handover *h);

// T135 D3: the "menu requested" marker, two words at the end of the same 4 KiB page, outside struct Handover and outside its sum, so every
// reader of the struct stays valid. A core application writes it just before its IPROG back to the host ("Return to host menu"); the host
// reads and clears it at the start of its decision. DDR2 holds noise after a power-up: the second word is the complement of the first, and
// the page of a core start (handover_fill, cfw_handover_page) is written without it.
#define HANDOVER_MENU_OFFSET 0xFF8u
#define HANDOVER_MENU_MAGIC  0x554E454Du     // "MENU", little endian
void handover_menu_request(void *page);      // page = HANDOVER_ADDR (or a test buffer of 4096 bytes)
bool handover_menu_take(void *page);         // true when the marker was there; clears it either way

// T366 D4: the "start this core again" request in the same two words. A core application fills the page with its own .cor and a config (handover_fill,
// handover_set_config) and writes this marker instead of the menu's just before its IPROG to the host; the host takes it at the start of its decision and starts that
// .cor with that config, as a start from its menu. Only for a host that says it knows the request (the start file's "restart=1"): an older one would read no marker at
// all and start its default.
#define HANDOVER_START_MAGIC 0x54525453u     // "STRT", little endian
void handover_restart_request(void *page, const char *cor_path, const char *core_name, const char *core_id, const char *config);
bool handover_restart_take(void *page, char *cor, int corlen, char *name, int namelen, char *config, int cfglen);   // true when a request with a valid page was there; clears the marker

// #519: the board's access token that a core made (its person allowed the first browser at the board) while the host's settings lie in the flash, which a core does not write. It goes to the host in
// the same page when the core leaves, outside struct Handover and its sums; the host takes it at its start and stores it when it has none. Magic, 32 characters, a check word.
#define HANDOVER_TOKEN_OFFSET 0xFC0u
#define HANDOVER_TOKEN_MAGIC  0x4E4B4F54u    // "TOKN", little endian
#define HANDOVER_TOKEN_LEN    32
void handover_token_put(void *page, const char *token);          // token: HANDOVER_TOKEN_LEN characters of lower case hex
bool handover_token_text_ok(const char *text, int n);             // what a token file holds is a token: 32 characters of lower case hex, then nothing but line ends
bool handover_token_take(void *page, char out[HANDOVER_TOKEN_LEN + 1]);   // true when a whole one was there; the place is wiped either way
inline const char *&handover_leave_token(void) { static const char *t = 0; return t; }      // the token to give the host when this application leaves; null: none (one object for the whole app)

// Fills *h completely (the page is wiped first); strings are cut to their fields, never left unterminated.
void handover_fill(Handover *h, const char *path, const char *core_name, const char *core_version, uint32_t host_key,
                   uint32_t video = 0, const char *core_id = 0);

// The core's id the block carries, or "" when there is none or the bytes do not belong to this block (noise, or left behind by another
// start): never a wrong id, the name decides then. Call on a block handover_valid() accepted.
const char *handover_core_id(const Handover *h);

// T191: puts the host's local time (calendar year) into a filled block; handover_time() gives it back, false when the block carries none, the
// check does not hold (noise, a block of an older host) or the date is no plausible one (year 2020..2099).
void handover_set_time(Handover *h, int year, int mon, int day, int hour, int min, int sec);
bool handover_time(const Handover *h, int *year, int *mon, int *day, int *hour, int *min, int *sec);

// T198 D7: puts the config's name into a filled block (after handover_fill); a name that is empty or longer than HANDOVER_CONFIG_MAX leaves the block without one
// and returns false. handover_config() gives it back, "" when the block carries none, the check does not hold (noise, a block of an older host) or the bytes are not a
// terminated name: never a wrong name, the core then starts plain.
bool handover_set_config(Handover *h, const char *name);
// T221: the host gateware SemVer into a filled block / out of it ("" when the block carries none or the check does not hold)
bool handover_set_host_version(Handover *h, const char *version);
const char *handover_host_version(const Handover *h);
const char *handover_config(const Handover *h);

// T224 D2: asks for the safe graphics start (handover_safe() gives it back; false for a block that carries none, whose check does not hold, or that was never asked).
void handover_set_safe(Handover *h, bool on);
bool handover_safe(const Handover *h);

// T287 D3: the host's "Joystick in menus" setting (handover_joymenu() gives it back; false = Off for a block that carries none, whose check does not hold, or that was set Off).
void handover_set_joymenu(Handover *h, bool on);
bool handover_joymenu(const Handover *h);
// T287 D4, P6: whether the core application's menu keys ignore the joystick ports: when the F8 setting is Off, or while a diag test with menu_input = "keyboard" runs
// (`test_allows`: false while it runs, true otherwise).
static inline bool joymenu_keyboard_only(bool f8_on, bool test_allows) { return !(f8_on && test_allows); }

// T223 D4: a large core is started as full firmware and the hand-over page may not survive its bitstream change, so the host also writes a small text file on the
// medium of the .cor ("<medium>/trx64-start.txt", the SD card for the usual place) just before the jump. It carries the .cor path, the config and the safe flag; the core application
// reads it once at its start and deletes it. Line 1 "TRXSTART1", then "cor=<path>", "config=<name>", "safe=0|1", and (T287) "joymenu=0|1", and (T366) "restart=1" from a host that takes handover_restart_request, with
// "again=0|1": 1 when this start is the answer to such a request (the media that were in stay in, mediamounts.cc) - a reader that does not know a line skips it.
#define STARTFILE_NAME "trx64-start.txt"
#define STARTFILE_MAX  (HANDOVER_PATH_MAX + 96)
bool startfile_path(const char *cor_path, char *out, int outlen);                 // "/SD/cores/x.cor" or "/SD/MultiCore/cores/x.cor" -> "/SD/trx64-start.txt" (the root of the medium); false for a path with no medium
int startfile_format(char *out, int outlen, const char *cor_path, const char *config, bool safe, bool joymenu = false, bool restart = false, int again = -1);   // again < 0: no such line   // the text; its length, 0 when it does not fit
// False for text that is not this file (other first line, no cor=, a config over HANDOVER_CONFIG_MAX characters).
bool startfile_parse(const char *text, int len, char *cor, int corlen, char *config, int cfglen, bool *safe, bool *joymenu = 0, bool *restart = 0, int *again = 0);   // *again: 0 or 1, -1 when the host said nothing

// True when magic, version and sum agree and the path is terminated. DDR2 holds noise after a power-up and the previous
// core's block after a JTAG start: this tells noise from a block, not a fresh block from a stale one.
bool handover_valid(const Handover *h);

// "<dir>/<name>.cor" -> "<dir>/<name>.cfg" (T93 S6: the settings follow the bundle, never a fixed place). False when
// the path does not end in .cor (any case) or does not fit.
bool handover_cfg_path(const char *cor_path, char *out, int outlen);

#endif
