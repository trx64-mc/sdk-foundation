// T119: the ULA's picture into a frame buffer in the DDR2 for the host's pixel layer (pix_layer.v): RGB565, 344 x 280 source
// pixels (the ULA's visible raster: 44 pixels of border, 256 of paper, 44 of border across, 44 + 192 + 44 lines down), 688 bytes a
// row, four buffers (the layer shows one, the app flips on the frame-done report, the core writes the next buffer in the ring).
// Written for this project (TREX), no upstream code; the shape is cores/c264/rtl/trx/c264_pixw.v (line buffer in sys_clk, written to
// the DDR2 in ui_clk through the host's e_ port, one MIG command at a time), with the window of the ULA: `dotst` is the pixel enable
// (ce_7mp), a row starts with the first pixel after HBlank, the first row is `y0` lines after VBlank ends (the 48K and the 128K
// differ by a line, so the core hands y0 in). A row of 344 pixels is 43 words of 8 pixels, no tail.
// T316: the 60 Hz frame (264 lines) shows fewer lines than the buffer has rows. The ULA's lines go to rows ytop .. ybot - 1 (the paper at
// the same rows as at 50 Hz); rows ybot .. LINES - 1 of this frame's buffer and rows 0 .. ytop - 1 of the next frame's are written black
// in the VBlank, from no line (the DDR2 side writes zeros), so every frame writes every row and the frame is complete after the last black
// row. At 50 Hz ytop = 0 and ybot = LINES: no black row, the frame is complete after the ULA's last row, as before.
//
// Everything on the sys_clk side moves only on `dotst`, so the pause (no pixel enables) stops it too. A completed line goes to the
// ui_clk side by a toggle; that side reads the word from the line buffer and writes it through the e_ port.
`timescale 1ns / 1ps
module zx_pixw #(
    parameter integer X0 = 0,                       // pixels skipped after HBlank ends
    parameter integer COLS = 344,                   // a multiple of 8
    parameter integer LINES = 280
) (
    input  wire         sys_clk,
    input  wire         sys_rst,
    input  wire         dotst,
    input  wire [9:0]   y0,                       // lines skipped after VBlank ends (quasi static)
    input  wire [9:0]   ytop,                     // T316: the row of the first line taken; rows above it are written black (quasi static)
    input  wire [9:0]   ybot,                     // T316: rows from here to LINES - 1 are written black, no line goes there (quasi static)
    input  wire [15:0]  rgb565,
    input  wire         hblank,
    input  wire         vblank,
    output wire         quiet,                        // sys_clk: no line is on its way to the DDR2
    output reg          frame_tgl = 1'b0,             // toggles with every complete frame
    output reg  [7:0]   latest = 8'd0,                // b7 valid, b1:0 the buffer of the newest complete frame
    output reg  [7:0]   seq = 8'd0,
    output reg  [15:0]  overruns = 16'd0,
    // the board can read these (JTAG words 8, 9): lines handed to the ui side, commands the port took, the ui side's state
    output reg  [15:0]  lines_out = 16'd0,
    output reg  [15:0]  e_acc = 16'd0,
    output wire [15:0]  ui_dbg,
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
    reg [9:0]   x = 10'd0;                            // dots since hblank ended
    reg [9:0]   ly = 10'h3FF;                         // lines since vblank ended
    reg         cap = 1'b0;                           // this line is in the window
    reg [9:0]   cap_row = 10'd0;
    reg [127:0] acc = 128'd0;
    reg [2:0]   pk = 3'd0;
    reg [5:0]   grp = 6'd0;
    reg         half = 1'b0;
    reg [1:0]   fcnt = 2'd0;                          // buffer of the frame that starts next
    reg [1:0]   fwb = 2'd0;                           // buffer of this frame
    (* ram_style = "block" *) reg [127:0] lb [0:127];
    reg         ln_tgl = 1'b0;
    reg [9:0]   ln_row = 10'd0;
    reg [1:0]   ln_wb = 2'd0;
    reg         ln_half = 1'b0;
    reg         ln_blk = 1'b0;                        // T316: the row handed over is black (no line buffer)
    reg         waiting_last = 1'b0;
    // T316: the black rows of the VBlank. bk_go: rows to write; bk_top: the rows above the next frame (else the ones below this one)
    reg         bk_go = 1'b0, bk_top = 1'b0;
    reg [9:0]   bk_row = 10'd0;
    reg [1:0]   bk_wb = 2'd0;
    wire        ack_tgl;
    (* ASYNC_REG = "TRUE" *) reg [1:0] ack_s = 2'b00;
    assign quiet = (ack_s[1] == ln_tgl);

    // the next state of one dot, combinational
    reg         ls, fs, fe, in_n, cap_n, last_word;
    reg [9:0]   x_n, ly_n, row_n;
    reg [2:0]   pk_n;
    reg [5:0]   grp_n;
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
            x_n = 10'd0; pk_n = 3'd0; grp_n = 6'd0;
            if (in_n && !vblank) begin
                ly_n = ly_n + 10'd1;
                cap_n = (ly_n >= y0) && (ly_n - y0 + ytop < ybot);
                row_n = ly_n - y0 + ytop;
            end else cap_n = 1'b0;
        end
        if (!hblank) begin
            if (cap_n && x_n >= X0 && x_n < X0 + COLS) begin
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
            if (fs) begin fwb <= fcnt; fcnt <= fcnt + 2'd1; waiting_last <= 1'b0; bk_go <= 1'b0; end   // T316: a black row not written by now waits for the next VBlank
            if (fe && (ybot < LINES || ytop != 10'd0)) begin                                            // T316: the black rows start with the VBlank
                bk_go <= 1'b1;
                bk_top <= (ybot >= LINES);
                bk_row <= (ybot >= LINES) ? 10'd0 : ybot;
                bk_wb <= (ybot >= LINES) ? fcnt : fwb;
            end else if (bk_go && !fs && !last_word && ack_s[1] == ln_tgl) begin                        // one at a time, when no row is on its way
                ln_tgl <= ~ln_tgl;
                ln_row <= bk_row; ln_wb <= bk_wb; ln_blk <= 1'b1;
                lines_out <= lines_out + 16'd1;
                if (!bk_top && bk_row == LINES - 1) begin
                    waiting_last <= 1'b1;                     // this frame is complete when its last row is written
                    bk_top <= 1'b1; bk_row <= 10'd0; bk_wb <= fcnt;
                    if (ytop == 10'd0) bk_go <= 1'b0;
                end else if (bk_top && bk_row == ytop - 10'd1) bk_go <= 1'b0;
                else bk_row <= bk_row + 10'd1;
            end
            if (pix_cap) begin
                acc <= {rgb565, acc[127:16]};
                if (pk_n == 3'd0) lb[{half, grp}] <= {rgb565, acc[127:16]};
            end
            x <= x_n; ly <= ly_n; cap <= cap_n; pk <= pk_n; grp <= grp_n; cap_row <= row_n; in_frame <= in_n;
            if (last_word) begin                            // the line is complete: hand it to the ui side
                if (ack_s[1] != ln_tgl) overruns <= overruns + 16'd1;
                lines_out <= lines_out + 16'd1;
                ln_tgl <= ~ln_tgl;
                ln_row <= row_n; ln_wb <= fwb; ln_half <= half; ln_blk <= 1'b0;
                half <= ~half;
                cap <= 1'b0;
                if (row_n == LINES - 1) waiting_last <= 1'b1;
            end
        end
        // frame done: the last line is written (acknowledged by the ui side)
        if (waiting_last && ack_s[1] == ln_tgl) begin
            waiting_last <= 1'b0;
            frame_tgl <= ~frame_tgl;
            latest <= {1'b1, 5'd0, fwb};
            seq <= seq + 8'd1;
        end
        if (sys_rst) begin in_frame <= 1'b0; waiting_last <= 1'b0; cap <= 1'b0; bk_go <= 1'b0; end
    end

    // ------------------------------------------------------------------ ui_clk side
    (* ASYNC_REG = "TRUE" *) reg [2:0] ln_s = 3'b000;
    reg         ack_r = 1'b0;
    assign ack_tgl = ack_r;
    reg [127:0] lb_q = 128'd0;
    reg [6:0]   rd_a = 7'd0;
    reg [3:0]   us = 4'd0;
    reg [5:0]   ug = 6'd0;
    reg [9:0]   u_row = 10'd0;
    reg [1:0]   u_wb = 2'd0;
    reg         u_half = 1'b0;
    reg         u_blk = 1'b0;
    // the registers cross from cpu_clk: a value counts when two samples in a row agree
    reg [31:0]  b_a = 32'd0, b_b = 32'd0, b_q = 32'h01D00000;
    reg [31:0]  s_a = 32'd0, s_b = 32'd0, s_q = 32'h00100000;
    reg [26:0]  buf_w = 27'd0;
    localparam U_IDLE = 4'd0, U_BASE = 4'd1, U_RD = 4'd2, U_W1 = 4'd3, U_W2 = 4'd4, U_PUT = 4'd5, U_NEXT = 4'd6;
    // 16-bit units: a row is 344 (256 + 64 + 16 + 8), a word 8
    wire [26:0] row_w = ({17'd0, u_row} << 8) + ({17'd0, u_row} << 6) + ({17'd0, u_row} << 4) + ({17'd0, u_row} << 3);
    wire [26:0] base_w = b_q[27:1];
    wire [26:0] stride_w = s_q[27:1];
    assign e_wdf_mask = 16'h0000;
    assign ui_dbg = {ui_rst, us, u_wb, u_half, ug};
    assign e_wdf_wren = e_en & (e_cmd == 3'b000);

    always @(posedge ui_clk) begin
        ln_s <= {ln_s[1:0], ln_tgl};
        lb_q <= lb[rd_a];
        if (e_en && e_rdy) e_acc <= e_acc + 16'd1;
        b_a <= fb_base;   b_b <= b_a;   if (b_a == b_b) b_q <= b_b;
        s_a <= fb_stride; s_b <= s_a;   if (s_a == s_b) s_q <= s_b;
        if (ui_rst) begin
            us <= U_IDLE; e_en <= 1'b0;
        end else case (us)
        U_IDLE: if (ln_s[2] != ln_s[1]) begin
            u_row <= ln_row; u_wb <= ln_wb; u_half <= ln_half; u_blk <= ln_blk; ug <= 6'd0;
            us <= U_BASE;
        end
        U_BASE: begin                                  // buffer base in 16-bit units
            buf_w <= base_w + (u_wb == 2'd0 ? 27'd0 : u_wb == 2'd1 ? stride_w : u_wb == 2'd2 ? {stride_w[25:0], 1'b0} : {stride_w[25:0], 1'b0} + stride_w);
            us <= U_RD;
        end
        U_RD: begin rd_a <= {u_half, ug}; us <= U_W1; end
        U_W1: us <= U_W2;
        U_W2: begin                                    // lb_q holds the word
            e_wdf_data <= u_blk ? 128'd0 : lb_q;            // T316: a black row writes zeros
            e_addr <= buf_w + row_w + {18'd0, ug, 3'd0};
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
