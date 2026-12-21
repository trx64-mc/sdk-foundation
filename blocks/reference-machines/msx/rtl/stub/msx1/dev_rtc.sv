// SPDX-License-Identifier: GPL-3.0-or-later
// Stub of dev_rtc for the MSX1 bitstream (core msx, docs/specs/msx-architecture.md 1.3, 9.4): idle: this device is outside MSX1's set (docs/specs/msx-architecture.md 9.4); the machines that name it are the other bitstream's.
// Same module name and ports as the vendored module it replaces; outputs at the value the vendored module gives when it is not enabled (WP4 measured these idle versions).
module dev_rtc (
    cpu_bus_if.device_mp    cpu_bus,
    clock_bus_if.base_mp    clock_bus,
    input  MSX::io_device_t io_device[3],
    input            [64:0] rtc_time,
    input                   sram_init,
    output            [7:0] data,
    input             [5:0] nv_addr,
    input                   nv_we,
    input             [7:0] nv_din,
    output            [7:0] nv_q,
    output                  nv_wr
);
    assign data  = 8'hFF;
    assign nv_q  = 8'h00;
    assign nv_wr = 1'b0;
endmodule
