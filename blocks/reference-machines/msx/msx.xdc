# SPDX-License-Identifier: GPL-3.0-or-later
# Timing of the MSX core's own clock (rtl/msx_clk.v; docs/specs/msx-architecture.md 2.3, 9.5). tools/build_core.tcl reads every *.xdc of the core's
# folder after the host's constraints.
#
# The fifth MMCM of the XC7A50T makes msx_free (21.477273 MHz) from the host's 100 MHz cpu_clk; msx_clk is a BUFGCE copy of the same output, so both
# are one clock object. Vivado derives it from cpu_clk, with a related period of 5 x 44 / 47.25 cpu_clk clocks, and would time every path between them
# against the worst edge pair. None of those paths is timed: the two domains meet only where msx_clk.v and msx_regs.v put a synchronizer or a
# handshake, or where the data is quasi-static by construction:
#   - toggles and their acknowledges (the key event, the status word's request, the statistics' window and snapshot): two or three flops on the
#     receiving clock; the data beside a toggle is set a clock of its own before the toggle moves and stays until its acknowledge;
#   - the loader bus (ld_we, ld_addr, ld_wdata on cpu_clk) into the tables WP-R1 reads on msx_clk: written only while CTRL b2 holds the machine in
#     reset and read after STATUS b3 (4,096 machine clocks later), never while the machine runs; the tables are LUT RAM with a write clock cpu_clk
#     and an asynchronous read, so no path between them is meaningful;
#   - CTRL b0 and b2, the halt and the LEDs: single bits through two flops, quasi-static.
# The one group declares msx_free asynchronous to every other clock of the design; the host's own groups (blocks/host/pins.xdc) do the same for theirs.
set_clock_groups -asynchronous -group [get_clocks -of_objects [get_pins -hier -filter {NAME =~ *mmcm_msx/CLKOUT0}]]
