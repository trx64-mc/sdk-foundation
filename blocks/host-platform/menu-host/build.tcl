# Non-project build of c64_basic. Run through tools/vivado.sh or CI.
# TRX_PART picks the part (T53: xc7a100tfgg484-1 for the Ultimate 64 Elite II);
# TRX_BUILD the output directory, so builds for two parts do not overwrite each other.
set part xc7a50tfgg484-1
if {[info exists ::env(TRX_PART)] && $::env(TRX_PART) ne ""} { set part $::env(TRX_PART) }
set bdir build
if {[info exists ::env(TRX_BUILD)] && $::env(TRX_BUILD) ne ""} { set bdir $::env(TRX_BUILD) }
# capability bits 29:28: the FPGA type the app and our boot ROM read (itu.h
# CAPAB_FPGA_TYPE): 2 = XC7A50T, 3 = XC7A100T (flash layout, update, app address)
switch -glob $part {
  xc7a50t*  { set fpga_type 2 }
  xc7a100t* { set fpga_type 3 }
  default   { error "no FPGA type for part $part" }
}
set core ../vendor/icepi
set kawari $core/vicii-kawari/hdl
source ../tools/vivado_lib.tcl
source check/trx_constraints.tcl

# One flat full build (T284): the host is the whole design, no partition, no floorplan, no pblock. cores/common/av_port.v is the only
# file read from outside host/. Vivado runs in host/, so every path below is relative to it.
set common ../cores/common
file mkdir $bdir
set ::trx_build $bdir
set trx_stage ""
if {[info exists ::env(TRX_STAGE)]} { set trx_stage $::env(TRX_STAGE) }

# Gideon's VHDL the host reads ($gvhdl)
source gideon_vhdl.tcl

# The host's switches from TRX_FEATURES (unset or empty = jtag): the JTAG debug master on or off (NO_JTAG_DBG).
set trx_on {jtag}
if {[info exists ::env(TRX_FEATURES)] && $::env(TRX_FEATURES) ne ""} {
  set trx_on [split $::env(TRX_FEATURES) ", "]
}
set top_synth {}
if {"jtag" ni $trx_on}    { lappend top_synth -verilog_define NO_JTAG_DBG }

create_project -in_memory -part $part
set_property target_language Verilog [current_project]

# GTP transmitters: 1.5 Gb/s from 150 MHz picks the same PLL dividers
# (N = 20, M = 1, D = 4) as the real 1.481-1.491 Gb/s from 148.06-149.14 MHz.
trx_ip gt_hdmi xilinx.com:ip:gtwizard [list \
  CONFIG.identical_val_tx_line_rate {1.5} \
  CONFIG.identical_val_tx_reference_clock {150.000} \
  CONFIG.identical_val_rx_line_rate {1.5} \
  CONFIG.identical_val_rx_reference_clock {150.000} \
  CONFIG.identical_val_no_rx {true} \
  CONFIG.gt0_val {true} CONFIG.gt1_val {true} CONFIG.gt2_val {true} CONFIG.gt3_val {true} \
  CONFIG.gt0_val_tx_refclk {REFCLK0_Q0} CONFIG.gt1_val_tx_refclk {REFCLK0_Q0} \
  CONFIG.gt2_val_tx_refclk {REFCLK0_Q0} CONFIG.gt3_val_tx_refclk {REFCLK0_Q0} \
  CONFIG.gt0_val_encoding {None} CONFIG.gt0_val_tx_data_width {20} CONFIG.gt0_val_tx_int_datawidth {20} \
  CONFIG.gt0_val_txbuf_en {true} CONFIG.gt0_usesharedlogic {1} CONFIG.gt_val_drp {false} \
]

# The DDR2 controller is ours (ddr2_ctrl.v: ddr2_lean.v + cal_seq.v, no IP, no MIG).

# --- board glue ---
set_msg_config -id {Project 1-486} -new_severity INFO
read_verilog -sv hdmi_gtp.v
# T164 G4: the encoder is host/hdmi_enc (ce, runtime frame, PR = 0: six forked files); the three unforked ones come from the vendor tree
read_verilog -sv [list {*}[glob hdmi_enc/*.sv] hdmi_enc/hdmi.v $core/hdmi/audio_sample_packet.sv $core/hdmi/audio_info_frame.sv \
  $core/hdmi/source_product_description_info_frame.sv]
read_verilog top.v host_menu.v crypto_aesgcm.v crypto_ecc.v host_pins.v vic_scaler.v pal_ram.v hdmi_out.v av_rgb.v $common/av_port.v hdmi_timing.v mode_req.v cdce_mode.v tmds_rep.v mode_ctl.v c64u_keyboard.v bling_keyboard.v jtag_dbg.v ddr2_port.v ddr2_ctrl.v ddr2_lean.v cal_seq.v i2s_out.v trx_gain.v trx_tone.v \
  con_ring.v app_i2c.v overlay.v usb_phy.v pix_layer.v rv_dbg.v
read_verilog bling_io.v esp_ctl.v ui_buttons.v case_leds.v spdif_out.v trng.v
# Gideon's RISC-V and the blocks around it (vendor/gideon), our boot ROM package for his bootrom_8k, and ultimate_sys.vhd that puts them together.
read_vhdl -library work $gvhdl
read_xdc ddr2_pins.xdc
read_xdc pins.xdc
read_xdc gtp_pins.xdc
read_xdc usb_pins.xdc
# the SD card block's pin timing (sd-fast brings sd_pins.xdc; sd-slow has none)
if {[file exists sd_pins.xdc]} { read_xdc sd_pins.xdc }
# T239.4.2 P3: the true random generator's ring oscillators (loops allowed, kept, placed)
read_xdc trng.xdc

synth_design -top top -part $part -generic FPGA_TYPE=$fpga_type {*}$top_synth
report_utilization -file $bdir/utilization_synth.rpt
report_utilization -hierarchical -hierarchical_depth 8 -file $bdir/utilization_hier_synth.rpt
trx_check_constraints "host, before opt_design"
opt_design
# the host is slice-bound (many small blocks, each with its own clock, reset and enable): merge equivalent control sets
opt_design -control_set_merge
trx_mtim_static   ;# T259 D31: tools/vivado_lib.tcl
# The app CPU's register file -> multiplier path (rvlite, 100 MHz) failed on
# placement luck alone (run 289); patch 0006 (docs/specs/OPT-rvmul.md) pipelines
# the multiplier, the directives stay for the rest of the design.
write_checkpoint -force $bdir/opt.dcp

# One implementation pass: place, phys_opt, route, phys_opt. Returns the worst setup slack.
proc impl_pass {place_dir} {
  # T87 run 399: the global placer can fail on the cascaded USB buffer RAM (6 RAMB36 that must sit in one
  # clock-region column, [Place 30-859] "120 %" inside the host's block RAM) in one netlist and not in the
  # next; it is placement luck, so a failed placement is tried again with other directives before the
  # build gives up. A pass that places at the first try is unchanged.
  if {[catch {place_design -directive $place_dir} perr]} {
    puts "=== placement with $place_dir failed: [string range $perr 0 200]"
    set placed 0
    foreach alt {Explore AltSpreadLogic_high ExtraNetDelay_high SSI_SpreadLogic_high} {
      if {$alt eq $place_dir} continue
      if {![catch {place_design -directive $alt} perr2]} { puts "=== placement retry with $alt succeeded"; set placed 1; break }
      puts "=== placement retry with $alt failed: [string range $perr2 0 200]"
    }
    if {!$placed} { error $perr }
  }
  phys_opt_design -directive AggressiveExplore
  # T79: where routing will be tight, before the router runs (runs 705-707 hung in rip-up and reroute).
  # Run 708: the placer's table was empty (no congested window); the router's own estimate
  # (Route 35-449, printed by ci/bitstream.sh) is the next look.
  if {![catch {report_design_analysis -congestion -file $::bdir/congestion_placed.rpt}]} {
    set fh [open $::bdir/congestion_placed.rpt]
    set n 0
    foreach ln [split [read $fh] "\n"] {
      if {[regexp {^\| (North|South|East|West)|Window|INT_|CLE|Level|Congestion} $ln] && $n < 40} { puts "=== route congestion $ln"; incr n }
    }
    close $fh
  }
  set rdir Explore
  if {[catch {route_design -directive $rdir} rerr]} {
    # T79 run 718: routing gave up with conflicts left; where are they? (driver site of each
    # conflicted net, counted per clock region and per 8 x 25 slice window)
    set cn [get_nets -quiet -hier -filter {ROUTE_STATUS == CONFLICTS}]
    puts "=== route conflicts: [llength $cn] nets"
    set reg [dict create]; set win [dict create]; set nm [dict create]
    foreach n $cn {
      set d [get_cells -quiet -of_objects [get_pins -quiet -of_objects $n -filter {DIRECTION == OUT && IS_LEAF}]]
      if {[llength $d] == 0} { continue }
      set site [get_property LOC [lindex $d 0]]
      if {$site eq ""} { continue }
      set cr [get_property CLOCK_REGION [get_sites $site]]
      dict incr reg $cr
      if {[regexp {X(\d+)Y(\d+)} $site -> sx sy]} { dict incr win "[expr {$sx / 8 * 8}]-[expr {$sy / 25 * 25}] ([lindex [split $site _] 0])" }
      dict incr nm [join [lrange [split $n /] 0 2] /]
    }
    foreach {k v} [lsort -stride 2 -index 1 -integer -decreasing $reg] { puts "=== route conflicts region $k: $v" }
    set i 0
    foreach {k v} [lsort -stride 2 -index 1 -integer -decreasing $win] { if {[incr i] > 25} break; puts "=== route conflicts window x-y $k: $v" }
    set i 0
    foreach {k v} [lsort -stride 2 -index 1 -integer -decreasing $nm] { if {[incr i] > 25} break; puts "=== route conflicts module $k: $v" }
    error $rerr
  }
  phys_opt_design -directive AggressiveExplore
  set p [get_timing_paths -setup -max_paths 1]
  if {[llength $p] == 0} { return 1000.0 }
  # a few picoseconds short (run 735: -0.007 ns on the RISC-V cache): more post-route
  # optimisation, minutes, instead of a second placement
  foreach d {AlternateReplication AggressiveFanoutOpt} {
    if {[get_property SLACK $p] >= 0} break
    phys_opt_design -directive $d
    set p [get_timing_paths -setup -max_paths 1]
    puts "=== post-route phys_opt $d: WNS [get_property SLACK $p] ns"
  }
  return [get_property SLACK $p]
}

# The chip is ~99.9 % slices, so placement decides timing. A failed first pass gets a
# second one with directives that spread logic / pessimise net delay, from the same
# post-opt checkpoint; the better of the two is kept (docs/architecture-reset-2026-10-05.md).
set pdir ExtraTimingOpt
set wns [impl_pass $pdir]
puts "=== impl pass 1 ($pdir): WNS $wns ns"
# The second placement only when the first misses (Alex 2026-10-11: 60 min a run
# is too long; green runs stay one pass). Runs 735/736: the RISC-V instruction cache loop (tag RAM ->
# compare -> next fetch address) is layer 1's critical path in every build (+0.138, +0.103, -0.007 ns).
if {$wns < 0} {
  write_checkpoint -force $bdir/routed_pass1.dcp
  set best $wns
  set best_dcp $bdir/routed_pass1.dcp
  foreach dir {AltSpreadLogic_high ExtraNetDelay_high} {
    open_checkpoint $bdir/opt.dcp
    set w [impl_pass $dir]
    puts "=== impl pass ($dir): WNS $w ns"
    if {$w > $best} {
      set best $w
      write_checkpoint -force $bdir/routed_alt.dcp
      set best_dcp $bdir/routed_alt.dcp
    }
    if {$w >= 0} { break }
  }
  open_checkpoint $best_dcp
  puts "=== kept: $best_dcp (WNS $best ns)"
}
write_checkpoint -force $bdir/routed.dcp
trx_axss
write_bitstream -force $bdir/c64_basic.bit
puts "=== bitstream: $bdir/c64_basic.bit"
report_utilization -file $bdir/utilization.rpt
report_utilization -hierarchical -hierarchical_depth 8 -file $bdir/utilization_hier.rpt
report_timing_summary -max_paths 5 -file $bdir/timing.rpt
# Analysis for the next change: where it is tight and what Vivado would do about it.
if {[catch {report_design_analysis -congestion -complexity -timing -max_paths 10 -file $bdir/design_analysis.rpt} e]} {
  puts "report_design_analysis: $e"
}
# Clock-domain crossings (check only, not a gate yet): summary plus every crossing with its safety class.
if {[catch {report_cdc -details -file $bdir/cdc.rpt} e]} {
  puts "report_cdc: $e"
}
if {[catch {report_qor_suggestions -max_paths 20 -file $bdir/qor_suggestions.rpt} e]} {
  puts "report_qor_suggestions: $e"
}
# the SD pins: timing of the card's data into the IOB flop, the pins' placement (empty with sd-slow: no flop in the IOB, no constraint)
catch {report_timing -from [get_ports SD_MISO] -delay_type min_max -max_paths 2 -file $bdir/sd_timing.rpt} e
catch {report_timing -to [get_ports {SD_MOSI SD_SSn SD_CLK}] -delay_type min_max -max_paths 4 -append -file $bdir/sd_timing.rpt} e
catch {report_io -file $bdir/sd_io.rpt} e
# every endpoint that fails, worst first, one path each
report_timing -delay_type max -max_paths 60 -nworst 1 -slack_lesser_than 0 -sort_by slack -file $bdir/timing_neg.rpt
puts "=== done"
