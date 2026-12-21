// SPDX-License-Identifier: GPL-3.0-or-later
// Stub of mapper_yamanooto for the MSX core (docs/specs/msx-architecture.md 1.3, 2.2): same module name and ports as the instance at mappers.sv:271
// (the original is not vendored: Yamanooto is out (decision 1)), outputs at the value a device that is not enabled leaves on its bus.
// Idle values as mapper_mfrsd; psg_echo 0 (devices.sv: the cartridge PSG is not echoed on A0h-A1h).
module mapper_yamanooto (
    cpu_bus_if.device_mp     cpu_bus,
    flash_bus_if.device_mp   flash_bus,
    input  MSX::block_info_t block_info,
    output MSX::mapper_out_t out,
    output MSX::device_bus_t device_out,
    output                   psg_echo
);
    assign out        = MSX::MAPPER_OUT_IDLE;
    assign device_out = MSX::DEVICE_BUS_IDLE;
    assign psg_echo   = 1'b0;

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
