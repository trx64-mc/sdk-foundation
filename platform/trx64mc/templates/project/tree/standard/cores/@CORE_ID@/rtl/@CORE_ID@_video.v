// SPDX-License-Identifier: GPL-3.0-or-later
// Made from the example core's file (cores/example/rtl/example_video.v). Owned by this core, yours to change; it is not part of the host contract.
//
// The machine of the @CORE_NAME@ core: a raster (@CORE_ID@_dots.v, 400 x 312 pixels of two mclk, 49.2 frames a second) and a test picture of
// 352 x 200 RGB565 pixels made from the pixel's position, the chosen pattern and the frame count. No memory, no ROM. Your core's machine
// takes this file's place: whatever it is, it hands the frame writer rgb565, hblank, vblank and a pixel strobe (dotst).
// What this file fixes: W = 352 and H = 200 (localparams below; the bars and the grid are laid out for them; layer2_@CORE_ID@.v, app/desc.toml
// [video] and @CORE_ID@_regs.v's PIX_W / GEOM_LINES say the same numbers), RGB565, the clocks mclk (the picture) and cpu_clk (the controls).
//   pattern 0 colour bars (eight bars, a grey ramp below)     1 grid (a line every 16 pixels, the border, the centre cross)
//   pattern 2 gradient (red along x, green along y, blue by frame)   3 checkerboard of 8 x 8 pixels that moves one pixel a frame
// Every pattern carries an 8 x 8 white square that runs along the bottom line: a frozen picture is visible at once.
`timescale 1ns / 1ps
module @CORE_ID@_video (
    input  wire        cpu_clk,
    input  wire        hold,                        // cpu_clk: the app's reset hold (CTRL b0)
    input  wire        halt,                        // cpu_clk: Freeze
    input  wire [1:0]  pattern,                     // cpu_clk: PICTURE b1:0, quasi static
    input  wire        mclk,
    input  wire        mclk_rst,
    output reg  [15:0] rgb565 = 16'd0,
    output wire        hblank,
    output wire        vblank,
    output wire        dotst,
    output wire        video_rst,                   // mclk: the frame writer's reset
    output reg  [31:0] frames = 32'd0               // mclk: frames since the reset (INFO)
);
    localparam integer W = 352;
    localparam integer H = 200;

    (* ASYNC_REG = "TRUE" *) reg [1:0] hold_v = 2'b11, halt_v = 2'b00;
    (* ASYNC_REG = "TRUE" *) reg [3:0] pat_v = 4'd0;
    reg rst_v = 1'b1;
    always @(posedge mclk) begin
        hold_v <= {hold_v[0], hold};
        halt_v <= {halt_v[0], halt};
        pat_v  <= {pat_v[1:0], pattern};
        rst_v  <= mclk_rst | hold_v[1];
    end
    assign video_rst = rst_v;
    wire [1:0] pat = pat_v[3:2];

    wire [8:0] x, y;
    wire       ph, frame_start;
    @CORE_ID@_dots #(.ACT_W(W), .ACT_H(H)) u_dots (
        .clk(mclk), .rst(rst_v), .run(~halt_v[1]), .x(x), .y(y), .ph(ph),
        .hblank(hblank), .vblank(vblank), .dotst(dotst), .frame_start(frame_start)
    );

    always @(posedge mclk) begin
        if (rst_v) frames <= 32'd0;
        else if (frame_start) frames <= frames + 32'd1;
    end

    // ---- the patterns (x, y stay for both clocks of a pixel: the colour is registered on ph 0, the writer takes it on ph 1)
    function [15:0] rgb(input [4:0] r, input [5:0] g, input [4:0] b);
        rgb = {r, g, b};
    endfunction

    // colour bars: 44 pixels each (352 / 8); the last 40 lines a grey ramp of 32 steps
    wire [2:0] bar = (x < 9'd44) ? 3'd0 : (x < 9'd88) ? 3'd1 : (x < 9'd132) ? 3'd2 : (x < 9'd176) ? 3'd3 :
                     (x < 9'd220) ? 3'd4 : (x < 9'd264) ? 3'd5 : (x < 9'd308) ? 3'd6 : 3'd7;
    reg [15:0] c_bars;
    always @(*) begin
        case (bar)
            3'd0: c_bars = rgb(5'd31, 6'd63, 5'd31);   // white
            3'd1: c_bars = rgb(5'd31, 6'd63, 5'd0);    // yellow
            3'd2: c_bars = rgb(5'd0,  6'd63, 5'd31);   // cyan
            3'd3: c_bars = rgb(5'd0,  6'd63, 5'd0);    // green
            3'd4: c_bars = rgb(5'd31, 6'd0,  5'd31);   // magenta
            3'd5: c_bars = rgb(5'd31, 6'd0,  5'd0);    // red
            3'd6: c_bars = rgb(5'd0,  6'd0,  5'd31);   // blue
            default: c_bars = rgb(5'd0, 6'd0, 5'd0);   // black
        endcase
    end
    wire [8:0]  xr = (x > 9'd351) ? 9'd351 : x;
    wire [8:0]  r3 = {4'd0, xr[8:4]} * 9'd3;                               // 22 steps of 16 pixels over the width: 0 .. 63
    wire [4:0]  ramp = r3[5:1];                                            // 0 .. 31
    wire [15:0] c_ramp = rgb(ramp, {ramp, ramp[4]}, ramp);
    wire [15:0] p_bars = (y >= 9'd160) ? c_ramp : c_bars;

    // grid: a line every 16 pixels, the border, and the centre cross in red
    wire        g_line = (x[3:0] == 4'd0) || (y[3:0] == 4'd0) || (x == 9'd351) || (y == 9'd199);
    wire        g_mid  = (x == 9'd176) || (y == 9'd100);
    wire [15:0] p_grid = g_mid ? rgb(5'd31, 6'd0, 5'd0) : g_line ? rgb(5'd31, 6'd63, 5'd31) : rgb(5'd0, 6'd0, 5'd4);

    // gradient: red along x, green along y, blue by frame
    wire [13:0] gxm = x * 14'd23;                                         // 351 * 23 >> 8 = 31
    wire [13:0] gym = y * 14'd81;                                         // 199 * 81 >> 8 = 62
    wire [15:0] p_grad = rgb(gxm[12:8], gym[13:8], frames[6:2]);

    // checkerboard: 8 x 8 squares, shifted right by one pixel a frame
    wire [8:0]  cx = x + frames[8:0];
    wire [15:0] p_chk = (cx[3] ^ y[3]) ? rgb(5'd31, 6'd63, 5'd31) : rgb(5'd0, 6'd0, 5'd0);

    // the running square: 8 x 8 on the lines 188-195, one pixel further each frame, 0 .. 343
    reg  [8:0]  sx = 9'd0;
    always @(posedge mclk) begin
        if (rst_v) sx <= 9'd0;
        else if (frame_start) sx <= (sx == 9'd343) ? 9'd0 : sx + 9'd1;
    end
    wire        sq = (y >= 9'd188) && (y < 9'd196) && (x >= sx) && (x < sx + 9'd8);

    always @(posedge mclk) begin
        if (!ph) begin
            if (sq) rgb565 <= rgb(5'd31, 6'd63, 5'd31);
            else case (pat)
                2'd0: rgb565 <= p_bars;
                2'd1: rgb565 <= p_grid;
                2'd2: rgb565 <= p_grad;
                default: rgb565 <= p_chk;
            endcase
        end
    end
endmodule
