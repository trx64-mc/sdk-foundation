// The table "mouse": what the generic application asks of the USB mouse library (mousesink.cc) and the types a core's description uses to name a mouse. The generic code finds the table
// through libtab_export("mouse", 1) (libtab.h) and calls no function of the library; an app linked without the library has no table and no mouse: coreapp.cc registers a sink that drops every
// report, so the USB driver's own path (cursor keys, port 1, the menu) never runs (T321 S11), and the application's settings answer the driver (baseset.cc). Size first; within a major members are only appended. The header ships in the SDK (include/), so a library or a core's app can read the table.
#ifndef COREAPP_MOUSE_API_H
#define COREAPP_MOUSE_API_H

#include <stdint.h>

struct CoreCtx;

enum MouseKind : uint8_t { MOUSE_COUNTERS = 0, MOUSE_POT1351 = 1 };

struct MouseSinkSpec {
    uint16_t reg_dx, reg_dy, reg_btn;     // reg_dy: this write sends the pair (MOUSE_COUNTERS). MOUSE_POT1351 (T269): POT_X1, POT_Y1 and POT_MODE of the core, or all three 0: the board's own pot lines
    int16_t clamp;                        // 4000: the accumulator (MOUSE_COUNTERS only)
    int16_t step;                         // 127: one pair (MOUSE_COUNTERS only)
    uint8_t interval_ms;                  // 2: the shortest time between two writes
    MouseKind kind;                       // the backend
};

// The critical section around the accumulators (the input task and the poll task share them; each library sets its own: mouse_board.cc here, pad_board.cc for the pad service; both use portENTER_CRITICAL). The board sets it once; null: none (benches).
class MouseCrit {
public:
    virtual ~MouseCrit() { }
    virtual void enter() = 0;
    virtual void leave() = 0;
};

// The 1351 backend's board side: the POT lines and joystick port 1. x / y are the pointer position in counts (the board scales it to the
// pot value; a 1351 steps the pot by two per count); joy is the port-1 byte, active low (left 0x10, right 0x01, middle 0x02, 0x1F released).
// Called from the USB task. Null (benches, a board without pots): the 1351 backend writes nothing. position() is called only for a record that
// names no register (the board's own pot lines); a record that names the core's POT registers is paced through mousesink.h MousePotLines (T269).
class MousePots {
public:
    virtual ~MousePots() { }
    virtual void position(int16_t x, int16_t y) = 0;
    virtual void buttons(uint8_t joy) = 0;
};

#define MOUSE_API_NAME "mouse"

typedef struct MouseApi {
    uint32_t size;
    void (*configure)(const MouseSinkSpec *spec);      // the core's sink, made known once when the engines are set up for the core (null: no mouse). Until then motion is dropped
    void (*reset)(void);                               // forgets everything: a new core (not the scaling below, which is the person's setting)
    bool (*pace)(CoreCtx *c);                          // the poll's side: true when it wrote a pair
    void (*set_sensitivity)(int value);                // operation mouse.sens: 1 .. 16, 8 = 1.0
    void (*set_acceleration)(int value);               // operation mouse.accel: 0 Off, 1 Adaptive
    bool (*scaling)(int cfg_key, int *value);          // the value for the USB driver's key (0x5D, 0x5E) when a core declared it; false: nobody has set it, or another key
    void (*set_enabled)(int mode);                     // operation mouse.mode (T269 D10): 0 the 1351 on port 1 (the start state), 1 on port 2, 2 Off: the USB mouse does nothing in this core (the 1351 backend: POT_MODE 0, the buttons released)
} MouseApi;

#endif
