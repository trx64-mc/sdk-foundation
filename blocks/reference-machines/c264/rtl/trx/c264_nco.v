// T90, T316: the TED clock enable, a modulo phase accumulator on sys_clk that fires STEP times in MOD clocks. sys_clk is the host's PAL
// dot4x, 50 MHz x 56.75 / 90 = 31,527,778 Hz, in this core always: no part of the C264 app writes the host's video format (the mode
// controller's family stays PAL, the HDMI synthesizer's table is the one for the PAL reference, mono/host/hdmi_modes.vh hm_cdce).
//   PAL  (ntsc 0): 9 / 10       -> 28,375,000 Hz (17.734475 MHz x 8 / 5 = 28,375,160 Hz: -5.6 ppm, the host's PAL clock's own error)
//   NTSC (ntsc 1): 2268 / 2497  -> 28,636,364 Hz (3.579545 MHz x 8 = 315 / 11 MHz exactly: 2268 / 2497 = (315 / 11) / (50 x 56.75 / 90))
// The PAL sequence is the one this module had before T316 (the accumulator 0, 9, 8, ... 1, 0: no enable at 0). The pause (hold) freezes
// the accumulator, so a resume continues with the phase it stopped in (the same state a skipped clock leaves). `ntsc` is quasi static
// (c264_std changes it only in the machine's reset); a change starts the accumulator at 0.
// Written for this project (TREX), no upstream code.
`timescale 1ns / 1ps
module c264_nco (
    input  wire clk,
    input  wire hold,       // pause: no enable, accumulator frozen
    input  wire ntsc,       // 0 PAL, 1 NTSC
    output wire en
);
    wire [11:0] step = ntsc ? 12'd2268 : 12'd9;
    wire [11:0] modv = ntsc ? 12'd2497 : 12'd10;
    reg  [11:0] acc = 12'd0;
    reg         ntsc_q = 1'b0;
    wire [12:0] sum = {1'b0, acc} + {1'b0, step};
    wire        fire = (sum >= {1'b0, modv});
    assign en = fire & ~hold & (ntsc == ntsc_q);
    always @(posedge clk) begin
        ntsc_q <= ntsc;
        if (ntsc != ntsc_q) acc <= 12'd0;
        else if (!hold) acc <= fire ? sum[11:0] - modv : sum[11:0];
    end
endmodule
