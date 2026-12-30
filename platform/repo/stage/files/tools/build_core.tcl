# SPDX-License-Identifier: GPL-3.0-or-later
# A core of this repository as a large core (T279.1 P-4, P-6; MultiCore T284 D1): the host top (host/top.v) and the core's module
# layer2_<id> (renamed to `layer2`, the module top.v instantiates) in ONE design of the XC7A50T: no partition, no out-of-context checkpoint.
# The flow and the file list are MultiCore's large-core build (cores/vc20/mono/build_mono.tcl of MultiCore f598d1f3b); the difference is
# where the files come from: tools/build_core.sh stages this repository's files by cores/<id>/stage.toml in MultiCore's shape, and Vivado runs in
# the stage's host/, so every host file is read by its bare name as MultiCore's host/build.tcl reads it, unedited.
# A core that needs another flow puts its own cores/<id>/build.tcl next to its core.toml; build_core.sh takes that one first.
#
# Environment (set by tools/build_core.sh):
#   TRX_CORE      the core's id                       TRX_BUILD   the output directory under the stage's host/
#   TRX_RTL       the core's RTL files (paths relative to cores/<id>/, in order)
#   TRX_FEATURES  host blocks: a list of uci, jtag, streams (default "jtag")
#   TRX_DEFS      extra Verilog defines for the whole design, space separated
#   TRX_VHDL2008  true: every .vhd of TRX_RTL is read with -vhdl2008 (default: not)
#   TRX_INCLUDE_DIRS  directories (relative to cores/<id>/) added to synth_design -include_dirs
#   TRX_STOP      synth | place | route (default route = also writes the bitstream)
set part xc7a50tfgg484-1
set fpga_type 2
set id $::env(TRX_CORE)
set bdir $::env(TRX_BUILD)
set stop route
if {[info exists ::env(TRX_STOP)] && $::env(TRX_STOP) ne ""} { set stop $::env(TRX_STOP) }
set core ../vendor/icepi
set common ../cores/common
set cdir ../cores/$id

file mkdir $bdir
set ::trx_build $bdir
set ::env(TRX_MONO) 1
source ../tools/vivado_lib.tcl
# the host's VHDL list: Gideon's RISC-V and the blocks around it, the boot ROM package, the drive glue, ultimate_sys.vhd ($gvhdl)
source gideon_vhdl.tcl

set trx_on {jtag}
if {[info exists ::env(TRX_FEATURES)] && $::env(TRX_FEATURES) ne ""} { set trx_on [split $::env(TRX_FEATURES) ", "] }
set defs {}
if {"uci" ni $trx_on}     { lappend defs NO_UCI }
if {"jtag" ni $trx_on}    { lappend defs NO_JTAG_DBG }
if {"streams" ni $trx_on} { lappend defs NO_STREAMS }
if {[info exists ::env(TRX_DEFS)]} { foreach d $::env(TRX_DEFS) { lappend defs $d } }
set defs [lsort -unique $defs]
set synth_defs {}
foreach d $defs { lappend synth_defs -verilog_define $d }
puts "=== core $id: defines $defs"

create_project -in_memory -part $part
set_property target_language Verilog [current_project]
set_msg_config -id {Project 1-486} -new_severity INFO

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

# the host (MultiCore's large-core file list)
read_verilog -sv hdmi_gtp.v
read_verilog -sv [list {*}[glob hdmi_enc/*.sv] hdmi_enc/hdmi.v $core/hdmi/audio_sample_packet.sv $core/hdmi/audio_info_frame.sv \
  $core/hdmi/source_product_description_info_frame.sv]
read_verilog [list top.v vic_scaler.v pal_ram.v hdmi_out.v hdmi_timing.v mode_req.v cdce_mode.v tmds_rep.v mode_ctl.v c64u_keyboard.v \
  bling_keyboard.v jtag_dbg.v ddr2_port.v ddr2_ctrl.v ddr2_lean.v cal_seq.v i2s_out.v trx_gain.v trx_tone.v portlock_clk.v esp_ctl.v ui_buttons.v \
  con_ring.v pktport_host.v app_i2c.v overlay.v usb_phy.v $common/iec_bus.v \
  cart_fill.v $common/trx_io.v $common/trx_sys.v $common/dma_win.v pix_layer.v av_rgb.v c64_text.v $common/trx_engine.v \
  $common/drv_dbg.v app_input.v rv_dbg.v bling_io.v case_leds.v reu_ddr_map.v dfx_decouple.v]
# the S/PDIF encoder (T385): a host copy from before it has no such file, and its top.v does not name the module
if {[file exists spdif_out.v]} { read_verilog spdif_out.v }
read_vhdl -library work $gvhdl
# the A/V port's encoder, which av_rgb.v instantiates
read_verilog [list $common/av_port.v]

# the core: layer2_<id>.v becomes the module "layer2" that top.v instantiates
set fh [open $cdir/layer2_$id.v]; set txt [read $fh]; close $fh
set n [regsub "module layer2_$id " $txt {module layer2 } txt]
if {$n != 1} { error "layer2_$id.v: 'module layer2_$id ' not found exactly once" }
set fh [open $bdir/layer2_mono.v w]; puts -nonewline $fh $txt; close $fh
set rtl {}
if {[info exists ::env(TRX_RTL)]} { foreach f $::env(TRX_RTL) { lappend rtl $cdir/$f } }
set v2008 {}
if {[info exists ::env(TRX_VHDL2008)] && [string tolower $::env(TRX_VHDL2008)] eq "true"} { set v2008 -vhdl2008 }
foreach f $rtl {
  if {[string match *.vhd $f] || [string match *.vhdl $f]} { read_vhdl {*}$v2008 -library work $f } elseif {[string match *.sv $f]} { read_verilog -sv $f } else { read_verilog $f }
}
read_verilog $bdir/layer2_mono.v

set inc [list $core .]
if {[info exists ::env(TRX_INCLUDE_DIRS)]} { foreach d $::env(TRX_INCLUDE_DIRS) { lappend inc [file normalize $cdir/$d] } }

read_xdc ddr2_pins.xdc
read_xdc pins.xdc
read_xdc gtp_pins.xdc
read_xdc usb_pins.xdc
# the block sd-fast brings the timing of the SD card pins; sd-slow has no such file and needs none
if {[file exists sd_pins.xdc]} { read_xdc sd_pins.xdc }
foreach x [lsort [glob -nocomplain $cdir/*.xdc]] { read_xdc $x }

synth_design -top top -part $part -generic FPGA_TYPE=$fpga_type -include_dirs $inc {*}$synth_defs
report_utilization -file $bdir/utilization_synth.rpt
report_utilization -hierarchical -hierarchical_depth 8 -file $bdir/utilization_hier_synth.rpt
puts "=== core $id: synthesis done"
if {$stop eq "synth"} { return }

opt_design
opt_design -control_set_merge
trx_mtim_static
write_checkpoint -force $bdir/opt.dcp

proc impl_pass {place_dir} {
  place_design -directive $place_dir
  phys_opt_design -directive AggressiveExplore
  if {$::stop eq "place"} { return 1000.0 }
  route_design -directive Explore
  phys_opt_design -directive AggressiveExplore
  set p [get_timing_paths -setup -max_paths 1]
  if {[llength $p] == 0} { return 1000.0 }
  foreach d {AlternateReplication AggressiveFanoutOpt} {
    if {[get_property SLACK $p] >= 0} break
    phys_opt_design -directive $d
    set p [get_timing_paths -setup -max_paths 1]
    puts "=== post-route phys_opt $d: WNS [get_property SLACK $p] ns"
  }
  return [get_property SLACK $p]
}
set wns [impl_pass ExtraTimingOpt]
puts "=== impl pass 1 (ExtraTimingOpt): WNS $wns ns"
if {$wns < 0 && $stop eq "route"} {
  write_checkpoint -force $bdir/routed_pass1.dcp
  set best $wns; set best_dcp $bdir/routed_pass1.dcp
  foreach dir {AltSpreadLogic_high ExtraNetDelay_high ExtraPostPlacementOpt} {
    open_checkpoint $bdir/opt.dcp
    set w [impl_pass $dir]
    puts "=== impl pass ($dir): WNS $w ns"
    if {$w > $best} { set best $w; write_checkpoint -force $bdir/routed_alt.dcp; set best_dcp $bdir/routed_alt.dcp }
  }
  open_checkpoint $best_dcp
  puts "=== kept: $best_dcp (WNS $best ns)"
}
report_utilization -file $bdir/utilization.rpt
report_timing_summary -max_paths 5 -file $bdir/timing.rpt
report_route_status -file $bdir/route_status.rpt
puts "=== core $id: reports written"
if {$stop eq "route"} {
  write_bitstream -force $bdir/$id.bit
  puts "=== bitstream: $bdir/$id.bit [file size $bdir/$id.bit] bytes"
}
