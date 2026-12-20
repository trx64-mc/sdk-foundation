// T305: the board's power cycle and power off, two operations of the base that every core has: the rows Power cycle and Power off of F8 System and their
// two hotkeys call them (menutree.cc FixedDef, hotkeys.cc). Each first asks the ESP32 control module CMD_IDENTIFY and waits for the answer (the command itself
// is sent without a wait, which says "sent" when no module is there): no answer, nothing is written back or sent and the answer says so. Then it writes the
// mounted media back (media_writeback, WB_WHY_POWER: a medium that cannot be written back keeps the board on, the reason is the answer) and sends the module its
// command without waiting for an answer (the power goes): reboot 0x13 for the power cycle, power off 0x0F. The commands are the ones of the board service
// (svc_board.h esp32_rpc, hw.cc hw_esp32_rpc).
// Pure: the request goes through the function the board attaches (run.cc); a build that attached none answers OPE_UNSUPPORTED. The wait for the answer happens
// inside the operation: the F8 rows say POWER_CHECKING on the status line first (their FixedDef `wait`, menutree.cc; the loop draws it before the operation runs).
#ifndef COREAPP_POWER_H
#define COREAPP_POWER_H

#include <stdint.h>
#include "ops.h"

#define POWER_OP_CYCLE "board.power_cycle"
#define POWER_OP_OFF "board.power_off"
#define POWER_ESP_REBOOT 0x13            // rpc_calls.h CMD_MACHINE_REBOOT
#define POWER_ESP_OFF 0x0F               // rpc_calls.h CMD_MACHINE_OFF
#define POWER_ESP_IDENTIFY 0x02          // rpc_calls.h CMD_IDENTIFY: asked first, so a board with no module answering sends nothing
#define POWER_IDENTIFY_MS 500            // as the host's wifi_detect waits (Gideon's wifi_cmd.cc: wifi_transmit(buf, 500))
#define POWER_IDENTIFY_MIN 9             // rpc_identify_resp: 8 bytes of header (4), major (2) and minor (2), then the first byte of the name
#define POWER_CHECKING "Checking the ESP32 control module..."

// hw_esp32_rpc's shape: 0 sent (timeout_ms 0: no answer is waited for), the bytes of the answer, below 0 not sent: -1 no answer in time, -2 bad arguments,
// -3 no free reply slot or send buffer (the link is busy)
typedef int (*PowerRpc)(uint8_t cmd, const uint8_t *args, int nargs, uint8_t *reply, int maxreply, int timeout_ms);
void power_attach(PowerRpc rpc);
void power_register(OpRegistry &r);

#endif
