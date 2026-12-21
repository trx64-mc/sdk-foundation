// SPDX-License-Identifier: GPL-3.0-or-later
// Stub of dev_opl4 for the MSX core (docs/specs/msx-architecture.md 1.3, 2.2): same module name and ports as the instance at devices.sv:150
// (the original is not vendored: Q2: no MoonSound (OPL4)), outputs at the value a device that is not enabled leaves on its bus.
// The wave bus is the sample-memory master port: no request, so system_memory never starts a wave transfer. wait_rq 0: devices.sv ORs it into the CPU's ext_wait.
module dev_opl4 (
    cpu_bus_if.device_mp     cpu_bus,
    input  MSX::io_device_t  io_device[3],
    input  MSX::io_device_mem_ref_t io_memory[8],
    wave_bus_if.device_mp    wave_bus,
    output MSX::sound_t      sound_L,
    output MSX::sound_t      sound_R,
    output             [7:0] data,
    output                   irq,
    output                   wait_rq
);
    assign wave_bus.req   = 1'b0;
    assign wave_bus.we    = 1'b0;
    assign wave_bus.addr  = '0;
    assign wave_bus.wdata = '0;
    assign sound_L = '0;
    assign sound_R = '0;
    assign data    = 8'hFF;
    assign irq     = 1'b0;
    assign wait_rq = 1'b0;
endmodule
