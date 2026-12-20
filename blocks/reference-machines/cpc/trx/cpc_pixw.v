// T92 D6: the CPC picture into a frame buffer in the DDR2 for the host's pixel layer (pix_layer.v): RGB565, 720 x 540 source pixels (every CPC
// line twice), 1,440 bytes a row, three buffers (the layer shows one, the app flips on the frame-done report, the core writes the next
// buffer in the ring). Written for this project (TREX), no upstream code; it follows cores/c264/rtl/trx/c264_pixw.v (the same line buffer in
// sys_clk, the same hand-over to ui_clk by a toggle), with the line written twice.
//
// Everything on the sys_clk side moves only on `dotst`, one strobe per Gate Array pixel (16 MHz) at the phase where the colour table's output is
// settled, so the pause (no Gate Array clocks) stops it too. A pixel is one 16 MHz clock; the window is COLS pixels wide from the X0'th pixel
// after `hblank` ends (the Gate Array's HSYNC) and LINES lines from the Y0'th line after `vblank` ends (its VSYNC). Pixels are packed little
// endian, 8 to a 128-bit word (90 words a row). A completed line goes to the ui_clk side by a toggle; that side writes each word through the
// host's e_ port twice, to row 2n and row 2n+1 (MIG command, data with the command, one command at a time).
// T316: the window starts Y0_60 lines after VSYNC when `hz60` is set (the 60 Hz System Mode). A frame whose VSYNC comes before its last window line
// (the 60 Hz CRTC frame of 262 lines, any program's shorter frame) is complete at that VSYNC. The rows it did not reach must not show an earlier
// frame of that buffer: per buffer, drt says from which row on the rows are known black (LINES after sys_rst: none). The rows from the frame's
// last row up to drt are written black (a row handed over with `ln_blk`, no line buffer read), one at a time on the same toggle, downward from
// drt - 1, and drt follows each row. They stop when VSYNC ends: the next frame's window is ahead, and a line it hands over while a black row is
// still on its way would take that row's place. What is left is written in that buffer's next short frame. A black row is written again whenever a frame of that buffer ends before the
// mark (a shorter frame than any before it in that buffer). A frame whose black rows were cut short is shown with the earlier rows below it.
`timescale 1ns / 1ps
module cpc_pixw #(
    parameter integer X0 = 168,
    parameter integer Y0 = 31,
    parameter integer Y0_60 = 5,
    parameter integer COLS = 720,
    parameter integer LINES = 270
) (
    input  wire         sys_clk,
    input  wire         sys_rst,
    input  wire         dotst,
    input  wire         hz60,                         // sys_clk, quasi static (taken in the machine's reset): the window starts at Y0_60
    input  wire [15:0]  rgb565,
    input  wire         hblank,
    input  wire         vblank,
    output wire         quiet,                        // sys_clk: no line is on its way to the DDR2
    output reg          frame_tgl = 1'b0,             // toggles with every complete frame
    output reg  [7:0]   latest = 8'd0,                // b7 valid, b1:0 the buffer of the newest complete frame
    output reg  [7:0]   seq = 8'd0,
    output reg  [15:0]  overruns = 16'd0,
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
    localparam integer WORDS = COLS / 8;
    // ------------------------------------------------------------------ sys_clk side
    reg         hb_d = 1'b1, vb_d = 1'b1;
    reg         in_frame = 1'b0;
    reg [10:0]  x = 11'd0;                            // pixels since hblank ended
    reg [9:0]   ly = 10'h3FF;                         // lines since vblank ended
    reg         cap = 1'b0;                           // this line is in the window
    reg [9:0]   cap_row = 10'd0;
    reg [127:0] acc = 128'd0;
    reg [2:0]   pk = 3'd0;
    reg [6:0]   grp = 7'd0;
    reg         half = 1'b0;
    reg [1:0]   fcnt = 2'd0;                          // buffer of the frame that starts next
    reg [1:0]   fwb = 2'd0;                           // buffer of this frame
    reg [63:0]  lb [0:511];                           // 64 bit entries (4 pixels): one RAMB36 instead of two for the 128 bit words
    reg         ln_tgl = 1'b0;
    reg [9:0]   ln_row = 10'd0;
    reg [1:0]   ln_wb = 2'd0;
    reg         ln_half = 1'b0;
    reg         waiting_last = 1'b0;
    reg [1:0]   wl_wb = 2'd0;                         // the buffer of the frame that is complete once the last row handed over is written
    reg         ln_blk = 1'b0;                        // the row handed over is black (no line buffer)
    reg [9:0]   nrow = 10'd0;                         // rows of this frame handed over (0 .. nrow-1)
    reg         fdone = 1'b0;                         // this frame is complete (its last window row, or its VSYNC came first)
    reg         fill = 1'b0;
    reg [9:0]   fill_row = 10'd0, fill_lo = 10'd0;
    reg [1:0]   fill_wb = 2'd0;
    reg [9:0]   drt0 = LINES, drt1 = LINES, drt2 = LINES;   // per buffer: rows at and above it are black
    wire [9:0]  drt_cur = (fwb == 2'd0) ? drt0 : (fwb == 2'd1) ? drt1 : drt2;
    wire [9:0]  y0 = hz60 ? Y0_60 : Y0;
    wire        ack_tgl;
    (* ASYNC_REG = "TRUE" *) reg [1:0] ack_s = 2'b00;
    assign quiet = (ack_s[1] == ln_tgl);

    reg         ls, fs, fe, in_n, cap_n, last_word;
    reg [10:0]  x_n;
    reg [9:0]   ly_n, row_n;
    reg [2:0]   pk_n;
    reg [6:0]   grp_n;
    reg         pix_cap;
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
            x_n = 11'd0; pk_n = 3'd0; grp_n = 7'd0;
            if (in_n && !vblank) begin
                ly_n = ly_n + 10'd1;
                cap_n = (ly_n >= y0) && (ly_n < y0 + LINES);
                row_n = ly_n - y0;
            end else cap_n = 1'b0;
        end
        if (!hblank) begin
            if (cap_n && x_n >= X0 && x_n < X0 + COLS) begin
                pix_cap = 1'b1;
                pk_n = pk_n + 3'd1;
                if (pk_n == 3'd0) begin
                    grp_n = grp_n + 7'd1;
                    if (grp_n == WORDS) last_word = 1'b1;
                end
            end
            x_n = x_n + 11'd1;
        end
    end

    always @(posedge sys_clk) begin
        ack_s <= {ack_s[0], ack_tgl};
        // first, so that a frame completed in the same clock (below) stays waiting
        if (waiting_last && quiet) begin
            waiting_last <= 1'b0;
            frame_tgl <= ~frame_tgl;
            latest <= {1'b1, 5'd0, wl_wb};
            seq <= seq + 8'd1;
        end
        if (dotst) begin
            hb_d <= hblank; vb_d <= vblank;
            if (fs) begin
                fwb <= fcnt; fcnt <= (fcnt == 2'd2) ? 2'd0 : fcnt + 2'd1; nrow <= 10'd0; fdone <= 1'b0;
                if (fill) begin fill <= 1'b0; waiting_last <= 1'b1; wl_wb <= fill_wb; end     // T316: the black rows stop before the next window
            end
            if (pix_cap) begin
                acc <= {rgb565, acc[127:16]};
                if (pk_n == 3'd4 || pk_n == 3'd0) lb[{half, grp, pk_n == 3'd0}] <= {rgb565, acc[127:80]};      // one write port: the first four pixels of the word, then the last four
            end
            x <= x_n; ly <= ly_n; cap <= cap_n; pk <= pk_n; grp <= grp_n; cap_row <= row_n; in_frame <= in_n;
            // T316: VSYNC before the last window row: the frame is complete; the rows from drt - 1 down to nrow go black first
            if (fe && in_frame && !fdone && nrow != 10'd0) begin
                fdone <= 1'b1;
                if (nrow < drt_cur) begin fill <= 1'b1; fill_row <= drt_cur - 10'd1; fill_lo <= nrow; fill_wb <= fwb; end
                else begin
                    waiting_last <= 1'b1; wl_wb <= fwb;
                    case (fwb) 2'd0: drt0 <= nrow; 2'd1: drt1 <= nrow; default: drt2 <= nrow; endcase      // the frame wrote rows up to nrow - 1
                end
            end
            if (last_word) begin
                if (ack_s[1] != ln_tgl) overruns <= overruns + 16'd1;
                ln_tgl <= ~ln_tgl;
                ln_row <= row_n; ln_wb <= fwb; ln_half <= half; ln_blk <= 1'b0;
                half <= ~half;
                cap <= 1'b0;
                nrow <= row_n + 10'd1;
                if (row_n == LINES - 1) begin
                    waiting_last <= 1'b1; wl_wb <= fwb; fdone <= 1'b1;
                    case (fwb) 2'd0: drt0 <= LINES; 2'd1: drt1 <= LINES; default: drt2 <= LINES; endcase
                end
            end else if (fill && quiet) begin                                // a black row, when the row before it is written
                ln_tgl <= ~ln_tgl;
                ln_row <= fill_row; ln_wb <= fill_wb; ln_blk <= 1'b1;
                case (fill_wb) 2'd0: drt0 <= fill_row; 2'd1: drt1 <= fill_row; default: drt2 <= fill_row; endcase
                fill_row <= fill_row - 10'd1;
                if (fill_row == fill_lo) begin fill <= 1'b0; waiting_last <= 1'b1; wl_wb <= fill_wb; end
            end
        end
        if (sys_rst) begin
            in_frame <= 1'b0; waiting_last <= 1'b0; cap <= 1'b0; fill <= 1'b0; fdone <= 1'b0; nrow <= 10'd0;
            drt0 <= LINES; drt1 <= LINES; drt2 <= LINES;
        end
    end

    // ------------------------------------------------------------------ ui_clk side
    (* ASYNC_REG = "TRUE" *) reg [2:0] ln_s = 3'b000;
    reg         ack_r = 1'b0;
    assign ack_tgl = ack_r;
    reg [63:0]  lb_q = 64'd0, lb_lo = 64'd0;
    reg [8:0]   rd_a = 9'd0;
    reg [3:0]   us = 4'd0;
    reg [6:0]   ug = 7'd0;
    reg [9:0]   u_row = 10'd0;
    reg [1:0]   u_wb = 2'd0;
    reg         u_half = 1'b0;
    reg         u_blk = 1'b0;
    reg         u_pass = 1'b0;
    reg [31:0]  b_a = 32'd0, b_b = 32'd0, b_q = 32'h01D00000;
    reg [31:0]  s_a = 32'd0, s_b = 32'd0, s_q = 32'h00100000;
    reg [26:0]  buf_w = 27'd0;
    localparam U_IDLE = 4'd0, U_BASE = 4'd1, U_RD = 4'd2, U_W1 = 4'd3, U_W2 = 4'd4, U_W3 = 4'd7, U_PUT = 4'd5, U_NEXT = 4'd6;
    // 16-bit units: a source row is 720, a word 8; the row of the DDR2 is 2n (first pass) or 2n+1 (second)
    wire [9:0]  drow = {u_row[8:0], u_pass};
    wire [26:0] row_w = ({17'd0, drow} << 9) + ({17'd0, drow} << 7) + ({17'd0, drow} << 6) + ({17'd0, drow} << 4);   // x 720
    wire [26:0] base_w = b_q[27:1];
    wire [26:0] stride_w = s_q[27:1];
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
            u_row <= ln_row; u_wb <= ln_wb; u_half <= ln_half; u_blk <= ln_blk; ug <= 7'd0; u_pass <= 1'b0;
            us <= U_BASE;
        end
        U_BASE: begin
            buf_w <= base_w + (u_wb == 2'd0 ? 27'd0 : u_wb == 2'd1 ? stride_w : {stride_w[25:0], 1'b0});
            us <= U_RD;
        end
        U_RD: begin rd_a <= {u_half, ug, 1'b0}; us <= U_W1; end
        U_W1: begin rd_a <= {u_half, ug, 1'b1}; us <= U_W2; end                   // lb_q is taking the low half
        U_W2: begin lb_lo <= lb_q; us <= U_W3; end                                 // and now the high half
        U_W3: begin
            e_wdf_data <= u_blk ? 128'd0 : {lb_q, lb_lo};
            e_addr <= buf_w + row_w + {17'd0, ug, 3'd0};
            e_cmd <= 3'b000;
            e_en <= 1'b1;
            us <= U_PUT;
        end
        U_PUT: if (e_rdy) begin e_en <= 1'b0; us <= U_NEXT; end
        U_NEXT: begin
            if (ug == WORDS - 1) begin
                if (!u_pass) begin u_pass <= 1'b1; ug <= 7'd0; us <= U_RD; end
                else begin ack_r <= ln_s[2]; us <= U_IDLE; end
            end else begin ug <= ug + 7'd1; us <= U_RD; end
        end
        default: us <= U_IDLE;
        endcase
    end
endmodule
