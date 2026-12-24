# usage (in a directory holding mem_bus_pkg.vhd, mem_bus_arbiter_pri_32.vhd and arb_probe.vhd): vivado -mode batch -source arb_probe.tcl
read_vhdl -library work {mem_bus_pkg.vhd mem_bus_arbiter_pri_32.vhd arb_probe.vhd}
foreach top {arb4 arb5_idle} {
  synth_design -top $top -part xc7a50tfgg484-1 -mode out_of_context
  report_utilization -file $top.rpt
  puts "=== $top: [llength [get_cells -hier -filter {REF_NAME =~ LUT*}]] LUT cells, [llength [get_cells -hier -filter {REF_NAME =~ FD*}]] FF cells"
}
