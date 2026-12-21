// SPDX-License-Identifier: CERN-OHL-S-2.0
// The sound between the machine's time and the host's: a FIFO of sample pairs in mclk. The machine's filter gives its pairs in machine time
// (TrxGba's audioClock), which keeps step with real time only within the pacing's credit (up to about 1 ms behind, TrxGba maxCredits);
// the host takes one pair per I2S frame (`pop`, i2s_out's frame_en, 48,003 Hz). Both rates are equal by the pacing's construction
// (chisel/src/trx/TrxGba.scala), so the FIFO's level only moves by the machine's lag. It plays once it holds half its depth (1.3 ms of
// sound, more than the pacing's cap) and stops when it runs empty (the machine halted: Freeze, the menu) until it holds half again; the
// host keeps the last pair meanwhile. A pair that finds it full is dropped. Written for this core (spec docs/specs/gba.md G13).
`timescale 1ns / 1ps
module gba_aufifo #(
    parameter AW = 7                            // 2^AW pairs
) (
    input  wire        clk,                     // mclk
    input  wire        rst,
    input  wire        push,                    // a new pair (the producer's toggle, synchronised); `din` is stable around it
    input  wire [31:0] din,                     // {left, right}
    input  wire        pop,                     // the host's frame
    output reg  [31:0] dout = 32'd0,            // the pair the host plays, held between pops
    output wire [AW:0] level,
    output reg  [15:0] underruns = 16'd0,       // saturating
    output reg  [15:0] overruns = 16'd0         // saturating
);
    localparam [AW:0] DEPTH = 1 << AW, HALF = 1 << (AW - 1);
    (* ram_style = "distributed" *) reg [31:0] mem [0:(1 << AW) - 1];
    reg [AW:0] wp = 0, rp = 0;
    reg        playing = 1'b0;
    assign level = wp - rp;
    always @(posedge clk) begin
        if (push && level != DEPTH) mem[wp[AW-1:0]] <= din;
        if (rst) begin
            wp <= 0; rp <= 0; playing <= 1'b0;
        end else begin
            if (push) begin
                if (level != DEPTH) wp <= wp + 1'd1;
                else if (overruns != 16'hFFFF) overruns <= overruns + 16'd1;
            end
            if (pop) begin
                if (!playing) playing <= level >= HALF;
                else if (level == 0) begin
                    playing <= 1'b0;
                    if (underruns != 16'hFFFF) underruns <= underruns + 16'd1;
                end else begin
                    dout <= mem[rp[AW-1:0]];
                    rp <= rp + 1'd1;
                end
            end
        end
    end
endmodule
