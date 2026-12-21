// The board side of the gamepad library: what its `init` and `core` entries in the TOML B (pad_lib_init, pad_lib_core) do. Board code: it builds only for the RISC-V application (the native tests and
// the menu simulator stand without it).
#include "pad.h"
#include "board.h"
#include "desc.h"
#include "descrec.h"
#include "FreeRTOS.h"
#include "task.h"
#include "usb_hid.h"
#include "usb_xinput.h"

// The service's state is shared by the USB task and the poll task (pad.h): a critical section.
class BoardPadCrit : public MouseCrit {
public:
    void enter() { portENTER_CRITICAL(); }
    void leave() { portEXIT_CRITICAL(); }
};

static const UsbPadSink g_pad_sink = { pad_attach, pad_report, pad_detach };

// T156: a USB gamepad reaches the core through the pad service and nowhere else; a core without a pad record drops the reports.
void pad_lib_init(const BoardProfile &)
{
    static BoardPadCrit crit;
    pad_set_crit(&crit);
    usb_hid_set_pad_sink(&g_pad_sink);
    usb_xinput_set_sink(&g_pad_sink, true);            // the USB task enumerates from here on, long before the core is known (pad_lib_core)
}

// T196 D3, D4: an XInput pad is claimed only in a core that names the capability `pad` or whose record declares a pad ([pad], gate fix 4, T228 R10). The run calls this twice:
// before the bundle is read (rec null) and after it. The USB task enumerates what is plugged in between the two (the bundle waits for the stick), and a device a driver
// has refused is never offered again, so until the record is known a pad is claimed too; the second call decides for the pads that come later. A pad claimed in a core
// without a pad record moves nothing: its reports end in the pad service (MultiCore #427: a pad plugged in before the start was dead on the NES and SNES).
void pad_lib_core(CoreCtx *, const CoreDesc *d, const DescRecord *rec)
{
    static bool decided;
    usb_xinput_set_sink(&g_pad_sink, !decided || desc_has_capability(d, "pad") || (rec && rec->has_pad));
    decided = true;
}
