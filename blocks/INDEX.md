# Gateware building blocks

Everything TRX64U MultiCore has built in gateware, sorted by what it does, so that a person or an LLM porting a core can say "my core needs these things and
brings these things" and a tool assembles the blocks (T334). Copies only: no file here was edited; each block says where its files come from.

## How a block is described

A block is a directory `blocks/<group>/<block>/` with a `block.toml` and the files it names. The fields:

| Field | Meaning |
|---|---|
| `name`, `group` | the block and its group; equal to the directory names |
| `summary` | one sentence |
| `licence` | the licence of the block's files in short form; `licence_files` lists the licence and NOTICE texts copied along (`licence/`, or inside the block) |
| `provides` | what the block gives, in short words a tool can match: `cpu:6502`, `video:vic-ii`, `bus:iec`, `hdmi-out` |
| `needs` | what it needs from outside: clocks (`clock:enable`), pins (`pins:ULPI`), buses, ports of the machine, other blocks (`block:<name>`) |
| `used_by` | the cores that build it (MultiCore's, or a fork's by its id: `msx`), from where the files lie and from the core's build scripts (`host` = the menu bitstream, `core-example`); a vendor tree read by glob counts as used |
| `files` | the block's files, relative to the block directory; a file keeps the path it has in the build that reads it (`hdmi_enc/hdmi.v`) |
| `[origin]` | repository (MultiCore, or the fork the files come from), commit and source directories of the files |
| `default_for` | optional: capabilities for which this block is the default when several blocks provide them and the core names none (`sd-slow`: `sd-card:spi-port`) |
| `note`, `omitted` | free text; `omitted` names files left out on purpose and why |
| `[[variant]]` | a file of the same name with different bytes: `file` (under `variants/<tag>/`), `of` (the main file), `used_by`, `differs` (line count against the main file), `origin` (a path in `[origin]`'s repository, or `owner/repo@commit:path` for another) |
| `[sha256]` | the sha256 of every file in `files` |

Two more tables where they apply: `[[part]]` (a block that is one unit but has named functional parts, `large-core-host`) and `[machine]` (a `reference-machines` block: the core and the component blocks it is made of).

Rules: one identical file used by several cores is in the block once and `used_by` names the cores. Copies of "the same" module that differ are kept as variants, named by the first core that has them;
nothing is merged. Generated forms (GHDL output) stay with the machine that builds them. ROM images, disks and cartridges are never in a block; the `needs` of a reference machine names the ROM the user brings.

`python3 tools/blocks.py check` verifies the tables against the files; `python3 tools/blocks.py index` rewrites this file's block list.

## Interchangeable blocks: one capability, several providers

Some blocks give the same entity or interface so that a core takes one of them and changes nothing else. The first case is the SD card port: `sd-slow` (Gideon's byte block, the default of a core)
and `sd-fast` (streaming engine, the second choice for a core that reads large files from the card and has room and timing) both provide `sd-card:spi-port` as the entity `sd_port`, which `ultimate_sys.vhd` instantiates.
A block lists the capability in `provides`, the block that needs it lists it in `needs`; `trx64mc-cli add` resolves it: the block you ask for (or already hold) wins, else the block that says
`default_for`, else it stops and asks you to bind (`--bind sd-card:spi-port=host-platform/sd-slow`). To change the choice later `add` the other, bind the needs it lists, `remove` the first and read the files
the new one lists (the VHDL list `gideon_vhdl.tcl` finds the files by name; the constraint file `sd_pins.xdc` exists for sd-fast only and `tools/large_core.tcl` reads it if it is there).

## Not in the blocks

The per-core application sources (`app/`), testbenches and sim media (`sim/`), Vivado reports, logos, the host's software (`host/app`, `vendor/gideon/software`), and the cores that moved to their own repositories
(apple2, atari800, ddt_novic, coleco, defender, ti99). Left out as ROM-like: see `omitted` in `gideon-char-generator` and `zx-spectrum-next`.

## Blocks

### host-platform (16)

The part every large core brings with the board: HDMI and A/V out, audio out, DDR2, the RISC-V system and its menu interface, USB, network, pins, buttons, boot and flash; Gideon's generic VHDL; the menu bitstream.

- [`av-port`](host-platform/av-port/block.toml): The A/V port (THS8136 DAC): RGB, or S-Video and composite out, from the machine raster or the frame buffer scan-out; plus every core's pin map for the AVID balls.
- [`gideon-char-generator`](host-platform/gideon-char-generator/block.toml): Character generator of the host menu overlay (registers, slave, font package). The 2 KiB character ROM package is not here.
- [`gideon-command-interface`](host-platform/gideon-command-interface/block.toml): The Ultimate Command Interface (UCI): command protocol and interface.
- [`gideon-ethernet-rmii`](host-platform/gideon-ethernet-rmii/block.toml): Ethernet MAC over RMII: transceiver, filter, transmit (store and forward, patch 0003), CRC.
- [`gideon-io-misc`](host-platform/gideon-io-misc/block.toml): Small I/O peripherals of the host: ITU (timers and interrupts), SPI, UART lite with SLIP, the noise generator.
- [`gideon-ip-library`](host-platform/gideon-ip-library/block.toml): Gideon's generic VHDL building blocks: bus packages and splitters, FIFOs, synchronisers, memories, clock divider, arbiters; the Altera-specific helper entities.
- [`gideon-nano-cpu`](host-platform/gideon-nano-cpu/block.toml): Gideon's tiny 16-bit "nano" CPU (the USB host sequencer runs on it).
- [`gideon-rvlite-cpu`](host-platform/gideon-rvlite-cpu/block.toml): The RISC-V soft CPU (rvlite) with its caches wrapper source and boot ROM entity, the application processor of the host.
- [`gideon-usb2-host`](host-platform/gideon-usb2-host/block.toml): USB 2.0 host controller over ULPI: sequencer, token and data CRC, memory controller, host interface.
- [`hdmi-hdl-util`](host-platform/hdmi-hdl-util/block.toml): The upstream HDMI encoder (hdl-util, Sameer Puri) as the C64 base of the icepi-zero tree vendors it; the large-core host keeps forked copies of six of its files in hdmi_enc/.
- [`ip-cdc`](host-platform/ip-cdc/block.toml): Clock-domain-crossing helpers: synchroniser, pulse and handshake.
- [`large-core-host`](host-platform/large-core-host/block.toml): The host half of every large core: board pins, clocks, DDR2, HDMI and A/V out, audio out, USB, network, buttons, the RISC-V system with the menu app interface, and top.v that instantiates the machine as layer2.
  - part `top-and-contract`: top.v instantiates the machine as layer2 and ties every other part together; the port list it offers the machine.
  - part `clocks-and-modes`: PLL programming for the HDMI mode (CDCE I2C), the mode tables, the locked pixel clock.
  - part `hdmi-out`: HDMI transmitter path: timing, mode control and request, picture scaler, TMDS repeat, GTP serialisers, the forked hdl-util encoder.
  - part `frame-buffer-and-overlay`: Pixel layer (frame buffer in DDR2, the app's picture), menu overlay with fonts, C64 text layer, and the scan-out used by the A/V port.
  - part `audio-out`: Audio to the codec (I2S) and to HDMI: volume, tone presets, monitor.
  - part `ddr2-memory`: DDR2 controller without MIG (calibration, PHY, ports) and the arbiter that shares it between the RISC-V, the machine and the picture.
  - part `riscv-system`: The RISC-V application processor system (ultimate_sys) with caches, boot ROM package, debug master, console ring and UCI unit; the VHDL file list of Gideon's blocks.
  - part `usb`: ULPI PHY interface and pins of the USB host.
  - part `board-io`: Board pins and the user-facing I/O: buttons, case LEDs, Bling board, keyboard and joystick scan, app I2C, ESP32 control, the keys the app may inject.
  - part `boot-and-machine-interface`: Flash write guard, the cartridge fill from the app, the packet port to the machine and the DFX leftovers the large-core top still instantiates.
- [`menu-host`](host-platform/menu-host/block.toml): The flat menu bitstream since T284: the same host files without a machine (no layer2 instance), the menu identity block, the pins, the crypto and TRNG blocks, the boot ROM source and the build script.
- [`sd-fast`](host-platform/sd-fast/block.toml): The SD card port, streaming (the second choice in a core: take it where large files come from the SD card and the timing allows; the host has it): Gideon's byte registers plus an engine that moves whole blocks between the card and the DDR2 at 25 MHz (about 3.1 MB/s in the bench), CRC16 in hardware. The same entity as sd-slow.
- [`sd-slow`](host-platform/sd-slow/block.toml): The SD card port, byte by byte: Gideon's spi_peripheral_io as ultimate_sys.vhd had it (12.5 MHz, one byte per register access) behind the same entity as sd-fast. The default of a core; sd-fast is the step up where it is worth it.
- [`vivado-build-lib`](host-platform/vivado-build-lib/block.toml): Tcl procedures every core build script sources (ip generation, static timing helpers).

### trx-services (5)

The TRX modules a large core carries beside its machine: register window, DMA/freeze window, time-warp ring, drive debug.

- [`dma-window`](trx-services/dma-window/block.toml): The DMA / freeze window: the application reads and writes machine memory through it. Per-machine copies are variants.
- [`drive-debug`](trx-services/drive-debug/block.toml): Debug tap of the drive CPU (PC, status) for the monitor.
- [`paced-audio-fifo`](trx-services/paced-audio-fifo/block.toml): A FIFO of sample pairs between a paced machine's sound and the host's I2S frames: plays from half full, keeps the last pair while empty, drops a pair when full.
- [`timewarp-ring`](trx-services/timewarp-ring/block.toml): The time-warp ring engine: records machine state into DDR2 and replays it (TRX64's ring, F4 scrub).
- [`trx-register-io`](trx-services/trx-register-io/block.toml): The TRX register window and system block every large core carries: application-visible registers, machine control, status.

### cpus (12)

Processors: 6502 family, 65816, Z80 family, 68000 family, 6809, SPC700.

- [`cpu-6502-skibo`](cpus/cpu-6502-skibo/block.toml): Thomas Skibo's 6502 in Verilog (Pet2001_Arty), the PET's CPU.
- [`cpu-6502n-gideon`](cpus/cpu-6502n-gideon/block.toml): Gideon's cycle-exact 6502 (6502n): the drive CPU of the 1541; entities carry the prefix drv_ in the host build.
- [`cpu-6510-icepi`](cpus/cpu-6510-icepi/block.toml): The 6510 (6502 with I/O port) in Verilog of the icepi-zero C64; the C128 core has a fork.
- [`cpu-65816-s816`](cpus/cpu-65816-s816/block.toml): A 65816 CPU in VHDL with its Verilog wrapper (SuperCPU core).
- [`cpu-65816-snes`](cpus/cpu-65816-snes/block.toml): The 65C816 of SNES_MiSTer (srg320): the S-CPU core.
- [`cpu-68000-fx68k`](cpus/cpu-68000-fx68k/block.toml): FX68K: cycle-exact 68000 in SystemVerilog (Jorge Cwik), with its microcode tables; Amiga and Neo Geo copies.
- [`cpu-68020-tg68k`](cpus/cpu-68020-tg68k/block.toml): TG68K kernel (VHDL) with its 68020 Verilog wrapper (Tobias Gubener), the Amiga 1200 CPU.
- [`cpu-6809-mc6809is`](cpus/cpu-6809-mc6809is/block.toml): MC6809 (Greg Miller, mc6809is) used for the SuperPET.
- [`cpu-spc700`](cpus/cpu-spc700/block.toml): The SPC700 sound CPU of SNES_MiSTer.
- [`cpu-t65`](cpus/cpu-t65/block.toml): T65: 6502 / 65C02 CPU in VHDL (Daniel Wallner and others). Four copies from different MiSTer cores; variants differ in small fixes.
- [`cpu-z80-t80`](cpus/cpu-z80-t80/block.toml): T80: Z80 in VHDL (Daniel Wallner, MikeJ, Sorgelig). Copies of the Spectrum, C128 and Neo Geo cores; the Spectrum also has a GHDL-converted Verilog form (zx machine).
- [`cpu-z80n-t80n`](cpus/cpu-z80n-t80n/block.toml): T80N: the Z80N (Z80 with Next extensions) of the ZX Spectrum Next.

### video-chips (12)

Video chips and video units of the machines.

- [`video-ga40010`](video-chips/video-ga40010/block.toml): Amstrad CPC Gate Array (GA40010): video, sync and CAS generation, colour mix.
- [`video-neogeo-lspc`](video-chips/video-neogeo-lspc/block.toml): Neo Geo video chips: LSPC2, line buffer, fix layer, shrink, timers, the sync generator; with the three fixed copies (irq, lspc2_a2).
- [`video-nes-ppu`](video-chips/video-nes-ppu/block.toml): The NES PPU of NES_MiSTer (SystemVerilog) and its generated form with a clock enable on every process.
- [`video-snes-ppu`](video-chips/video-snes-ppu/block.toml): The S-PPU of SNES_MiSTer (VHDL).
- [`video-ted`](video-chips/video-ted/block.toml): MOS 8360 TED (FPGATED, Istvan Hegedus): video and sound of the Commodore 16 / 116 / Plus4 plus the colour table.
- [`video-tms9918-vdp18`](video-chips/video-tms9918-vdp18/block.toml): TMS9918A video chip in SystemVerilog (Arnim Laeuger's vdp18, as ported in MSX_MiSTer): the MSX1 VDP.
- [`video-v9938-ese`](video-chips/video-v9938-ese/block.toml): ESE-VDP (Kunihiko Ohnaka), as ported to SystemVerilog in MSX_MiSTer: the V9938 / V9958 video chip of MSX2 and MSX2+, with MSX_MiSTer's VRAM access-slot model.
- [`video-vdc8563`](video-chips/video-vdc8563/block.toml): The 8563 VDC (80 column chip) of the C128: top, signals, RAM interface, video.
- [`video-vic20-m6561`](video-chips/video-vic20-m6561/block.toml): The VIC 6561 of the VIC-20 (VIC20_MiSTer).
- [`video-vicii-kawari`](video-chips/video-vicii-kawari/block.toml): VIC-II Kawari: a VIC-II 6567/6569 compatible video chip with hires extensions (Kawari, Thomas Kawari/Mark Spaeth). The C128 and SuperCPU cores carry forks of vicii.v.
- [`video-zx-ula`](video-chips/video-zx-ula/block.toml): The ZX Spectrum ULA (Sorgelig): timing, Timex, ULA+, Pentagon.
- [`video-zxnext`](video-chips/video-zxnext/block.toml): The video of the ZX Spectrum Next: ULA, Layer 2, lores, sprites, tilemap.

### sound-chips (10)

Sound chips and audio units.

- [`sound-jt12`](sound-chips/sound-jt12/block.toml): JT12/JT10 (Jose Tejada): YM2612/YM2610 FM and ADPCM; the Neo Geo copy with the fixed jt12_div.
- [`sound-jt49`](sound-chips/sound-jt49/block.toml): JT49 (Jose Tejada): YM2149 / AY-3-8910.
- [`sound-nes-apu`](sound-chips/sound-nes-apu/block.toml): The NES APU of NES_MiSTer and its generated form.
- [`sound-redip-sid`](sound-chips/sound-redip-sid/block.toml): reDIP-SID (Dag Lem): 6581/8580 SID with waveform, filter and DAC models, up to eight chips; our per-core wrappers and the POT port.
- [`sound-scc-ese`](sound-chips/sound-scc-ese/block.toml): scc_wave (Kazuhiro Tsujikawa, ESE): the Konami SCC wave-table sound generator of the MSX SCC cartridges.
- [`sound-snes-dsp`](sound-chips/sound-snes-dsp/block.toml): The S-DSP of SNES_MiSTer.
- [`sound-trx-sid`](sound-chips/sound-trx-sid/block.toml): TRX SID engine of the C64U core: SID with sampler (Ultimate Audio Cartridge), audio path and the lookup tables for the decimation filters.
- [`sound-ym2149`](sound-chips/sound-ym2149/block.toml): YM2149 / AY-3-8910 in SystemVerilog (MikeJ, Sorgelig).
- [`sound-ym2413-ikaopll`](sound-chips/sound-ym2413-ikaopll/block.toml): IKAOPLL (Raki): YM2413 (OPLL) FM sound chip in Verilog, the MSX-MUSIC / FM-PAC sound.
- [`sound-zxnext-audio`](sound-chips/sound-zxnext-audio/block.toml): Audio of the ZX Spectrum Next: TurboSound (3 AY), SoundDrive, mixer, DAC, PWM, I2S.

### io-chips (14)

I/O chips: CIA, VIA, PIA, CRTC, PPI, floppy controllers, USB HID, peripherals.

- [`io-i8255`](io-chips/io-i8255/block.toml): i8255 PPI (Sorgelig) of the CPC.
- [`io-neogeo-system-chips`](io-chips/io-neogeo-system-chips/block.toml): Neo Geo system ASICs and glue: NEO-C1/D0/E0/F0/G0, PVC, SMA, ZMC, UPD4990 RTC, PCM, watchdog, system latch, plus the standard cells.
- [`io-pia6520`](io-chips/io-pia6520/block.toml): Thomas Skibo's 6520 PIA (PET).
- [`io-redip-cia-via`](io-chips/io-redip-cia-via/block.toml): reDIP-CIA (Dag Lem): 6526/8521 CIA and 6522 VIA cores with wrappers.
- [`io-rtc-rp5c01-ese`](io-chips/io-rtc-rp5c01-ese/block.toml): rtc (Takayuki Hara, ESE): the RP5C01 real-time clock of MSX2.
- [`io-snes-coprocessors`](io-chips/io-snes-coprocessors/block.toml): SNES cartridge chips: DSP-n family, OBC1, S-RTC, RTC4513.
- [`io-tc8566af-msx`](io-chips/io-tc8566af-msx/block.toml): TC8566AF (uPD765-class) floppy controller of the MSX2 core on sectors instead of flux: registers, command and result phases, status as MSX_MiSTer's tc8566af, with a drive model (head, motor, index, rotation).
- [`io-u765-fdc`](io-chips/io-u765-fdc/block.toml): u765: NEC 765 floppy controller (Gyorgy Szombathelyi), source and GHDL/Verilator form.
- [`io-um6845-crtc`](io-chips/io-um6845-crtc/block.toml): UM6845R CRTC (Sorgelig) of the CPC.
- [`io-usb-hid-host`](io-chips/io-usb-hid-host/block.toml): USB HID host (keyboard, mouse, gamepad) on a tiny soft CPU with its program memory file.
- [`io-via6522`](io-chips/io-via6522/block.toml): Several independent 6522 VIA implementations (Skibo, Gideon, the VIC-20 core's, icepi's, the IEEE drive's): different code under the same chip name.
- [`io-wd177x`](io-chips/io-wd177x/block.toml): WD177x floppy controller (Gideon).
- [`io-wd279x-msx`](io-chips/io-wd279x-msx/block.toml): WD2793 floppy controller of the MSX core on sectors instead of flux: registers, type I-IV commands and status as MSX_MiSTer's wd279x, the track built from the sectors of a .DSK image (MFM; seven MSX interface styles).
- [`io-zxnext-peripherals`](io-chips/io-zxnext-peripherals/block.toml): ZX Spectrum Next devices: Copper, CTC, DMA, DivMMC, Multiface, IM2, UART, SPI master, debouncers.

### drives-and-buses (5)

Disk drives and the buses they sit on.

- [`bus-iec`](drives-and-buses/bus-iec/block.toml): The IEC serial bus arbiter shared by machine and drive; per-machine copies.
- [`drive-1541-gideon`](drives-and-buses/drive-1541-gideon/block.toml): 1541 drive of 1541ultimate (Gideon): GCR codec, floppy, drive registers, the TRX wrappers and memory; the C128 core's 1571-style variants.
- [`drive-1541-icepi`](drives-and-buses/drive-1541-icepi/block.toml): The Verilog 1541 of the icepi-zero C64 (Mateusz Nalewajski): CPU logic, GCR, track buffer, RAM/ROM modules, lookup tables.
- [`drive-ieee-pet`](drives-and-buses/drive-ieee-pet/block.toml): IEEE-488 floppy drive of the PET (2031/4040 style) with its M6532 RIOT, GCR track generator and stepper (htt).
- [`drive-leds-map`](drives-and-buses/drive-leds-map/block.toml): Maps drive activity to the case LEDs.

### memory-and-mappers (9)

Memory expansion, cartridge ports and mappers, memory managers.

- [`c64-cartridge-port`](memory-and-mappers/c64-cartridge-port/block.toml): The C64 expansion port: cartridge types, flash/EEPROM emulation, Action Replay PLA, the slot port and the cartridge fill from the application; per-core copies.
- [`c64-reu`](memory-and-mappers/c64-reu/block.toml): RAM Expansion Unit (1700/1764/1750 style, up to 16 MB in DDR2).
- [`gb-cartridge-ddr2`](memory-and-mappers/gb-cartridge-ddr2/block.toml): The Game Boy cartridge's ROM (to 8 MiB) and RAM (to 128 KiB) in the DDR2 behind a 16 KiB direct-mapped block-RAM cache, for TrxCartridge's data port.
- [`gba-memory-ddr2`](memory-and-mappers/gba-memory-ddr2/block.toml): The Game Boy Advance's cartridge ROM (to 32 MiB), EWRAM (256 KiB) and save memory (to 128 KiB) in the DDR2, behind block-RAM caches with a ROM prefetch and an EWRAM write FIFO, for Game Bub's memory ports.
- [`mapper-amstrad-mmu`](memory-and-mappers/mapper-amstrad-mmu/block.toml): The CPC memory mapper (Sorgelig).
- [`mapper-c128-mmu8722`](memory-and-mappers/mapper-c128-mmu8722/block.toml): The C128 MMU (8722) in VHDL.
- [`mapper-msx-megaram-ese`](memory-and-mappers/mapper-msx-megaram-ese/block.toml): mapper_megaram (Kazuhiro Tsujikawa's megaram.vhd, ESE; rewritten in Verilog by Molekula): Mega-ROM emulation (ASCII 8K, ASCII 16K, SCC+) for the MSX slots.
- [`mapper-msx-slots`](memory-and-mappers/mapper-msx-slots/block.toml): MSX_MiSTer's slot and cartridge mapper logic (Molekula): primary and secondary slots, the mapper multiplexer and the MegaROM mappers.
- [`mapper-nes`](memory-and-mappers/mapper-nes/block.toml): NES cartridge boards (mappers) of NES_MiSTer: MMC1/2/3/5, VRC, Namco, Sunsoft, Sachen, JY, FDS and others, the cartridge multiplexer cart.sv; the generated subset the build uses.

### chipsets (4)

Whole chipsets that are more than one chip: the Amiga chipset, the C64 skeleton.

- [`chipset-amiga-minimig`](chipsets/chipset-amiga-minimig/block.toml): The Amiga chipset of Minimig-AGA / NanoMig: Agnus (blitter, copper, DMA), Denise, Paula (audio, floppy, UART), Gary, Gayle, CIAs, the bridges. The A1200 copy differs in several files (variants), the A500 adds three floppy files.
- [`chipset-c64`](chipsets/chipset-c64/block.toml): The TRX C64 machine skeleton on the icepi-zero base: top, core, memory glue, PLA, RAM, bus arbiter, turbo, tape, keyboard; the C64U core is the unmodified form, the C128 and SuperCPU cores carry forks.
- [`chipset-msx`](chipsets/chipset-msx/block.toml): The MSX machine of MSX_MiSTer (Molekula): machine top, configuration, clocks, system memory, device bus and device wrappers (PPI, PSG, OPLL, SCC, VDP, RTC, kanji, FDC), sound mix, flash, tape, mouse.
- [`game-bub`](chipsets/game-bub/block.toml): Game Bub (Eli Lipsitz) in Chisel: the Game Boy / Game Boy Color and the Game Boy Advance with their emulated cartridges, the tops of TRX64U-MC-GameBoy and the generated Verilog of both machines.
  - part `gameboy`: The Game Boy / Game Boy Color: SM83 CPU with its microcode table, PPU, APU, timer, serial, joypad, OAM and VRAM DMA, the boot ROM port, and the emulated cartridge with MBC1, MBC2, MBC3 (RTC), MBC5 and MBC7.
  - part `gba`: The Game Boy Advance: ARM7TDMI, PPU, APU, DMA, timers, interrupts, keypad, link port, bus and EWRAM controller, the BIOS port, and the emulated cartridge with SRAM, Flash and EEPROM saves, GPIO with RTC, tilt and gyro sensors.
  - part `lib`: Shared by both machines: the audio filter chain (CIC decimator, FIR, DC blocker, rate interpolator), the memory interfaces and the logger.
  - part `trx-tops`: The tops of TRX64U-MC-GameBoy: TrxGameboy, TrxGba with its pacing, TrxCartridge and TrxMbc1, Generate, build.mill and generate.sh.
  - part `generated`: The generated Verilog of both machines, one file per top, as Vivado builds them.

### reference-machines (15)

One block per core of TRX64U MultiCore: the machine's own glue and build scripts, with the list of component blocks it is made of.

- [`c128`](reference-machines/c128/block.toml): Commodore 128: C64 skeleton forks, MMU, VDC and Z80 side, own large-core top (mono/top.v fork of the host top with its diff), analogue A/V path (c128_avout.v), stubs.
- [`c264`](reference-machines/c264/block.toml): Commodore 16/116/Plus4 (TED) from C16Nano: layer2, the TRX glue (cpu, memory, audio, keys, pixel writer), build scripts.
- [`c64scpu`](reference-machines/c64scpu/block.toml): C64 with SuperCPU (65816): C64 skeleton forks, SuperCPU register block, cache, memory and config table, own large-core top fork, analogue A/V path, a trial build (trial/, build scripts only).
- [`c64u`](reference-machines/c64u/block.toml): The C64 of the Ultimate family on the icepi base (a "vanilla" C64U core, T103): layer2, sockets, UDP stream and audio, UCI, tape and drive wrappers over Gideon's VHDL, pins. Has no mono/ descriptor: not part of the pipeline.
- [`cpc`](reference-machines/cpc/block.toml): Amstrad CPC 464/6128 from Amstrad_MiSTer: layer2, the TRX glue (board, DDR2 mux, FDC, keys, memory), build scripts.
- [`ddt-mandelbrot`](reference-machines/ddt-mandelbrot/block.toml): DDT's Mandelbrot demo as a core: his engines (CC BY 4.0), our glue and own host top (it has no layer2 instance; mono/top.v).
- [`diag`](reference-machines/diag/block.toml): Port Diagnostics core: pin bank, capture, probes, A/V and pin ROM, own host top fork (mono/top.v) with the diag layer2 beside it.
- [`msx`](reference-machines/msx/block.toml): MSX1 and MSX2/2+ from MSX_MiSTer (two bitstreams, msx and msx2): layer2, the TRX glue (registers, clock gate, DDR2 cache and hub, frame writer, audio, input, sector buffer), own loader, device RAM and keyboard, stubs, changed copies with diffs, build scripts.
- [`neogeo`](reference-machines/neogeo/block.toml): SNK Neo Geo (MVS/AES): layer2, TRX glue (clocks, cores, memory, memory card, pads, audio), fixed upstream copies (fix/ with patches), synthesis helper scripts.
- [`nes`](reference-machines/nes/block.toml): Nintendo NES/Famicom from NES_MiSTer: the upstream machine (nes.v), its generated Verilog form (gen/), layer2 and TRX glue.
- [`pet`](reference-machines/pet/block.toml): Commodore PET (2001..8096, SuperPET) from Pet2001_Arty and own glue: layer2, video, memory, keys, tape, IEEE port, SuperPET registers.
- [`snes`](reference-machines/snes/block.toml): Super Nintendo from SNES_MiSTer: the upstream machine, its GHDL-generated Verilog form (gen/), Altera IP stand-ins, layer2 and TRX glue.
- [`vc20`](reference-machines/vc20/block.toml): Commodore VIC-20 from VIC20_MiSTer: layer2, the VHDL machine, TRX glue.
- [`zx-spectrum`](reference-machines/zx-spectrum/block.toml): ZX Spectrum 48/128/Pentagon from ZX-Spectrum_MiSTer: layer2, GHDL-generated Z80, TRX glue, parts shared with the CPC core (shared/).
- [`zx-spectrum-next`](reference-machines/zx-spectrum-next/block.toml): ZX Spectrum Next from the official FPGA sources: the machine top, GHDL-generated Verilog form, layer2, TRX glue (clock, I2C, SD, memory, keys).
