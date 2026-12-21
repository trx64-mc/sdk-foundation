// SPDX-License-Identifier: GPL-3.0-or-later
// Stub of dev_s1990 for the MSX core (docs/specs/msx-architecture.md 1.3, 2.2): same module name and ports as the instance at devices.sv:414
// (the original is not vendored: Q2: no turbo R (S1990)), outputs at the value a device that is not enabled leaves on its bus.
// r800 0 and dram 0: msx.sv:177,189 read them as 'Z80, ROM in its own slot'.
module dev_s1990 (
    cpu_bus_if.device_mp     cpu_bus,
    input  MSX::io_device_t  io_device[3],
    input                    firmware_sw,
    output             [7:0] data,
    output                   r800,
    output                   dram
);
    assign data = 8'hFF;
    assign r800 = 1'b0;
    assign dram = 1'b0;
endmodule
