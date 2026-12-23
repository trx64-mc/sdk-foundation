# large-core-host: the reference copy and where the other copies deviate

Origin: TRX64U MultiCore, the 14 copies `cores/<id>/mono/host/` (commit in `block.toml`), the `blocks/host/` copy of `trx64-mc/core-example` (as of MultiCore 2fa7d7f0) and the menu bitstream's `host/` (T284).
Nothing here was merged or corrected: every file of every copy is reproducible from this block (the primary file, or the named variant). Checked 2026-12-20 by hash: 898 files of the 14 copies, 0 not found.

## How the reference was chosen (measured)

70 distinct file names occur in the 14 copies. 48 are byte-identical in every copy that has them; 22 differ in at least one copy. Counting, per core, the files
whose bytes equal the most common version of that file (of the 25 files that differ anywhere): snes 21, c264 20, cpc 20, pet 20, zx 20, zxnext 20, amiga 19, nes 19, amiga1200 18,
neogeo 17, diag 15, vc20 15, c128 11, c64scpu 10. The SNES copy is the reference (`files` of the block).

Caveats, so nobody takes the reference for the newest of everything:
- `hdmi_out.v` of the SNES copy carries two registers (`e_fwm1`, `e_ey`) that are in no other copy (timing fix of run 46184832797, `provenance/snes.FROM`).
- The VC20 copy (and with it core-example) is newer than the reference in `pix_layer.v` (the host's T283 D4 timing registers), `hdmi_out.v` (`pix_rst_t`), `hdmi_enc/hdmi.v` (`ey_m1`) and has the hotkey mask (`app_input.v`, `ultimate_sys.vhd`, T181 D2).
- The Neo Geo copy is older: no `trx_tone.v`, no tone register, 24-bit `trx_gain.v`.
- Every copy has its own `overlay.v` only for two lines (the `$readmemh` path of the fonts points into the copy's own `mem/` folder). That line is counted in every core's tally below; it is not a functional deviation.
- `variants/<core>-fork/` are the files a core builds INSTEAD of its `mono/host` copy: `mono/top.v` of c128, c64scpu and diag, and `mono/cache_cfg_pkg.vhd` of c128, c64scpu and neogeo (the build scripts read these; see each core's `provenance/<core>.FROM`).
- `variants/host/` is the menu bitstream's `host/` file where the same name exists (it has no machine); `variants/core-example/` is the example's copy.

## Per file

| File | Variant (used by) | What differs, read from the diff |
|---|---|---|
| `overlay.v` | every core | font `$readmemh` paths point into the copy's own `mem/` |
| `top.v` | amiga, amiga1200 | `av_v60` from the line count of layer 2's raw `hs`/`vs` inside top.v (two flops into `cpu_clk`); `core_fr_tgl` (layer 2 frame event `drive_dbg[255]`) to `hdmi_out` for hdmi_timing FOLLOW (T188 D3) |
| | c128, diag (host copy) / c64scpu | no `AVID_*` ports and no A/V DAC forwarding: the analogue output of these cores is their own (see forks) |
| | c128-fork, c64scpu-fork | `mono/top.v` built instead: the core's own A/V output (`c128_avout.v`, `c64scpu_avout.v`) switching the one `av_port` between the VIC raster and the scan-out |
| | diag-fork | `mono/top.v` built instead: pin bank `diag_slot_pads` for the cartridge port, C2N, paddles, IEC, SID lines (T260) |
| | c264, cpc, pet, zx | `av_v60` comes from layer 2 (TED, Gate Array, PET, ULA rate); pet and zx hand `vmode_sys` to layer 2; comments |
| | zxnext | `av_v60` as `l2_av_v60`, `vmode_sys` to layer 2 |
| | neogeo | no tone preset (`trx_tone`, `tone_sel`); `av_v60` taken from clk48 through two flops into `cpu_clk` |
| | nes | PPU raw syncs counted in top.v (`l2_av_hs/vs`), `av_rate.v` decides until the first frame (T259 D34) |
| | vc20 (core-example: other lines) | hotkey mask wires (T181 D2), a register stage for the drive/GCR io window |
| `hdmi_out.v` | amiga, amiga1200 | `hdmi_modes_amiga.vh` (rows 12..14, T234), `core_fr_tgl` in, `av_std` unused |
| | c128, c64scpu | own A/V path: `av_mode`/`av_menu` out, `av_rmode`/`av_rstd` in, `avx_*` out; c64scpu also the VIC lock ports (`c64_type`, `core_decouple`, `vmode`) of U16 |
| | c264, cpc, pet, zx | A/V standard from the machine's rate (`av_v60` port order, `av_std` not used) |
| | diag | audio variants of T275 (`aud_cfg`, `aud_req_tgl`, `aud_hold`); no `av_rgb` (no scan-out A/V) |
| | neogeo | `av_rgb #(.AW(7))` instead of `#(.PORT(1))` |
| | nes, zxnext | `av_rgb` with default parameters; no `e_fwm1`/`e_ey` registers |
| | vc20, core-example | `pix_rst_t` register (`DONT_TOUCH`) |
| | host | menu bitstream: no scaler/A/V ports of a machine |
| `mode_req.v` | amiga, amiga1200 | `hdmi_modes_amiga.vh`; `av_std` held (T259 D8) |
| | c128 | `av_menu` bit (0x4F0A b4) for the core's own A/V path, no `av_col` |
| | c64scpu | version 3 register map (read of 0x4F0A stays the scale), `fstart` input instead of `c64_type` |
| | diag | no A/V registers (`av_mode`, `av_col`, `av_std` outputs absent) |
| | nes | `av_std` held (not used); `av_reg` read back at 0x4F0A |
| | c264, cpc, zx, zxnext, vc20 | 2 to 4 lines (comments) |
| `pix_layer.v` | amiga, amiga1200 | T316 fetch margin (an HDMI line request pauses an A/V line in flight); older than the host's T283 D4 timing registers |
| | c128 | the core's own: format 3 (VIC capture, 13-word rows, three slots, two-port palette, T194) |
| | diag | no A/V requester (older base) |
| | vc20, core-example, host | the host's version with the T283 D4 timing registers (`f_hsm_ch`, `f_fmt2_c`, `ys_hit`) |
| `hdmi_timing.v` | amiga, amiga1200 | `FOLLOW` parameter (frame follows the core's frame event) |
| | c128 | `vtot_m1` from the registered `yact0 + vact` (timing fix, run 1142) |
| | neogeo | `htot_m1`/`vtot_m1` from registered values (run 46184832797) |
| | c64scpu | U16 file: `scpu_hdmi_modes.vh`, no `align` input |
| | ddt_mandel | (not in this block: its reduced host has its own copy) |
| `cdce_mode.v` | amiga, amiga1200 | includes `hdmi_modes_amiga.vh` |
| | c64scpu | U16 file with `scpu_hdmi_modes.vh` |
| `vic_scaler.v` | c64scpu | U16 scaler (Integer, Fit, Fill; lock to the VIC frame) |
| `c64_text.v` | c64scpu | U16 version (SPDX header; 32 lines differ, mostly the geometry comment; code not compared line by line) |
| `av_rgb.v` | pet, neogeo | line buffers as distributed RAM (no RAMB36 left in these cores) |
| | host | 1 line |
| | (absent) | diag has no `av_rgb.v` |
| `trx_gain.v` | neogeo | 24-bit input (no tone filter before it) |
| `ultimate_sys.vhd` | neogeo | no `tone_sel` register (0x51) |
| | c128 | `ram_style block` on the page RAM (T140 D29) |
| | vc20, core-example | hotkey mask registers 0x60..0x6A (T181 D2) |
| | host | menu bitstream (no machine ports) |
| `app_input.v` | vc20, core-example | hotkey mask hiding action keys from the core (T181 D2) |
| `bootrom_pkg.vhd` | vc20, core-example, host | a different build of the RISC-V boot ROM (the words differ) |
| `pins.xdc` | diag | `DRIVE 4`/`SLOW` on the open-drain joystick pads |
| | vc20 | adds the A/V DAC pins (T265 P4); core-example / host: their own |
| `ddr2_port.v` | c128 | one comment (cart_fill tied off with `NO_CART_EMU`) |
| `cdce_mode.v`, `hdmi_gtp.v`, `tmds_rep.v`, `gtp_pins.xdc`, `hdmi_timing.v`, `hdmi_enc/*` | ddt_mandel | a 7-file reduced host in `reference-machines/ddt-mandelbrot/mono/host/`, not a large-core host |
| `hdmi_enc/*` | c128, c64scpu | the six encoder modules renamed `trx_*` (module names) |
| | diag | T275 audio variants (`aud_cfg`, sample rate select, CTS measurement); extra files `audio_sample_packet.sv`, `cts_fix_calc.sv` |
| | vc20, core-example, host | `hdmi.v` with the `ey_m1` register |
| | nes | `packet_picker.sv`: comment text only (same wrap fix as the others) |
| `gideon_vhdl.tcl` | core-example, host | other path roots |
| `bling_keyboard.v` | core-example, host | 3 lines |
| `rv_icache.vhd`, `rv_dcache.vhd` | host | 1 line each |
| `cache_cfg_pkg.vhd` | c128-fork, c64scpu-fork, neogeo-fork | the core's own cache sizes (`mono/cache_cfg_pkg.vhd`) |

## Files only some copies have

- `aud_mon.v`, `hdmi_enc/audio_sample_packet.sv`, `hdmi_enc/cts_fix_calc.sv`: diag only (T275).
- `av_rate.v`: nes only (T259 D34).
- `hdmi_modes_amiga.vh`: amiga, amiga1200. `scpu_hdmi_modes.vh`: c64scpu.
- `hdmi_modes.vh`: the other 11 copies (identical); `mem/ovl_font8.mem`, `mem/ovl_font12.mem`: all 14.
- `trx_tone.v`: all but neogeo. `av_rgb.v`: all but diag.
- `contract/layer2_ports.txt` and `contract/VERSION`: the port list `top.v` offers the machine (from core-example, generated there from a reference core in the partition days; version 2).

## Edited in the kit after the copies were taken: the SD card port (T322 D5)

The one change that is not a copy of what a core builds today. `ultimate_sys.vhd` (the primary file and the variants c128, neogeo, vc20, host) instantiates `sd_port` as `i_sd`
where the cores' copies still instantiate Gideon's `spi_peripheral_io`, the memory arbiter has five ports (Ethernet, WiFi, USB, SD, CPU) where the copies have four, and the VHDL lists
(`gideon_vhdl.tcl`, `variants/core-example`, `variants/host`) add the files of the SD block the core holds (`sd_phy.vhd`, `sd_stream.vhd`, `sd_port.vhd`) before `ultimate_sys.vhd`.
The same three hunks are in all five `ultimate_sys.vhd`; the hunks do not touch any other difference listed above. `sd_port` is the block `sd-slow` (the default of a core) or `sd-fast` (second choice); with `sd-slow`
the core's register behaviour and pins are what the copies have, byte for byte (`tests/gateware/sd/run_compare.sh`). A core that stays on its present copy is not touched.
