# sd-fast: the streaming SD card port

One of two interchangeable SD card blocks. Both give the entity `sd_port` with the same ports, so `ultimate_sys.vhd` does not change between them and
a core changes only which block it takes. **sd-fast is the default.** The application is the same for both: the driver reads byte `0x1C` of the
register window (`SDCARD_BASE`); sd-fast answers `0xA6`, sd-slow the odd CRC7 alias, and the driver uses the engine or the byte mode accordingly.

| | sd-fast | sd-slow |
|---|---|---|
| SCK | 25 MHz with the engine (12.5 MHz byte mode as before) | 12.5 MHz, one byte per register access |
| data path | whole blocks card <-> DDR2 by the engine (fifth master on the memory bus), CRC16 in hardware | the CPU moves every byte |
| measured in the bench | about 3.1 MB/s read and write (instant card, 25 MHz) | the byte path of today |
| area (host's Vivado reports, T322 5.9.2) | about 600 LUT, 270 registers, no block RAM, no DSP | Gideon's block: 68 LUT, 73 registers |
| constraints | `sd_pins.xdc` (must be read) | none |

## Files

`sd_port.vhd` (the common entity), `sd_stream.vhd` (registers, engine, memory master), `sd_phy.vhd` (the SPI shifter, pin flops in the IOBs),
`sd_pins.xdc` (timing of the pins). Needs `gideon-ip-library` (`io_bus_pkg`, `mem_bus_pkg`). The VHDL list of the core (`gideon_vhdl.tcl`) names the
three VHDL files before `ultimate_sys.vhd`; the build script reads `sd_pins.xdc` after the core's clock constraints.

## Ports of `sd_port` (the same in both blocks)

`clock`, `reset`, `tick_ms` (one pulse per millisecond), `io_req`/`io_resp` (the register window), `mem_req`/`mem_resp` (the engine's memory master, tag
`0x18`; idle in sd-slow), `SD_DETECTn`, `SD_WRPROTn`, `SPI_SSn`, `SPI_CLK`, `SPI_MOSI`, `SPI_MISO`. `ultimate_sys.vhd` wires `mem_req`/`mem_resp` to the
fifth port of its memory arbiter (`g_ports => 5`: Ethernet, WiFi, USB, SD, CPU) and `tick_ms` to its `tick_1kHz`.

## Registers (byte offsets in the window; the bus is 8 bits wide)

`0x00 DATA`, `0x04 SPEED`, `0x08 CTRL`, `0x0C CRC7` as Gideon's block. New: `0x10` CMD (bit 0 start, bit 1 direction, bit 2 abort) / STATUS, `0x11` ERRVAL,
`0x14` SMP (MISO sample delay 0..3), `0x18/0x19` BLOCKS, `0x1A/0x1B` GOOD, `0x1C..0x1F` capability `0xA6`, version, features, log2 of the FIFO depth,
`0x20..0x23` ADDR (DDR2 byte address), `0x24/0x25` TOKEN_MS, `0x26/0x27` BUSY_MS. The header of `sd_stream.vhd` is the list; the fault codes and
the engine's rules are in the T322 spec of TRX64U MultiCore (5.9).

## Cost and timing

Measured on the xc7a50t, against sd-slow in the same core:

| | sd-slow | sd-fast |
|---|---|---|
| `i_sd` in the synthesis of the Standard core of this kit (LUT / FF / LUT as memory) | 71 / 73 / 0 | 633 / 462 / 24 |
| the whole Standard core, synthesis only (LUT / FF / LUT as memory / block RAM tiles / DSP) | 14162 / 17829 / 621 / 26.5 / 35 | 14787 / 18219 / 645 / 26.5 / 35 |
| the host, routed (T322 5.9.2, against Gideon's block) | | +597 LUT, +267 FF, +21 LUT as memory, WNS -0.106 ns, no block RAM |

The registers fall after optimisation (270 routed against 390 in synthesis). A core with little margin must look at its own report: the new paths are the four pin flops
(constrained by `sd_pins.xdc`) and the engine inside the cpu clock. The pad constraints apply in a core made from the kit: after synthesis `report_timing -from SD_MISO` gives
setup +5.711 ns and hold +11.708 ns, `report_exceptions` lists the multicycle paths, and the clock is found from the MISO flop (no MMCM name is assumed); with sd-slow the same report says `inf`.

## When the timing or the area does not work: take sd-slow

Replace the four sd-fast files by the one file of sd-slow in the core (`trx64mc-cli add host-platform/sd-slow`, `remove host-platform/sd-fast`), drop
`sd_pins.xdc` from the build, and the core is as it was before the engine. Nothing else changes: `ultimate_sys.vhd`, the pins and the application stay.
