// The saves block, the board's part (T354 step 2; save_block.cc is the rest): the port of the write-back service - the tick counter, the critical section and the TRX block's interrupt, which the cartridge's flash reports its
// changes with - the start of the service (run.cc, through the table) and the task that writes a change when it is due. No global object with a constructor.
#include "libtab.h"
#include "writeback.h"
#include "libboard.h"
#include "ops_glue.h"
#include "service.h"
#include "FreeRTOS.h"
#include "task.h"
#include "trx_io.h"
#include <stdio.h>

namespace {
class HwWbPort : public WbPort {
public:
    uint32_t ticks_ms() { return (uint32_t)((uint64_t)xTaskGetTickCountFromISR() * 1000u / configTICK_RATE_HZ); }
    void enter() { portENTER_CRITICAL(); }
    void leave() { portEXIT_CRITICAL(); }
    void irq_attach(uint8_t causes, uint8_t (*handler)(uint8_t)) { trx_irq_attach(causes, handler); }
    void irq_enable(uint8_t causes, bool on) { trx_irq_enable(causes, on); }
};
}

void saves_attach(CoreCtx *c)
{
    static HwWbPort port;
    wb_attach(c, &port);                                     // T154: "Save Changed Cartridge", the interrupt of the cartridge's flash, the writes of the file
    if (lib_board_loader()) {
        lib_board_loader()->set_wb(wb_lib_svc());            // T239.3 D51: api->wb, the service for libraries (a library registers from the core's start hook on; before it: SVCWB_E_NOSERVICE)
    }
}

void saves_task(CoreCtx *c, OsPort *os, CoreLock *lock, bool ident_ok)
{
    static PollTask wb_task(os, lock, ops_of(c), c, "writeback.poll", WB_POLL_MS, false);
    if (!ident_ok) {
        printf("[core] the write-back task does not start: the bitstream is not this core's\n");
    } else if (!wb_task.start("Save cartridge", 0, 8 * configMINIMAL_STACK_SIZE)) {
        printf("[core] the write-back task did not start; a changed cartridge is written at the menu's open only\n");
    }
}
