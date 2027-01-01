// T135 D1, T290 D8: the one decision the host application takes before it builds anything: start the core (the default, or the one started last) now, or show the menu and say why.
// Pure code (no hardware): the inputs are read by hostui.cc (boot.cfg, the return marker, the menu keys, a cheap look at the default's file)
// and tests/hostapp/test_directboot.cc runs the table.
#ifndef HOST_DIRECTBOOT_H
#define HOST_DIRECTBOOT_H

#include <stdint.h>
#include "bootcfg.h"

enum DbDefault {          // what the cheap look at the default entry found (hostui.cc probe_state)
    DD_OK,                // the file is there and is what boot.cfg stored (or boot.cfg stored no check: an installer-written entry)
    DD_MISSING,           // no such file (the medium may not be mounted yet: the caller waits before it asks the last time)
    DD_CHANGED,           // size, mtime or header differ from what boot.cfg stored
    DD_REFUSED            // not a package, a partial core of 0.3.x
};

struct DirectIn {
    bool cfg_loaded;      // boot.cfg and menu.cfg were read
    bool cfg_absent;      // not read, and there is no such file (a first start): not a fault, no note (Alex 2026-12-18, translated: "Yes, only the hint")
    int boot;             // T290 D8: boot.cfg boot= (BOOT_AUTO, BOOT_LAST, BOOT_MENU)
    int n;                // entries
    int target;           // T290 D8: the entry to start: the default for Auto, the one recorded last for Last (-1 = none)
    bool marker;          // a core asked for the menu (D3)
    bool key_cbm;         // C= held (D2)
    bool key_fire;        // fire on joystick port 1 held (D2)
    DbDefault dstate;     // the target's file; only read when everything before it says "start"
    bool fast_failed;     // T290 D9: the boot ROM's fast start failed at this power-on (legacy_fast_failed): the menu, no second try; T297 D15: the core's menu request (marker) wins
    bool ask;             // T271 D20: the default is a patch and its ESP32 question is due (read only together with dstate DD_OK)
    bool setup_due;       // T294 D6, D20: host.cfg says the setup wizard is due (a new installation) and the mark that ends it landed (directboot_setup_due)
};

enum DbReason {
    DB_START = 0,         // start the default now
    DB_RETURN,            // a core asked for the menu
    DB_KEY_CBM,
    DB_KEY_FIRE,
    DB_OFF,               // boot=menu: the menu
    DB_NOCFG,             // no boot.cfg could be read: the menu (which keeps trying to read it)
    DB_NODEFAULT,         // Auto: no entry is the default
    DB_NOLAST,            // T290 D8, Last: no core was recorded, or the recorded one is no entry of the menu any more
    DB_MISSING,
    DB_CHANGED,
    DB_REFUSED,
    DB_ASK,               // T271 D20: the default would start, but its ESP32 question is due: the menu comes up and starts it at once (Y starts, N stays)
    DB_FASTFAIL,          // T290 D9: the fast start of a large core failed (record refused or the bitstream did not come up): the menu, so the boot does not cycle the power again
    DB_SETUP,             // T294 D6: the first start: the menu with the setup wizard, no core (once: the mark is written before the decision, directboot_setup_due)
    DB_NOFILE             // no boot.cfg exists (a first start): the menu, which shows its empty-menu hint and no note; a boot.cfg that exists and cannot be read is DB_NOCFG
};

// Order of the rules: a failed fast start -> no boot.cfg (a held key still wins over it, issue #69) -> a return marker -> a held key -> boot=menu -> the first start (T294) -> no entry to start -> the entry's file. The first that applies wins.
DbReason directboot_decide(const DirectIn &in);

// T408 D1, D2: an auto config that is a patch. The menu comes up and asks (DB_ASK) only for a question that is due, or when the media that hold patches do not answer yet;
// a patch that is gone or does not fit while they answer is left out and the core starts directly.
struct DbPatch {
    bool wanted;          // the auto config names a patch
    bool resolved;        // it is there and fits the entry
    bool asks;            // its ESP32 question is due (read only when resolved)
    bool answers;         // the folder for patches and the SD card (the old /SD/patches) are there
};
bool directboot_patch_asks(const DbPatch &p);
bool directboot_patch_unused(const DbPatch &p);      // the start goes without it: said in the start log

// T408 D2: just before the menu starts the core by itself: DB_START, or the key that keeps the menu
DbReason directboot_menu_start(bool key_cbm, bool key_fire);

// One line for the menu's note and the console; "" for DB_START. boot (BOOT_AUTO, BOOT_LAST) words the notes of the file rules for the behaviour in force.
const char *directboot_text(DbReason r, int boot = BOOT_AUTO);

// True when a menu that comes up for this reason shows directboot_text as its note (the others are the person's own doing: a held key, boot behaviour Menu, a core's return; DB_ASK has its question).
bool directboot_has_note(DbReason r);

// T347 S6: DirectIn::cfg_absent - the menu was not read and NEITHER file is there (boot.cfg, and menu.cfg beside it). A menu.cfg that exists and cannot be read is no first start: the host waits for it and shows no empty menu (DB_NOCFG).
bool directboot_cfg_absent(bool loaded, bool boot_cfg_exists, bool menu_cfg_exists);

// True when the default's file has to be looked at at all: every rule before the file rule says "start".
bool directboot_needs_file(const DirectIn &in);

// T294 D6, review S1 and nit 7: DirectIn::setup_due - the wizard is due (`due`, hs_wizard_due) and the mark that ends it (`mark`, hs_wizard_mark, called only
// then) landed. A mark that did not land takes no first start: the boot behaviour decides, else the wizard would replace the auto core at every power-on.
// direct_phase and the render rig's start (hostui_test_init) take it from here; tests/hostapp/test_directboot.cc runs it over fakes.
bool directboot_setup_due(bool (*due)(void), bool (*mark)(void));

// T411 (#578): the wait for a settings stick at power-on (setloc_start_wait_ui), and C= or fire on port 1 during it: "the menu instead of the auto core", remembered by the
// menukeys latch and read by directboot_decide after the wait. With the settings on the stick (keeps) a held key does not end the wait: only a new press does, after the key was
// seen up for two looks in a row. With the settings in the flash the key costs nothing: the first press ends the wait.
enum StickEnd { STICK_NONE = 0, STICK_FOUND, STICK_KEY, STICK_LIMIT };     // STICK_NONE: there was no wait

struct StickWait {
    bool keeps;           // the settings lie on the stick
    bool noted;           // C= or fire was seen: the menu comes
    bool armed;           // up for two looks after the first press: the next press ends the wait
    bool was_down;        // the level of the look before (pressed says a new press)
    uint8_t up;           // looks in a row with the key up since noted
    uint32_t ms;          // how long the wait was (the caller's clock)
    StickEnd end;
};

StickWait &directboot_stick_wait(void);                                  // the one record of this start: StickWaitUi (hostapp.cc) fills it, hostui.cc writes it into the start log
// begin: the look before the first step (it only notes). True: a press (for the console).
bool stickwait_begin(StickWait &w, bool keeps, bool latched, bool down);
// One look per step of the wait. pressed (may be null): a new press began with this look. True: end the wait now.
bool stickwait_tick(StickWait &w, bool latched, bool down, bool *pressed);
void stickwait_text(const StickWait &w, uint32_t s, char *out, int n);   // the two rows of the countdown ('\n' between them), at most 40 columns each
void stickwait_log(const StickWait &w, char *out, int n);                // the start log's line

// Issue #14: the default's file on a removable medium (USB, SD) is looked at until it is there. A medium that is not mounted yet, or whose
// root was listed only a moment ago, is not "missing": the wait ends when the file shows up, a key is held, the medium has been listed for
// DB_GRACE_MS and the file is still absent (the answer is then DD_MISSING), or limit_ms ran out. All hardware comes in through DbEnv, so
// tests/hostapp/test_directboot.cc drives the very loop the host application runs with a fake clock and a fake medium.
#define DB_POLL_MS  50
#define DB_GRACE_MS 1500
#define DB_MEDIUM_WAIT_MS 30000     // the limit at power-on (hostui.cc BOOT_WAIT_MS; T304: the settings seesaw waits for the medium of the core that ran last up to it, cfgseesaw_board.cc)

struct DbEnv {
    uint32_t (*now)(void *ctx);                  // ms
    void (*sleep)(void *ctx, uint32_t ms);       // also samples the menu keys
    DbDefault (*look)(void *ctx);                // the cheap look at the default (hostui.cc direct_default_state)
    bool (*root_listed)(void *ctx);              // the default's medium (first path component) is in the root listing
    bool (*key_held)(void *ctx);                 // C= or fire (the direct boot); the settings seesaw's wait: RUN/STOP or ESC on the start panel, C= or fire in a direct start
    void (*waiting)(void *ctx, bool on);         // on: put "waiting for <medium>" up, off: back to the start line
    void *ctx;
};

DbDefault directboot_look(const DbEnv &env, bool removable, uint32_t limit_ms, uint32_t grace_ms);

#endif
