# SPDX-License-Identifier: GPL-3.0-or-later
# The MSX core's own Vivado flow (docs/specs/msx-architecture.md 2.5; tools/build_core.sh takes cores/<id>/build.tcl before tools/build_core.tcl).
# Vivado runs in the stage's host/ (so ../cores/msx2/ is this folder), with the same environment as tools/build_core.tcl: TRX_CORE, TRX_BUILD,
# TRX_RTL (the core's `rtl` list), TRX_FEATURES, TRX_DEFS, TRX_STOP. A build without jtag in TRX_FEATURES keeps the host's clock groups (msx_clock_groups below).
#
#  0. `msx_measure` (below) is 0 for the turns of milestone 1: the flat design (host + layer2_msx with msx_top inside it) is the only thing built, plus the
#     post-route hierarchical utilization of it (item 4, first part) in utilization.rpt. A lever question sets it to 1 for one run: items 1 and 4 then run as
#     they did before the flat design held the machine. Without cores/<id>/measure/variants.tcl (core msx2 has none) it is 0 whatever it says.
#  1. (msx_measure 1) Before the flat flow, msx_top (rtl/msx_top.sv, the MSX machine) is synthesized out of context, alone, in its own in-memory project: its
#     per-module utilization goes to vivado.log as `=== OOC msx_top ...` lines and to $bdir/utilization_ooc_msx_top.rpt. The files are read one by one in the
#     order of `rtl`, as tools/build_core.tcl reads them (the interfaces and typedefs of package.sv sit in the compilation unit). If that fails, the same files
#     are read once more with one read_verilog command, and both outcomes are printed: which of the two reads works says whether the compilation unit is the
#     problem. If both fail, 23 parts of the machine are then each elaborated alone (`=== PROBE <module>` lines), so one run names every part Vivado refuses.
#     Then the variants of measure/variants.tcl (docs/specs/msx-architecture.md 6.2): the same OOC synthesis with defines, with entries of `rtl` left out and
#     files added. Each prints `=== VARIANT <name>: LUT .. FF .. RAMB36 .. RAMB18 .. DSP ..` and its per-module tables, and all go into utilization.rpt. A variant
#     that fails makes the run red at the end (after the flat flow, so the bitstream log is there); the others still run.
#  2. Then tools/build_core.tcl, unchanged, sourced at global level (it sets `bdir`, `stop` as globals that impl_pass reads, and `return`s at TRX_STOP synth).
#  3. After it, the OOC table is appended to $bdir/utilization.rpt (which the entry bit-<id>-<key> publishes), and an OOC failure makes the run red.
#     The lever run (docs/specs/msx-architecture.md 6.5.2): variants may name XDC files (5th field of variants.tcl, read before synth_design) and patched copies
#     under measure/lever/ (never in the `rtl` list: nothing of measure/ is in the bitstream).
#  4. After the flat flow, with its numbers taken: the post-route `report_utilization -hierarchical -hierarchical_depth 4` (always). With msx_measure 1 also the host
#     switches (6.5.2): the flat flow's own file tools/build_core.tcl is sourced again, four times, with TRX_STOP=synth, another TRX_BUILD and TRX_FEATURES changed (no
#     JTAG debug master; NO_NET; both; NO_C64VIDEO, option F: the host without the C64 video path) and the pass's defines appended to the core's own (core.toml `defs`):
#     the host top with the machine in it, synthesized only. Core.toml is not touched: the published bitstream is the one of the flat flow above.
#     The synthesis summaries and hierarchical reports of those and of the base are appended to utilization.rpt, a `=== HOSTSWITCH` line each.
#  5. `msx_passes` (below; 1 for a turn that measures where the LUTs are, 0 otherwise; run 50341373962 had it 1): after the flat flow, whether it passed or failed (the first full builds fail at the placer),
#     synthesis-only passes of the whole design with another TRX_BUILD, each written to $bdir/utilization_pass_<name>.rpt (a `=== PASS` line each in vivado.log):
#       rebuilt         the core as built, as the flat flow synthesizes it, with every LUT cell under l2/clk_i and l2/regs listed by name (what the logic is called)
#       none            the core as built, `-flatten_hierarchy none`: the LUT of each module is its own (the flat flow's `rebuilt` attributes logic across module boundaries)
#     The published result is still the flat flow's: a failed pass is printed and ignored, a failed flat flow is returned at the end.
#  6. `msx_levers` (below: the core ids that measure the levers; empty otherwise): after the flat flow and item 5, the flat flow's LUT after opt_design (its opt.dcp) as
#     `lever_base`, then one pass per lever in `msx_lever_set` through the same msx_pass, synthesis plus the flat flow's two opt_design calls, LUT after opt_design
#     on the `=== PASS` line. A pass keeps the flat flow's features and defines and adds its own:
#       lever_l1        L1, the define MSX_V_SCC1 (rtl/msx_package.sv: N_SCC = 1, one SCC instance in devices/scc.sv)
#     N6 and L3 are decided for msx2 (Alex 2026-12-19, docs/specs/msx-architecture.md 8): its core.toml has `features = "none"` and NO_NET in `defs`
#     (make_variant.py), so lever_base is msx2 with both. L1 is open: the flat flow keeps two SCCs, the pass gives the figure with one.
# Nothing here changes what the flat flow builds, but for the clock groups of a build without jtag (msx_clock_groups); this file is not a key field of ci/keys.py but it is part of cores/msx2/ outside app/, sim/, logo/,
# so a change here moves the key.
set msx_part  xc7a50tfgg484-1
set msx_id    $::env(TRX_CORE)
set msx_bdir  $::env(TRX_BUILD)
set msx_cdir  ../cores/$msx_id
file mkdir $msx_bdir
# 1 only for a lever question, for one run (item 0)
set msx_measure 0
if {![file exists $msx_cdir/measure/variants.tcl]} { set msx_measure 0 }

# the files of msx_top: the `rtl` list without the layer2's own files: the plain-Verilog files straight under rtl/ (rtl/msx_regs.v ...) and rtl/msx_avl.sv (instantiated in layer2_msx)
set msx_rel {}
if {[info exists ::env(TRX_RTL)]} {
  foreach f $::env(TRX_RTL) {
    if {[regexp {^rtl/([^/]+\.v|msx_avl\.sv)$} $f]} continue
    lappend msx_rel $f
  }
}
set msx_files {}
foreach f $msx_rel { lappend msx_files $msx_cdir/$f }

proc msx_read {files} {
  foreach f $files {
    if {[string match *.sv $f]} { read_verilog -sv $f } else { read_verilog $f }
  }
}

# the five numbers of a utilization report, on one line
proc msx_numbers {rpt} {
  set out {}
  foreach {label re} {LUT {\| Slice LUTs\*? +\| +([0-9]+)} FF {\| Slice Registers +\| +([0-9]+)} RAMB36 {\| +RAMB36/FIFO\*? +\| +([0-9]+)}
                      RAMB18 {\| +RAMB18 +\| +([0-9]+)} DSP {\| DSPs +\| +([0-9]+)} BRAMtiles {\| Block RAM Tile +\| +([0-9.]+)}} {
    if {[regexp $re $rpt -> v]} { lappend out "$label $v" } else { lappend out "$label ?" }
  }
  return [join $out " "]
}

# one OOC synthesis of msx_top; returns {ok text}: the utilization text, or the error message
proc msx_ooc {tag mode files {defs {}} {xdcs {}}} {
  set rc [catch {
    create_project -in_memory -part $::msx_part
    set_property target_language Verilog [current_project]
    if {$mode eq "one_command"} {
      read_verilog -sv $files
    } else {
      msx_read $files
    }
    foreach x $xdcs { puts "=== XDC for $tag: $x"; read_xdc $x }
    if {[llength $defs]} {
      synth_design -mode out_of_context -top msx_top -part $::msx_part -verilog_define $defs
    } else {
      synth_design -mode out_of_context -top msx_top -part $::msx_part
    }
    set sum [report_utilization -return_string]
    set txt "=== VARIANT $tag: [msx_numbers $sum] (defines: $defs)\n"
    append txt "=== OOC msx_top ($tag): summary ===\n"
    append txt $sum
    append txt "\n=== OOC msx_top ($tag): hierarchical ===\n"
    append txt [report_utilization -hierarchical -hierarchical_depth 10 -return_string]
  } res]
  catch {close_project}
  return [list [expr {!$rc}] $res]
}

# elaboration only (synth_design -rtl) of one module as top: when msx_top fails, which of its parts Vivado refuses
proc msx_probe {top files} {
  set rc [catch {
    create_project -in_memory -part $::msx_part
    set_property target_language Verilog [current_project]
    msx_read $files
    synth_design -rtl -top $top -part $::msx_part
  } res]
  catch {close_project}
  puts "=== PROBE $top (elaboration only): [expr {$rc ? {FAILED} : {ok}}]"
}

# the passes of item 5: 1 for the turn that measures, else 0
set msx_passes 0
# the lever passes of item 6: the core ids that run them (msx2, the bitstream the levers are asked for), else empty; and the passes: name, TRX_FEATURES
# (empty: the flat flow's), defines added to the flat flow's
set msx_levers {msx2}
set msx_lever_set {l1 {} MSX_V_SCC1}

# N6 keeps the host's clock groups. A build whose `features` leave jtag out (msx2: "none") has no dbg/bscan, so pins.xdc's create_clock jtag_tck
# finds no pin, and its set_clock_groups, one of whose -group options names jtag_tck, is dropped as a whole ([Vivado 12-4739] three times: the
# create_clock, the jtag_tck group, the empty group): every crossing between the host's clock domains would then be timed, and a negative WNS
# sends build_core.tcl through three more place-and-route passes. MultiCore saw the same command dropped for one empty group (T164, run 1119,
# WNS -6.155 ns) and names this case ("without JTAG debug the shared XDC's jtag_tck group would be empty and drop all clock groups again").
# So before such a synthesis the same command, taken from pins.xdc, is written without its jtag_tck line to $TRX_BUILD/msx_clock_groups.xdc
# and read after the host's XDC files. The three critical warnings stay in the log (per synthesis); the groups hold. A build with jtag: nothing.
proc msx_clock_groups {} {
  set feat [expr {[info exists ::env(TRX_FEATURES)] ? $::env(TRX_FEATURES) : {}}]
  if {$feat eq "" || "jtag" in [split $feat ", "]} { return }
  set fh [open pins.xdc]; set lines [split [read $fh] "\n"]; close $fh
  set k [lsearch -all -regexp $lines {^\s*-group \[get_clocks jtag_tck\]\s*\\$}]
  if {[llength $k] != 1} { error "cores/msx2/build.tcl: pins.xdc has [llength $k] lines '-group \[get_clocks jtag_tck\] \\' (expected one): the clock groups of a build without jtag cannot be kept" }
  set s $k
  while {$s > 0 && ![regexp {^set_clock_groups -asynchronous\s*\\$} [lindex $lines $s]]} { incr s -1 }
  set e $s
  while {$e < [llength $lines] - 1 && [regexp {\\\s*$} [lindex $lines $e]]} { incr e }
  if {![regexp {^set_clock_groups -asynchronous} [lindex $lines $s]] || $k <= $s || $k >= $e} {
    error "cores/msx2/build.tcl: the jtag_tck group of pins.xdc (line [expr {$k + 1}]) is not inside one set_clock_groups command it can be taken out of"
  }
  set out [concat [lrange $lines $s [expr {$k - 1}]] [lrange $lines [expr {$k + 1}] $e]]
  set f $::env(TRX_BUILD)/msx_clock_groups.xdc
  set fh [open $f w]
  puts $fh "# written by cores/msx2/build.tcl (features {$feat}, no jtag): pins.xdc lines [expr {$s + 1}]-[expr {$e + 1}] without line [expr {$k + 1}] (jtag_tck)"
  puts $fh [join $out "\n"]
  close $fh
  read_xdc $f
  puts "=== msx: features {$feat} without jtag: pins.xdc's set_clock_groups (lines [expr {$s + 1}]-[expr {$e + 1}]) read again without its jtag_tck group, from $f"
}

# synth_design with extra arguments for a pass (the flat flow's own call stays as it is: msx_synth_extra is empty then), and with the clock groups above
set msx_synth_extra {}
set msx_wrap_ok [expr {![catch {
  rename synth_design msx_synth_design_orig
  proc synth_design {args} {
    global msx_synth_extra
    # the host top only (build_core.tcl: -top top), not the OOC synthesis or the probes of msx_top (item 1)
    set i [lsearch -exact $args -top]
    if {$i >= 0 && [lindex $args [expr {$i + 1}]] eq "top"} { msx_clock_groups }
    return [uplevel 1 [list msx_synth_design_orig {*}$args {*}$msx_synth_extra]]
  }
}]}]
if {!$msx_wrap_ok && [info exists ::env(TRX_FEATURES)] && $::env(TRX_FEATURES) ne "" && "jtag" ni [split $::env(TRX_FEATURES) ", "]} {
  error "cores/msx2/build.tcl: synth_design could not be wrapped, so a build without jtag would lose the host's clock groups (msx_clock_groups)"
}

set msx_ooc_text ""
set msx_ooc_failed 0
set msx_ooc_errors {}
set msx_variant_text ""
set msx_variant_failed {}
if {$msx_measure} {
puts "=== OOC msx_top: [llength $msx_files] files, one read_verilog per file, in `rtl` order"
foreach {ok res} [msx_ooc full one_by_one $msx_files] {}
if {!$ok} {
  puts "=== OOC msx_top FAILED (one read_verilog per file): $res"
  lappend msx_ooc_errors "one by one: $res"
  puts "=== OOC msx_top: again with all files in one read_verilog command"
  foreach {ok res} [msx_ooc full_one_command one_command $msx_files] {}
  if {!$ok} {
    puts "=== OOC msx_top FAILED (one read_verilog command): $res"
    lappend msx_ooc_errors "one command: $res"
  } else {
    puts "=== OOC msx_top: only the one-command read works: the compilation unit across files is the problem"
  }
}
if {!$ok} {
  foreach t {memory_upload msx_devram msx_secbuf ddram system_memory keyboard tape TV80a msx_cpu dev_v99 dev_tms dev_FDC msx_wdface dev_TC8566AF dev_opll dev_scc dev_psg mappers msx_slots devices msx msx_system} {
    msx_probe $t $msx_files
  }
}
if {$ok} {
  set msx_ooc_text $res
  puts $res
  set fh [open $msx_bdir/utilization_ooc_msx_top.rpt w]; puts $fh $res; close $fh
  puts "=== OOC msx_top: synthesized out of context"
} else {
  set msx_ooc_failed 1
}

# the variants of measure/variants.tcl
if {$msx_ooc_failed} {
  puts "=== VARIANTS: skipped, the full msx_top did not synthesize"
} else {
  source $msx_cdir/measure/variants.tcl
  foreach v $msx_variants {
    lassign $v vname vdefs vdrop vadd vxdc
    set vf {}
    foreach f $msx_rel {
      if {[lsearch -exact $vdrop $f] >= 0} continue
      lappend vf $msx_cdir/$f
    }
    foreach f $vdrop { if {[lsearch -exact $msx_rel $f] < 0} { puts "=== VARIANT $vname: `rtl` has no entry $f" ; lappend msx_variant_failed "$vname: $f not in rtl" } }
    foreach f $vadd { lappend vf $msx_cdir/$f }
    set vx {}
    foreach f $vxdc { lappend vx $msx_cdir/$f }
    puts "=== VARIANT $vname: [llength $vf] files, defines {$vdefs}, left out [llength $vdrop], added [llength $vadd], xdc [llength $vxdc]"
    foreach {ok res} [msx_ooc $vname one_by_one $vf $vdefs $vx] {}
    if {$ok} {
      puts $res
      append msx_variant_text "\n\n$res"
      set fh [open $msx_bdir/utilization_ooc_$vname.rpt w]; puts $fh $res; close $fh
    } else {
      puts "=== VARIANT $vname FAILED: $res"
      lappend msx_variant_failed "$vname: $res"
    }
  }
  # the table of all of them, from the lines above
  set tab "=== VARIANT TABLE (msx_top out of context, Slice LUTs* = Vivado's combined count)\n"
  foreach line [split "$msx_ooc_text\n$msx_variant_text" "\n"] {
    if {[string match "=== VARIANT *: LUT *" $line]} { append tab "$line\n" }
  }
  puts $tab
  append msx_variant_text "\n\n$tab"
}
}

# the flat flow, unchanged
set msx_flat_rc [catch {source ../tools/build_core.tcl} msx_flat_msg msx_flat_opts]
# its post-route hierarchy (item 4), taken now: the passes below close the flat flow's design
set msx_host_text ""
if {$msx_flat_rc == 0 && [file exists $msx_bdir/utilization.rpt]} {
  catch {
    set h [report_utilization -hierarchical -hierarchical_depth 4 -return_string]
    append msx_host_text "\n\n=== FLAT post-route hierarchical (depth 4), features [expr {[info exists ::env(TRX_FEATURES)] ? $::env(TRX_FEATURES) : {}}] defs [expr {[info exists ::env(TRX_DEFS)] ? $::env(TRX_DEFS) : {}}]\n$h"
  }
}

# the passes (item 5 of the header): synthesis only, hierarchy of every module with its own LUT, into $msx_bdir/utilization_pass_<name>.rpt
set msx_pass_text ""
set msx_pass_failed {}
# feat: TRX_FEATURES of the pass (empty: the flat flow's); opt 1: the flat flow's two opt_design calls after the synthesis, the line's numbers are then those after opt_design
proc msx_pass {name core rtl defs extra {dump {}} {feat {}} {opt 0}} {
  global msx_bdir msx_synth_extra msx_pass_text msx_pass_failed
  foreach k {STOP BUILD CORE RTL DEFS FEATURES} { set sv($k) [expr {[info exists ::env(TRX_$k)] ? $::env(TRX_$k) : {}}] }
  catch {close_design}; catch {close_project}
  set ::env(TRX_STOP) synth
  set ::env(TRX_BUILD) build_msx_pass_$name
  set ::env(TRX_CORE) $core
  set ::env(TRX_RTL) $rtl
  set ::env(TRX_DEFS) $defs
  if {$feat ne ""} { set ::env(TRX_FEATURES) $feat }
  set feat [expr {[info exists ::env(TRX_FEATURES)] ? $::env(TRX_FEATURES) : {}}]
  set msx_synth_extra $extra
  puts "=== PASS $name: core $core, [llength $rtl] files, defines {$defs}, features {$feat}, synth_design extra {$extra}, opt_design $opt"
  set rc [catch {source ../tools/build_core.tcl} msg]
  set msx_synth_extra {}
  if {($rc == 0 || $rc == 2) && $opt} {
    set syn [msx_synth_numbers build_msx_pass_$name/utilization_synth.rpt]
    set rc [catch { opt_design; opt_design -control_set_merge } msg]
    if {$rc == 0} {
      set txt "=== PASS $name (after opt_design; core $core; defines {$defs}; features {$feat}): [msx_numbers [report_utilization -return_string]] (synthesis: $syn)\n"
      catch { append txt [report_utilization -return_string] }
    }
  } elseif {$rc == 0 || $rc == 2} {
    set rc 0
    set txt "=== PASS $name (synthesis; core $core; defines {$defs}; synth_design extra {$extra}): [msx_synth_numbers build_msx_pass_$name/utilization_synth.rpt]\n"
    catch { append txt [report_utilization -return_string] }
  }
  if {$rc == 0} {
    catch { append txt "\n=== PASS $name: hierarchical (depth 12)\n[report_utilization -hierarchical -hierarchical_depth 12 -return_string]\n" }
    puts [lindex [split $txt "\n"] 0]
    # the cells (LUT) under the named hierarchies, one line each: where a count that the code cannot explain comes from (the names are the nets the cells drive)
    foreach pfx $dump {
      catch {
        append txt "\n=== PASS $name: LUT cells under $pfx (name ref)\n"
        foreach c [lsort [get_cells -hier -quiet -filter "NAME =~ $pfx/* && PRIMITIVE_GROUP == LUT"]] { append txt "[get_property NAME $c] [get_property REF_NAME $c]\n" }
      } dmsg
      if {[info exists dmsg]} { append txt "=== dump of $pfx: $dmsg\n"; unset dmsg }
    }
    set fh [open $msx_bdir/utilization_pass_$name.rpt w]; puts $fh $txt; close $fh
    append msx_pass_text "\n$txt"
  } else {
    puts "=== PASS $name FAILED: $msg"
    lappend msx_pass_failed "$name: $msg"
  }
  catch {close_design}; catch {close_project}
  foreach k {STOP BUILD CORE RTL DEFS FEATURES} { set ::env(TRX_$k) $sv($k) }
}
proc msx_synth_numbers {rptfile} {
  if {![file exists $rptfile]} { return "no report" }
  set fh [open $rptfile r]; set t [read $fh]; close $fh
  return [msx_numbers $t]
}
if {$msx_passes && $msx_wrap_ok} {
  set cur_defs [expr {[info exists ::env(TRX_DEFS)] ? $::env(TRX_DEFS) : {}}]
  set cur_rtl  [expr {[info exists ::env(TRX_RTL)] ? $::env(TRX_RTL) : {}}]
  msx_pass none $::env(TRX_CORE) $cur_rtl $cur_defs {-flatten_hierarchy none}
  # the flat flow's own synthesis once more (rebuilt), with the cells under clk_i and regs listed
  msx_pass rebuilt $::env(TRX_CORE) $cur_rtl $cur_defs {} {l2/clk_i l2/regs}
} elseif {$msx_passes} {
  puts "=== PASS: synth_design could not be wrapped, no passes"
}
# the lever passes (item 6 of the header)
if {[lsearch -exact $msx_levers $msx_id] >= 0} {
  set cur_defs [expr {[info exists ::env(TRX_DEFS)] ? $::env(TRX_DEFS) : {}}]
  set cur_rtl  [expr {[info exists ::env(TRX_RTL)] ? $::env(TRX_RTL) : {}}]
  set cur_feat [expr {[info exists ::env(TRX_FEATURES)] ? $::env(TRX_FEATURES) : {}}]
  catch {close_design}; catch {close_project}
  if {[file exists $msx_bdir/opt.dcp] && ![catch {open_checkpoint $msx_bdir/opt.dcp}]} {
    set u [report_utilization -return_string]
    set txt "=== PASS lever_base (the flat flow's opt.dcp, after opt_design; core $msx_id; defines {$cur_defs}; features {$cur_feat}): [msx_numbers $u] (synthesis: [msx_synth_numbers $msx_bdir/utilization_synth.rpt])\n$u"
    puts [lindex [split $txt "\n"] 0]
    set fh [open $msx_bdir/utilization_pass_lever_base.rpt w]; puts $fh $txt; close $fh
    append msx_pass_text "\n$txt"
  } else {
    puts "=== PASS lever_base: no opt.dcp of the flat flow (it stopped before opt_design)"
    lappend msx_pass_failed "lever_base: no opt.dcp"
  }
  catch {close_design}; catch {close_project}
  foreach {lname lfeat ldefs} $msx_lever_set {
    msx_pass lever_$lname $msx_id $cur_rtl [concat $cur_defs $ldefs] {} {} $lfeat 1
  }
}
if {$msx_pass_text ne "" && [file exists $msx_bdir/utilization.rpt]} {
  set fh [open $msx_bdir/utilization.rpt a]; puts $fh "\n\n########## passes (cores/msx2/build.tcl, items 5 and 6) ##########$msx_pass_text"; close $fh
}

# the host switches (item 4 of the header): the flat flow's post-route hierarchy is taken above, right after the flat flow; then four more synthesis-only passes of the same host top
set msx_host_failed {}
if {$msx_flat_rc == 0 && [file exists $msx_bdir/utilization.rpt]} {
  if {$msx_measure} {
    set base_syn [msx_synth_numbers $msx_bdir/utilization_synth.rpt]
    puts "=== HOSTSWITCH base (as published, synthesis): $base_syn"
    append msx_host_text "\n=== HOSTSWITCH base (as published, synthesis): $base_syn\n"
    if {[file exists $msx_bdir/utilization_hier_synth.rpt]} {
      set fh [open $msx_bdir/utilization_hier_synth.rpt r]; append msx_host_text "=== HOSTSWITCH base: hierarchical (synthesis, depth 8)\n[read $fh]\n"; close $fh
    }
    foreach k {STOP FEATURES DEFS BUILD} { set msx_env_saved($k) [expr {[info exists ::env(TRX_$k)] ? $::env(TRX_$k) : {}}] }
    foreach {hname hfeat hdefs} {nojtag none {} nonet jtag NO_NET nojtag_nonet none NO_NET novideo jtag NO_C64VIDEO} {
      catch {close_design}; catch {close_project}
      set ::env(TRX_STOP) synth
      set ::env(TRX_FEATURES) $hfeat
      set ::env(TRX_DEFS) [concat $msx_env_saved(DEFS) $hdefs]
      set ::env(TRX_BUILD) build_msx_hostsw_$hname
      puts "=== HOSTSWITCH $hname: features {$hfeat} defs {$hdefs}: host top synthesis only"
      set hrc [catch {source ../tools/build_core.tcl} hmsg]
      if {$hrc == 0 || $hrc == 2} {
        set nums [msx_synth_numbers build_msx_hostsw_$hname/utilization_synth.rpt]
        puts "=== HOSTSWITCH $hname (synthesis): $nums"
        append msx_host_text "\n=== HOSTSWITCH $hname (features {$hfeat} defs {$hdefs}; synthesis): $nums\n"
        if {[file exists build_msx_hostsw_$hname/utilization_hier_synth.rpt]} {
          set fh [open build_msx_hostsw_$hname/utilization_hier_synth.rpt r]; append msx_host_text "=== HOSTSWITCH $hname: hierarchical (synthesis, depth 8)\n[read $fh]\n"; close $fh
        }
      } else {
        puts "=== HOSTSWITCH $hname FAILED: $hmsg"
        lappend msx_host_failed "$hname: $hmsg"
      }
    }
    foreach k {STOP FEATURES DEFS BUILD} { set ::env(TRX_$k) $msx_env_saved($k) }
    catch {close_design}; catch {close_project}
  }
}

# the OOC table into the report the entry publishes
if {$msx_ooc_text ne "" && [file exists $msx_bdir/utilization.rpt]} {
  set fh [open $msx_bdir/utilization.rpt a]
  puts $fh "\n\n########## msx_top out of context (cores/msx2/build.tcl) ##########\n"
  puts $fh $msx_ooc_text
  puts $fh $msx_variant_text
  close $fh
}
if {$msx_host_text ne "" && [file exists $msx_bdir/utilization.rpt]} {
  set fh [open $msx_bdir/utilization.rpt a]
  puts $fh "\n\n########## host switches (cores/msx2/build.tcl) ##########"
  puts $fh $msx_host_text
  close $fh
}
if {$msx_flat_rc != 0} { return -options $msx_flat_opts $msx_flat_msg }
if {[llength $msx_pass_failed]} { puts "=== PASS: failed (measurement only, the run stays as the flat flow left it): [join $msx_pass_failed { | }]" }
if {[llength $msx_host_failed]} { puts "=== HOSTSWITCH: passes failed (measurement only, the run stays green): [join $msx_host_failed { | }]" }
if {[llength $msx_variant_failed]} { error "cores/msx2/build.tcl: variants did not synthesize: [join $msx_variant_failed { | }]" }
if {$msx_ooc_failed} { error "cores/msx2/build.tcl: msx_top did not synthesize out of context: [join $msx_ooc_errors { | }]" }
