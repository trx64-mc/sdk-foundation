// SPDX-License-Identifier: GPL-3.0-or-later
// Stub of dev_opm for the MSX core (docs/specs/msx-architecture.md 1.3, 2.2): same module name and ports as the instance at devices.sv:136
// (the original is not vendored: Q2: no OPM (YM2151)), outputs at the value a device that is not enabled leaves on its bus.
// Idle values read from the consumers: data FF (devices.sv `data` is the AND of all devices), irq 0 (OR into cpu_interrupt), sound 0 (sound_mix sums it).
module dev_opm (
    cpu_bus_if.device_mp     cpu_bus,
    input  MSX::device_bus_t device_bus,
    clock_bus_if.base_mp     clock_bus,
    input  MSX::io_device_t  io_device[3],
    output                   irq,
    output             [7:0] data,
    output MSX::sound_t      sound_L,
    output MSX::sound_t      sound_R
);
    assign irq     = 1'b0;
    assign data    = 8'hFF;
    assign sound_L = '0;
    assign sound_R = '0;
endmodule
