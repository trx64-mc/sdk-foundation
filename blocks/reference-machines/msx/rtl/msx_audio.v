// SPDX-License-Identifier: GPL-3.0-or-later
// The sound of the MSX core (docs/specs/msx-architecture.md 9.1 row 6, 9.2 WP3c / WP15, P10): msx_top's mixed stereo sample (audio_L / audio_R, 16 bit signed,
// on msx_clk, mixed and clipped by the vendored sound_mix) as the signed 24 bit pair the host takes on audio_l / audio_r, once for every audio_sample_en.
// The request / answer shape is cores/snes/trx/snes_audio.v's (the host asks, a toggle goes into the machine's clock, the answer comes back by a toggle and is
// held until the next ask); the filter is ours.
//
// The decimator (first cut): the mean of the last 512 clocks of msx_clk (21.477 MHz: a boxcar, zeros at 41.95 kHz and its multiples), a sliding sum with a
// delay RAM of 512 x 32 bit (one RAMB18; both channels in one word), read at the moment of the ask, so the 48 kHz of the host is cut from the sliding value
// and no pair is repeated. The PSG, SCC and OPLL are already low-rate sources; anything above the first zero folds back, which a later cut may replace by
// a second stage. The DC level of the mix is followed by a slow tracker at the ask rate (time constant 256 asks = 5.3 ms, high-pass corner 30 Hz): the
// sample is the mean minus that level, so a silent machine is 0 and the mute below is no step.
// The sum is never reset (the delay RAM and the sum stay equal to each other; both start at 0 in the configuration).
//
// Silent under halt: `mute` (the layer2's `held`, on cpu_clk) goes through two flops into mclk and holds audio_l / audio_r at exactly 0, whatever the machine's
// clock does (it is stopped then and would never answer). The clock stops with the machine: the window and the tracker age in machine time.
//
// Clocks and crossings:
//   mclk -> clk      rq, a toggle flipped by every asen, through three flops on clk; two asks that arrive while msx_clk is stopped may cancel: the next one is answered.
//   clk -> mclk      ak, a toggle; hl / hr are written before it moves, three clocks of clk ahead of it, and stay until the next answer (>= 20 us): quasi static.
//   cpu_clk -> mclk  mute, two flops.
// msx.xdc's group makes msx_free (= msx_clk) asynchronous to every other clock.
// Block RAM: 1 RAMB18 (512 x 32).
`timescale 1ns / 1ps
module msx_audio (
    input  wire               clk,           // msx_clk
    input  wire signed [15:0] l_in,
    input  wire signed [15:0] r_in,
    input  wire               mute,          // quasi static, any clock (the layer2's held)
    input  wire               mclk,
    input  wire               asen,          // mclk: the host takes the next pair (one mclk, once per frame)
    output reg  signed [23:0] audio_l = 24'sd0,
    output reg  signed [23:0] audio_r = 24'sd0
);
    // ---- the sliding sum: S(t) = S(t-1) + x(t) - x(t-512)
    (* ram_style = "block" *) reg [31:0] dl [0:511];
    reg  [8:0]  ptr = 9'd0;
    reg  [31:0] xin = 32'd0, xin_d = 32'd0, dout = 32'd0;
    reg  signed [24:0] sl = 25'sd0, sr = 25'sd0;
    always @(posedge clk) begin
        xin   <= {r_in, l_in};
        dout  <= dl[ptr];                                  // the sample written 512 clocks ago (read first)
        dl[ptr] <= xin;
        xin_d <= xin;                                      // aligned with dout
        ptr   <= ptr + 9'd1;
        sl <= sl + $signed({{9{xin_d[15]}}, xin_d[15:0]})  - $signed({{9{dout[15]}}, dout[15:0]});
        sr <= sr + $signed({{9{xin_d[31]}}, xin_d[31:16]}) - $signed({{9{dout[31]}}, dout[31:16]});
    end

    // ---- the ask: mclk -> clk
    reg rq = 1'b0;
    always @(posedge mclk) if (asen) rq <= ~rq;
    (* ASYNC_REG = "TRUE" *) reg [2:0] rq_s = 3'b000;
    reg [1:0] st = 2'd0;                                   // 0 idle, 1 mean, 2 minus the level, 3 hand over
    reg signed [23:0] ml = 24'sd0, mr = 24'sd0;            // the means as 24 bit: S / 4 = the mean x 128
    reg signed [31:0] dcl = 32'sd0, dcr = 32'sd0;          // the levels x 256
    reg signed [23:0] hl = 24'sd0, hr = 24'sd0;
    reg ak = 1'b0;
    reg [1:0] wait_c = 2'd0;
    function signed [23:0] sat24(input signed [24:0] v);
        sat24 = (v > 25'sd8388607) ? 24'sh7FFFFF : (v < -25'sd8388608) ? 24'sh800000 : v[23:0];
    endfunction
    wire signed [23:0] dcl24 = dcl[31:8];
    wire signed [23:0] dcr24 = dcr[31:8];
    wire signed [24:0] el = {ml[23], ml} - {dcl24[23], dcl24};
    wire signed [24:0] er = {mr[23], mr} - {dcr24[23], dcr24};
    always @(posedge clk) begin
        rq_s <= {rq_s[1:0], rq};
        case (st)
        2'd0: if (rq_s[2] != rq_s[1]) st <= 2'd1;
        2'd1: begin
            ml <= {sl[24], sl[24:2]}; mr <= {sr[24], sr[24:2]};
            st <= 2'd2;
        end
        2'd2: begin                                        // the sample is the mean minus the level; the level moves by 1/256 of the difference
            hl <= sat24(el); hr <= sat24(er);
            dcl <= dcl + $signed({{7{el[24]}}, el});
            dcr <= dcr + $signed({{7{er[24]}}, er});
            wait_c <= 2'd0;
            st <= 2'd3;
        end
        default: begin                                     // the value settles three clocks before the toggle moves
            wait_c <= wait_c + 2'd1;
            if (wait_c == 2'd2) begin ak <= ~ak; st <= 2'd0; end
        end
        endcase
    end

    // ---- the answer and the mute: on mclk
    (* ASYNC_REG = "TRUE" *) reg [2:0] ak_s = 3'b000;
    (* ASYNC_REG = "TRUE" *) reg [1:0] mu_s = 2'b11;
    always @(posedge mclk) begin
        ak_s <= {ak_s[1:0], ak};
        mu_s <= {mu_s[0], mute};
        if (mu_s[1]) begin audio_l <= 24'sd0; audio_r <= 24'sd0; end
        else if (ak_s[2] != ak_s[1]) begin audio_l <= hl; audio_r <= hr; end
    end
endmodule
