# sd-slow: the byte SD card port

One of two interchangeable SD card blocks (the other is `sd-fast`, the second choice). Both give the entity `sd_port` with the same ports, so
`ultimate_sys.vhd` does not change between them. **sd-slow is what a core takes when it says nothing**; it takes sd-fast where large files come from the SD card and its timing and area allow the engine (+600 LUT).

`sd_port.vhd` is Gideon's `spi_peripheral_io` (block `gideon-io-misc`) with the generics `ultimate_sys.vhd` gave it before the engine: rate 500 at reset,
CRC7. The registers, the pins and their timing are as they were: 12.5 MHz at the most, one byte per register access. The memory port is tied off
(`mem_req` is constant idle: the arbiter's fifth port is removed in synthesis), `tick_ms` is not used, and there is no constraint file. The driver
reads byte `0x1C` of the window, finds an odd value (the CRC7 register's alias, `spi.vhd`: `crc & '1'`) and uses the byte mode.

Taking it: the VHDL list names `sd_port.vhd` before `ultimate_sys.vhd` (and `spi.vhd`, `spi_peripheral_io.vhd` of `gideon-io-misc`, which the list already holds);
no `sd_pins.xdc`. To move to sd-fast: see its README (add, bindings, remove, stage rows, `sd_pins.xdc`).

Cost: `i_sd` is 71 LUT and 73 registers in the synthesis of the Standard core; the arbiter with the idle fifth port is 143 LUT out of context, the same as with four ports (the whole core
synthesises 112 LUT bigger than before this change, which is the run-to-run noise of modules this change did not touch: `i_cpu`, `i_itu`, `i_flash_gate` are 10 to 29 LUT bigger with identical sources).
Cores that use T149's `sd_spi` (25 MHz, IOB flops) through their own `sd_mono.tcl` (amiga1200, zxnext) would go back to 12.5 MHz with this block: they take sd-fast or keep theirs, never sd-slow.
