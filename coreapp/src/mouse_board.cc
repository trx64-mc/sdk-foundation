// The board side of the USB mouse library (mousesink.cc): what the `init` entry of the library in the TOML B (mouse_lib_init) does once the board is known. Board code: it builds only for the RISC-V
// application (the native tests and the menu simulator stand without it).
#include "mousesink.h"
#include "board.h"
#include "FreeRTOS.h"
#include "task.h"
#include "usb_hid.h"
#include "joystick_output.h"
#include "mouse_pot_pacer.h"

extern "C" int usb_hid_get_active_mouse_interfaces(void);    // usb_hid.cc: the mice registered (USB and the REST mouse)

// The accumulators are shared by the input task and the poll task (mousesink.h): a critical section, as the reference's was.
class BoardMouseCrit : public MouseCrit {
public:
    void enter() { portENTER_CRITICAL(); }
    void leave() { portEXIT_CRITICAL(); }
};

// The 1351 backend's pots (mouse_api.h): the driver's own port-1 output, as it drove it before the library took the reports.
class BoardMousePots : public MousePots {
public:
    void position(int16_t x, int16_t y)
    {
        portENTER_CRITICAL();
        usb_hid_set_mouse1_position(x, y);
        portEXIT_CRITICAL();
        JoystickOutput::instance().paceMouse();
    }
    void buttons(uint8_t joy) { usb_hid_set_joy1_output(joy); }
};

// T269 D4: the 1351 on the core's own POT registers (mousesink.h MousePotLines). The pacing of the driver's port-1 output (MousePotPacer, as JoystickOutput::setMousePosition and
// tickMouse use it; a 1351 steps the pot by two per count, usb_hid.cc MOUSE_POT_COUNTS_PER_STEP), here on the poll's side only: the values change only when the library writes
// them, so any two writes a C64 driver can see between two of its reads are inside one pacing window. On while a mouse is registered (C64_MOUSE_EN_1's rule, usb_hid.cc).
class BoardMousePotLines : public MousePotLines {
    MousePotPacer pacer;
    bool shown;
public:
    BoardMousePotLines() : shown(false) { }
    bool lines(int16_t x, int16_t y, uint32_t now_ms, bool restart, uint8_t *pot_x, uint8_t *pot_y)
    {
        bool plugged = usb_hid_get_active_mouse_interfaces() > 0;
        int16_t px = (int16_t)(x * 2);
        int16_t py = (int16_t)(y * 2);
        uint16_t now = (uint16_t)now_ms;
        if (!plugged) {
            shown = false;
        } else if (restart || !shown) {
            pacer.reset(px, py, now);                 // shows the position at once and spends the window
            shown = true;
        } else {
            pacer.setTarget(px, py);
            pacer.advance(now);
        }
        *pot_x = pacer.potX();
        *pot_y = pacer.potY();
        return plugged;
    }
};

// The USB mouse reaches the core through the library and nowhere else (T104.1 5.6): while the hook is registered the driver's own handling of a mouse report (port-1 output, cursor keys,
// menu navigation) does not run, so our menus are keys only. A core without a mouse record takes the report and drops it.
void mouse_lib_init(const BoardProfile &)
{
    static BoardMouseCrit crit;
    static BoardMousePots pots;
    static BoardMousePotLines lines;
    mouse_sink_set_crit(&crit);
    mouse_sink_set_pots(&pots);
    mouse_sink_set_lines(&lines);
    usb_hid_set_mouse_sink(mouse_sink_usb_report);
}
