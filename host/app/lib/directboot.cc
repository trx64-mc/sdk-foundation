#include "directboot.h"
#include "bootcfg.h"
#include <stdio.h>

bool directboot_cfg_absent(bool loaded, bool boot_cfg_exists, bool menu_cfg_exists) { return !loaded && !boot_cfg_exists && !menu_cfg_exists; }

DbReason directboot_decide(const DirectIn &in)
{
    // T297 D15: a core that asks for the menu ran, so the fast start that brought it up did not fail. An own large core comes back by an IPROG with DDR2 kept, so the boot
    // ROM still finds the marker it left before its jump (bootrom.c fast_start) and reads it as a fall-back; the core's request wins.
    if (in.fast_failed && !in.marker) {
        return DB_FASTFAIL;
    }
    if (!in.cfg_loaded) {
        // issue #69: a held key is a request for the menu even when boot.cfg could not be read in time; else the start is decided once it is read
        return in.key_cbm ? DB_KEY_CBM : in.key_fire ? DB_KEY_FIRE : in.cfg_absent ? DB_NOFILE : DB_NOCFG;
    }
    if (in.marker) {
        return DB_RETURN;
    }
    if (in.key_cbm) {
        return DB_KEY_CBM;
    }
    if (in.key_fire) {
        return DB_KEY_FIRE;
    }
    if (in.boot == BOOT_MENU) {
        return DB_OFF;
    }
    if (in.setup_due) {
        return DB_SETUP;                         // T294 D6: after an install the default is the old firmware's backup: the first start shows the menu and the wizard instead
    }
    if (in.n <= 0 || in.target < 0 || in.target >= in.n) {
        return in.boot == BOOT_LAST ? DB_NOLAST : DB_NODEFAULT;
    }
    switch (in.dstate) {
    case DD_OK: return in.ask ? DB_ASK : DB_START;
    case DD_MISSING: return DB_MISSING;
    case DD_CHANGED: return DB_CHANGED;
    default: return DB_REFUSED;
    }
}

bool directboot_patch_asks(const DbPatch &p) { return p.wanted && (p.resolved ? p.asks : !p.answers); }
bool directboot_patch_unused(const DbPatch &p) { return p.wanted && !p.resolved && p.answers; }
DbReason directboot_menu_start(bool key_cbm, bool key_fire) { return key_cbm ? DB_KEY_CBM : key_fire ? DB_KEY_FIRE : DB_START; }

bool directboot_setup_due(bool (*due)(void), bool (*mark)(void))
{
    return due && mark && due() && mark();
}

bool directboot_needs_file(const DirectIn &in)
{
    DirectIn t = in;
    t.dstate = DD_OK;
    DbReason r = directboot_decide(t);
    return r == DB_START || r == DB_ASK;
}

bool directboot_has_note(DbReason r)
{
    return r == DB_NOCFG || r == DB_NODEFAULT || r == DB_NOLAST || r == DB_MISSING || r == DB_CHANGED || r == DB_REFUSED || r == DB_FASTFAIL;
}

const char *directboot_text(DbReason r, int boot)
{
    bool last = boot == BOOT_LAST;
    switch (r) {
    case DB_RETURN: return "Menu requested by the core";
    case DB_KEY_CBM: return "Menu: C= was held";
    case DB_KEY_FIRE: return "Menu: fire on port 1 was held";
    case DB_OFF: return "Boot behaviour: Menu";
    case DB_NOCFG: return "boot.cfg could not be read - menu";
    case DB_NODEFAULT: return "No auto core is set";
    case DB_NOLAST: return "Last core: none yet or no longer in the menu";
    case DB_MISSING: return last ? "Last core: file missing" : "Auto core: file missing";
    case DB_CHANGED: return last ? "Last core: file changed (press R to check it)" : "Auto core: file changed (press R to check it)";
    case DB_REFUSED: return last ? "Last core: refused (see its badge)" : "Auto core: refused (see its badge)";
    case DB_ASK: return last ? "Last core: ESP32 question due, the menu asks it and starts the core" : "Auto core: ESP32 question due, the menu asks it and starts the core";
    case DB_FASTFAIL: return "Fast start failed - menu";
    case DB_SETUP: return "First start: the setup wizard";
    case DB_NOFILE: return "";
    default: return "";
    }
}

DbDefault directboot_look(const DbEnv &env, bool removable, uint32_t limit_ms, uint32_t grace_ms)
{
    DbDefault d = env.look(env.ctx);
    if (d != DD_MISSING || !removable) {
        return d;
    }
    uint32_t t0 = env.now(env.ctx);
    bool shown = false;
    bool listed = false;
    uint32_t t_listed = 0;
    while (d == DD_MISSING && !env.key_held(env.ctx)) {
        uint32_t t = env.now(env.ctx);
        if (t - t0 >= limit_ms) {
            break;
        }
        bool l = env.root_listed(env.ctx);
        if (l && !listed) {
            t_listed = t;
        }
        listed = l;
        if (listed && t - t_listed >= grace_ms) {
            break;                               // the medium is there and has been for a while: the file is really not
        }
        if (!shown && !listed) {
            env.waiting(env.ctx, true);
            shown = true;
        }
        env.sleep(env.ctx, DB_POLL_MS);
        d = env.look(env.ctx);
    }
    if (shown) {
        env.waiting(env.ctx, false);
    }
    return d;
}

StickWait &directboot_stick_wait(void)
{
    static StickWait w;
    return w;
}

bool stickwait_begin(StickWait &w, bool keeps, bool latched, bool down)
{
    w = StickWait();
    w.keeps = keeps;
    w.noted = latched || down;
    w.was_down = down;
    return down;
}

bool stickwait_tick(StickWait &w, bool latched, bool down, bool *pressed)
{
    if (pressed) {
        *pressed = down && !w.was_down;
    }
    w.was_down = down;
    w.noted = w.noted || latched || down;
    if (!w.noted) {
        return false;
    }
    if (!w.keeps) {
        return true;
    }
    if (down) {
        w.up = 0;
        return w.armed;
    }
    if (w.up < 2 && ++w.up == 2) {
        w.armed = true;
    }
    return false;
}

void stickwait_text(const StickWait &w, uint32_t s, char *out, int n)
{
    const char *keys = !w.keeps ? "C= or fire: go to the menu" : w.noted ? "Menu comes next. C= again: do not wait" : "C= or fire: menu, no auto start";
    snprintf(out, (size_t)n, "Waiting for the USB stick: %u s\n%s", (unsigned)s, keys);
}

void stickwait_log(const StickWait &w, char *out, int n)
{
    const char *end = w.end == STICK_FOUND ? "stick" : w.end == STICK_KEY ? "key" : "limit";
    snprintf(out, (size_t)n, "wait for the settings stick: %u ms, menu key %s, ended by %s", (unsigned)w.ms, w.noted ? "noted" : "not seen", end);
}
