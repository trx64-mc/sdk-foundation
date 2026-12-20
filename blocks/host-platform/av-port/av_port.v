// T259 P5 (D6, D8, D9, D12, D14): the A/V port's foundation block. Read in place by the host (host/av_rgb.v) and by the large cores that
// drive the port from their own raster (cores/c128, cores/c64scpu: their c*_avout.v). Written from the standards (BT.470 / BT.1700 for PAL,
// SMPTE 170M for NTSC), not tuned; the board facts it rests on are T259 §1 H1 and §5 (2026-11-26, 2026-11-27).
//
// In (clk = sys_clk, the machine's clock; t0 = the caller's registers): one RGB pixel stream (8 bit a colour, read only while `de`), the line's
// sync `hs` (high from the line's leading edge 0H, every line, the vsync lines too; not the equalizing pulses), the composite sync `cs` (high in
// a pulse) and the picture window `de`.
// Out: the three DAC words in the names map (top.v: AVID_R[9:2] = av_r, AVID_G[9:2] = av_g, AVID_B[9:2] = av_b, MSB first) and the two pins.
//
//   mode 1  RGB:     the picture x 175/255 (x 11/16: 255 -> 175 = 0.7 V) on R, G, B, 0 outside the window, no sync in the words; SYNCn = the
//                    composite sync (low in a pulse), FB high (the SCART TV takes RGB). T265 P4's RGB, unchanged.
//   mode 2  S-Video: G = luma, B = chroma, R = composite, all three at once (D12). FB low (the TV must not switch to RGB). SYNCn = the composite
//                    sync as in RGB: the Y/C standards carry the sync in luma and composite, a separate sync exists only beside RGB (SCART pin 20
//                    with FB high); the C64U's Y/C and composite cables leave DIN 7 (SYNCn) open (the U64 pinout, T259 §1), and both SYNCn high
//                    and csync gave a picture on the Y/C inputs on 2026-11-27 (T259 §5), so a set that takes a separate sync still gets one.
//   mode 0, 3        off: every word 0, SYNCn high, FB low.
//
// Levels: the DAC's scale on the board (D6) is 175 codes = 0.7 V, 250 codes a volt. Luma: sync tip 0, blanking 77 (0.3 V), white 77 + 175 =
// 252 (1.0 V), no NTSC set-up (black = blanking in both standards, as Rick's 1702 ran, T259 §5). Chroma: 128 + the subcarrier, 128 in the sync
// and the blanking. Composite: luma + chroma - 128, clamped to 0..255 (the DAC's top is 1.02 V; saturated yellow and cyan peak above it).
// Colour: Y = (77 R + 150 G + 29 B) / 256 (BT.601 0.299 / 0.587 / 0.114), luma word = blanking + Y x 11/16; U = 0.493 (B - Y), V = 0.877 (R - Y)
// on the same scale: x 87 / 256 and x 154 / 256. chroma = U sin(wt) + s V cos(wt) / 127, s = +1 / -1 line by line in PAL (the V switch),
// +1 in NTSC (NTSC on the U / V axes, burst at 180 degrees; I / Q are the same plane turned by 33 degrees).
// Burst: amplitude 38 codes (= half the blanking level: 0.3 V peak to peak PAL, 40 IRE NTSC); PAL at 135 / 225 degrees by the switch (U = -27,
// V = s x 27), 5.6 us after 0H, 10 cycles; NTSC at 180 degrees (U = -38), 5.3 us after 0H (19 cycles), 9 cycles. Not while the composite sync
// is low (no burst in a broad pulse).
// Subcarrier: a 26-bit phase accumulator, increment = fsc / f_clk x 2^26 for the clock of the System Mode (vmode) and the standard: 0.47 Hz a
// step, each constant is the rounded one, within 0.25 Hz of the standard's 4.43361875 / 3.579545 MHz (against the MMCM's exact clocks, tools/mmcm_drp_gen.v: at most 0.22 Hz). PAL or NTSC is the colour system the caller names
// (D8 as amended by D27 and D32): v60 = NTSC, else PAL. av_rgb sets it by its colour setting: Auto = a 60 Hz raster or the System Mode NTSC-50, NTSC always, PAL never (an NTSC-only set such as the 1702 shows PAL colour as black and white);
// the raster's rate and the line and frame counts are the caller's own and do not depend on it.
//
// DSP: 1 puts the seven multiplications (the matrix's three, U, V, the two carrier products) into DSP48s; 0 builds them in LUTs (a constant
// factor becomes shift-add). Same numbers either way (T259 §5 has the cost of both).
// Timing: RGB words two clocks after t0, the S-Video words nine; SYNCn and FB follow the words of their mode. The words and pins are I/O flops.
module av_port #(
    parameter DSP = 0
) (
    input  wire        clk,
    input  wire [1:0]  mode,         // clk domain (the caller crosses its register in): 0 off, 1 RGB, 2 S-Video + composite, 3 off
    input  wire [1:0]  vmode,        // clk domain: the System Mode whose clock clk is (0 PAL 31.527778, 1 NTSC 32.725694, 2 PAL-60 32.765152, 3 NTSC-50 31.584821 MHz)
    input  wire        v60,          // the colour system is NTSC (the subcarrier and burst of SMPTE 170M), whatever the System Mode or the rate (av_rgb's colour setting, D32); else PAL
    input  wire        hs, cs, de,   // t0
    input  wire [23:0] rgb,          // t0: R, G, B
    output wire [7:0]  av_r, av_g, av_b,
    output wire        av_syn_n, av_fb
);
    localparam [7:0] BLANK = 8'd77;

    // ---- the standard by the raster, the subcarrier's increment and the burst window by the clock
    reg        pal = 1'b1;
    reg [25:0] inc = 26'h900035;
    reg [8:0]  bs = 9'd177, be = 9'd248;         // burst: clocks [bs, be) after 0H
    always @(posedge clk) begin
        pal <= !v60;
        case ({v60, vmode})
        3'b000:  inc <= 26'h900035;              // PAL  4.43361875 MHz on 31.527778 MHz
        3'b001:  inc <= 26'h8abacd;              // PAL  on 32.725694
        3'b010:  inc <= 26'h8a9009;              // PAL  on 32.765152 (the rounded constant: 0x8a9008 would be 0.29 Hz off)
        3'b011:  inc <= 26'h8fbda1;              // PAL  on 31.584821
        3'b100:  inc <= 26'h7442d8;              // NTSC 3.579545 MHz on 31.527778
        3'b101:  inc <= 26'h700162;              // NTSC on 32.725694
        3'b110:  inc <= 26'h6fdeda;              // NTSC on 32.765152
        default: inc <= 26'h740d18;              // NTSC on 31.584821
        endcase
        case ({v60, vmode == 2'd1 || vmode == 2'd2})
        2'b00:   begin bs <= 9'd177; be <= 9'd248; end   // PAL at 31.5 MHz: 5.6 us, 10 cycles = 71 clocks
        2'b01:   begin bs <= 9'd183; be <= 9'd257; end   // PAL at 32.7 MHz: 74 clocks
        2'b10:   begin bs <= 9'd167; be <= 9'd246; end   // NTSC at 31.5 MHz: 5.3 us, 9 cycles = 79 clocks
        default: begin bs <= 9'd173; be <= 9'd255; end   // NTSC at 32.7 MHz: 82 clocks
        endcase
    end

    // ---- t1: the inputs; the clocks since 0H, the burst window, the V switch
    reg [7:0] r1 = 8'd0, g1 = 8'd0, b1 = 8'd0;
    reg       hs1 = 1'b0, cs1 = 1'b0, de1 = 1'b0, hs1d = 1'b0;
    reg [8:0] hc = 9'h1FF;                       // after the clock that registers sample k of a line into t1: k (saturates)
    reg       sw = 1'b0;                         // PAL: the line's V sign is -1 (NTSC: always 0)
    always @(posedge clk) begin
        {r1, g1, b1} <= rgb; hs1 <= hs; cs1 <= cs; de1 <= de; hs1d <= hs1;
        if (hs1 && !hs1d) begin hc <= 9'd1; sw <= pal & ~sw; end
        else if (hc != 9'h1FF) hc <= hc + 9'd1;
    end
    wire bw1 = !cs1 && hc >= bs && hc < be;
    reg [6:0] dq = 7'd0, cq = 7'd0, wq = 7'd0;   // [k] = de / cs / burst at t(k + 2)
    always @(posedge clk) begin dq <= {dq[5:0], de1}; cq <= {cq[5:0], cs1}; wq <= {wq[5:0], bw1}; end

    // ---- t2: the matrix's products; t3: their sum; t4: Y and the colour differences
    wire signed [17:0] pr, pg, pb;
    av_port_mul #(.AW(9), .BW(9), .DSP(DSP)) m_r (.clk(clk), .a({1'b0, r1}), .b(9'sd77),  .p(pr));
    av_port_mul #(.AW(9), .BW(9), .DSP(DSP)) m_g (.clk(clk), .a({1'b0, g1}), .b(9'sd150), .p(pg));
    av_port_mul #(.AW(9), .BW(9), .DSP(DSP)) m_b (.clk(clk), .a({1'b0, b1}), .b(9'sd29),  .p(pb));
    reg [7:0]  r2 = 8'd0, b2 = 8'd0, r3 = 8'd0, b3 = 8'd0;
    reg [16:0] ys3 = 17'd0;
    always @(posedge clk) begin
        r2 <= r1; b2 <= b1; r3 <= r2; b3 <= b2;
        ys3 <= pr[16:0] + pg[16:0] + pb[16:0] + 17'd128;
    end
    wire [7:0] y3 = ys3[15:8];                   // 0..255 (white: 255 x 256 + 128)
    reg  [7:0] y4 = 8'd0;
    reg  signed [8:0] du4 = 9'sd0, dv4 = 9'sd0;
    always @(posedge clk) begin
        y4  <= y3;
        du4 <= $signed({1'b0, b3}) - $signed({1'b0, y3});
        dv4 <= $signed({1'b0, r3}) - $signed({1'b0, y3});
    end

    // ---- t5: U and V, the luma x 11/16; t6: what the carrier takes (the burst, the picture's U and V, or nothing)
    wire signed [17:0] pu, pv;
    av_port_mul #(.AW(9), .BW(9), .DSP(DSP)) m_u (.clk(clk), .a(du4), .b(9'sd87),  .p(pu));
    av_port_mul #(.AW(9), .BW(9), .DSP(DSP)) m_v (.clk(clk), .a(dv4), .b(9'sd154), .p(pv));
    wire [11:0] y11 = {1'b0, y4, 3'b000} + {3'b000, y4, 1'b0} + {4'b0000, y4};
    reg  [7:0]  yw5 = 8'd0, yw6 = 8'd0, yw7 = 8'd0, yw8 = 8'd0;
    always @(posedge clk) begin yw5 <= y11[11:4]; yw6 <= yw5; yw7 <= yw6; yw8 <= yw7; end
    wire signed [17:0] pu_r = pu + 18'sd128, pv_r = pv + 18'sd128;
    wire signed [7:0]  u5 = pu_r[15:8], v5 = pv_r[15:8];                  // |U| <= 77, |V| <= 108
    reg  signed [7:0]  ue6 = 8'sd0, ve6 = 8'sd0;
    always @(posedge clk)
        if (wq[3])      begin ue6 <= pal ? -8'sd27 : -8'sd38; ve6 <= pal ? 8'sd27 : 8'sd0; end
        else if (dq[3]) begin ue6 <= u5; ve6 <= v5; end
        else            begin ue6 <= 8'sd0; ve6 <= 8'sd0; end

    // ---- the carrier (free running): the phase, sin and cos (cos with the line's V sign) at t6
    function [6:0] qsin;                         // round(127 sin((i + 0.5) pi / 128)): the first quarter, mirrored for the second
        input [5:0] i;
        case (i)
        6'd0: qsin = 7'd2;    6'd1: qsin = 7'd5;    6'd2: qsin = 7'd8;    6'd3: qsin = 7'd11;   6'd4: qsin = 7'd14;   6'd5: qsin = 7'd17;
        6'd6: qsin = 7'd20;   6'd7: qsin = 7'd23;   6'd8: qsin = 7'd26;   6'd9: qsin = 7'd29;   6'd10: qsin = 7'd32;  6'd11: qsin = 7'd35;
        6'd12: qsin = 7'd38;  6'd13: qsin = 7'd41;  6'd14: qsin = 7'd44;  6'd15: qsin = 7'd47;  6'd16: qsin = 7'd50;  6'd17: qsin = 7'd53;
        6'd18: qsin = 7'd56;  6'd19: qsin = 7'd58;  6'd20: qsin = 7'd61;  6'd21: qsin = 7'd64;  6'd22: qsin = 7'd67;  6'd23: qsin = 7'd69;
        6'd24: qsin = 7'd72;  6'd25: qsin = 7'd74;  6'd26: qsin = 7'd77;  6'd27: qsin = 7'd79;  6'd28: qsin = 7'd82;  6'd29: qsin = 7'd84;
        6'd30: qsin = 7'd86;  6'd31: qsin = 7'd89;  6'd32: qsin = 7'd91;  6'd33: qsin = 7'd93;  6'd34: qsin = 7'd95;  6'd35: qsin = 7'd97;
        6'd36: qsin = 7'd99;  6'd37: qsin = 7'd101; 6'd38: qsin = 7'd103; 6'd39: qsin = 7'd105; 6'd40: qsin = 7'd106; 6'd41: qsin = 7'd108;
        6'd42: qsin = 7'd110; 6'd43: qsin = 7'd111; 6'd44: qsin = 7'd113; 6'd45: qsin = 7'd114; 6'd46: qsin = 7'd115; 6'd47: qsin = 7'd117;
        6'd48: qsin = 7'd118; 6'd49: qsin = 7'd119; 6'd50: qsin = 7'd120; 6'd51: qsin = 7'd121; 6'd52: qsin = 7'd122; 6'd53: qsin = 7'd123;
        6'd54: qsin = 7'd124; 6'd55: qsin = 7'd124; 6'd56: qsin = 7'd125; 6'd57: qsin = 7'd125; 6'd58: qsin = 7'd126; 6'd59: qsin = 7'd126;
        default: qsin = 7'd127;
        endcase
    endfunction
    function signed [7:0] sinq;                  // 127 sin(2 pi (p + 0.5) / 256), negated when neg
        input [7:0] p;
        input       neg;
        reg   [6:0] m;
        begin
            m = qsin(p[6] ? ~p[5:0] : p[5:0]);
            sinq = (p[7] ^ neg) ? -$signed({1'b0, m}) : $signed({1'b0, m});
        end
    endfunction
    reg [25:0] acc = 26'd0;
    reg [7:0]  ph = 8'd0;
    reg signed [7:0] sn6 = 8'sd0, cn6 = 8'sd0;
    always @(posedge clk) begin
        acc <= acc + inc;
        ph  <= acc[25:18];
        sn6 <= sinq(ph, 1'b0);
        cn6 <= sinq(ph + 8'd64, sw);
    end

    // ---- t7: the carrier products; t8: chroma
    wire signed [15:0] cu7, cv7;
    av_port_mul #(.AW(8), .BW(8), .DSP(DSP)) m_cu (.clk(clk), .a(ue6), .b(sn6), .p(cu7));
    av_port_mul #(.AW(8), .BW(8), .DSP(DSP)) m_cv (.clk(clk), .a(ve6), .b(cn6), .p(cv7));
    wire signed [16:0] cs7 = cu7 + cv7 + 17'sd64;
    reg  signed [8:0]  c8 = 9'sd0;               // |chroma| <= 111 codes
    always @(posedge clk) c8 <= cs7[15:7];

    // ---- the words at t8, into the I/O flops at t9 (S-Video) or t2 (RGB)
    wire       de8 = dq[6], cs8 = cq[6];
    wire [7:0] lum8 = BLANK + (de8 ? yw8 : 8'd0);                       // <= 252
    wire signed [9:0]  chs = 10'sd128 + c8;
    wire signed [10:0] cvs = $signed({3'b000, lum8}) + c8;
    wire [7:0] chr8 = chs[9] ? 8'd0 : chs[8] ? 8'd255 : chs[7:0];
    wire [7:0] cvb8 = cvs[10] ? 8'd0 : (cvs[9] | cvs[8]) ? 8'd255 : cvs[7:0];
    function [7:0] w11;                          // x 11/16
        input [7:0] x;
        reg  [11:0] t;
        begin t = {1'b0, x, 3'b000} + {3'b000, x, 1'b0} + {4'b0000, x}; w11 = t[11:4]; end
    endfunction
    (* IOB = "TRUE" *) reg [7:0] r_q = 8'd0;
    (* IOB = "TRUE" *) reg [7:0] g_q = 8'd0;
    (* IOB = "TRUE" *) reg [7:0] b_q = 8'd0;
    (* IOB = "TRUE" *) reg       syn_q = 1'b1;
    (* IOB = "TRUE" *) reg       fb_q = 1'b0;
    always @(posedge clk)
        case (mode)
        2'd1: begin
            r_q <= de1 ? w11(r1) : 8'd0; g_q <= de1 ? w11(g1) : 8'd0; b_q <= de1 ? w11(b1) : 8'd0;
            syn_q <= ~cs1; fb_q <= 1'b1;
        end
        2'd2: begin
            r_q <= cs8 ? 8'd0 : cvb8; g_q <= cs8 ? 8'd0 : lum8; b_q <= cs8 ? 8'd128 : chr8;
            syn_q <= ~cs8; fb_q <= 1'b0;
        end
        default: begin r_q <= 8'd0; g_q <= 8'd0; b_q <= 8'd0; syn_q <= 1'b1; fb_q <= 1'b0; end
        endcase
    assign av_r = r_q, av_g = g_q, av_b = b_q, av_syn_n = syn_q, av_fb = fb_q;
endmodule

// One registered product a x b: in a DSP48 (DSP = 1) or in LUTs (DSP = 0; a constant b becomes shift-add).
module av_port_mul #(
    parameter integer AW = 9,
    parameter integer BW = 9,
    parameter DSP = 0
) (
    input  wire                     clk,
    input  wire signed [AW-1:0]     a,
    input  wire signed [BW-1:0]     b,
    output wire signed [AW+BW-1:0]  p
);
    generate if (DSP) begin : g_dsp
        (* use_dsp = "yes" *) reg signed [AW+BW-1:0] q = {(AW+BW){1'b0}};
        always @(posedge clk) q <= a * b;
        assign p = q;
    end else begin : g_lut
        (* use_dsp = "no" *) reg signed [AW+BW-1:0] q = {(AW+BW){1'b0}};
        always @(posedge clk) q <= a * b;
        assign p = q;
    end endgenerate
endmodule
