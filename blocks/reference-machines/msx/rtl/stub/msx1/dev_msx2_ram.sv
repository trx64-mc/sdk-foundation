// SPDX-License-Identifier: GPL-3.0-or-later
// Stub of dev_msx2_ram for the MSX1 bitstream (core msx, docs/specs/msx-architecture.md 1.3, 9.4): idle: this device is outside MSX1's set (docs/specs/msx-architecture.md 9.4); the machines that name it are the other bitstream's.
// Same module name and ports as the vendored module it replaces; outputs at the value the vendored module gives when it is not enabled (WP4 measured these idle versions).
module dev_msx2_ram (
    cpu_bus_if.device_mp    cpu_bus,
    input  MSX::device_bus_t device_bus,
    input  MSX::io_device_t io_device[3],
    input                   limit_internal_mapper,
    output            [7:0] data,
    output logic      [7:0] data_to_mapper
);
    assign data           = 8'hFF;
    assign data_to_mapper = 8'hFF;
endmodule
