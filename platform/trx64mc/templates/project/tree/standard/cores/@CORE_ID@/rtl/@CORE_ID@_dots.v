// SPDX-License-Identifier: GPL-3.0-or-later
// Made from the example core's file (cores/example/rtl/example_dots.v). Owned by this core, yours to change; it is not part of the host contract.
//
// The raster of the example's machine: a clock, a pixel position and the two blanking lines for the frame writer (@CORE_ID@_pixw.v). There is no
// analogue signal to time, only a picture to hand over.
// What this file fixes: one pixel is two clocks (ph 0, 1) of `clk` (the example passes mclk, 12.288 MHz); a line is H_TOTAL pixels, a frame V_TOTAL
// lines (defaults 400 x 312 = 124,800 pixels = 49.2 frames a second with mclk); x and y are 9 bit, so H_TOTAL and V_TOTAL stay below 512. The picture
// is the top left ACT_W x ACT_H, the rest is blanking for the writer (hblank / vblank).
//
//   x, y        the pixel being made; stable for both clocks of the pixel (the picture logic may take its two clocks)
//   dotst       one clock per pixel (ph 1): the writer takes `rgb565` of the pixel at this edge
//   frame_start one clock at (x, y) = (0, 0), ph 0, never in reset
//   run = 0     the raster stands still and gives no dotst: the Freeze of the core (the writer waits, the last frame stays on the screen)
`timescale 1ns / 1ps
module @CORE_ID@_dots #(
    parameter integer ACT_W = 352,
    parameter integer ACT_H = 256,
    parameter integer H_TOTAL = 400,
    parameter integer V_TOTAL = 312
) (
    input  wire        clk,
    input  wire        rst,
    input  wire        run,
    output reg  [8:0]  x = 9'd0,
    output reg  [8:0]  y = 9'd0,
    output reg         ph = 1'b0,
    output wire        hblank,
    output wire        vblank,
    output wire        dotst,
    output wire        frame_start
);
    assign hblank = (x >= ACT_W);
    assign vblank = (y >= ACT_H);
    assign dotst = run & ph;
    assign frame_start = run & ~rst & ~ph & (x == 9'd0) & (y == 9'd0);

    always @(posedge clk) begin
        if (rst) begin
            x <= 9'd0; y <= 9'd0; ph <= 1'b0;
        end else if (run) begin
            ph <= ~ph;
            if (ph) begin
                if (x == H_TOTAL - 1) begin
                    x <= 9'd0;
                    y <= (y == V_TOTAL - 1) ? 9'd0 : y + 9'd1;
                end else x <= x + 9'd1;
            end
        end
    end
endmodule
