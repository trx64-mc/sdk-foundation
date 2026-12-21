// SPDX-License-Identifier: GPL-3.0-or-later
// Stub of dev_v99 for the MSX1 bitstream (core msx, docs/specs/msx-architecture.md 1.3, 9.4): idle: this device is outside MSX1's set (docs/specs/msx-architecture.md 9.4); the machines that name it are the other bitstream's.
// Same module name and ports as the vendored module it replaces; outputs at the value the vendored module gives when it is not enabled (WP4 measured these idle versions).
module dev_v99 (
    cpu_bus_if.device_mp    cpu_bus,
    clock_bus_if.base_mp    clock_bus,
    output MSX::video_t     video_bus,
    vram_bus_if.device_mp   vram_bus,
    input  MSX::io_device_t io_device[3],
    output            [7:0] data,
    output                  interrupt,
    input                   border
);
    assign video_bus      = '0;
    assign vram_bus.addr  = '1;
    assign vram_bus.data  = '1;
    assign vram_bus.we_lo = 1'b0;
    assign vram_bus.we_hi = 1'b0;
    assign data           = 8'hFF;
    assign interrupt      = 1'b0;
endmodule
