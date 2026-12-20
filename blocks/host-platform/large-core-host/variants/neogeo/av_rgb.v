// T259 P7 (D21, 2026-11-29), D30 (2026-12-01): (a) parameter PORT: 1 = av_port inside (the host, the PET and, since D30, every large core that shows its
// frame buffer: the scan-out runs at all times, game and menu); 0 = no av_port, the words av_port would take
// leave on x_hs / x_cs / x_de / x_rgb / x_v60 (sys_clk) for a core's own av_port in its top (the C128 while HDMI shows the VDC, D25; the C64SCPU), which switches between them and the
// machine's raster; (b) HT4 from the pair (s60, vmode): the line is nominal for every System Mode clock (64.0 us at
// 50 Hz, 63.56 us at 60 Hz within 0.3 %: before, 2016 / 2080 whatever the clock, 60 Hz on the PAL clock was 3.7 % long and the TV bent the
// top); (c) the window 1440 sys_clk instead of 1600, centred 36.1 us after the sync's leading edge (HA0 by vmode) instead of starting at 364:
// the Sony shows about 11.5-60.5 us of the line (board 2026-11-29), the 50.8 us window lost both edges. Every large core's
// mono/host/av_rgb.v is a copy of this file (the PET's and the Neo Geo's with their line buffers in distributed RAM, AW 7 and 6).
// T265 P4, T259 P5: the host's analogue out on the A/V port. The pixel layer's shown buffer (the host menu, or the picture of a frame-buffer core:
// apple2, atari800, vc20, T259 D10 / D15) at 15 kHz, in sys_clk (dot4x), black outside the window. The words and the two pins come from the
// foundation block cores/common/av_port.v (T259 D9): mode 1 RGB (the 565 pixel widened by bit repetition, x 11/16, csync on SYNCn, FB high),
// mode 2 S-Video (luma on G, chroma on B, composite on R; FB low), the colour system by r_col (T259 D32): 0 Auto = NTSC for a 60 Hz raster and for the
// System Mode NTSC-50 (vmode 3), else PAL (D8, D27); 1 = NTSC for every raster; 2 = PAL for every raster; 3 = Auto. The rate stays the raster's. The
// subcarrier from the System Mode's clock (vmode). The names map, MSB first: AVID_R[9:2] = R, AVID_G[9:2] = G,
// AVID_B[9:2] = B (top.v).
//
// Raster: its own, 312 (50 Hz) or 263 (60 Hz) lines of HT4 sys_clk (2004-2097 by standard and System Mode, below), hsync 37 / 38 dots, three (50 Hz) or
// six (60 Hz) broad vsync lines (D27: three lines roll a 1702 at 60 Hz; the sync timing of cores/c128/mono/c128_avout.v). The window is 1440 sys_clk wide (45.7 us at the PAL clock), centred 36.1 us after the sync's edge, 288 (50 Hz) or
// 240 (60 Hz) lines from line 22 / 18; the source picture (W <= 960 pixels) is spread over the window by a phase accumulator (nearest),
// one output sample per sys_clk. Standard: r_std 1 = 50 Hz, 2 = 60 Hz, 0 and 3 = the core's raster as measured (pix_y: lines per frame).
// Vertical: a source taller than 1.25 x the window's lines (the menu at 540 / 576 / 480 / 600, the Apple II at 384) goes out with two lines
// averaged into one, and since T259 D23 fitted into FIT rows (272 at 50 Hz, 224 at 60 Hz: what a TV shows of 288 / 240, D17) by a
// line accumulator: 2 or 3 source lines a row, the first two of them averaged (sources up to 3 x FIT lines); any other height 1:1,
// centred, black bars above and below or cropped.
//
// Source lines come from the DDR2 through pix_layer's fetcher (the a_* ports, ui_clk): at hc 8 of line L the line(s) of output line L+1
// are asked for into line RAM A (the first line) and B (the second line of a pair), pair L+1 mod 2; the output reads A and B at the same
// address every clock, so no word is held. Format 1 (RGB565) and, since T259 D30, format 2 (32 bit {x, R, G, B}, the A1200's frame buffer) are
// shown; another format leaves the port black, as does a line of more than 2^AW words.
module av_rgb #(
    parameter PORT = 1,                 // 1: av_port inside (r_o ... fb); 0: its inputs on x_* (the core's top owns the port)
    parameter AW   = 7,                 // T259 D30: a line RAM pair holds 2^AW words of 128 bit (a source line of up to 8 x 2^AW pixels in format 1, 4 x 2^AW in format 2);
                                        // 7 = 128 words, the line RAMs of before D30 (a game line is 720 px at most, the host menu 960 px = 120 words); only the A1200 takes 8
    parameter FMT2 = 0                  // T259 D30: 1 = the 32-bit pixel format 2 (the A1200's AGA buffer); 0 = format 1 only: the format-2 muxes are not built
                                        // (the host and every other core; the host must stay what it routed with, T259 §5 "D30 build: the host")
) (
    // the app's register (cpu_clk): mode 0 off / 1 RGB / 2 S-Video / 3 off, std 0 follow the core / 1 50 Hz / 2 60 Hz
    input  wire         cpu_clk,
    input  wire [1:0]   r_mode,
    input  wire [1:0]   r_std,
    input  wire [1:0]   r_col,          // T259 D32: the colour system, independent of the rate: 0 Auto (60 Hz and System Mode NTSC-50: NTSC, else PAL), 1 NTSC, 2 PAL, 3 as 0
    // the pixel layer's registers (cpu_clk) and their commit toggles
    input  wire [6:0]   r_ctrl,
    input  wire [15:0]  r_w, r_h, r_stride,
    input  wire [31:0]  r_front, r_back,
    input  wire         cfg_tgl, front_tgl, back_tgl,
    // the core's raster (sys_clk), for std 0; the System Mode in use (sys_clk), whose clock sys_clk is
    input  wire [8:0]   pix_y,
    input  wire [1:0]   vmode,
    // the fetcher: the request (toggle, data stable until the next one), its completion and the line RAMs' write port (ui_clk)
    output reg          a_rq_tgl = 1'b0,
    output reg  [26:4]  a_rq_addr = 23'd0,
    output reg  [15:0]  a_rq_stride = 16'd0,
    output reg  [7:0]   a_rq_n = 8'd0,
    output reg          a_rq_two = 1'b0,
    output reg          a_rq_pair = 1'b0,
    input  wire         a_done_tgl,
    input  wire         ui_clk,
    input  wire         a_we_a, a_we_b,
    input  wire [8:0]   a_wa,                // {pair, word}: word 0 .. 255 of the line in flight (T259 D30: 9 bit, was 7 bit words)
    input  wire [127:0] a_wd,
    // sys_clk; the words and pins are av_port's I/O flops
    input  wire         clk,
    output wire [7:0]   r_o, g_o, b_o,
    output wire         syn_n, fb,
    // PORT = 0: what av_port takes (sys_clk), 0 when PORT = 1
    output wire         x_hs, x_cs, x_de, x_v60,
    output wire [23:0]  x_rgb
);
    // ---- crossings into sys_clk
    (* ASYNC_REG = "TRUE" *) reg [5:0] mo1 = 6'd0, mo2 = 6'd0;
    (* ASYNC_REG = "TRUE" *) reg [2:0] s_cfg = 3'd0, s_fr = 3'd0, s_bk = 3'd0, s_dn = 3'd0;
    always @(posedge clk) begin
        mo1 <= {r_col, r_std, r_mode}; mo2 <= mo1;
        s_cfg <= {s_cfg[1:0], cfg_tgl}; s_fr <= {s_fr[1:0], front_tgl}; s_bk <= {s_bk[1:0], back_tgl}; s_dn <= {s_dn[1:0], a_done_tgl};
    end
    reg [6:0]  c_ctrl = 7'd0;
    reg [9:0]  c_w = 10'd0;
    reg [10:0] c_h = 11'd0;
    reg [15:0] c_stride = 16'd0;
    reg [26:4] c_show = 23'd0;
    always @(posedge clk) begin
        if (s_cfg[2] != s_cfg[1]) begin
            c_ctrl <= r_ctrl; c_w <= (r_w > 16'd960) ? 10'd960 : r_w[9:0]; c_h <= (r_h > 16'd1080) ? 11'd1080 : r_h[10:0]; c_stride <= r_stride;
        end
        if (s_fr[2] != s_fr[1]) c_show <= r_front[26:4];
        if (s_bk[2] != s_bk[1]) c_show <= r_back[26:4];
    end
    wire on = mo2[1:0] == 2'd1 || mo2[1:0] == 2'd2;         // RGB or S-Video: the window is fetched

    // std 0: the core's raster as measured, the highest line number of a frame of pix_y
    reg [8:0] py_d = 9'd0, py_max = 9'd311, py_run = 9'd0;
    always @(posedge clk) begin
        py_d <= pix_y;
        if (pix_y == 9'd0 && py_d != 9'd0) begin py_max <= py_run; py_run <= 9'd0; end
        else if (pix_y > py_run) py_run <= pix_y;
    end
    wire [1:0] col = mo2[5:4];
    wire s60 = (mo2[3:2] == 2'd2) || ((mo2[3:2] == 2'd0 || mo2[3:2] == 2'd3) && py_max < 9'd288);

    // ---- the raster: hc in sys_clk, 4 per dot; ly the line
    // T259 P7: the line is nominal for the System Mode's clock (vmode: 0 PAL 31.5278, 1 NTSC 32.7257, 2 PAL-60 32.7652, 3 NTSC-50 31.5848 MHz):
    // 64.0 us at 50 Hz, 63.56 us at 60 Hz within 0.3 % (2016 and the PAL-60 2080 are the VIC's counts; before: 2016 / 2080 whatever the clock)
    wire [11:0] HT4 = s60 ? ((vmode == 2'd0) ? 12'd2004 : (vmode == 2'd3) ? 12'd2007 : 12'd2080)
                          : ((vmode == 2'd1) ? 12'd2094 : (vmode == 2'd2) ? 12'd2097 : 12'd2016);
    wire [8:0]  LT  = s60 ? 9'd263 : 9'd312;
    wire [11:0] HS4 = s60 ? 12'd152 : 12'd148;       // hsync 38 / 37 dots
    // the window: NW sys_clk centred 36.1 us after the sync's edge (HA0 = 36.1 us x clock - NW / 2); its end (1858-1903) < every HT4 - 1.5 us
    localparam [11:0] NW = 12'd1440;
    wire [11:0] HA0 = (vmode == 2'd1) ? 12'd461 : (vmode == 2'd2) ? 12'd463 : (vmode == 2'd3) ? 12'd420 : 12'd418;
    wire [8:0]  VA0 = s60 ? 9'd18 : 9'd22;           // first window line (after the broad lines 0 .. VL - 1)
    wire [8:0]  ACT = s60 ? 9'd240 : 9'd288;
    reg  [11:0] hc = 12'd0;
    reg  [8:0]  ly = 9'd0;
    always @(posedge clk) begin
        if (hc >= HT4 - 12'd1) begin
            hc <= 12'd0;
            ly <= (ly >= LT - 9'd1) ? 9'd0 : ly + 9'd1;
        end else hc <= hc + 12'd1;
    end
    wire [8:0] VL = s60 ? 9'd6 : 9'd3;                   // broad vsync lines: 6 at 60 Hz (D27), 3 at 50 Hz
    wire vs_l = ly < VL;
    wire cs_w = vs_l ? (hc < HT4 - HS4) : (hc < HS4);   // csync active (low on the pin)
    wire [8:0] lv = ly - VA0;                            // the window line (wraps above the line before the first)
    wire act_l = ly >= VA0 && lv < ACT;

    // ---- per frame (at line 3, inside the broad lines at either standard): what is shown and where
    reg        f_en = 1'b0, f_two = 1'b0;
    reg [9:0]  f_w = 10'd0;
    reg [7:0]  f_n = 8'd0;
    reg        f_fmt2 = 1'b0;
    reg [8:0]  f_top = 9'd0, f_rows = 9'd0;              // black lines above, lines shown
    reg [10:0] f_src0 = 11'd0;                           // first source line
    reg [15:0] f_stride = 16'd0;
    reg [26:4] f_show = 23'd0;
    wire        fmt2_c = FMT2 != 0 && c_ctrl[3:1] == 3'd2;      // 32 bit pixels: four to a word (FMT2 = 0: never, the muxes fold away)
    wire [7:0]  n_new  = fmt2_c ? c_w[9:2] + {7'd0, c_w[1:0] != 2'd0} : {1'b0, c_w[9:3]} + {7'd0, c_w[2:0] != 3'd0};
    wire        n_fits = ((n_new - 8'd1) >> AW) == 8'd0;        // the line (n_new >= 1 words) fits the RAM pair: its last word is word n_new - 1 < 2^AW
    wire [10:0] act_x = {2'b00, ACT};
    wire        two_n = c_h > act_x + {2'b00, ACT[8:2]};        // taller than 1.25 x the window: two lines into one
    wire [10:0] hs_n  = two_n ? {1'b0, c_h[10:1]} : c_h;
    wire        crop  = hs_n > act_x;
    wire [10:0] over  = hs_n - act_x;
    wire [8:0]  FIT   = s60 ? 9'd224 : 9'd272;               // T259 D23: rows a TV shows (the 60 Hz menu lost its top and foot bars)
    wire        fit_n = two_n && hs_n > {2'b00, FIT};       // a tall source: fitted, not cropped
    reg  [10:0] f_h = 11'd0;                                 // source lines (the fit's accumulator step)
    always @(posedge clk) if (hc == 12'd0 && ly == 9'd3) begin
        f_en   <= on && c_ctrl[0] && (c_ctrl[3:1] == 3'd1 || fmt2_c) && c_w != 10'd0 && c_h != 11'd0 && n_fits;
        f_fmt2 <= fmt2_c;
        f_two  <= two_n;
        f_w    <= c_w;
        f_n    <= n_new;
        f_rows <= fit_n ? FIT : crop ? ACT : hs_n[8:0];
        f_top  <= fit_n ? (ACT - FIT) >> 1 : crop ? 9'd0 : (ACT - hs_n[8:0]) >> 1;
        f_src0 <= (crop && !two_n) ? {1'b0, over[10:1]} : 11'd0;
        f_h    <= c_h;
        f_stride <= c_stride;
        f_show <= c_show;
    end

    // ---- line requests: at hc 8 of line L the source line(s) of window line L + 1, into pair (L + 1) mod 2
    wire [8:0]  ln    = lv + 9'd1;
    wire        ln_in = (ln >= f_top) && (ln < f_top + f_rows);
    reg [26:4]  la = 23'd0;                              // the first source line of the next request, in 16 byte units
    reg [10:0]  kk = 11'd0;
    wire [26:4] st16 = {7'd0, f_stride[15:4]};
    // T259 D23: a two-line source steps 2 or 3 lines a row so that f_h lines fill f_rows rows (vacc < f_rows; t = vacc + f_h - 2 rows;
    // an exact 2:1 source, the 50 Hz menu, steps 2 every row as before)
    reg  [11:0] vacc = 12'd0;
    wire [11:0] vt   = vacc + {1'b0, f_h} - {2'b00, f_rows, 1'b0};
    wire        k3   = f_two && (vt >= {3'b000, f_rows});
    always @(posedge clk) begin
        if (hc == 12'd1 && ly == 9'd3) begin la <= f_show; kk <= f_src0; vacc <= 12'd0; end
        else if (kk != 11'd0) begin la <= la + st16; kk <= kk - 11'd1; end
        if (hc == 12'd8 && f_en && (ly + 9'd1 >= VA0) && ln_in) begin
            a_rq_addr <= la; a_rq_stride <= f_stride; a_rq_n <= f_n; a_rq_two <= f_two; a_rq_pair <= ln[0];
            a_rq_tgl <= ~a_rq_tgl;
            la <= la + (f_two ? {6'd0, f_stride[15:4], 1'b0} : st16) + (k3 ? st16 : 23'd0);
            if (f_two) vacc <= k3 ? vt - {3'b000, f_rows} : vt;
        end
    end
    reg ok0 = 1'b0, ok1 = 1'b0;                          // pair 0 / 1 holds the line of the window line that reads it
    always @(posedge clk) begin
        if (hc == 12'd8) begin if (ln[0]) ok1 <= 1'b0; else ok0 <= 1'b0; end
        if (s_dn[2] != s_dn[1]) begin if (a_rq_pair) ok1 <= 1'b1; else ok0 <= 1'b1; end
    end

    // ---- the line RAMs: pair x 128 words x 128 bit, write ui_clk, read clk every clock (A: the first line, B: the second line of a pair)
    // T259 P7, the NeoGeo's copy (as the PET's): distributed, not block - the NeoGeo's last green build used 75 of 75 RAMB tiles, the two line buffers (4 tiles as block) do not fit
    (* ram_style = "distributed" *) reg [127:0] lba [0:(2 << AW) - 1];
    (* ram_style = "distributed" *) reg [127:0] lbb [0:(2 << AW) - 1];
    wire [AW:0] a_wi = {a_wa[8], a_wa[AW-1:0]};
    wire        a_wok = (a_wa[7:0] >> AW) == 8'd0;                  // a word past the RAM pair is dropped (n_fits keeps such a line off the screen)
    always @(posedge ui_clk) begin
        if (a_we_a && a_wok) lba[a_wi] <= a_wd;
        if (a_we_b && a_wok) lbb[a_wi] <= a_wd;
    end

    // ---- the window: the phase accumulator gives the source pixel of each sys_clk
    reg        h_on = 1'b0, l_ok = 1'b0, row_pair = 1'b0;
    reg [9:0]  pidx = 10'd0;
    reg [11:0] hacc = 12'd0, hcnt = 12'd0;
    wire       row_on = act_l && f_en && (lv >= f_top) && (lv < f_top + f_rows);
    wire [11:0] hsum = hacc + {2'b00, f_w};
    always @(posedge clk) begin
        if (hc == HA0 - 12'd1) begin
            h_on <= row_on; l_ok <= lv[0] ? ok1 : ok0; row_pair <= lv[0]; pidx <= 10'd0; hacc <= 12'd0; hcnt <= NW - 12'd1;
        end else if (h_on) begin
            if (hsum >= NW) begin hacc <= hsum - NW; pidx <= pidx + 10'd1; end
            else hacc <= hsum;
            if (hcnt == 12'd0) h_on <= 1'b0; else hcnt <= hcnt - 12'd1;
        end
    end

    // stage 1: the RAMs' output registers (qa / qb) and the lane; stage 2: widen, add; then av_port (t0 = stage 2: the average, its window, the syncs)
    reg [127:0] qa, qb;
    reg [2:0]   lane1 = 3'd0;
    reg         two1 = 1'b0, fm1 = 1'b0;
    wire [7:0]  rd_w = f_fmt2 ? pidx[9:2] : {1'b0, pidx[9:3]};      // the word of the shown pixel
    reg [1:0]   on_p = 2'd0;
    always @(posedge clk) begin
        qa    <= lba[{row_pair, rd_w[AW-1:0]}];
        qb    <= lbb[{row_pair, rd_w[AW-1:0]}];
        lane1 <= f_fmt2 ? {1'b0, pidx[1:0]} : pidx[2:0];
        two1  <= f_two;
        fm1   <= f_fmt2;
        on_p  <= {on_p[0], h_on && l_ok};
    end
    wire [15:0] pa = qa[16*lane1 +: 16];
    wire [15:0] pb = two1 ? qb[16*lane1 +: 16] : pa;
    wire [31:0] da = qa[32*lane1[1:0] +: 32];
    wire [31:0] db = two1 ? qb[32*lane1[1:0] +: 32] : da;
    wire [23:0] wa8 = fm1 ? da[23:0] : {pa[15:11], pa[15:13], pa[10:5], pa[10:9], pa[4:0], pa[4:2]};
    wire [23:0] wb8 = fm1 ? db[23:0] : {pb[15:11], pb[15:13], pb[10:5], pb[10:9], pb[4:0], pb[4:2]};
    reg [8:0] sr = 9'd0, sg = 9'd0, sb = 9'd0;
    always @(posedge clk) begin
        sr <= {1'b0, wa8[23:16]} + {1'b0, wb8[23:16]};
        sg <= {1'b0, wa8[15:8]}  + {1'b0, wb8[15:8]};
        sb <= {1'b0, wa8[7:0]}   + {1'b0, wb8[7:0]};
    end
    // the syncs as late as the sums: hs = the line's sync (every line), cs = the composite sync
    reg [1:0] cs_d = 2'd0, hs_d = 2'd0;
    always @(posedge clk) begin cs_d <= {cs_d[0], cs_w}; hs_d <= {hs_d[0], hc < HS4}; end
    generate if (PORT != 0) begin : g_port
        // DSP = 1: pb_l1's tight resource is LUTs; its DSP48 sites serve only the host, 24 of 80 in use (T265 P4 report). Costs: T259 5
        av_port #(.DSP(1)) port (
            .clk(clk), .mode(mo2[1:0]), .vmode(vmode), .v60(col == 2'd1 || (col != 2'd2 && (s60 || vmode == 2'd3))),    // av_port's v60 = the colour system NTSC (D32: Auto = the raster's rate, D27: also for NTSC-50; NTSC / PAL = as chosen)
            .hs(hs_d[1]), .cs(cs_d[1]), .de(on_p[1]), .rgb({sr[8:1], sg[8:1], sb[8:1]}),
            .av_r(r_o), .av_g(g_o), .av_b(b_o), .av_syn_n(syn_n), .av_fb(fb)
        );
        assign x_hs = 1'b0, x_cs = 1'b0, x_de = 1'b0, x_v60 = 1'b0, x_rgb = 24'd0;
    end else begin : g_ext
        assign r_o = 8'd0, g_o = 8'd0, b_o = 8'd0, syn_n = 1'b1, fb = 1'b0;
        // x_v60 is the raster's rate (r_col is not applied: only the C128 and the C64SCPU use PORT 0 and tie it to 0); a core that offers the System Mode NTSC-50 adds it to the colour system in its own top (c128_avout, c64scpu_avout: x_v60 || vmode == 3)
        assign x_hs = hs_d[1], x_cs = cs_d[1], x_de = on_p[1], x_v60 = s60, x_rgb = {sr[8:1], sg[8:1], sb[8:1]};
    end endgenerate
endmodule
