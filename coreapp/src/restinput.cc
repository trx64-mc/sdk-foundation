// T268 B3: the sources of /v1/machine:input (restinput.h): the key matrix, the joystick lines, the menu's key repeat and the mouse queue's pacing. Derived from TRX64-Ultimate's fork of
// the Ultimate firmware, software/api/route_input.cc (GPL-3.0, PROVENANCE.md). On the board the work runs under one mutex; a bench (no U64) calls restinput_tick instead.
// T354 D16: the HTTP side (restinput_serve: the batch, the answer, the timers) is the block ultimate_rest's (restinput_http.cc); this file is the kernel's and is linked in every core, because a
// library's keys and joystick lines (T333) and the release of a reset go to the same sources.
// T333: a library's keys and joystick lines (restinput_keys_*, restinput_joy_*, restinput_held) go to the same sources under the same mutex.
#include "restinput.h"
#include "restinput_int.h"
#include "keyboard_usb.h"
#include "joystick_output.h"
#include <stdio.h>
#include <string.h>
#if U64
#include "timers.h"
#include "usb_hid.h"
#include "u2p.h"
#endif

namespace restin {

int ms_ticks(int ms)
{
    int t = ms / (int)RI_MS_PER_TICK;
    return t > 0 ? t : 1;
}

RouteInputMenuKeyboardState s_menu;
RestMouseQueue s_mouse_queue;
const RestInputMouse *s_mouse;
uint32_t s_mouse_since = 0x100000;                // ticks since the last report went out (the bench's clock; the board reads the tick count): long ago
bool s_used;                                      // a request has run: there is something to release

#if U64
SemaphoreHandle_t s_mutex;
#endif

bool lock(void)
{
#if U64
    if (!s_mutex) {
        taskENTER_CRITICAL();
        if (!s_mutex) {
            s_mutex = xSemaphoreCreateMutex();
        }
        taskEXIT_CRITICAL();
    }
    return s_mutex && xSemaphoreTake(s_mutex, portMAX_DELAY) == pdTRUE;
#else
    return true;
#endif
}

void unlock(void)
{
#if U64
    xSemaphoreGive(s_mutex);
#endif
}

// The base never pointed Keyboard_USB at the key matrix of the host (setMatrix had no caller: its REST matrix reached nothing). The first request does, with the
// USB keyboard's own forwarding left off (enableMatrix stays false): the matrix gets the REST keys only, MATRIX_KEYB bytes 0-7, 8 reset, 9 RESTORE, 10 freeze
// (host/ultimate_sys.vhd page 001, the address hw.cc's matrix_keys writes).
void ensure_matrix(void)
{
#if U64
    static bool set;
    if (!set) {
        system_usb_keyboard.setMatrix((volatile uint8_t *)(U2P_IO_BASE + 0x0300));
        set = true;
    }
#endif
}

void queue_menu_repeat_key(uint8_t key)
{
    int opposite = key == KEY_UP ? KEY_DOWN : key == KEY_DOWN ? KEY_UP : key == KEY_LEFT ? KEY_RIGHT : key == KEY_RIGHT ? KEY_LEFT : 0;
    if (opposite) {
        system_usb_keyboard.remove_injected_key(opposite);
    }
    if (system_usb_keyboard.count_injected_key(key) < MENU_MAX_PENDING_REPEAT_KEYS) {
        system_usb_keyboard.push_head(key);
    }
}

void menu_repeat(void)
{
    uint8_t keys[1];
    int n = s_menu.repeatTick(keys, 1, system_usb_keyboard.repeatSpeed());
    for (int i = 0; i < n; i++) {
        queue_menu_repeat_key(keys[i]);
    }
}

void mouse_due(int ticks_since_last, bool *sent)
{
    RestMouseReport rep;
    *sent = false;
    if (s_mouse && s_mouse->report && s_mouse_queue.takeDue(ticks_since_last, ms_ticks(MOUSE_REPORT_MS), rep)) {
        s_mouse->report(rep.buttons, rep.dx, rep.dy, rep.wheel, rep.pan);
        *sent = true;
    }
}


// T333 D7: the two halves of release_all: REST's release_all and a reset call both, a library one at a time (restinput_keys_release_all, restinput_joy_release_all)
void release_keys(void)
{
    system_usb_keyboard.restReleaseAll();
}

void release_joysticks(void)
{
    JoystickOutput::instance().releaseAllRest();
}

void release_mouse(void)
{
    s_mouse_queue.clear(0);
    if (s_mouse && s_mouse->attached && s_mouse->attached() && s_mouse->detach) {
        s_mouse->detach();
    }
}


// T333 D5: a library's call takes the batch's mutex, points the keyboard at the matrix as the first request does, and marks the path used, so that a reset's
// restinput_release_all lets go of what the library holds as well
bool lib_begin(void)
{
    if (!lock()) {
        return false;
    }
    ensure_matrix();
    s_used = true;
    return true;
}

}   // namespace restin

using namespace restin;

void restinput_set_mouse(const RestInputMouse *m)
{
    s_mouse = m;
}


void restinput_release_all(void)
{
    if (!s_used || !lock()) {
        return;
    }
    s_menu.clear();
    release_keys();
    release_joysticks();
    release_mouse();
    unlock();
}

// ---- T333: a library's keys and joystick lines (SvcIo, base 4.4; libboard.cc forwards the members here) ------------------------------------------------------
bool restinput_keys_tap(const uint8_t m[8], bool restore, uint8_t hold, uint8_t gap)
{
    static const uint8_t none[8] = { 0, 0, 0, 0, 0, 0, 0, 0 };
    if (!lib_begin()) {
        return false;
    }
    bool ok = system_usb_keyboard.restQueueTap(m ? m : none, none, restore, hold ? hold : KEY_TAP_HOLD_TICKS, gap ? gap : REST_TAP_GAP_TICKS);
    unlock();
    return ok;
}

void restinput_keys_press(const uint8_t m[8])
{
    if (!m || !lib_begin()) {
        return;
    }
    system_usb_keyboard.restPressMatrix(m);
    unlock();
}

void restinput_keys_release(const uint8_t m[8])
{
    if (!m || !lib_begin()) {
        return;
    }
    system_usb_keyboard.restReleaseMatrix(m);
    unlock();
}

void restinput_keys_release_all(void)
{
    if (!lib_begin()) {
        return;
    }
    release_keys();
    unlock();
}

void restinput_joy_set(int port, uint8_t pressed)
{
    if ((port != 1 && port != 2) || !lib_begin()) {
        return;
    }
    const uint8_t five = 0x1F;                                            // up, down, left, right, fire; fire2 and fire3 stay as they are
    JoystickOutput &j = JoystickOutput::instance();
    uint8_t p1, p2;
    j.restPersistentSnapshot(p1, p2);
    uint8_t letgo = (uint8_t)(~pressed & five);
    uint8_t lines = (uint8_t)(((port == 1 ? p1 : p2) & ~five) | letgo);  // the sources are active low
    if (port == 1) {
        j.setRestPort1Persistent(lines);
        j.cancelRestPort1Overlay(letgo);                                  // as REST's release: a tap in flight cannot hold a line let go
    } else {
        j.setRestPort2Persistent(lines);
        j.cancelRestPort2Overlay(letgo);
    }
    unlock();
}

void restinput_joy_release_all(void)
{
    if (!lib_begin()) {
        return;
    }
    release_joysticks();
    unlock();
}

bool restinput_held(uint8_t m[8], bool *restore, uint8_t joy[2])
{
    if (!lock()) {
        return false;
    }
    uint8_t mm[8], j1, j2;
    bool rs;
    system_usb_keyboard.restSnapshot(mm, rs);
    JoystickOutput::instance().snapshot(j1, j2);
    unlock();
    const uint8_t lines = (uint8_t)((1 << INPUT_API_MAX_JOYSTICK_INPUTS) - 1);
    if (m) {
        memcpy(m, mm, sizeof(mm));
    }
    if (restore) {
        *restore = rs;
    }
    if (joy) {
        joy[0] = (uint8_t)(~j1 & lines);
        joy[1] = (uint8_t)(~j2 & lines);
    }
    return true;
}

void restinput_tick(int elapsed)
{
    s_mouse_since += elapsed;
    menu_repeat();
    bool sent;
    mouse_due((int)s_mouse_since, &sent);
    if (sent) {
        s_mouse_since = 0;
    }
}

int restinput_mouse_pending(void)
{
    return s_mouse_queue.pending();
}
