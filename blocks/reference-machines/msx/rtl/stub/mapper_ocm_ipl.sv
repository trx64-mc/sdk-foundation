// SPDX-License-Identifier: GPL-3.0-or-later
// Stub of mapper_ocm_ipl for the MSX core (docs/specs/msx-architecture.md 1.3, 2.2): same module name and ports as the instance at mappers.sv:329
// (the original is not vendored: the OCM IPL ROM is out (Q2)), outputs at the value a device that is not enabled leaves on its bus.
// out at MSX::MAPPER_OUT_IDLE.
module mapper_ocm_ipl (
    cpu_bus_if.device_mp     cpu_bus,
    input  MSX::block_info_t block_info,
    input                    ipl_en,
    output MSX::mapper_out_t out
);
    assign out = MSX::MAPPER_OUT_IDLE;
endmodule
