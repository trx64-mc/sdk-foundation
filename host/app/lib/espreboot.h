// T152 D11: the power cycle of the board, asked of the ESP32 control module. The same request as the core application's `u64.power_cycle`
// (TRX64-Ultimate's library u64cfg since T239.3 P2-6; hw.cc hw_esp32_rpc): rpc_header_t { command, thread, sequence } over the WiFi UART's SLIP link, command 0x13 MACHINE_REBOOT, no
// answer (the power goes). Before it the module is asked who it is (CMD_IDENTIFY 0x02): a module that does not answer is reported, not assumed.
// The board side is espreboot.cc; the render bench links its own.
#ifndef HOST_ESPREBOOT_H
#define HOST_ESPREBOOT_H

#include <stdint.h>

#define ESP_CMD_IDENTIFY       0x02
#define ESP_CMD_MACHINE_REBOOT 0x13

// true = the request was sent (the board is about to lose its power); false = it was not, *why says why (static text)
bool esp_power_cycle(const char **why);

// T305 D1: the same through CMD_MACHINE_OFF (Gideon's wifi_machine_off, the call of his U64 II updater): the board is switched off; same result as above
bool esp_power_off(const char **why);

// T271 D2: the version the module reports (CMD_IDENTIFY), the one a .txp is compared with; false: it did not answer
bool esp_module_version(uint16_t *major, uint16_t *minor);

#endif
