# cores/c128 provenance (T113)

Spec: `docs/specs/T113-c128-core.md` (D1, §5). Third-party files keep their headers and are TREX-internal until the licence question is settled
(T113 Q9: "We use them, as all MiSTer and daughter projects do too", translated). Sources were read outside this repository
(MiSTer-devel/C128_MiSTer at `9bc3c5d`, 2026-09-10); `releases/` and `mra/` of that repository, which hold ROM images and bitstreams, were never fetched.
`tools/check_c128_tree.py` (bench `sim/run_scan.sh`, scenario S1) checks this file against the tree: every source file is listed here, the third-party
files carry their header, no ROM-like file is present.

## Taken from MiSTer-devel/C128_MiSTer (header kept)
- `vdc/vdc_top.sv`, `vdc/vdc_signals.sv`, `vdc/vdc_signals_h.sv`, `vdc/vdc_signals_v.sv`, `vdc/vdc_ramiface.sv`, `vdc/vdc_video.sv`: `rtl/vdc856x/`
  (Erik Scheffers, no licence text). Edits: `output` ports that are assigned in procedures become `output reg` (`vdc_top.sv` `db_out`;
  `vdc_ramiface.sv` `reg_ua reg_wc reg_da reg_ba busy rowbuf attrbuf charbuf dispaddr`); `vdc_signals_h.sv` / `vdc_signals.sv` / `vdc_top.sv` (T113 D1, T257): `reg_cdh` and `reg_hss` wired through, the capture window opens on the dot `ps` where the first character is loaded (`vstart`); `vdc_video.sv`: the scalar-port variant under
  `ifdef VERILATOR` is now under `VDC_SCALAR_BUFS` (never defined; it did not match `vdc_top.sv`'s array connection under Verilator 5).
  `vdc_top.sv` (T257 D12, 2026-12-06): the dot enable is no longer `clkdiv` (every second clock, 15.764 MHz at PAL) but an exact rational accumulator of the machine clock for 16.000 MHz, constants per System Mode (`facc`, `fn`, `fd`, `ffire`; double width takes every second pulse, `ftog`), and the new input `vmode`; no other VDC file changed.
  `vdc_top.sv` (T257 fault 10): the interlace field flag `ilace[0]` is `vmid` (this field's vsync began half a line after an hsync, three flip-flops), no longer `~vfield`; (T257 fault 9) the outputs `sync_h`, `sync_v` (the syncs before the polarity bits) for the frame writer's window in `c128_x.v`.
  `vdc_signals_h.sv` / `vdc_signals.sv` / `vdc_top.sv` (T257 fault 5 review, 2026-12-06): the outputs `hmode` (= R25[7:4], `vdc_top.sv` only) and `hps` = `ps` (the wire of `vdc_signals_h.sv` that places the visible column's first dot: R25[3:0] of the line, double-width rule), led out through the three modules, read by `c128_x.v`; no logic changed.
  `vdc_top.sv` (T257 fault 5): R25[3:0] is taken once per line into `hss_l` (at the end of the last column), and the picture logic reads `hss_l`; the R25 read-back stays `reg_hss`.
  `vdc_signals_v.sv`: the `field` output and the interlaced-bitmap rule at the frame wrap (T113 D11; T257 fault 2: no line is fetched before row 1, so the
  second field carries on right after the first).
  `vdc_signals.sv` (T257, 2026-12-06): `vSyncStartF1`'s column `(hp + (reg_ht>>1) - 1) % reg_ht` is reduced by repeated subtraction into the register `f1_col` (the combinational divider failed timing once the vsync was used).
- `c128_mmu8722.vhd`: `rtl/mmu8722.vhd` (same author/terms). Edits: `crBank` expression parenthesised (width mismatch), port `do` renamed `dout`
  (`do` is a Verilog keyword), the `case page(15 downto 14)` ends in `when others` (GHDL), the negative-control define `C128_MUT_ONEBANK` in `c128_map.v`.
- `z80/cpu_z80.vhd`: `rtl/cpu_z80.vhd` (Erik Scheffers). Edits: `work.T80pa` instantiated as an entity, port `do` renamed `dout`, the reset inverted in a
  signal (`RESET_n => reset_n_s`; GHDL: "actual expression must be globally static").
- `z80/T80.vhd`, `T80_ALU.vhd`, `T80_MCode.vhd`, `T80_Pack.vhd`, `T80_Reg.vhd`, `T80pa.vhd`: `rtl/t80/` (Daniel Wallner 2001-2002, BSD-style; Sorgelig 2018).

## Taken from eilers/c128Mega65 (T257, header kept; GPL v3, Stefan Eilers and Jeff Flitton, read at `ef48a75`, 2026-11-11)
The side-effect-free read-back of the VDC (their `vdc_top.sv` / `vdc_ramiface.sv` / `vdcram.v` under `CORE/C128_MiSTer/rtl/vdc856x/`, a MEGA65 edit of Erik Scheffers' files):
- `vdc/vdc_top.sv`: the ports `dbg_addr`, `dbg_ram`, `dbg_reg`, the function `regval()` (R0-R37 without a read's side effects) and the `dbg_reg` process (38 = status, 39 = selected register),
  copied from their `vdc_top.sv:290-345`; `status` is a wire there as in theirs. Since T257 fault 3 the `dbg_reg` process runs on our `dbg_clk` (the ungated sys_clk), not on the machine's clock. The read values equal our `db_out` case (checked register by register, 2026-11-23).
- `vdc/vdc_ramiface.sv`: the ports `dbg_addr`, `dbg_do` and the two lines that connect the second RAM port through `shuffleAddr` (their `vdc_ramiface.sv:35-37,110-112`); their `dbg_rd` is not taken.
- `vdc/vdcram.v`: the idea and the port names `addr_b` / `dao_b` of their second read port; the code is ours (it reads every clock, no `rd_b`; since T257 fault 3 port B has its own clock `clk_b`, the ungated sys_clk).
Not taken: `vdc_peek.vhd` (the MEGA65's HyperRAM/REST window), their `vdcram.v` read gating, `dbg_rd`, the `clkdiv` move. The request/answer engine (`c128_x.v`, `vk_*`) and the register window (`c128_regs.v` 100-143) are ours.

## Taken from eilers/c128Mega65 (T170)
- `c128_iecfs.v`: from eilers/c128Mega65 (`CORE/C128_MiSTer/rtl/fpga64_sid_iec.vhd:1189-1202`, commit `ef48a75`, 2026-11-11; GPL-3.0; Stefan Eilers), which carries Erik Scheffers'
  MiSTer-devel/C128_MiSTer (Release 20240904, `5f0bdb4`; file header: Peter Wendrich 2014, Dar 2014, Alexey Melnikov 2021, Erik Scheffers 2022, no licence text). Taken: the
  fast serial wiring equations (`fs_o`, `fclk_o`, `iec_data_o`, `iec_srq_n_o`, `fs_i`, `cia1_flag_n`, `cia1_cnt_i`, `cia1_sp_i`), written again in Verilog in our polarity; no line of
  VHDL is copied, so there is no header to keep. The file was read outside this repository.

## Ours (written for this project, or copies of our own tree)
- `vdc/vdcram.v` (replaces the Intel altsyncram instance; T257: a second read port after the MEGA65 core's, see above), `vdc/vdc_cpu.v` (the CPU-visible part of the VDC, variant 2, not used by the core).
- `c128_map.v`, `c128_x.v`, `c128_keys.v`, `c128_regs.v`, `c128_rgbi.v`, `c128_romc.v`, `c128_rome.v`, `c128_chr.v`, `c128_joyswap.v` (T157), `c128_act.v` (T194): ours.
- `c128_ramd.v`, `c128_ddrx.v` (T140 D25/D27, the RAM in the DDR2; `c128_ddrx.v` replaces `c128_rome.v` in that build): ours. `c64_mem_c128d.v`: copy of `c64_mem_c128.v` with the RAM behind `c128_ramd.v`;
  `dma_win_c128.v`: copy of `cores/c64u/dma_win_c64u.v` that waits for the RAM port's answer.
- `cart_slot_c64u.v`, `cart_fill_c64u.v`, `slot_port_c64u.v`, `c64_turbo_c64u.v` (T257 D11, 2026-11-23): copies of the files of the same names in `cores/c64u/` (first line names the source; content unchanged), so the C128 reads nothing of the c64u tree for them.
  `cart_slot_c64u.v` and `cart_fill_c64u.v` are read but unused while the define `NO_CART_EMU` is set (the mono build sets it); they stay so the define is switchable.
- `pot_port.v` (T277, 2026-12-02): TRX64-Ultimate's `cores/trx_sid/rtl/pot_port.v` (U29 D8, `461db43`), taken byte for byte (sha256 `f3eb1f50...200d08a7`) and changed since (T269 D9, 2026-12-03: the input `port2`, the generator on port 2 while the joystick swap is set; a later sync must carry it),
  ours; port 1's POT lines crossed (X from `cmp[1]`, Y from `cmp[0]`). `cores/c64u/pot_port.v` (the c64scpu's) keeps the old order.
- `sid_api_c128.sv` (T308): copy of `vendor/icepi/c64_redip_sid/sid_api.sv` (reDIP-SID, Dag Lem, CERN-OHL-S v2; the vendor file is host-pinned, so not edited) as module `sid_api_c128` with five more inputs, the 6581 filter curve (FC base and offset) of SID 1 and SID 2 that the vendor text fixes to 245 / -780 and 240 / -785, and SID 2's own model `sid2_model` (T308 D8; the vendor text gives both engines `sid_model`, which is SID 1's here). `c64_redip_sid_pot_c128.v` (T308): copy of `cores/c64u/c64_redip_sid_pot.v` (itself the vendor wrapper with `pot_dis`, T269) as module `c64_redip_sid_pot_c128` around `sid_api_c128`, with the same five inputs. Nothing else differs from their sources.
- `c128_pixw.v`: copy of `cores/c264/rtl/trx/c264_pixw.v` (ours) for the VDC's 640-dot picture, every line written twice, three buffers, 7 bit word counter; T257: frames of up to 240 lines, the rows after a shorter frame written black (ours).
- `vicii_c128.v`: copy of `vendor/icepi/vicii-kawari/hdl/vicii.v` (Kawari, GPL-3.0-or-later). Two changes: the dot phase (`dot_rising`) stops while `stall` is up and the enable
  the dot-clocked logic sees is 0 then (the original lets raster_x count on while only the PHI generator stops: a stall of the ROM line cache moved the VIC against the CPU);
  the input `fast` (the 2 MHz mode) keeps AEC with PHI, so no badline or sprite DMA takes the CPU half then (T257 fault 4).
- `vicii_kawari_c128.v` (T257 fault 4): copy of `vendor/icepi/vicii_kawari.v` (GPL-3.0-or-later), module `vicii_kawari_c128`, with the input `fast` passed to the VIC;
  the build reads it in place of the original (`core_sources.tcl`, `sim/build_machine.sh`).
- `c64_bus_arbiter_c128.v`, `c64_pla_c128.v`, `cpu6510_c128.v`: copies of `vendor/icepi/c64_bus_arbiter.v`, `c64_pla.v`, `cpu6510.v` (GPL-3.0-or-later) with the
  C128 map, the 2 MHz bus cycles, the 8502's port bit 6. T306 (#335): a write of the 8502 to `$0000`/`$0001` leaves the VIC-II's phi1 byte in RAM
  (`cpu_port_wr` from `c64_top_c128.v`; the arbiter does not drive the bus with the CPU's byte, `ram_din = cpu_port_wr ? last_bus : cpu_dout`), taken 1:1 from
  TRX64-Ultimate-Kawari commit 8012854b3 (its issue 1, as TRX64-Ultimate PR #30); here `cpu_port_wr` also leaves out the Z80's cycles.
- `c64_top_c128.v`, `c64_core_c128.v`, `c64_mem_c128.v`, `layer2_c128.v`: copies of the `cores/c64u` files, cut down and extended.
- `mono/c128_avout.v` (T140, T259 P5): ours. The words come from `cores/common/av_port.v` and `av_guard.v` (T259 P5, ours, written from the standards);
  the T140 encoder `mono/c128_yc.v` (derived from `vendor/mister/yc_out.sv`, GPL-2.0-or-later) and `mono/c128_avpins.v` are gone with it.
- `mono/top.v` (T140 D1, T164 WP18): copy of the host copy's `top.v` (`mono/host/top.v`, the A500's set) with the A/V port added and `c64_type` 1 (`mono/top.v.diff`). The Ethernet cut of T140 Q2b is the host's `NO_NET` / `g_net`; the C128 fork of `ultimate_sys.vhd` is gone.
- `iec_bus_c128.v` (T170): copy of `cores/c64u/iec_bus_c64u.v` (ours) with the SRQ line and the trace taps; T170 D8: drive A pulls and hears SRQ too (the burst clock of a 1571). `c128_iecfs.v` (above), `c128_iectrace.v` (T170 D2, the bus trace): ours.
- `drive/mm_drive_cpu.vhd`, `drive/drive_registers.vhd`, `drive/mm_drive.vhd` (T170 D8, 2026-12-05): copies of the files of the same names in `cores/c64u/gideon/` (Gideon's 1541ultimate, `fpga/1541/vhdl_source/`,
  headers kept) with the 1571 put back: the three files are byte for byte the state before commit `18e44da6e` (T103 Q3), made by applying that commit's diff in reverse (the 1571 bundle `m(1)` of
  `mm_drive_cpu` - decode, VIA 1 port A, fast serial, side, 2 MHz - the drive type register's bit 0, the GCR floppy's side input in `mm_drive`). The c64u core and every other core keep
  `cores/c64u/gideon/` and their build keys. `drive/c128_drive_l2.vhd`: ours, a copy of the entity `c64u_drive_l2` of `cores/c64u/gideon/c64u_l2.vhd` with the ports `iec_srq_i` / `iec_srq_o`
  (`fast_clk_i` / `fast_clk_o` of `mm_drive`); `layer2_c128.v` instantiates it, `core_sources.tcl` and `mono/build_mono.tcl` read these four files in place of the c64u ones.
- `mono/` (the flat build `build_mono.tcl`, `iec_srq_pins.xdc` (T170, the SRQ input's ball), `stubs/`, `reports/`), `sim/` (benches), `core.toml`, `core_sources.tcl`, `c64_core_ooc.xdc`.
- Unmodified files are read in place from `vendor/icepi`, `cores/c64u`; nothing there is edited.
- Variant switches: `TAPE`, `SOCK_AUDIO`, `Z80`, `SID2`, `VDC64`, `ROM_P2`, `RAM_P2`, `ROM_CACHE`, `MONO`, `VDC_WHOLE`; negative-control defines `C128_MUT_ONEBANK`,
  `C128_MUT_FASTC64`, `KEYS_MUT_NOCBM`, `ROMC_MUT_*`.
- VDC benches (S8, S9, T257 S4-S6): `sim/run_vkpeek.sh` (the read-back), `sim/run_vdc.sh` + `sim/vdc_model.py` (independent model from the 8563 programmer's reference), `sim/run_pixw.sh`,
  `sim/run_techtech.sh` (T257 fault 5 reopened, the dot oracle of R25[3:0] per line), `sim/run_vdcsw.sh` (T257 fault 5; needs the demo's data, never in the repository) and `sim/run_ruler.sh` (T257 fault 4; needs the real ROMs, local only).

No ROM byte is in this tree.
