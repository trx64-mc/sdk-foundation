// T164 WP2 (the host, all cores): the HDMI mode timing generator, from the A1200's (T107 D7). One of the 9 modes of host/hdmi_modes.vh
// (tools/hdmi_modes.py host-gen) is taken while rst is high and kept; the generator then runs free. A mode that is not in the table
// (hm_valid 0: family 0 with hdmi 3..5, or mode 12..15) is refused: `valid` is 0 and the generator never starts (`running` stays 0).
//
// `align` (T164 G5, Q4): a one-clock pulse from the VIC path; only on a locked row (hm_locked: the two 1080p rows) it restarts the frame at
// the origin of the active area (the pixel after the one registered at the pulse clock is cx = xact0, cy = yact0), as vic_scaler's `frame_seen && !locked` did with its own counters.
// On every other row it is ignored. `aligned` is set by the first accepted pulse and cleared by rst.
//
// Pixel repetition ("gear" g, 1/2/3/5): clk is the TMDS clock, g x the pixel clock; every video pixel lasts g clocks. `ce` is high in
// the last clock of a pixel; every register of the pixel chain after this module (overlay, pix_layer) changes only when ce is high,
// so each pixel value is held for g clocks and the encoder (hdmi.v fork, clocked every cycle) sends it g times.
//
// Counters, as the pixel chain takes them (cx, cy): cx = 0 at the first clock after the active area, then front porch, sync, back porch
// (blanking B = hfp + hsync + hbp), the active area is cx B .. B + hact - 1; cy = 0 at the first line after the active lines, vertical
// front porch, sync, back porch (Bv), active lines Bv .. Bv + vact - 1. vs changes at the pixel where hs starts (T390 D1, CTA-861). xact0 = B and yact0 = Bv go down to the layers as their origin
// (they replaced the 768 / 45 of vic_scaler's fixed 1080p). hs/vs have the mode's polarity. rgb is black.
//
// For the encoder: sx_e = g * B (first active TMDS clock of the line), fw_m1 = g * htot - 1, sy = Bv, ey = Bv + vact = vtot, and the
// phase ph_e: clocks since the pixel registers last changed, so that g * cx + ph_e is the position in TMDS clocks.
module hdmi_timing (
    input  wire        clk,
    input  wire        rst,             // sync to clk; mode is taken while it is high
    input  wire [3:0]  mode,            // family * 6 + hdmi (hdmi_modes.vh)
    input  wire        align,           // pulse (clk): re-phase the frame on a locked row
    output wire        valid,           // the captured mode is a row of the table
    output reg         aligned,         // an align pulse was accepted since rst
    output reg         ce,
    output reg  [23:0] rgb,
    output reg         de, hs, vs,
    output reg  [11:0] cx,
    output reg  [10:0] cy,
    output reg         running,
    // the mode, static while running
    output reg  [11:0] hact,
    output reg  [10:0] vact,
    output reg  [11:0] xact0,
    output reg  [10:0] yact0,
    output reg  [3:0]  gear,
    output reg  [6:0]  vic,
    output reg  [31:0] rate,            // the PIXEL clock in Hz (hm_rate); the TMDS clock is gear times it
    output reg  [12:0] sx_e,
    output reg  [12:0] fw_m1,
    output reg  [10:0] sy_e,
    output reg  [10:0] ey_e,
    output reg  [2:0]  ph_e,
    output wire [3:0]  mode_q           // the mode this generator runs (JTAG read-out)
);
`include "hdmi_modes.vh"

    // ---- the mode: captured while rst, derived values a clock later (rst is held for several clocks, running waits for them)
    reg  [3:0]   m = 4'd2;
    assign mode_q = m;
    assign valid = hm_valid(m);
    wire do_align = align && hm_locked(m);
    // T164 run 1126 (cpc -0.165 ns, nes -0.039 ns at 150 MHz: m -> table -> four-term sums -> vtot_m1 / htot_m1): the row is registered
    // before the sums. One clock more for the derived values; m is captured while rst and is stable for many clocks before rst falls.
    // T259 P6 (this copy only): htot_m1, vtot_m1 and ey_e are two-term sums of the registered xact0 / yact0, so they settle a clock later still.
    reg  [104:0] row = 105'd0;
    always @(posedge clk) row <= hm_row(m);
    wire [6:0]  r_vic   = row[104:98];
    wire [3:0]  r_gear  = row[97:94];
    wire [11:0] r_hact  = row[93:82];
    wire [11:0] r_hfp   = row[81:70];
    wire [11:0] r_hsync = row[69:58];
    wire [11:0] r_hbp   = row[57:46];
    wire        r_hpol  = row[45];
    wire [10:0] r_vact  = row[44:34];
    wire [10:0] r_vfp   = row[33:23];
    wire [10:0] r_vsync = row[22:12];
    wire [10:0] r_vbp   = row[11:1];
    wire        r_vpol  = row[0];
    reg  [11:0] hfp, hs0, hs1, htot_m1;      // hs0 .. hs1 - 1: the sync pulse
    reg         hpol, vpol;
    reg  [10:0] vfp_r, vs0, vs1, vtot_m1;
    reg  [3:0]  wait_n = 4'd0;
    wire [12:0] htot = {1'b0, htot_m1} + 13'd1;
    always @(posedge clk) begin
        if (rst) m <= mode;
        vic <= r_vic; gear <= r_gear; hact <= r_hact; vact <= r_vact; hpol <= r_hpol; vpol <= r_vpol;
        rate <= hm_rate(m);
        hfp <= r_hfp; hs0 <= r_hfp; hs1 <= r_hfp + r_hsync;
        xact0 <= r_hfp + r_hsync + r_hbp;
        htot_m1 <= xact0 + r_hact - 12'd1;          // T259 P6 (neogeo copy): from the registered xact0, a clock later (run 46184832797: -0.48 ns on the four-term sums)
        vs0 <= r_vfp; vs1 <= r_vfp + r_vsync;
        yact0 <= r_vfp + r_vsync + r_vbp;
        vtot_m1 <= yact0 + r_vact - 11'd1;          // T259 P6 (neogeo copy): from the registered yact0, a clock later
        sy_e <= r_vfp + r_vsync + r_vbp;
        ey_e <= yact0 + r_vact;                     // T259 P6 (neogeo copy): from the registered yact0, a clock later
    end
    // the encoder's TMDS-clock positions: g x
    function [12:0] times_g(input [11:0] v, input [3:0] g);
        case (g)
        4'd1:    times_g = {1'b0, v};
        4'd2:    times_g = {v, 1'b0};
        4'd3:    times_g = {v, 1'b0} + {1'b0, v};
        4'd4:    times_g = {v[10:0], 2'b00};
        default: times_g = {v[10:0], 2'b00} + {1'b0, v};     // 5
        endcase
    endfunction
    always @(posedge clk) begin
        sx_e  <= times_g(xact0, gear);
        fw_m1 <= times_g(htot_m1 + 12'd1, gear) - 13'd1;
    end

    // ---- pixel phase and counters
    reg  [2:0]  ph = 3'd0;
    wire [2:0]  ph_n = (ph == gear[2:0] - 3'd1) ? 3'd0 : ph + 3'd1;
    reg  [11:0] hc = 12'd0;
    reg  [10:0] vc = 11'd0;
    wire last_h = hc == htot_m1;
    // T390 D1: vsync takes the state of the line at the pixel where hsync starts, and keeps it to that pixel of the next line (a register, not a
    // compare of vc and hc: the Amiga's follower repeats a line, which must not raise it again)
    reg  vs_on = 1'b0;
    wire vs_n = (hc == hs0) ? (vc >= vs0 && vc < vs1) : vs_on;
    always @(posedge clk) begin
        if (rst) begin
            running <= 1'b0; aligned <= 1'b0; wait_n <= 4'd0; ph <= 3'd0; ce <= 1'b0; ph_e <= 3'd0;
            hc <= 12'd0; vc <= 11'd0; vs_on <= 1'b0; de <= 1'b0; hs <= 1'b0; vs <= 1'b0; cx <= 12'd0; cy <= 11'd0; rgb <= 24'd0;
        end else if (!running) begin
            wait_n <= wait_n + 4'd1;
            if (wait_n == 4'd8 && valid) begin running <= 1'b1; ce <= (gear == 4'd1); ph <= 3'd0; end
        end else begin
            ph <= ph_n;
            ce <= (ph_n == gear[2:0] - 3'd1);
            ph_e <= ce ? 3'd0 : ph_e + 3'd1;
            if (ce) begin
                de <= (hc >= xact0) && (vc >= yact0);
                hs <= (hc >= hs0 && hc < hs1) ? hpol : ~hpol;
                vs <= vs_n ? vpol : ~vpol;
                vs_on <= vs_n && !do_align;
                cx <= hc;
                cy <= vc;
                if (do_align) begin
                    hc <= xact0; vc <= yact0; aligned <= 1'b1;
                end else if (last_h) begin
                    hc <= 12'd0;
                    vc <= (vc == vtot_m1) ? 11'd0 : vc + 11'd1;
                end else
                    hc <= hc + 12'd1;
            end
        end
    end
endmodule
