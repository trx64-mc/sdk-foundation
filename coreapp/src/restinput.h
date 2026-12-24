// T268 B3 (TRX64-Ultimate U24 rows 4 and 5): POST and GET /v1/machine:input as trx64g's, derived from the fork's api/route_input.cc (GPL-3.0, PROVENANCE.md).
// The batch is parsed and checked whole by input_api.h (vendor/gideon/software/api, taken unchanged) before any event is applied; then the events go in order to
// the REST sources the base links already: the key matrix of Keyboard_USB (restQueueTap, restPressMatrix, restReleaseMatrix: taps queued, 2 ticks of 20 ms down
// and 1 up, press and release persistent), JoystickOutput's REST lines (setRestPortNPersistent, armRestPortNOverlay) and the virtual USB mouse
// (UsbHidDriver::restMouse, its reports paced from the queue of rest_mouse_queue.h). While the menu is open a keyboard event drives the menu
// (route_input_menu.h: the keys the menu reads, with repeat), as trx64g's does; joystick and mouse events still go to the lines.
// The answer is trx64g's state: {"keyboard":{"inputs":[..]},"joysticks":[{"port":1,"inputs":[..]},{"port":2,..}],"mouse":{"attached":..,"inputs":[..],"pending":n},"errors":[]}.
#ifndef COREAPP_RESTINPUT_H
#define COREAPP_RESTINPUT_H

#include <stdint.h>

// The block ultimate_rest's (restinput_http.cc, T354 D16; the kernel's restinput.cc has the rest of this header).
// The body of a POST (its Content-Type `ctype`) or a GET (post false, no body): the answer's JSON into out[0..cap), its length (-1: does not fit), the status in *status
// (200; 400 a bad batch, "events[i]: ..." naming the first bad event, nothing applied; 429 the mouse queue has no room for the batch; 500 no memory).
// menu_open: the base's menu is on the screen (CoreCtx::menu_open).
typedef int (*RestInputFn)(bool post, const char *ctype, const char *body, int len, bool menu_open, char *out, int cap, int *status);
// The block ultimate_rest's table binds restinput_serve into its route (restx.cc); a unit that does not link this file leaves the route as the unit set it.
void restx_bind(RestInputFn *into);
int restinput_serve(bool post, const char *ctype, const char *body, int len, bool menu_open, char *out, int cap, int *status);

// Every REST key, joystick line and mouse button let go, the pending mouse reports dropped (release_all of a batch; a successful machine.warm_reset or machine.cold_reset operation, boot.cc, T354 D16: every way of a reset, the REST
// routes included, as trx64g's route_machine.cc). Nothing to do before the first request or the first call of a library below; what a library holds is in the same sources and goes too.
void restinput_release_all(void);

// T333 (base 4.4, svc_io.h): a library's keys and joystick lines, on the sources a batch drives and under its mutex; libboard.cc forwards the members of SvcIo here.
// REST and libraries share the sources: what one presses, the other's release lets go of, and the taps of both run in one queue in the order of the calls.
// Every call points the USB keyboard at the matrix as the first request does and marks the path used (restinput_release_all). Any task but an interrupt and
// the timer service task: a call waits for the mutex while a batch waits for room in the tap queue. The keys do not look at the menu: they go to the matrix
// also while it is open (a batch's keys go to the menu then).
// m: the key matrix, byte = the column line the scan drives, bit = the row (keys_read's layout; input_api.h's row = byte, col = bit); null in a tap: no key.
// A tap: down `hold` ticks of the keyboard's 20 ms timer, then up `gap` ticks before the next queued tap; 0 takes a batch's (2 and 1). false: the queue is full,
// nothing queued (a batch waits instead).
bool restinput_keys_tap(const uint8_t m[8], bool restore, uint8_t hold, uint8_t gap);
void restinput_keys_press(const uint8_t m[8]);           // held until released, as a batch's press
void restinput_keys_release(const uint8_t m[8]);         // a tap in flight of the same key runs out, as a batch's release
void restinput_keys_release_all(void);                    // every key, queued tap and RESTORE; the joystick lines stay
// port 1 or 2; pressed bits 0-4 = up, down, left, right, fire (1 = pressed): the port's five lines become exactly these, a tap in flight on a line let go ends
// with it; fire2 and fire3 stay as they are. 0 lets go of the port. Any other port: nothing.
void restinput_joy_set(int port, uint8_t pressed);
void restinput_joy_release_all(void);                     // both ports' lines, all seven; the keys stay
// What the sources hold now, taps in flight included (the state a GET answers, without the menu's keys): the matrix, RESTORE, and per port the pressed
// lines (bits 0-6 = up, down, left, right, fire, fire2, fire3). Null pointers are skipped. false: the mutex could not be made, nothing written.
bool restinput_held(uint8_t m[8], bool *restore, uint8_t joy[2]);

// The virtual mouse: the board's is UsbHidDriver::restMouse (restinput.cc); a bench sets its own. Null members: no mouse (its events are taken, nothing moves).
struct RestInputMouse {
    bool (*attached)(void);
    void (*attach)(void);
    void (*detach)(void);
    void (*report)(uint8_t buttons, int dx, int dy, int wheel, int pan);
    uint8_t (*buttons)(void);
};
void restinput_set_mouse(const RestInputMouse *m);

// The 20 ms work the board's timers do (the menu's key repeat, the mouse reports that are due), for a bench that has no timers: `elapsed` ticks since the last report.
void restinput_tick(int elapsed);
int restinput_mouse_pending(void);

#endif
