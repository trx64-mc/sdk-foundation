// T140 D1 (first made for the C128 core), T259 P5 (D7): the C64SCPU's analogue picture on the A/V port - RGB, or S-Video (Y and C) and composite - from the VIC-II's native
// 15 kHz picture, no scaler. The words come from the foundation block cores/common/av_port.v (the names map, levels, PAL/NTSC encoding), the
// timing guard cores/common/av_guard.v switches the port off while the raster is outside the 15 kHz television band (T259 D9).
// The same logic as cores/c128/mono/c128_avout.v; only the module name, this header and the av_menu comments differ (no VDC here; a copy per core, T164 3a Q1).
//
// Input: the same stream the HDMI scaler takes (vic_scaler): palette index, raster x (dots), raster line, in sys_clk (dot4x, the
// machine's clock, 31.5-32.8 MHz by System Mode). The timing is the VIC's own: the line has HT dots (63 or 65 cycles x 8), the
// frame LT lines; the picture is the same 400 x 270/240 window as the HDMI scaler cuts (X0 = 96). Sync, blanking and the window are
// made here from the raster position (hx, ly), which follows the VIC while it runs (a dot step loads the position) and runs on
// by itself while the VIC is paused, so the picture does not lose its sync in the freeze menu.
//
//   sx  = dots since the sync's leading edge: raster x XS (11 at 63 cycles, 4 at 65; T259 P7: 5 before at 63, the right border was cut
//         on the Sony, board 2026-11-29; 65 not measured), so the lines are 63/65 cycles apart as the VIC's
//   hsync     sx < W (37 dots = 4.7 us at 63 cycles, 38 = 4.65 us at 65)
//   active    raster x 96..495 (400 dots), lines Y0..Y0+ACT-1 (16/272 at 312 lines, 31/240 at 263 lines, wrapping over the frame end)
//   vsync     serrated lines (the sync is low for the whole line but the last W dots): vpos VS .. VS+VL-1 (VS 280 / 244). VL = 3 lines at 50 Hz, 6 lines at
//             60 Hz (NTSC and PAL-60): 3 lines roll the picture on a 1702 at 60 Hz (GitHub #73 / discussion #59, T259 §1: preset rix02, "2.5 and 3 roll at 60 Hz")
//
// T259 P7 (D21): while the menu is shown (av_menu = 0x4F0A b4) the one av_port takes hs / cs / de / rgb / v60 from the pixel layer's scan-out (x_*, hdmi_out's
// av_rgb.v) with the plain mode, no guard; otherwise the VIC raster as above.
// The mode is mode_req's 0x4F0A b1:0 (mono/host/mode_req.v: written by the core app, write only in this core; 0 off, 1 RGB, 2 S-Video + composite, 3 off), crossed
// into sys_clk here. PAL or NTSC is the colour system the System Mode names, except PAL-60 (T259 D8, amended): vmode 0 PAL (63 x 312, 50 Hz) goes out as
// PAL; 1 NTSC, 3 NTSC-50 (63 x 312, 50 Hz, the NTSC subcarrier: an NTSC-only monitor such as the 1702 shows PAL colour as black and white) and
// 2 PAL-60 (65 x 263, 60 Hz, as before) as NTSC; vmode also names the clock the subcarrier is made from (mode_ctl.v: 0 31.5278, 1 32.7257,
// 2 32.7652, 3 31.5848 MHz).
module c64scpu_avout (
    input  wire        clk,             // sys_clk
    input  wire [1:0]  vmode,           // sys_clk domain
    input  wire [1:0]  av_mode,         // cpu_clk domain (mode_req)
    input  wire        av_menu,         // cpu_clk domain (mode_req 0x4F0A b4, T259 P7): the menu is shown, the port takes x_* (the pixel layer's scan-out)
    input  wire        x_hs, x_cs, x_de, x_v60,   // clk: the scan-out (hdmi_out's av_rgb), aligned as hs_r / cs_r / de_r / rgb_w are
    input  wire [23:0] x_rgb,
    input  wire [3:0]  pix,             // VIC pixel (colour index), raster position px / py, all clk
    input  wire [9:0]  px,
    input  wire [8:0]  py,
    input  wire        pal_clk,         // the app's palette writes (C64_PALETTE), as the scaler's
    input  wire        pal_we,
    input  wire [5:0]  pal_addr,
    input  wire [7:0]  pal_wdata,
    output wire [7:0]  av_r, av_g, av_b,    // the DAC words in the names map (AVID_R/G/B[9:2]), av_port's I/O flops
    output wire        av_syn_n, av_fb
);
    wire v60 = (vmode == 2'd1) || (vmode == 2'd2);
    wire ntsc = v60 || (vmode == 2'd3);          // the colour system: NTSC subcarrier (av_port's v60 input) for NTSC, PAL-60 and NTSC-50

    wire [9:0] HT = v60 ? 10'd520 : 10'd504;
    wire [8:0] LT = v60 ? 9'd263  : 9'd312;
    wire [9:0] XS = v60 ? 10'd4   : 10'd11;      // T259 P7: 50 Hz 6 dots later (was 5), the 400-dot window centred 36.2 us after the edge
    wire [9:0] W  = v60 ? 10'd38  : 10'd37;
    wire [8:0] Y0 = v60 ? 9'd31   : 9'd16;
    wire [8:0] ACT = v60 ? 9'd240 : 9'd272;
    wire [8:0] VS = v60 ? 9'd244  : 9'd280;
    wire [8:0] VL = v60 ? 9'd6    : 9'd3;        // vsync lines: 6 at 60 Hz (3 and 2.5 roll on the 1702), 3 at 50 Hz

    // ---- the raster position: loaded at every dot of the VIC, free-running in between ------------------------------------
    reg  [9:0] pxd = 10'd0;
    reg  [3:0] pix_r = 4'd0;
    reg  [9:0] hx = 10'd0;
    reg  [8:0] ly = 9'd0;
    reg  [1:0] dv = 2'd0;
    always @(posedge clk) begin
        pxd   <= px;
        pix_r <= pix;
        if (px != pxd) begin
            hx <= px; ly <= py; dv <= 2'd1;
        end else begin
            dv <= dv + 2'd1;
            if (dv == 2'd3) begin
                if (hx >= HT - 10'd1) begin
                    hx <= 10'd0;
                    ly <= (ly >= LT - 9'd1) ? 9'd0 : ly + 9'd1;
                end else hx <= hx + 10'd1;
            end
        end
    end

    wire [9:0] sx   = (hx >= XS) ? hx - XS : hx + HT - XS;
    wire [8:0] vpos = (ly >= Y0) ? ly - Y0 : ly + LT - Y0;
    reg        vs_cur = 1'b0;                       // the sync period that began at the last XS belongs to a vsync line
    always @(posedge clk) if (hx == XS - 10'd1) vs_cur <= (vpos >= VS) && (vpos < VS + VL);

    wire hs_w = (sx < W);
    wire cs_w = vs_cur ? (sx < HT - W) : hs_w;
    wire de_w = (hx >= 10'd96) && (hx < 10'd496) && (vpos < ACT);

    // ---- palette, guard, foundation block --------------------------------------------------------------------------------
    reg [3:0] idx_r = 4'd0;
    reg       hs_r = 1'b0, cs_r = 1'b0, de_r = 1'b0;
    always @(posedge clk) begin
        idx_r <= pix_r;
        hs_r <= hs_w; cs_r <= cs_w; de_r <= de_w;
    end
    wire [23:0] rgb_w;                              // the colour of idx_r (pal_ram reads asynchronously): aligned with hs_r, cs_r, de_r
    pal_ram pal_i (.clk_w(pal_clk), .we(pal_we), .addr(pal_addr), .wdata(pal_wdata), .idx(idx_r), .rgb(rgb_w));

    (* ASYNC_REG = "TRUE" *) reg [1:0] md1 = 2'd0, md2 = 2'd0;
    (* ASYNC_REG = "TRUE" *) reg [1:0] mn1 = 2'd0;
    always @(posedge clk) begin md1 <= av_mode; md2 <= md1; mn1 <= {mn1[0], av_menu}; end
    wire sel = mn1[1];                             // T259 P7: the menu is shown
    wire ok;
    av_guard guard (.clk(clk), .hs(hs_r), .vs(vs_cur), .ok(ok));
    // DSP = 1: the core's room is slices, not DSP48s (T259 5); the encoder this replaces (T140 c64scpu_yc.v) used them too
    av_port #(.DSP(1)) port (
        .clk(clk), .mode((ok || sel) ? md2 : 2'd0), .vmode(vmode), .v60(sel ? (x_v60 || (vmode == 2'd3)) : ntsc),
        .hs(sel ? x_hs : hs_r), .cs(sel ? x_cs : cs_r), .de(sel ? x_de : de_r), .rgb(sel ? x_rgb : rgb_w),
        .av_r(av_r), .av_g(av_g), .av_b(av_b), .av_syn_n(av_syn_n), .av_fb(av_fb)
    );
endmodule
