#include "mousesink.h"

namespace {

MouseCrit *crit;
const MouseSinkSpec *g_spec;
int acc_dx, acc_dy;
uint8_t btn, btn_sent;
MousePots *g_pots;
MousePotLines *g_lines;
int16_t pot_x, pot_y;
uint8_t pot_joy = 0x1F;
uint8_t vx_sent, vy_sent, mode_sent;          // what the core's POT_X1, POT_Y1 and POT_MODE hold (T269)
uint32_t last_ms;
bool first = true;
int g_sens = -1, g_acc = -1;                 // -1: not set
int g_mode = 0;                              // T269 D10 mouse.mode: 0 the 1351 on port 1, 1 on port 2, 2 Off (the USB mouse does nothing in this core)
uint8_t g_hid_btn;                           // the buttons of the last report (bit 0 left, bit 1 right), for POT_MODE b2 / b3 (pot_pace)

struct Guard {
    Guard() { if (crit) crit->enter(); }
    ~Guard() { if (crit) crit->leave(); }
};

int clampi(int v, int lim)
{
    return v > lim ? lim : (v < -lim ? -lim : v);
}

// T269 D4: a 1351 record that names the core's POT registers; one that names none uses the board's own pot lines (MousePots::position)
bool pot_regs(const MouseSinkSpec *m)
{
    return m->reg_dx || m->reg_dy || m->reg_btn;
}

// The 1351 on the core's POT registers: the board's pacer turns the position into the two values; they are written when they change or when the override
// turns on, then POT_MODE (reg_btn) while a USB mouse is plugged, 0 when none is: b0 on, b1 port 2, b2 left button, b3 right button (T269 D10: the core drives the
// mouse's port with the buttons and masks the joysticks there). Everything is written again after a reset.
bool pot_pace(CoreCtx *c, const MouseSinkSpec *m)
{
    if (!pot_regs(m) || !g_lines) {
        return false;
    }
    uint32_t now = c->io->now_ms();
    if (!first && now - last_ms < m->interval_ms) {
        return false;
    }
    int16_t x, y;
    uint8_t hb;
    {
        Guard g;
        x = pot_x;
        y = pot_y;
        hb = g_hid_btn;
    }
    uint8_t vx = 0xFF, vy = 0xFF;
    bool on = g_lines->lines(x, y, now, first, &vx, &vy) && g_mode != 2;
    bool wrote = false;
    if (!on) {
        Guard g;
        g_hid_btn = 0;                                // no mouse (unplugged, or Off): a button released meanwhile must not come back with the next plug
    }
    if (on && (first || !(mode_sent & 1) || vx != vx_sent || vy != vy_sent)) {
        c->io->wr(m->reg_dx, vx);
        c->io->wr(m->reg_dy, vy);
        vx_sent = vx;
        vy_sent = vy;
        wrote = true;
    }
    uint8_t mode = on ? (uint8_t)(1 | (g_mode == 1 ? 2 : 0) | ((hb & 1) ? 4 : 0) | ((hb & 2) ? 8 : 0)) : 0;
    if (first || mode != mode_sent) {
        c->io->wr(m->reg_btn, mode);                  // after the values: the generator never shows a stale pair
        mode_sent = mode;
    }
    last_ms = now;
    first = false;
    return wrote;
}

}

void mouse_sink_set_crit(MouseCrit *c)
{
    crit = c;
}

void mouse_sink_set_pots(MousePots *pots)
{
    g_pots = pots;
}

void mouse_sink_set_lines(MousePotLines *lines)
{
    g_lines = lines;
}

void mouse_sink_reset()
{
    pot_x = pot_y = 0;
    pot_joy = 0x1F;
    acc_dx = acc_dy = 0;
    btn = btn_sent = 0;
    vx_sent = vy_sent = mode_sent = 0;
    g_hid_btn = 0;
    last_ms = 0;
    first = true;
}

void mouse_sink_set_sensitivity(int value)
{
    g_sens = value < 1 ? 1 : (value > 16 ? 16 : value);
}

void mouse_sink_set_acceleration(int value)
{
    g_acc = value ? 1 : 0;
}

void mouse_sink_set_enabled(int mode)
{
    g_mode = mode < 0 ? 0 : (mode > 2 ? 2 : mode);
    if (g_mode == 2) {
        Guard g;
        g_hid_btn = 0;                                // a button held while the mouse is switched off is released (POT_MODE goes to 0 with the next pace)
    }
    if (g_mode == 2 && g_pots && pot_joy != 0x1F) {
        pot_joy = 0x1F;
        g_pots->buttons(pot_joy);                     // a button held while the mouse is switched off is released
    }
}

bool mouse_sink_scaling(int cfg_key, int *value)
{
    int v = cfg_key == 0x5D ? g_sens : (cfg_key == 0x5E ? g_acc : -1);
    if (v < 0) {
        return false;
    }
    *value = v;
    return true;
}

void mouse_sink_scaling_forget()
{
    g_sens = g_acc = -1;
}

void mouse_sink_configure(const MouseSinkSpec *spec)
{
    g_spec = spec;
}

void mouse_sink_motion(int dx, int dy, uint8_t buttons)
{
    if (!g_spec || g_mode == 2) {
        return;                                       // the core has no mouse sink, or the person switched the mouse off (mouse.mode)
    }
    if (g_spec->kind == MOUSE_POT1351) {
        // the driver's own rule (HidMouseInterpreter::applyRelativeMotion): X adds, Y subtracts; the position wraps
        {
            Guard g;                                  // the poll's side reads it for the core's POT registers (pot_pace)
            pot_x = (int16_t)(pot_x + dx);
            pot_y = (int16_t)(pot_y - dy);
        }
        if (pot_regs(g_spec)) {
            Guard g;
            g_hid_btn = buttons & 3;                  // the core drives the mouse's port with them (pot_pace: POT_MODE b2 / b3); the host's joystick 1 is not used
            return;
        }
        uint8_t joy = 0x1F;
        if (buttons & 1) joy &= ~0x10;
        if (buttons & 2) joy &= ~0x01;
        if (buttons & 4) joy &= ~0x02;
        if (g_pots) {
            if (!pot_regs(g_spec)) {
                g_pots->position(pot_x, pot_y);
            }
            if (joy != pot_joy) {
                g_pots->buttons(joy);
            }
            pot_joy = joy;
        }
        return;
    }
    Guard g;
    acc_dx = clampi(acc_dx + dx, g_spec->clamp);
    acc_dy = clampi(acc_dy + dy, g_spec->clamp);
    btn = buttons;
}

bool mouse_sink_usb_report(int dx, int dy, uint8_t buttons)
{
    mouse_sink_motion(dx, dy, buttons);
    return true;
}

bool mouse_sink_pace(CoreCtx *c)
{
    const MouseSinkSpec *m = c->desc->mouse;
    if (!m) {
        return false;
    }
    if (m->kind == MOUSE_POT1351) {
        return pot_pace(c, m);
    }
    uint32_t now = c->io->now_ms();
    if (!first && now - last_ms < m->interval_ms) {
        return false;
    }
    int dx, dy;
    uint8_t b;
    {
        Guard g;
        dx = clampi(acc_dx, m->step);
        dy = clampi(acc_dy, m->step);
        acc_dx -= dx;
        acc_dy -= dy;
        b = btn;
    }
    if (b != btn_sent) {
        c->io->wr(m->reg_btn, b);
        btn_sent = b;
    }
    if (dx || dy) {
        c->io->wr(m->reg_dx, (uint8_t)(int8_t)dx);
        c->io->wr(m->reg_dy, (uint8_t)(int8_t)dy);     // sends the pair
        last_ms = now;
        first = false;
        return true;
    }
    return false;
}
