// SPDX-License-Identifier: GPL-3.0-or-later
// The frame writer of the MSX core (docs/specs/msx-architecture.md 9.1 row 6, 9.2 WP3c, P9): the machine's picture (msx_top's video_*, on msx_clk) as a
// 576 x 576 RGB565 frame in the DDR2 for the host's pixel layer (blocks/host/pix_layer.v), four buffers (the layer shows one, the app flips on the
// frame-done report, the writer fills the next buffer of the ring). Made from rtl/msx_pixw.v (line buffer on the source clock, a line handed to the ui_clk
// side by a toggle, 16-byte e_ commands, latest/seq after the last line); the raster is the machine's now, and the geometry is measured, not fixed.
//
// What this file fixes (layer2_msx.v, app/desc.toml [video] w and h, msx_regs.v PIX_W and GEOM_LINES, app/lib/msx.cc W and H say the same numbers):
//   576 x 576 RGB565, 1,152 bytes a row (72 words of 16 bytes), buffer n at fb_base + n x fb_stride (the registers of msx_regs.v), 663,552 bytes a buffer.
//
// The picture. One output pixel is a V99 dot (video_ce_pix every 2 clocks: v99.sv:50, 10.74 MHz). A TMS9918 dot comes every 4 clocks (tms.sv:48): the writer
// measures the gap between two video_ce_pix and writes each pixel twice (`slow`), so both VDPs give the same 576-pixel grid. Lines: a VDP line is written to
// two rows (the line doubling of a non-interlaced picture: PAL's 288 visible lines fill 576 rows); with R#9 IL a field is one row in two, the other field
// the rest (the weave: a frame is two fields in one buffer).
// Nothing is fixed to PAL or NTSC: the writer counts, per field, the lines the VDP shows (vblank low, N) and the dots of a line (hblank low, A) and centres
// the picture in the 576 x 576 frame: the columns by (576 - A) / 2 of the line before, the rows by 288 - N of the field before; what lies outside is cut,
// what the picture leaves free is written black (the rows above and below by two jobs of their own, the columns by the line buffer's zero fill). So PAL
// (N 293 with the border) is cut by five rows, NTSC (N 242) leaves 46 black rows above and 46 below, a text mode or border off (A 512) 32 black columns a side.
// The first frame after a change of N is placed by the old N (the rows it misses are black from the job below).
// The vertical figures come from the field before, so the first frame after reset is placed as N = 288.
//
// Clocks and crossings:
//   clk (msx_clk, the machine's gated clock): the pixel stream, the line buffer's write port, the job slot (payload registers and a toggle `jreq`); stops with
//     the machine, so a halt stops the writer's source side and the frame that was being written stays unfinished until the machine runs again.
//   ui_clk (the host's DDR2 user clock): the line buffer's read port, the e_* port, the job executor, latest and seq.
//   msx_clk -> ui_clk   jreq (a toggle) through three flops; the payload (type, row, count, buffer, half) is written a clock before the toggle moves and
//                       stays until the acknowledge: quasi static. msx.xdc declares msx_free (= msx_clk) asynchronous to every other clock.
//   ui_clk -> msx_clk   the acknowledge, a toggle, through two flops; the slot is free when it equals `jreq`.
//   cpu_clk -> ui_clk   fb_base and fb_stride (msx_regs.v, set by the app and constant while the machine runs): a value counts when two samples in a row agree.
//   fb_latest, fb_seq (ui_clk) and fb_over, frames (clk) are read on cpu_clk by msx_regs.v (FB_LATEST, FRAME_SEQ, FB_OVERRUNS, FRAMES): fb_latest, fb_seq and
//     frames change at most once a frame, overruns at most once a line; msx_regs.v takes each through its own two-sample agreement. latest is written before
//     seq, a few ui_clk apart.
// Block RAM: the line buffer, 2 halves x 128 words x 128 bit written on clk and read on ui_clk (a simple dual port, 2 RAMB36 for 256 x 128).
//
// The job slot. One job at a time: LINE (rows s .. s+cnt-1 from the line buffer's half h, 72 words each), ZERO (rows s .. s+cnt-1 black) and DONE (latest/seq
// of buffer b). A line whose job finds the slot busy is dropped and counted in `overruns`; the jobs at a frame's end (ZERO below the picture, DONE, ZERO above
// the next frame in the next buffer) wait for the slot, and the writer sends them in the field's blanking lines (20 or more).
// The two halves: a line is assembled in `half`; only a LINE job that takes it flips `half`, and the line's tail then clears the other half for the next line.
// A dropped line, or one with no row in the frame, keeps its half (the tail clears it, the next line goes there), so the half a running job reads is never touched.
`timescale 1ns / 1ps
module msx_fbw #(
    parameter integer COLS = 576,
    parameter integer ROWS = 576,
    parameter         UPPER_F1 = 1'b1                // video_f1 of the last line of a field = 1: the next field is the upper one (VDP.sv PVIDEOF1, "ascal places a field by F1 of the last line of the previous field")
) (
    // ---- clk: the machine (msx_top's video bus)
    input  wire         clk,
    input  wire         rst,                         // clk, synchronous: the machine is in reset or the clock is not locked
    input  wire         ce_pix,
    input  wire [7:0]   vr,
    input  wire [7:0]   vg,
    input  wire [7:0]   vb,
    input  wire         hblank,
    input  wire         vblank,
    input  wire         interlace,
    input  wire         f1,
    output reg  [31:0]  frames = 32'd0,              // clk: complete frames since the reset (FRAMES, INFO)
    output reg  [15:0]  overruns = 16'd0,            // clk: lines dropped because the previous job was not done
    // ---- cpu_clk values, quasi static
    input  wire [31:0]  fb_base,
    input  wire [31:0]  fb_stride,
    // ---- ui_clk: the host's e_ port and the frame report
    input  wire         ui_clk,
    input  wire         ui_rst,
    output reg  [7:0]   fb_latest = 8'd0,            // ui_clk: b7 valid, b1:0 the buffer of the newest complete frame
    output reg  [7:0]   fb_seq = 8'd0,
    output reg  [26:0]  e_addr = 27'd0,
    output reg  [2:0]   e_cmd = 3'd0,
    output reg          e_en = 1'b0,
    input  wire         e_rdy,
    output reg  [127:0] e_wdf_data = 128'd0,
    output wire [15:0]  e_wdf_mask,
    output wire         e_wdf_wren
);
    localparam integer WORDS = COLS / 8;
    generate
        if (COLS != 576 || ROWS != 576) begin : bad_geometry
            msx_fbw_is_laid_out_for_576_x_576_only geometry_error ();
        end
    endgenerate
    localparam [1:0] J_LINE = 2'd0, J_ZERO = 2'd1, J_DONE = 2'd2;

    // ================================================================== clk side
    // ---- the pixel stage: the gap between two ce_pix tells a V99 (2) from a TMS (4)
    reg  [7:0]  gcnt = 8'd0;
    reg         slow = 1'b0;
    reg         ce_q = 1'b0, ce_q2 = 1'b0, ce_q3 = 1'b0;
    reg  [15:0] px = 16'd0;
    reg         phb = 1'b1, pvb = 1'b1;
    always @(posedge clk) begin
        ce_q <= ce_pix; ce_q2 <= ce_q; ce_q3 <= ce_q2;
        if (gcnt != 8'hFF) gcnt <= gcnt + 8'd1;
        if (ce_pix) begin
            px  <= {vr[7:3], vg[7:2], vb[7:3]};
            phb <= hblank;
            pvb <= vblank;
            gcnt <= 8'd1;
            slow <= (gcnt >= 8'd3);
        end
    end
    wire em0 = ce_q;                                 // a new dot (px, phb, pvb are its)
    wire em1 = slow & ce_q3;                         // the second copy of a TMS dot
    reg         emB = 1'b0;                          // stage B: the pixel is stored one clock after the line state has seen it
    reg  [15:0] pxB = 16'd0;
    reg         phbB = 1'b1;
    reg         hb_p = 1'b1;
    wire        ls = em0 & hb_p & ~phb;              // the first dot of a line
    wire        le = em0 & ~hb_p & phb;              // the first blanked dot after a line

    // ---- the line buffer (clk write, ui_clk read)
    (* ram_style = "block" *) reg [127:0] lb [0:255];
    reg         lbw_en = 1'b0;
    reg  [7:0]  lbw_a = 8'd0;
    reg  [127:0] lbw_d = 128'd0;
    always @(posedge clk) if (lbw_en) lb[lbw_a] <= lbw_d;

    // ---- the job slot, clk side
    reg  [1:0]  j_type = 2'd0;
    reg  [9:0]  j_row = 10'd0, j_cnt = 10'd0;
    reg  [1:0]  j_buf = 2'd0;
    reg         j_half = 1'b0;
    reg         jgo = 1'b0;
    reg         jreq = 1'b0;
    wire        ack_tgl;
    (* ASYNC_REG = "TRUE" *) reg [1:0] ack_s = 2'b00;
    wire        slot_free = (ack_s[1] == jreq) & ~jgo;

    // ---- the picture state
    reg         armed = 1'b0;                        // a vblank line has been seen since the reset: a field that starts now is whole
    reg         in_field = 1'b0;
    reg         cap = 1'b0;                          // the line being shown is in the picture
    reg  [9:0]  ly = 10'd0;                          // index of the line in the field
    reg  [9:0]  a_reg = 10'd576;                     // A of the last line
    reg  [9:0]  n = 10'd0;                           // dots of this line
    reg  signed [11:0] xo = 12'sd0;                  // the column of the next dot
    reg  [127:0] acc = 128'd0;
    reg         half = 1'b0;
    reg         il_f = 1'b0, up_f = 1'b0;            // the field: interlaced, the upper one
    reg         f1_vb = 1'b0;
    reg         pair_open = 1'b0;
    reg  signed [12:0] oyc = 13'sd0;                 // rows above the picture in this frame's buffer
    reg  [1:0]  fwb = 2'd0;                          // buffer of the frame being written
    reg  [1:0]  tst = 2'd0;                          // the line's tail
    localparam [1:0] T_IDLE = 2'd0, T_FL = 2'd1, T_JOB = 2'd2, T_FILL = 2'd3;
    reg  [9:0]  t_row = 10'd0, t_cnt = 10'd0;
    reg  [6:0]  fz = 7'd0;
    reg  [2:0]  sq = 3'd0;                           // the frame's end
    localparam [2:0] SQ_IDLE = 3'd0, SQ_BOT = 3'd1, SQ_DONE = 3'd2, SQ_TOP = 3'd3;
    reg  [1:0]  sq_buf = 2'd0;
    reg  [9:0]  bot_s = 10'd0, bot_n = 10'd0, top_n = 10'd0;

    // arithmetic of the moment (13 bit signed)
    wire signed [12:0] ly2   = $signed({2'b00, ly, 1'b0});
    wire signed [12:0] r0_w  = ly2 + (il_f ? (up_f ? 13'sd0 : 13'sd1) : 13'sd0) + oyc;
    wire signed [12:0] r1_w  = r0_w + (il_f ? 13'sd1 : 13'sd2);
    wire signed [12:0] rs_w  = r0_w[12] ? 13'sd0 : r0_w;
    wire signed [12:0] re_w  = (r1_w > 13'sd576) ? 13'sd576 : r1_w;
    wire        row_ok_w     = (re_w > rs_w);
    wire [10:0] nf_w         = {1'b0, ly} + 11'd1;           // lines of this field
    wire signed [12:0] end_w = oyc + $signed({1'b0, nf_w, 1'b0});
    wire signed [12:0] bs_w  = end_w[12] ? 13'sd0 : ((end_w > 13'sd576) ? 13'sd576 : end_w);
    wire signed [12:0] oyn_w = 13'sd288 - $signed({2'b00, nf_w});
    wire signed [12:0] tn_w  = oyn_w[12] ? 13'sd0 : ((oyn_w > 13'sd576) ? 13'sd576 : oyn_w);
    wire signed [12:0] dx_w  = (13'sd576 - $signed({3'b000, a_reg})) >>> 1;

    task issue(input [1:0] t, input [9:0] row, input [9:0] cnt, input [1:0] b, input h);
        begin
            j_type <= t; j_row <= row; j_cnt <= cnt; j_buf <= b; j_half <= h;
            jgo <= 1'b1;
        end
    endtask

    always @(posedge clk) begin
        ack_s <= {ack_s[0], ack_tgl};
        lbw_en <= 1'b0;
        emB <= 1'b0;
        if (jgo) begin jgo <= 1'b0; jreq <= ~jreq; end
        if (em0) hb_p <= phb;
        if (em0 | em1) begin emB <= 1'b1; pxB <= px; phbB <= phb; end

        // ---- stage A: the line and field events of a new dot
        if (ls) begin
            n <= 10'd0;
            acc <= 128'd0;
            xo <= dx_w[11:0];
            if (pvb) begin
                armed <= 1'b1;
                f1_vb <= f1;
                cap <= 1'b0;
                if (in_field) begin                              // the field's end: the first blank line after the picture
                    in_field <= 1'b0;
                    if (il_f && up_f) pair_open <= 1'b1;         // the first field of a frame: the second one completes it
                    else begin
                        pair_open <= 1'b0;
                        frames <= frames + 32'd1;
                        sq_buf <= fwb; fwb <= fwb + 2'd1;
                        bot_s <= bs_w[9:0]; bot_n <= 10'd576 - bs_w[9:0];
                        top_n <= tn_w[9:0];
                        oyc <= oyn_w;
                        sq <= SQ_BOT;
                    end
                end
            end else if (!in_field) begin
                if (armed) begin                                 // the field's start
                    in_field <= 1'b1;
                    ly <= 10'd0;
                    cap <= 1'b1;
                    il_f <= interlace;
                    up_f <= interlace & (f1_vb == UPPER_F1);
                end else cap <= 1'b0;
            end else begin
                ly <= ly + 10'd1;
                cap <= 1'b1;
            end
        end
        if (le && cap) begin                                     // the line is done: its tail
            if (n != 10'd0) a_reg <= n;
            t_row <= rs_w[9:0];
            t_cnt <= row_ok_w ? (re_w[9:0] - rs_w[9:0]) : 10'd0;
            tst <= T_FL;
        end

        // ---- stage B: store the dot
        if (emB && cap && !phbB) begin
            if (n != 10'h3FF) n <= n + 10'd1;
            xo <= xo + 12'sd1;
            if (!xo[11] && xo < 12'sd576) begin
                acc <= {pxB, acc[127:16]};
                if (xo[2:0] == 3'd7) begin
                    lbw_en <= 1'b1; lbw_a <= {half, xo[9:3]}; lbw_d <= {pxB, acc[127:16]};
                end
            end
        end

        // ---- the line's tail: flush the last word, send the line, black out the half the next line goes to
        case (tst)
        T_FL: begin
            if (!xo[11] && xo != 12'sd0 && xo < 12'sd576 && xo[2:0] != 3'd0) begin
                acc <= {16'd0, acc[127:16]};
                xo <= xo + 12'sd1;
                if (xo[2:0] == 3'd7) begin
                    lbw_en <= 1'b1; lbw_a <= {half, xo[9:3]}; lbw_d <= {16'd0, acc[127:16]};
                end
            end else tst <= T_JOB;
        end
        T_JOB: begin                                             // the half flips only when a job takes it: a dropped line (slot busy) or a line outside the rows
            if (t_cnt != 10'd0 && slot_free) begin               // keeps its half, so T_FILL clears that one and never the half the running job reads
                issue(J_LINE, t_row, t_cnt, fwb, half);
                half <= ~half;
            end else if (t_cnt != 10'd0) overruns <= overruns + 16'd1;
            fz <= 7'd0;
            tst <= T_FILL;
        end
        T_FILL: begin
            lbw_en <= 1'b1; lbw_a <= {half, fz}; lbw_d <= 128'd0;
            if (fz == 7'd71) tst <= T_IDLE;
            else fz <= fz + 7'd1;
        end
        default: ;
        endcase

        // ---- the frame's end, in the blanking lines: black below the picture, report, black above the next frame (the next buffer)
        case (sq)
        SQ_BOT: if (bot_n == 10'd0) sq <= SQ_DONE;
                else if (tst == T_IDLE && slot_free) begin issue(J_ZERO, bot_s, bot_n, sq_buf, 1'b0); sq <= SQ_DONE; end
        SQ_DONE: if (tst == T_IDLE && slot_free) begin issue(J_DONE, 10'd0, 10'd0, sq_buf, 1'b0); sq <= SQ_TOP; end
        SQ_TOP: if (top_n == 10'd0) sq <= SQ_IDLE;
                else if (tst == T_IDLE && slot_free) begin issue(J_ZERO, 10'd0, top_n, fwb, 1'b0); sq <= SQ_IDLE; end
        default: ;
        endcase

        if (rst) begin
            armed <= 1'b0; in_field <= 1'b0; cap <= 1'b0; tst <= T_IDLE; sq <= SQ_IDLE;
            jgo <= 1'b0; pair_open <= 1'b0; frames <= 32'd0; half <= 1'b0;
            oyc <= 13'sd0; hb_p <= 1'b1;
        end
    end

    // ================================================================== ui_clk side
    (* ASYNC_REG = "TRUE" *) reg [2:0] ln_s = 3'b000;
    reg         ack_r = 1'b0;
    assign ack_tgl = ack_r;
    reg  [127:0] lb_q = 128'd0;
    reg  [7:0]   rd_a = 8'd0;
    reg  [3:0]   us = 4'd0;
    reg  [6:0]   ug = 7'd0;
    reg  [9:0]   ur = 10'd0, u_rem = 10'd0;
    reg  [1:0]   u_t = 2'd0, u_b = 2'd0;
    reg          u_h = 1'b0;
    reg  [2:0]   u_dly = 3'd0;
    reg  [31:0]  b_a = 32'd0, b_b = 32'd0, b_q = 32'h01C00000;
    reg  [31:0]  s_a = 32'd0, s_b = 32'd0, s_q = 32'h00100000;
    reg  [26:0]  buf_w = 27'd0, row_w = 27'd0;
    localparam [3:0] U_IDLE = 4'd0, U_BASE = 4'd1, U_ROW = 4'd2, U_RD = 4'd3, U_W1 = 4'd4, U_W2 = 4'd5, U_PUT = 4'd6, U_NXT = 4'd7, U_DONE = 4'd8;
    wire [26:0]  base_w   = b_q[27:1];
    wire [26:0]  stride_w = s_q[27:1];
    wire         zjob     = (u_t == J_ZERO);
    assign e_wdf_mask = 16'h0000;
    assign e_wdf_wren = e_en & (e_cmd == 3'b000);

    always @(posedge ui_clk) begin
        ln_s <= {ln_s[1:0], jreq};
        lb_q <= lb[rd_a];
        b_a <= fb_base;   b_b <= b_a;   if (b_a == b_b) b_q <= b_b;
        s_a <= fb_stride; s_b <= s_a;   if (s_a == s_b) s_q <= s_b;
        if (ui_rst) begin
            us <= U_IDLE; e_en <= 1'b0; ack_r <= ln_s[1];
        end else case (us)
        U_IDLE: if (ln_s[2] != ln_s[1]) begin
            u_t <= j_type; u_b <= j_buf; u_h <= j_half; ur <= j_row; u_rem <= j_cnt;
            us <= (j_type == J_DONE) ? U_DONE : U_BASE;
            u_dly <= 3'd0;
        end
        U_BASE: begin                                  // buffer base in 16-bit units
            buf_w <= base_w + (u_b == 2'd0 ? 27'd0 : u_b == 2'd1 ? stride_w : u_b == 2'd2 ? {stride_w[25:0], 1'b0} : {stride_w[25:0], 1'b0} + stride_w);
            us <= U_ROW;
        end
        U_ROW: begin                                   // a row is 576 units: ur x 512 + ur x 64
            row_w <= {8'd0, ur, 9'd0} + {11'd0, ur, 6'd0};
            ug <= 7'd0;
            us <= zjob ? U_W2 : U_RD;
        end
        U_RD: begin rd_a <= {u_h, ug}; us <= U_W1; end
        U_W1: us <= U_W2;
        U_W2: begin                                    // lb_q holds the word (a black row: zero)
            e_wdf_data <= zjob ? 128'd0 : lb_q;
            e_addr <= buf_w + row_w + {17'd0, ug, 3'd0};
            e_cmd <= 3'b000;
            e_en <= 1'b1;
            us <= U_PUT;
        end
        U_PUT: if (e_rdy) begin
            e_en <= 1'b0;
            if (ug == 7'd71) us <= U_NXT;
            else begin ug <= ug + 7'd1; us <= zjob ? U_W2 : U_RD; end
        end
        U_NXT: begin
            if (u_rem <= 10'd1) begin ack_r <= ~ack_r; us <= U_IDLE; end
            else begin ur <= ur + 10'd1; u_rem <= u_rem - 10'd1; us <= U_ROW; end
        end
        U_DONE: begin                                  // latest first, seq a few clocks later: the app reads seq, then latest
            fb_latest <= {1'b1, 5'd0, u_b};
            u_dly <= u_dly + 3'd1;
            if (u_dly == 3'd4) begin fb_seq <= fb_seq + 8'd1; ack_r <= ~ack_r; us <= U_IDLE; end
        end
        default: us <= U_IDLE;
        endcase
    end
endmodule
