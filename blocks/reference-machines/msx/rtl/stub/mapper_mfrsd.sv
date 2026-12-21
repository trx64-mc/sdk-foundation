// SPDX-License-Identifier: GPL-3.0-or-later
// Stub of mapper_mfrsd for the MSX core (docs/specs/msx-architecture.md 1.3, 2.2): same module name and ports as the instance at mappers.sv:292
// (the original is not vendored: MegaFlashROM SCC+ SD is out (decision 1)), outputs at the value a device that is not enabled leaves on its bus.
// out and device_out at MSX::MAPPER_OUT_IDLE / DEVICE_BUS_IDLE (the merge in mappers.sv ANDs / ORs over all mappers, these values change nothing); the flash and SD buses at what an inactive
// mapper drives (the flash buses are ORed, mappers.sv:244-252; the SD data_to_SD is ANDed, so FF, :368); slot_expander_force_en, expander_off, sd_wait 0.
module mapper_mfrsd (
    cpu_bus_if.device_mp     cpu_bus,
    ext_sd_card_if.device_mp ext_SD_card_bus,
    flash_bus_if.device_mp   flash_bus,
    input  MSX::block_info_t block_info,
    output MSX::mapper_out_t out,
    input              [7:0] data_to_mapper,
    output MSX::device_bus_t device_out,
    output                   slot_expander_force_en,
    output                   expander_off,
    output                   sd_wait
);
    assign out        = MSX::MAPPER_OUT_IDLE;
    assign device_out = MSX::DEVICE_BUS_IDLE;
    assign slot_expander_force_en = 1'b0;
    assign expander_off           = 1'b0;
    assign sd_wait                = 1'b0;

    assign ext_SD_card_bus.rx         = 1'b0;
    assign ext_SD_card_bus.tx         = 1'b0;
    assign ext_SD_card_bus.data_to_SD = 8'hFF;
    assign ext_SD_card_bus.deselect   = 1'b0;

    assign flash_bus.base_addr     = '0;
    assign flash_bus.addr          = '0;
    assign flash_bus.area_lo       = '0;
    assign flash_bus.area_size     = '0;
    assign flash_bus.chip          = 1'b0;
    assign flash_bus.id            = 1'b0;
    assign flash_bus.data_to_flash = '0;
    assign flash_bus.we            = 1'b0;
    assign flash_bus.ce            = 1'b0;
endmodule
