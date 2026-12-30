// CoreIo on the real core window (T93 D5). Board code.
#ifndef COREAPP_HW_H
#define COREAPP_HW_H

#include "io.h"
#include "board.h"

CoreIo *hw_io(void);


// The reads the board profile is made of (board.h); board_detect() takes it.
BoardProbe *hw_board_probe(void);

// The four ID bytes at the core window, read before anything else is known about the core.
void hw_read_id(uint8_t id[4]);

// A request to the ESP32 control module (rpc_calls.h: power off 0x0F, reboot 0x13, power-on mode 0x16/0x17, wake on Wi-Fi 0x18, Wi-Fi ...): the answer's bytes
// (header included) in reply, their number returned; 0 when no answer was asked for (timeout_ms 0), -1 none came in time, below that no link. Board code.
int hw_esp32_rpc(uint8_t cmd, const uint8_t *args, int nargs, uint8_t *reply, int maxreply, int timeout_ms);

// The host's menu button (ITU button 1), true once per press.
bool hw_menu_button_pressed(void);

// Must run once before the button is polled, and only from a task: it brings the ESP32 link up the way Gideon's
// application does (his DmaUART and its interrupt), which is what makes the rocker's events reach the host at all.
// It then proves the path to itself over the UART's loopback and prints the result (hw.cc, spec 5.13).
void hw_led_chain_on(void);
void hw_rocker_init(void);

// T93 D13: reloads the FPGA from the flash at address 0 through the ICAP (IPROG with WBSTAR 0), the end state of a power cycle: the host
// app's boot menu comes back. Does not return on success; false and a reason when the bitstream has no ICAP loader. The sequence
// is the standard 7-series one (UG470); the IPROG return is an open item of T79 and has not run on a board.
bool hw_return_to_host(char *msg, int n);
bool hw_restart_core(const char *cor_path, const char *core_name, const char *core_id, const char *config, char *msg, int n);   // T366 D4: the same way, with the request to start this core again with a config

// The rocker's link to the ESP32 stands still (its UART driver and interrupt are off): before the application is left for other firmware.
void hw_rocker_quiesce(void);

// The receive DMAs stand still: RMII's receiver off, the ESP32 uart_dma's armed receive address dropped (flowctrl bit 7, soft_reset). Called with the
// interrupts off as the last step before a jump into other firmware that this one has copied over its own heap: a frame received after it would land there.
void hw_net_rx_stop(void);

// "Joystick Input" (baseset.h): the host keyboard driver's joystick port (0: port 2, 1: port 1) and WASD mapping, in its registers and in the two globals the driver writes back
// into them when the menu closes (keyboard_c64.cc).
void hw_keyboard_joystick(uint8_t port, uint8_t wasd);

#endif
