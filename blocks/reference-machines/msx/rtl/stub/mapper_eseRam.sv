// SPDX-License-Identifier: GPL-3.0-or-later
// Stub of mapper_eseRam for the MSX core (docs/specs/msx-architecture.md 1.3, 2.2): same module name and ports as the instance at mappers.sv:308
// (the original is not vendored: only the OCM's MegaSD uses it (mappers.sv:308-316, megaSD_enable comes from dev_ocm)), outputs at the value a device that is not enabled leaves on its bus.
// mmc_on, mmc_wait 0; the SD bus as in mapper_mfrsd.
module mapper_eseRam (
    cpu_bus_if.device_mp     cpu_bus,
    input  MSX::block_info_t block_info,
    output MSX::mapper_out_t out,
    ext_sd_card_if.device_mp ext_SD_card_bus,
    input                    megaSD_enable,
    output                   mmc_on,
    output                   mmc_wait
);
    assign out      = MSX::MAPPER_OUT_IDLE;
    assign mmc_on   = 1'b0;
    assign mmc_wait = 1'b0;

    assign ext_SD_card_bus.rx         = 1'b0;
    assign ext_SD_card_bus.tx         = 1'b0;
    assign ext_SD_card_bus.data_to_SD = 8'hFF;
    assign ext_SD_card_bus.deselect   = 1'b0;
endmodule
