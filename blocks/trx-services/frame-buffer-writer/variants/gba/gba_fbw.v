// SPDX-License-Identifier: GPL-3.0-or-later
// The Game Boy Advance's picture into the frame buffers the host's pixel layer shows: RGB565, COLS x LINES (240 x 160), four buffers in a ring.
// The layer reads a buffer as rows of w * 2 bytes back to back (MultiCore coreapp video.cc: PX_STRIDE = VideoDesc::stride_bytes() =
// w * 2, w from app/desc.toml [video]); so row r of buffer b is at fb_base + b * fb_stride + r * COLS * 2, nothing between the rows.
// Written for this core: ../../gameboy/rtl/gb_fbw.v with this core's geometry. The sequencing is the one of the template's example
// writer (CoreExample v0.1.2 blocks/ddt/ddt_pixw.v, rows of 352 pixels): a line into a line buffer on the machine's clock, a toggle to ui_clk, eight pixels a
// MIG command.
//
// The input is gba_video's dot stream; everything on the sys_clk side moves only on `dotst`. A row starts at the first dot without hblank
// after one with it, the first row of a frame is the first line after vblank ends, every dot without hblank in a row is a pixel. A frame
// is done (latest, seq) when its last row is in the DDR2, as the ui side acknowledges it.
`timescale 1ns / 1ps
module gba_fbw #(
    parameter integer COLS = 240,                   // pixels a row and the row stride in pixels; a multiple of 8 (a MIG word holds 8)
    parameter integer LINES = 160,
    parameter [31:0]  FB_BASE0 = 32'h01C00000,      // the registers' reset values, used until the first value has crossed
    parameter [31:0]  FB_STRIDE0 = 32'h00100000
) (
    input  wire         sys_clk,
    input  wire         sys_rst,
    input  wire         dotst,
    input  wire [15:0]  rgb565,
    input  wire         hblank,
    input  wire         vblank,
    output reg  [7:0]   latest = 8'd0,                // b7 valid, b1:0 the buffer of the newest complete frame
    output reg  [7:0]   seq = 8'd0,                   // + 1 a frame
    output reg  [15:0]  overruns = 16'd0,             // a line completed while the ui side still wrote the one before
    // quasi static, from the app (cpu_clk)
    input  wire [31:0]  fb_base,                      // DDR2 byte address of buffer 0
    input  wire [31:0]  fb_stride,                    // bytes between the buffers
    // ui_clk: the host's e_ port
    input  wire         ui_clk,
    input  wire         ui_rst,
    output reg  [26:0]  e_addr = 27'd0,
    output reg  [2:0]   e_cmd = 3'd0,
    output reg          e_en = 1'b0,
    input  wire         e_rdy,
    output reg  [127:0] e_wdf_data = 128'd0,
    output wire [15:0]  e_wdf_mask,
    output wire         e_wdf_wren
);
    localparam integer WORDS = COLS / 8;              // MIG words a row
    // ------------------------------------------------------------------ sys_clk side
    reg         hb_d = 1'b1, vb_d = 1'b1;
    reg         in_frame = 1'b0;
    reg [9:0]   ly = 10'h3FF;                         // lines since vblank ended
    reg         cap = 1'b0;                           // this line is a row of the picture
    reg [9:0]   cap_row = 10'd0;
    reg [9:0]   x = 10'd0;                            // pixels of this row so far
    reg [127:0] acc = 128'd0;
    reg [2:0]   pk = 3'd0;
    reg [5:0]   grp = 6'd0;
    reg         half = 1'b0;                          // the half of the line buffer this row goes to
    reg [1:0]   fcnt = 2'd0;                          // buffer of the frame that starts next
    reg [1:0]   fwb = 2'd0;                           // buffer of this frame
    (* ram_style = "block" *) reg [127:0] lb [0:127];
    reg         ln_tgl = 1'b0;
    reg [9:0]   ln_row = 10'd0;
    reg [1:0]   ln_wb = 2'd0;
    reg         ln_half = 1'b0;
    reg         waiting_last = 1'b0;
    wire        ack_tgl;
    (* ASYNC_REG = "TRUE" *) reg [1:0] ack_s = 2'b00;

    // the next state of one dot, combinational
    reg         ls, fs, fe, in_n, cap_n, last_word, pix_cap;
    reg [9:0]   x_n, ly_n, row_n;
    reg [2:0]   pk_n;
    reg [5:0]   grp_n;
    always @* begin
        ls = hb_d & ~hblank;
        fs = vb_d & ~vblank;
        fe = ~vb_d & vblank;
        in_n = (in_frame | fs) & ~fe;
        x_n = x; ly_n = ly; cap_n = cap; pk_n = pk; grp_n = grp; row_n = cap_row;
        last_word = 1'b0;
        pix_cap = 1'b0;
        if (fs) begin ly_n = 10'h3FF; cap_n = 1'b0; end
        if (fe) cap_n = 1'b0;
        if (ls) begin
            x_n = 10'd0; pk_n = 3'd0; grp_n = 6'd0;
            if (in_n && !vblank) begin
                ly_n = ly_n + 10'd1;
                cap_n = (ly_n < LINES);
                row_n = ly_n;
            end else cap_n = 1'b0;
        end
        if (!hblank) begin
            if (cap_n && x_n < COLS) begin
                pix_cap = 1'b1;
                pk_n = pk_n + 3'd1;
                if (pk_n == 3'd0) begin                     // the eighth pixel of the word
                    grp_n = grp_n + 6'd1;
                    if (grp_n == WORDS) last_word = 1'b1;
                end
            end
            x_n = x_n + 10'd1;
        end
    end

    always @(posedge sys_clk) begin
        ack_s <= {ack_s[0], ack_tgl};
        if (dotst) begin
            hb_d <= hblank; vb_d <= vblank;
            if (fs) begin fwb <= fcnt; fcnt <= fcnt + 2'd1; waiting_last <= 1'b0; end
            if (pix_cap) begin
                acc <= {rgb565, acc[127:16]};
                if (pk_n == 3'd0) lb[{half, grp}] <= {rgb565, acc[127:16]};
            end
            x <= x_n; ly <= ly_n; cap <= cap_n; pk <= pk_n; grp <= grp_n; cap_row <= row_n; in_frame <= in_n;
            if (last_word) begin                            // the row is complete: hand it to the ui side
                if (ack_s[1] != ln_tgl) overruns <= overruns + 16'd1;
                ln_tgl <= ~ln_tgl;
                ln_row <= row_n; ln_wb <= fwb; ln_half <= half;
                half <= ~half;
                cap <= 1'b0;
                if (row_n == LINES - 1) waiting_last <= 1'b1;
            end
        end
        if (waiting_last && ack_s[1] == ln_tgl) begin      // the last row is written
            waiting_last <= 1'b0;
            latest <= {1'b1, 5'd0, fwb};
            seq <= seq + 8'd1;
        end
        if (sys_rst) begin in_frame <= 1'b0; waiting_last <= 1'b0; cap <= 1'b0; end
    end

    // ------------------------------------------------------------------ ui_clk side
    (* ASYNC_REG = "TRUE" *) reg [2:0] ln_s = 3'b000;
    reg         ack_r = 1'b0;
    assign ack_tgl = ack_r;
    reg [127:0] lb_q = 128'd0;
    reg [6:0]   rd_a = 7'd0;
    reg [2:0]   us = 3'd0;
    reg [5:0]   ug = 6'd0;
    reg [9:0]   u_row = 10'd0;
    reg [1:0]   u_wb = 2'd0;
    reg         u_half = 1'b0;
    // the registers cross from cpu_clk: a value counts when two samples in a row agree
    reg [31:0]  b_a = 32'd0, b_b = 32'd0, b_q = FB_BASE0;
    reg [31:0]  s_a = 32'd0, s_b = 32'd0, s_q = FB_STRIDE0;
    reg [26:0]  row_a = 27'd0;                        // the row's first 16-bit unit in the DDR2
    localparam U_IDLE = 3'd0, U_BASE = 3'd1, U_RD = 3'd2, U_W1 = 3'd3, U_W2 = 3'd4, U_PUT = 3'd5, U_NEXT = 3'd6;
    // in 16-bit units, as e_addr counts
    wire [26:0] base_w = b_q[27:1];
    wire [26:0] stride_w = s_q[27:1];
    wire [26:0] buf_off = u_wb == 2'd0 ? 27'd0 : u_wb == 2'd1 ? stride_w : u_wb == 2'd2 ? {stride_w[25:0], 1'b0} : {stride_w[25:0], 1'b0} + stride_w;
    wire [26:0] row_off = u_row * COLS;
    assign e_wdf_mask = 16'h0000;
    assign e_wdf_wren = e_en & (e_cmd == 3'b000);

    always @(posedge ui_clk) begin
        ln_s <= {ln_s[1:0], ln_tgl};
        lb_q <= lb[rd_a];
        b_a <= fb_base;   b_b <= b_a;   if (b_a == b_b) b_q <= b_b;
        s_a <= fb_stride; s_b <= s_a;   if (s_a == s_b) s_q <= s_b;
        if (ui_rst) begin
            us <= U_IDLE; e_en <= 1'b0;
        end else case (us)
        U_IDLE: if (ln_s[2] != ln_s[1]) begin
            u_row <= ln_row; u_wb <= ln_wb; u_half <= ln_half; ug <= 6'd0;
            us <= U_BASE;
        end
        U_BASE: begin row_a <= base_w + buf_off + row_off; us <= U_RD; end
        U_RD: begin rd_a <= {u_half, ug}; us <= U_W1; end
        U_W1: us <= U_W2;
        U_W2: begin                                    // lb_q holds the word
            e_wdf_data <= lb_q;
            e_addr <= row_a + {18'd0, ug, 3'd0};
            e_cmd <= 3'b000;
            e_en <= 1'b1;
            us <= U_PUT;
        end
        U_PUT: if (e_rdy) begin e_en <= 1'b0; us <= U_NEXT; end
        U_NEXT: begin
            if (ug == WORDS - 1) begin
                ack_r <= ln_s[2]; us <= U_IDLE;
            end else begin ug <= ug + 6'd1; us <= U_RD; end
        end
        default: us <= U_IDLE;
        endcase
    end
endmodule
