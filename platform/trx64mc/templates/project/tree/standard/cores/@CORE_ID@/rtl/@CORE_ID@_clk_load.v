// SPDX-License-Identifier: GPL-3.0-or-later
// Made from the example core's file (cores/example/rtl/example_clk_load.v). Owned by this core, yours to change; it is not part of the host contract.
//
// A flop that toggles on its clock and that nothing reads. A carry-over from MultiCore's DFX builds, where a clock port with no load fails
// Vivado's DRC for the host's pblock plan, MultiCore docs/dev/core-guide.md section 4). layer2_@CORE_ID@.v puts one on each clock the core does
// not use itself. This repository builds flat, with no partition and no pblock plan: nothing here needs the flop. Keep it or drop it.
`timescale 1ns / 1ps
module @CORE_ID@_clk_load (input wire clk);
    (* DONT_TOUCH = "TRUE" *) reg t = 1'b0;
    always @(posedge clk) t <= ~t;
endmodule
