// SPDX-License-Identifier: GPL-3.0-or-later
// Stub of dev_msx_midi for the MSX core (docs/specs/msx-architecture.md 1.3, 2.2): same module name and ports as the instance at devices.sv:178
// (the original is not vendored: Q2: no MSX-MIDI cartridge), outputs at the value a device that is not enabled leaves on its bus.
// tx 1: the UART line idles high (see dev_YM2148).
module dev_msx_midi (
    cpu_bus_if.device_mp     cpu_bus,
    input  MSX::io_device_t  io_device[3],
    input                    uart_rx,
    input              [7:0] uart_rx_data,
    output             [7:0] data,
    output                   irq,
    output                   tx
);
    assign data = 8'hFF;
    assign irq  = 1'b0;
    assign tx   = 1'b1;
endmodule
