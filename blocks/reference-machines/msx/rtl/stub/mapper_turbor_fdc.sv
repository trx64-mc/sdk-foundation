// SPDX-License-Identifier: GPL-3.0-or-later
// Stub of mapper_turbor_fdc for the MSX core (docs/specs/msx-architecture.md 1.3, 2.2): same module name and ports as the instance at mappers.sv:111
// (the original is not vendored: the turbo R is out (Q2)), outputs at the value a device that is not enabled leaves on its bus.
// out at MSX::MAPPER_OUT_IDLE.
module mapper_turbor_fdc (
    cpu_bus_if.device_mp     cpu_bus,
    input  MSX::block_info_t block_info,
    output MSX::mapper_out_t out
);
    assign out = MSX::MAPPER_OUT_IDLE;
endmodule
