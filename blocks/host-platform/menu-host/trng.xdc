# T239.4.2 P3: the ring oscillators of the true random generator (host/trng.v: trng/ro0..ro3, 3, 5, 7 and 9 LUT1 stages).
# Each ring is a combinational loop on purpose: ALLOW_COMBINATORIAL_LOOPS waives the bitstream DRC LUTLP-1, DONT_TOUCH keeps
# synthesis, opt_design and phys_opt_design from removing, merging or rewiring the stages. Placement: one CLB tile (slices
# X26|X27) per ring, rows four apart, the two sampling flip-flops in the slice of stages 0-3. X26-27 of rows 100-149 was inside
# the former host pblock pb_l1 (floorplans A and B); the flat host (T284) has no pblock, and every site exists on the
# XC7A50T (prjxray tilegrid: CLBLL_R_X17Y120..Y133).
set_property ALLOW_COMBINATORIAL_LOOPS TRUE [get_nets -hier -filter {NAME =~ trng/ro*/ro_loop*}]
set_property DONT_TOUCH TRUE [get_nets -hier -filter {NAME =~ trng/ro*/ro_loop*}]
set_property DONT_TOUCH TRUE [get_cells -hier -filter {IS_PRIMITIVE && REF_NAME == LUT1 && NAME =~ trng/ro*/g_st*}]
set_property LOC SLICE_X26Y120 [get_cells -hier -filter {IS_PRIMITIVE && NAME =~ trng/ro0/* && (NAME =~ *slice_a* || NAME =~ *smp_reg*)}]
set_property LOC SLICE_X26Y124 [get_cells -hier -filter {IS_PRIMITIVE && NAME =~ trng/ro1/* && (NAME =~ *slice_a* || NAME =~ *smp_reg*)}]
set_property LOC SLICE_X27Y124 [get_cells -hier -filter {IS_PRIMITIVE && NAME =~ trng/ro1/* && NAME =~ *slice_b*}]
set_property LOC SLICE_X26Y128 [get_cells -hier -filter {IS_PRIMITIVE && NAME =~ trng/ro2/* && (NAME =~ *slice_a* || NAME =~ *smp_reg*)}]
set_property LOC SLICE_X27Y128 [get_cells -hier -filter {IS_PRIMITIVE && NAME =~ trng/ro2/* && NAME =~ *slice_b*}]
set_property LOC SLICE_X26Y132 [get_cells -hier -filter {IS_PRIMITIVE && NAME =~ trng/ro3/* && (NAME =~ *slice_a* || NAME =~ *smp_reg*)}]
set_property LOC SLICE_X27Y132 [get_cells -hier -filter {IS_PRIMITIVE && NAME =~ trng/ro3/* && NAME =~ *slice_b*}]
set_property LOC SLICE_X26Y133 [get_cells -hier -filter {IS_PRIMITIVE && NAME =~ trng/ro3/* && NAME =~ *slice_c*}]
