// T268 B3: POST and GET /v1/machine:input (restinput.h). Derived from TRX64-Ultimate's fork of the Ultimate firmware, software/api/route_input.cc (GPL-3.0,
// PROVENANCE.md): the apply of a checked batch, the menu path, the mouse queue's pacing and the state answer; the HTTP side is rest.cc's. On the board the
// work runs under one mutex, the menu's key repeat and the mouse reports on 20 ms and 1 tick timers; a bench (no U64) calls restinput_tick instead.
// T333: a library's keys and joystick lines (restinput_keys_*, restinput_joy_*, restinput_held) go to the same sources under the same mutex.
#include "restinput.h"
#include "input_api.h"
#include "rest_mouse_queue.h"
#include "route_input_menu.h"
#include "keyboard_usb.h"
#include "joystick_output.h"
#include "json.h"
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#if U64
#include "FreeRTOS.h"
#include "semphr.h"
#include "timers.h"
#include "task.h"
#include "usb_hid.h"
#include "u2p.h"
#define RI_MS_PER_TICK portTICK_PERIOD_MS
#else
#define RI_MS_PER_TICK 1
#endif

namespace {

const int JOY_TAP_HOLD_TICKS = 1;                 // the joystick overlay's ticks (fork route_input.cc REST_JOYSTICK_TAP_HOLD_TICKS)
const uint8_t KEY_TAP_HOLD_TICKS = 2;             // a queued tap: 2 ticks of 20 ms down, then the queue's gap (REST_KEYBOARD_TAP_HOLD_QUEUE_TICKS)
const int MENU_MAX_PENDING_REPEAT_KEYS = 2;
const int MOUSE_TAP_HOLD_MS = 40;                 // two PAL frames: a program that reads the buttons once a frame sees a tap
const int MOUSE_REPORT_MS = 20;                   // no faster than a USB mouse is polled
const int MOUSE_IDLE_MS = 2 * INPUT_API_MAX_MOUSE_PATH_INTERVAL_MS;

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
TimerHandle_t s_menu_timer, s_mouse_timer;
TickType_t s_mouse_last;
volatile bool s_menu_open;                        // the last request's view of the menu, for the repeat timer

bool rm_attached(void) { UsbHidDriver *m = UsbHidDriver::restMouseIfBuilt(); return m && m->restMouseAttached(); }
void rm_attach(void) { UsbHidDriver *m = UsbHidDriver::restMouse(); if (m) m->restMouseAttach(); }
void rm_detach(void) { UsbHidDriver *m = UsbHidDriver::restMouseIfBuilt(); if (m && m->restMouseAttached()) m->restMouseDetach(); }
void rm_report(uint8_t b, int dx, int dy, int w, int p) { UsbHidDriver *m = UsbHidDriver::restMouseIfBuilt(); if (m) m->restMouseReport(b, dx, dy, w, p); }
uint8_t rm_buttons(void) { UsbHidDriver *m = UsbHidDriver::restMouseIfBuilt(); return m && m->restMouseAttached() ? m->restMouseButtons() : 0; }
const RestInputMouse s_board_mouse = { rm_attached, rm_attach, rm_detach, rm_report, rm_buttons };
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

#if U64
void menu_timer_cb(TimerHandle_t)
{
    if (!s_mutex || xSemaphoreTake(s_mutex, 0) != pdTRUE) {
        return;                                                   // the next tick does it
    }
    s_menu.sync(s_menu_open);
    if (s_menu_open) {
        menu_repeat();
    }
    xSemaphoreGive(s_mutex);
}

void mouse_timer_cb(TimerHandle_t t)
{
    if (!s_mutex || xSemaphoreTake(s_mutex, 0) != pdTRUE) {
        return;
    }
    TickType_t now = xTaskGetTickCount();
    bool sent;
    mouse_due((int)(now - s_mouse_last), &sent);
    if (sent) {
        s_mouse_last = now;
    }
    if (!s_mouse_queue.pending()) {
        xTimerStop(t, 0);
    }
    xSemaphoreGive(s_mutex);
}
#endif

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

void apply_mouse(const InputParsedEvent &e)
{
    if (!s_mouse || !s_mouse->attach) {
        return;
    }
#if U64
    if (!s_mouse_timer) {
        s_mouse_timer = xTimerCreate("RestMouse", 1, pdTRUE, NULL, mouse_timer_cb);
        if (!s_mouse_timer) {
            return;
        }
    }
#endif
    if (!s_mouse->attached()) {
        s_mouse->attach();
        s_mouse_queue.clear(0);
    }
#if U64
    TickType_t now = xTaskGetTickCount();
    if ((TickType_t)(now - s_mouse_last) > (TickType_t)ms_ticks(MOUSE_IDLE_MS)) {   // an idle queue's first report goes at once, unless one went less than 20 ms ago
        s_mouse_last = now - ms_ticks(MOUSE_IDLE_MS);
    }
#else
    if (!s_mouse_queue.pending() && s_mouse_since > (uint32_t)ms_ticks(MOUSE_IDLE_MS)) {
        s_mouse_since = ms_ticks(MOUSE_IDLE_MS);
    }
#endif
    s_mouse_queue.append(e, ms_ticks(MOUSE_TAP_HOLD_MS), RI_MS_PER_TICK);
#if U64
    xTimerStart(s_mouse_timer, 0);
#endif
}

void apply_joystick(const InputParsedEvent &e)
{
    JoystickOutput &j = JoystickOutput::instance();
    uint8_t p1, p2, hold[INPUT_API_MAX_JOYSTICK_INPUTS] = { 0, 0, 0, 0, 0, 0, 0 };
    j.restPersistentSnapshot(p1, p2);
    uint8_t lines = e.port == 1 ? p1 : p2;
    switch (e.transition) {
    case INPUT_PARSED_PRESS:
        lines &= ~e.joystick_mask;
        e.port == 1 ? j.setRestPort1Persistent(lines) : j.setRestPort2Persistent(lines);
        break;
    case INPUT_PARSED_RELEASE:
        lines |= e.joystick_mask;
        if (e.port == 1) {
            j.setRestPort1Persistent(lines);
            j.cancelRestPort1Overlay(e.joystick_mask);                 // an in-flight tap cannot mask the release
        } else {
            j.setRestPort2Persistent(lines);
            j.cancelRestPort2Overlay(e.joystick_mask);
        }
        break;
    case INPUT_PARSED_TAP:
        for (int i = 0; i < INPUT_API_MAX_JOYSTICK_INPUTS; i++) {
            if (e.joystick_mask & (1 << i)) {
                hold[i] = JOY_TAP_HOLD_TICKS;
            }
        }
        lines = ((1 << INPUT_API_MAX_JOYSTICK_INPUTS) - 1) & ~e.joystick_mask;
        e.port == 1 ? j.armRestPort1Overlay(lines, hold) : j.armRestPort2Overlay(lines, hold);
        break;
    }
}

void event_matrix(const InputParsedEvent &e, uint8_t m[8], bool *restore)
{
    const InputKeyboardMapEntry *map = input_api_keyboard_map();
    memset(m, 0, 8);
    if (restore) {
        *restore = false;
    }
    for (int i = 0; i < e.keyboard_count; i++) {
        const InputKeyboardMapEntry &k = map[e.keyboard_index[i]];
        if (k.restore) {
            if (restore) {
                *restore = true;
            }
        } else {
            m[k.row] |= (uint8_t)(1 << k.col);
        }
    }
}

void apply_keyboard_menu(const InputParsedEvent &e)
{
    uint8_t keys[INPUT_API_MAX_KEYBOARD_INPUTS], rel[INPUT_API_MAX_KEYBOARD_INPUTS];
    int nrel = s_menu.collectReleaseKeys(e, rel, INPUT_API_MAX_KEYBOARD_INPUTS);
    int n = s_menu.applyKeyboardEvent(e, keys, INPUT_API_MAX_KEYBOARD_INPUTS, system_usb_keyboard.initialRepeatDelay());
    for (int i = 0; i < nrel; i++) {
        system_usb_keyboard.remove_injected_key(rel[i]);
    }
    for (int i = 0; i < n; i++) {
        system_usb_keyboard.push_head(keys[i]);
    }
}

// The keys a tap held, for the answer: the tap is over before the state is read, trx64g names them anyway
struct TapKeys {
    uint8_t m[8];
    bool restore;
};

void apply_keyboard(const InputParsedEvent &e, bool menu, TapKeys *taps)
{
    uint8_t m[8], setup[8] = { 0, 0, 0, 0, 0, 0, 0, 0 };
    bool restore;
    event_matrix(e, m, &restore);
    if (e.transition == INPUT_PARSED_TAP) {
        if (menu) {
            apply_keyboard_menu(e);
        } else {
            while (!system_usb_keyboard.restQueueTap(m, setup, restore, KEY_TAP_HOLD_TICKS)) {   // the queue is full: its timer makes room
#if U64
                vTaskDelay(1);
#else
                system_usb_keyboard.tickRestOverlays();
#endif
            }
        }
        for (int r = 0; r < 8; r++) {
            taps->m[r] |= m[r];
        }
        taps->restore = taps->restore || restore;
        return;
    }
    if (e.transition == INPUT_PARSED_RELEASE) {
        system_usb_keyboard.restReleaseMatrix(m);                         // a release is cleanup: the live matrix lets go also when the menu takes the event
    }
    if (menu) {
        apply_keyboard_menu(e);
    } else if (e.transition == INPUT_PARSED_PRESS) {
        system_usb_keyboard.restPressMatrix(m);
    }
}

void apply_batch(const InputParsedEvent *ev, int n, bool menu, TapKeys *taps)
{
    for (int i = 0; i < n; i++) {
        switch (ev[i].kind) {
        case INPUT_PARSED_KEYBOARD:
            apply_keyboard(ev[i], menu, taps);
            break;
        case INPUT_PARSED_JOYSTICK:
            apply_joystick(ev[i]);
            break;
        case INPUT_PARSED_MOUSE_BUTTONS:
        case INPUT_PARSED_MOUSE_MOVE:
        case INPUT_PARSED_MOUSE_WHEEL:
        case INPUT_PARSED_MOUSE_PATH:
            apply_mouse(ev[i]);
            break;
        case INPUT_PARSED_RELEASE_ALL:
            s_menu.clear();
            memset(taps, 0, sizeof(*taps));
            release_keys();
            release_joysticks();
            release_mouse();
            break;
        }
    }
}

// ---- the answer ----------------------------------------------------------------------------------------------------------------------
struct Out {
    char *b;
    int cap, p;
    bool ok;
    void put(const char *fmt, ...)
    {
        if (!ok) {
            return;
        }
        va_list ap;
        va_start(ap, fmt);
        int n = vsnprintf(b + p, cap - p, fmt, ap);
        va_end(ap);
        if (n < 0 || n >= cap - p) {
            ok = false;
            return;
        }
        p += n;
    }
    void name(bool *first, const char *s)
    {
        put("%s\"%s\"", *first ? "" : ",", s);                       // the names of input_api.h's tables need no escape
        *first = false;
    }
};

void joy_names(Out &o, uint8_t active_low)
{
    const InputJoystickMapEntry *map = input_api_joystick_map();
    bool first = true;
    o.put("[");
    for (int i = 0; i < input_api_joystick_map_count(); i++) {
        if (!(active_low & (1 << map[i].bit))) {
            o.name(&first, map[i].name);
        }
    }
    o.put("]");
}

void state(Out &o, bool menu, const TapKeys *taps)
{
    uint8_t m[8], mm[8], j1, j2;
    bool restore;
    s_menu.sync(menu);
    system_usb_keyboard.restSnapshot(m, restore);
    JoystickOutput::instance().snapshot(j1, j2);
    s_menu.snapshot(mm);
    if (taps) {
        for (int r = 0; r < 8; r++) {
            m[r] |= taps->m[r];
        }
        restore = restore || taps->restore;
    }
    const InputKeyboardMapEntry *map = input_api_keyboard_map();
    bool first = true;
    o.put("{\"keyboard\":{\"inputs\":[");
    for (int i = 0; i < input_api_keyboard_map_count(); i++) {
        const InputKeyboardMapEntry &k = map[i];
        if (k.restore ? restore : ((m[k.row] | mm[k.row]) & (1 << k.col)) != 0) {
            o.name(&first, k.name);
        }
    }
    o.put("]},\"joysticks\":[{\"port\":1,\"inputs\":");
    joy_names(o, j1);
    o.put("},{\"port\":2,\"inputs\":");
    joy_names(o, j2);
    bool att = s_mouse && s_mouse->attached && s_mouse->attached();
    uint8_t buttons = att && s_mouse->buttons ? s_mouse->buttons() : 0;
    o.put("}],\"mouse\":{\"attached\":%s,\"inputs\":[", att ? "true" : "false");
    first = true;
    for (int i = 0; i < INPUT_API_MOUSE_BUTTON_MAP_COUNT; i++) {
        if (buttons & INPUT_API_MOUSE_BUTTON_MAP[i].mask) {
            o.name(&first, INPUT_API_MOUSE_BUTTON_MAP[i].name);
        }
    }
    o.put("],\"pending\":%d},\"errors\":[]}", s_mouse_queue.pending());
}

int refuse(char *out, int cap, int *status, int st, const char *fmt, ...)
{
    char msg[INPUT_API_ERROR_SIZE + 80];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);
    Out o = { out, cap, 0, true };
    o.put("{\"errors\":[\"");
    for (const char *s = msg; *s; s++) {                                     // the parser's words quote the client's text: escaped
        if (*s == '"' || *s == '\\') {
            o.put("\\%c", *s);
        } else if ((unsigned char)*s < 0x20) {
            o.put("\\u%04x", (unsigned char)*s);
        } else {
            o.put("%c", *s);
        }
    }
    o.put("\"]}");
    *status = st;
    return o.ok ? o.p : -1;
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

}   // namespace

void restinput_set_mouse(const RestInputMouse *m)
{
    s_mouse = m;
}

int restinput_serve(bool post, const char *ctype, const char *body, int len, bool menu_open, char *out, int cap, int *status)
{
#if U64
    if (!s_mouse) {
        s_mouse = &s_board_mouse;
    }
#endif
    if (post) {
        if (strncasecmp(ctype ? ctype : "", "application/json", 16) || (ctype[16] && ctype[16] != ';' && ctype[16] != ' ')) {
            return refuse(out, cap, status, 400, "Content type should be 'application/json'.");
        }
        if (!body || len <= 0) {
            return refuse(out, cap, status, 400, "Request body is required.");
        }
    }
    char *text = 0;
    JSON *obj = 0;
    if (post) {
        text = new char[len + 1];                                         // the parser writes into its text
        if (!text) {
            return refuse(out, cap, status, 500, "Could not allocate JSON buffer.");
        }
        memcpy(text, body, len);
        text[len] = 0;
        int tokens = convert_text_to_json_objects(text, len, INPUT_API_MAX_JSON_TOKENS, &obj);
        if (tokens < 0) {
            delete[] text;
            if (tokens == JSON_ALLOC_FAILED) {
                return refuse(out, cap, status, 500, "Could not allocate JSON buffer.");
            }
            if (tokens == JSON_TOO_MANY_VALUES) {
                return refuse(out, cap, status, 400, "The request has more than %d JSON values; send long mouse paths in several requests.", INPUT_API_MAX_JSON_TOKENS);
            }
            return refuse(out, cap, status, 400, "JSON could not be parsed. Error: %d", tokens);
        }
    }
    if (!lock()) {
        delete obj;
        delete[] text;
        return refuse(out, cap, status, 500, "Could not create REST input mutex.");
    }
#if U64
    s_menu_open = menu_open;
    if (!s_menu_timer) {
        s_menu_timer = xTimerCreate("RestMenu", ms_ticks(20), pdTRUE, NULL, menu_timer_cb);
        if (s_menu_timer) {
            xTimerStart(s_menu_timer, 0);
        }
    }
#endif
    int rc;
    if (post) {
        static InputParsedEvent events[INPUT_API_MAX_EVENTS];                // under the mutex: one batch at a time
        int n = 0, bad = -1, need = 0, room = 0;
        char err[INPUT_API_ERROR_SIZE];
        if (!input_api_validate_batch(obj, events, n, bad, err, sizeof(err))) {
            rc = bad >= 0 ? refuse(out, cap, status, 400, "events[%d]: %s", bad, err) : refuse(out, cap, status, 400, "%s", err);
        } else if (!RestMouseQueue::batchFits(events, n, s_mouse_queue.room(), need, room)) {
            rc = refuse(out, cap, status, 429, "The batch needs %d mouse reports and the queue has room for %d; wait for `mouse.pending` to fall.", need, room);
        } else {
            ensure_matrix();
            s_used = true;
            TapKeys taps;
            memset(&taps, 0, sizeof(taps));
            s_menu.sync(menu_open);
            apply_batch(events, n, menu_open, &taps);
            Out o = { out, cap, 0, true };
            state(o, menu_open, &taps);
            *status = 200;
            rc = o.ok ? o.p : -1;
        }
    } else {
        Out o = { out, cap, 0, true };
        state(o, menu_open, 0);
        *status = 200;
        rc = o.ok ? o.p : -1;
    }
    unlock();
    delete obj;
    delete[] text;
    return rc;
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
