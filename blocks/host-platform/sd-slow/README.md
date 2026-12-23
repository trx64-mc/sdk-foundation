# sd-slow: the byte SD card port

One of two interchangeable SD card blocks (the other is `sd-fast`, the default). Both give the entity `sd_port` with the same ports, so
`ultimate_sys.vhd` does not change between them. Take sd-slow when a core has no room for the engine (+600 LUT) or misses its timing with it.

`sd_port.vhd` is Gideon's `spi_peripheral_io` (block `gideon-io-misc`) with the generics `ultimate_sys.vhd` gave it before the engine: rate 500 at reset,
CRC7. The registers, the pins and their timing are as they were: 12.5 MHz at the most, one byte per register access. The memory port is tied off
(`mem_req` is constant idle: the arbiter's fifth port is removed in synthesis), `tick_ms` is not used, and there is no constraint file. The driver
reads byte `0x1C` of the window, finds an odd value (the CRC7 register's alias, `spi.vhd`: `crc & '1'`) and uses the byte mode.

Taking it: the VHDL list names `sd_port.vhd` before `ultimate_sys.vhd` (and `spi.vhd`, `spi_peripheral_io.vhd` of `gideon-io-misc`, which the list already holds);
no `sd_pins.xdc`. To move to sd-fast later: `trx64mc-cli add host-platform/sd-fast`, `remove host-platform/sd-slow`, and read its `sd_pins.xdc`.
