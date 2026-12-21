// SPDX-License-Identifier: GPL-3.0-or-later
// Stub of dev_YM2148 for the MSX core (docs/specs/msx-architecture.md 1.3, 2.2): same module name and ports as the instance at devices.sv:164
// (the original is not vendored: Q2: no YM2148 (MIDI of the turbo R)), outputs at the value a device that is not enabled leaves on its bus.
// tx 1: devices.sv `uart_tx = ym2148_tx & msx_midi_tx`, a UART line idles high.
module dev_YM2148 (
    cpu_bus_if.device_mp     cpu_bus,
    input  MSX::device_bus_t device_bus,
    clock_bus_if.base_mp     clock_bus,
    output                   irq,
    input  MSX::io_device_t  io_device[3],
    input              [7:0] uart_rx_data,
    input                    uart_rx,
    output             [7:0] data,
    output                   tx
);
    assign irq  = 1'b0;
    assign data = 8'hFF;
    assign tx   = 1'b1;
endmodule
