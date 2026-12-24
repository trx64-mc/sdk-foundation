// What restinput.cc (the kernel: a library's keys and joystick lines, the release, the sources they share) and restinput_http.cc (the block ultimate_rest: the HTTP side of /v1/machine:input)
// both stand on (T354 D16). Not an interface of the SDK.
#ifndef COREAPP_RESTINPUT_INT_H
#define COREAPP_RESTINPUT_INT_H

#include "restinput.h"
#include "input_api.h"
#include "rest_mouse_queue.h"
#include "route_input_menu.h"
#if U64
#include "FreeRTOS.h"
#include "semphr.h"
#include "task.h"
#define RI_MS_PER_TICK portTICK_PERIOD_MS
#else
#define RI_MS_PER_TICK 1
#endif

namespace restin {

static const int JOY_TAP_HOLD_TICKS = 1;                 // the joystick overlay's ticks (fork route_input.cc REST_JOYSTICK_TAP_HOLD_TICKS)
static const uint8_t KEY_TAP_HOLD_TICKS = 2;             // a queued tap: 2 ticks of 20 ms down, then the queue's gap (REST_KEYBOARD_TAP_HOLD_QUEUE_TICKS)
static const int MENU_MAX_PENDING_REPEAT_KEYS = 2;
static const int MOUSE_TAP_HOLD_MS = 40;                 // two PAL frames: a program that reads the buttons once a frame sees a tap
static const int MOUSE_REPORT_MS = 20;                   // no faster than a USB mouse is polled
static const int MOUSE_IDLE_MS = 2 * INPUT_API_MAX_MOUSE_PATH_INTERVAL_MS;

int ms_ticks(int ms);

extern RouteInputMenuKeyboardState s_menu;
extern RestMouseQueue s_mouse_queue;
extern const RestInputMouse *s_mouse;
extern uint32_t s_mouse_since;
extern bool s_used;
#if U64
extern SemaphoreHandle_t s_mutex;
#endif

bool lock(void);
void unlock(void);
void ensure_matrix(void);
void menu_repeat(void);
void mouse_due(int ticks_since_last, bool *sent);
void release_keys(void);
void release_joysticks(void);
void release_mouse(void);

}   // namespace restin

#endif
