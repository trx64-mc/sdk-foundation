// SPDX-License-Identifier: GPL-3.0-or-later
// Stub of dev_systimer for the MSX core (docs/specs/msx-architecture.md 1.3, 2.2): same module name and ports as the instance at devices.sv:494
// (the original is not vendored: Q2: no turbo R system timer), outputs at the value a device that is not enabled leaves on its bus.
// 
module dev_systimer (
    cpu_bus_if.device_mp     cpu_bus,
    input  MSX::io_device_t  io_device[3],
    output             [7:0] data
);
    assign data = 8'hFF;
endmodule
