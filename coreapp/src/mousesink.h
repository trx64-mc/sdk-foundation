// The mouse library (T104 5.2 `mouse_sink`, T104.1 5.6): the one way a USB mouse reaches a core, for every core that has a mouse. The USB
// driver (usb_hid.cc, one hook per report) calls mouse_sink_usb_report() with the pointer's motion and buttons; the core's descriptor names
// the backend (MouseSinkSpec::kind) that turns them into what the machine has:
//   MOUSE_COUNTERS  deltas into the core's registers (Amiga): the input side calls mouse_sink_motion() from its own task, the poll calls
//                   mouse_sink_pace(), which writes at most one pair per interval. Seven numbers and a pacer: the deltas accumulate clamped
//                   to +-clamp, one pair per interval_ms is sent clamped to +-step with the rest kept, the buttons only when they changed,
//                   then DX, then DY (the write of DY sends the pair). Pure: CoreIo only; the accumulators are guarded by a critical
//                   section the board supplies.
//   MOUSE_POT1351   a 1351's position on the POT lines (C64): the library keeps the position and hands the buttons to the board's MousePots
//                   (joystick port 1). A record that names the core's POT registers (T269 D4: reg_dx POT_X1, reg_dy POT_Y1, reg_btn POT_MODE)
//                   gets them from the poll: mouse_sink_pace() asks the board's MousePotLines for the paced values and writes them, then
//                   POT_MODE while a USB mouse is plugged (b0 on, b1 port 2, b2 left button, b3 right button, T269 D10: the buttons go
//                   to the core in that byte, not to the host's joystick 1). A record that names none leaves the position to MousePots::position (the board's
//                   own pot lines).
// A core without a mouse record gets none: the report is taken and dropped, the application's UI never sees a mouse (keys only).
#ifndef COREAPP_MOUSESINK_H
#define COREAPP_MOUSESINK_H

#include "ctx.h"
#include "mouse_api.h"

// The mouse library (mousesink.cc, mouse_exports.cc: the table "mouse", mouse_api.h, which also holds the types MouseKind, MouseSinkSpec, MouseCrit and MousePots). The generic application reaches it
// through that table; the USB hooks are registered by the library itself (mouse_board.cc, its `init` entry in the TOML B).

// The critical section around the accumulators; the board sets it once (mouse_board.cc). Null: none (benches).
void mouse_sink_set_crit(MouseCrit *crit);

// The 1351 backend's board side (MousePots, mouse_api.h). Null: the 1351 backend writes nothing.
void mouse_sink_set_pots(MousePots *pots);

// T269 D4: the 1351 on the core's own POT registers. The board turns the position (x, y in counts) into the two pot values as the driver's port-1 output did
// (MousePotPacer: a 1351 steps the pot by two per count, and what a C64 driver reads once per frame never jumps back), at the CoreIo's millisecond clock; restart
// shows the position at once (a new core, a reloaded one). Returns true while a USB mouse is plugged. Called from the poll's side only (mouse_sink_pace).
class MousePotLines {
public:
    virtual ~MousePotLines() { }
    virtual bool lines(int16_t x, int16_t y, uint32_t now_ms, bool restart, uint8_t *pot_x, uint8_t *pot_y) = 0;
};
// The board sets it once (mouse_board.cc). Null: a 1351 on the core's registers writes nothing.
void mouse_sink_set_lines(MousePotLines *lines);

// The core's sink: made known once, when the engines are set up for the core. Until then motion is dropped.
void mouse_sink_configure(const MouseSinkSpec *spec);

// motion in pixels (the USB driver has applied the sensitivity and the acceleration it reads through u64_get_usb_hid_config_value, defined in baseset.cc), buttons b0 left, b1 right, b2 middle. Any task.
void mouse_sink_motion(int dx, int dy, uint8_t buttons);
// The USB driver's hook (usb_hid_set_mouse_sink): one call per mouse report, HID button order. Always true: the report is consumed, so the
// driver's own handling (port-1 output, cursor keys, menu navigation by mouse) does not run while this is registered.
bool mouse_sink_usb_report(int dx, int dy, uint8_t buttons);
// The poll's side: the counters' next pair, or the 1351's values on the core's POT registers. Returns true when it wrote a pair. A core whose service is its own
// (not the base's media.poll) calls it from that service.
bool mouse_sink_pace(CoreCtx *c);
// Forgets everything: a new core, a new test. (Not the scaling below: it is the person's setting, applied at the core's start. The application's own mouse settings, baseset.h, are kept there.)
void mouse_sink_reset();

// T190: the person's mouse sensitivity (1 .. 16, 8 = 1.0) and acceleration (0 Off, 1 Adaptive) of a core that declares the items itself (the Amiga cores), set by the operations
// mouse.sens / mouse.accel (the core's settings, applied at its start and on every change). The USB driver reads them through
// u64_get_usb_hid_config_value (baseset.cc, CFG_MOUSE_SENSITIVITY 0x5D / CFG_MOUSE_ACCELERATION 0x5E) and scales every report before the sink.
void mouse_sink_set_sensitivity(int value);
void mouse_sink_set_acceleration(int value);
void mouse_sink_set_enabled(int mode);              // T269 D10: operation mouse.mode: 0 the 1351 on port 1, 1 on port 2, 2 Off; not part of mouse_sink_reset (the person's setting, as the scaling)
// The value for the driver's key (0x5D, 0x5E); false: nobody has set it (every other core answers from the application's settings, baseset.h) or another key.
bool mouse_sink_scaling(int cfg_key, int *value);
// A new process: no value set (tests).
void mouse_sink_scaling_forget();

#endif
