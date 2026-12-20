// T164 WP8 (G1, the host, every core): the HDMI side from the picture sources to the pins. One module holds the mode request and status
// (mode_req), the synthesizer sequencer (cdce_mode), mmcm_pix, the timing generator (hdmi_timing), the VIC path (vic_scaler on the timing's
// counters, 1080p rows only), the menu overlay, the pixel layer, the freeze text, the encoder fork (hdmi_enc), the TMDS bit repeater (tmds_rep),
// the GTPs, the HDMI side of the audio crossing and the measure register. A core delivers a picture and nothing else: the VIC raster (pix_*),
// or the DDR2 frame buffer through pix_layer.
//
// Clocks: the GTPs run on usrclk = pix_clk / 2; mmcm_pix (x14 / 7 from usrclk) makes pix_clk = the TMDS clock of the mode (92 .. 149 MHz). A
// pixel lasts `gear` pix_clk (hdmi_timing.v), `pce` is high in the last pix_clk of a pixel; every register of the picture chain after the
// timing changes only on that edge, the encoder and tmds_rep run on it as well.
//
// Selection of the picture: on a 1080p row (hm_locked) the VIC path (gear 1) is in the chain, on every other row hdmi_timing's own (black)
// picture goes into the overlay: the scaler's three clocks of delay would shift the pixels against `pce` of a repeated row.
//
// The A/V port (T265 P4, T259 P5, D30): av_rgb.v scans the pixel layer's shown buffer out at 15 kHz in sys_clk (own raster, a second requester in
// pix_layer's fetcher) as RGB or S-Video and composite (cores/common/av_port.v); the register is mode_req's 0x4F0A. This copy (the Amiga large core): the
// A/V picture is always this scan-out of the frame buffer, game and menu; the standard is the machine's 50 / 60 Hz rate (av_v60 from top.v), not 0x4F0A b3:2.
//
// c64_type (static): the core is a C64-type one, held to the System Mode's family and to the VIC-locked rows (mode_req, cdce_mode `lock`). The
// DFX host ties it to 0 (no DFX core ships on the VIC path, T164 Q4); a large C64-type core's top sets 1.
module hdmi_out #(
    parameter SMOOTH = 1                 // pix_layer: bilinear smoothing
) (
    input  wire        clk50,
    input  wire        cpu_clk,          // the application's bus clock (overlay, pixel layer, mode request, palette)
    input  wire        sys_clk,          // the C64 system clock (VIC pixel side, freeze text, measure register)
    input  wire        cdce_rst,         // clk50: por_rst | ~clocks_ok; cdce_mode also restarts with every accepted mode request
    input  wire        gt_rst,           // clk50: GTP reset (the synthesizer settles for 50 ms first)
    input  wire        c64_type,
    input  wire        fam_v60,          // clk50: the System Mode's family (mode_ctl cdce_v60)
    input  wire        core_decouple,    // JTAG: a core swap; the VIC lock is taken again afterwards

    // pins
    input  wire        refclk_p, refclk_n,
    output wire [2:0]  data_p, data_n,
    output wire        clk_p, clk_n,

    // the synthesizer's I2C (the top muxes the buses)
    output wire        scl_low, sda_low, i2c_done,

    // the application's overlay window (0x10140000) with the mode request / status read in
    input  wire        ovl_we,
    input  wire [14:0] ovl_addr,
    input  wire [7:0]  ovl_wdata,
    output wire [7:0]  ovl_rdata,
    output wire        ovl_own,

    // the pixel layer: registers, DDR2 client, still capture events
    input  wire        px_we, px_re,
    input  wire [11:0] px_addr,
    input  wire [7:0]  px_wdata,
    output wire [7:0]  pxl_rdata,
    output wire        px_ev_vsync, px_ev_flip,
    input  wire        ui_clk, ui_rst,
    output wire [26:0] v_addr,
    output wire [2:0]  v_cmd,
    output wire        v_en,
    input  wire        v_rdy,
    output wire [127:0] v_wdf_data,
    output wire [15:0] v_wdf_mask,
    output wire        v_wdf_wren,
    input  wire [127:0] v_rd_data,
    input  wire        v_rd_data_valid,
    output wire        v_urgent,

    // the freeze text
    output wire [7:0]  tx_rdata,
    input  wire        c64_halted,
    input  wire [15:0] tx_view,
    output wire        tx_req,
    output wire [15:0] tx_paddr,
    output wire        tx_rom,
    input  wire        tx_go,
    input  wire [7:0]  ram_rdata,
    output wire [9:0]  tx_cram_addr,
    input  wire        cram_grant,
    input  wire [3:0]  cram_rdata,

    // the VIC raster and the palette
    input  wire [3:0]  pix_color,
    input  wire [9:0]  pix_x,
    input  wire [8:0]  pix_y,
    input  wire        v60,
    input  wire        scanlines,
    input  wire        pal_we,
    input  wire [5:0]  pal_addr,
    input  wire [7:0]  pal_wdata,
    output wire [9:0]  x_text,

    // audio: the samples held in the mclk domain, a toggle per sample
    input  wire [47:0] snd_hold,
    input  wire        snd_tgl,
    // the A/V port (T265 P4): the words are registers in sys_clk (IOB flops), AVID_CLK is top's ODDR on the inverted sys_clk
    output wire [7:0]  av_r, av_g, av_b,
    output wire        av_syn_n, av_fb,
    input  wire        av_v60,           // the machine's 60 Hz setting (taken in cpu_clk through two flops in top.v): the scan-out's standard
    input  wire [1:0]  vmode_sys,        // sys_clk: the System Mode in use (the scan-out's line follows the clock, av_rgb.v)
    input  wire        core_fr_tgl,                // T188 D3: toggle of the core's frame-complete event (sys_clk), steers hdmi_timing FOLLOW

    // status
    output wire        gt_ready,
    output wire        video_locked_s,   // clk50: the picture is up (and locked to the VIC where the VIC path is in use)
    output reg  [31:0] hdmi_meas         // sys_clk: {gt_ready, pix_locked, locked, 0, frames in the last second (12), pixel clocks per frame / 256 (16)}
);
`include "hdmi_modes_amiga.vh"   // T234: a name of its own - Vivado runs in host/, where host/hdmi_modes.vh (no rows 12..14) would be found first

    // ---- clocks: usrclk from the GTPs, pix_clk = 2 x usrclk from mmcm_pix
    wire        usrclk;
    wire        pfb, pfb_bufg, pix_mmcm, pix_locked, pix_clk, pix_rst;
    MMCME2_BASE #(
        .CLKIN1_PERIOD(13.45), .DIVCLK_DIVIDE(1), .CLKFBOUT_MULT_F(14.0),   // VCO 645-1042 MHz for the TMDS clocks of all rows (92-149 MHz)
        .CLKOUT0_DIVIDE_F(7.0)                                             // = the TMDS clock (2 x usrclk)
    ) mmcm_pix (
        .CLKIN1(usrclk), .CLKFBIN(pfb_bufg), .CLKFBOUT(pfb), .CLKOUT0(pix_mmcm),
        .LOCKED(pix_locked), .RST(~gt_ready), .PWRDWN(1'b0),
        .CLKOUT0B(), .CLKOUT1(), .CLKOUT1B(), .CLKOUT2(), .CLKOUT2B(), .CLKOUT3(),
        .CLKOUT3B(), .CLKOUT4(), .CLKOUT5(), .CLKOUT6(), .CLKFBOUTB()
    );
    BUFG bg_pfb (.I(pfb), .O(pfb_bufg));            // feedback through a BUFG: in phase with usrclk
    BUFG bg_pix (.I(pix_mmcm), .O(pix_clk));
    rst_sync rs_pix (.clk(pix_clk), .arst(~pix_locked), .rst(pix_rst));

    // ---- the mode: request and status (cpu_clk), the synthesizer (clk50), the timing (pix_clk)
    wire [3:0]  vm_mode, mode_pix, m_mode;
    wire [1:0]  av_mode;
    wire        vm_rst, running;
    wire [7:0]  mr_rdata;
    wire        mr_rhit;
    wire [1:0]  av_col;                     // T259 D32: the A/V colour system (0x4F0A b6:5)
    mode_req mreq (
        .clk_sys(cpu_clk), .we(ovl_we), .addr(ovl_addr), .wdata(ovl_wdata), .rdata(mr_rdata), .rhit(mr_rhit),
        .clk50(clk50), .c64_type(c64_type), .fam_v60(fam_v60), .vm_mode(vm_mode), .vm_rst(vm_rst),
        .clk_pix(pix_clk), .mode_pix(mode_pix), .gt_ready(gt_ready), .pix_locked(pix_locked), .running(running), .mode_q(m_mode),
        .av_mode(av_mode), .av_col(av_col), .av_std()
    );
    cdce_mode i2c (.clk(clk50), .rst(cdce_rst | vm_rst), .scl_low(scl_low), .sda_low(sda_low), .done(i2c_done),
                   .mode(vm_mode), .lock(c64_type));

    wire        align, pce, t_de, t_hs, t_vs;
    wire [23:0] t_rgb;
    wire [11:0] t_cx, m_hact, m_xact0;
    wire [10:0] t_cy, m_vact, m_yact0;
    wire  [3:0] m_gear;
    wire  [6:0] m_vic;
    wire [31:0] m_rate;
    // T188 D3 (the Amiga copies): the core's frame event steers the frame length of the 50 Hz rows (hdmi_timing FOLLOW)
    hdmi_timing #(.FOLLOW(1)) mtim (
        .clk(pix_clk), .rst(pix_rst), .mode(mode_pix), .align(align), .valid(), .aligned(),
        .ce(pce), .rgb(t_rgb), .de(t_de), .hs(t_hs), .vs(t_vs), .cx(t_cx), .cy(t_cy), .running(running),
        .hact(m_hact), .vact(m_vact), .xact0(m_xact0), .yact0(m_yact0), .gear(m_gear), .vic(m_vic), .rate(m_rate),
        .sx_e(), .fw_m1(), .sy_e(), .ey_e(), .ph_e(), .mode_q(m_mode), .core_tgl(core_fr_tgl), .follow_e()
    );
    wire        vic_row = hm_locked(m_mode);       // static while running
    wire [1:0]  m_aspect = hm_aspect(m_mode);

    // ---- the VIC path (1080p rows)
    wire        dc_pix;
    reg         dc_pix_q = 1'b0;
    dfx_sync dcs_pix (.clk(pix_clk), .i(core_decouple), .o(dc_pix));
    always @(posedge pix_clk) dc_pix_q <= dc_pix;
    wire        relock = dc_pix_q && !dc_pix;
    wire [23:0] v_rgb;
    wire        v_de, v_hs, v_vs, sc_locked;
    wire [11:0] v_cx;
    wire [10:0] v_cy;
`ifdef NO_C64VIDEO
    // T164 console flat builds (NO_C64VIDEO): no VIC path. The picture selection below never takes it (vic_sel = 0), the status reads "locked".
    wire        vic_sel = 1'b0;
    assign v_rgb = 24'd0, v_de = 1'b0, v_hs = 1'b0, v_vs = 1'b0, v_cx = 12'd0, v_cy = 11'd0, sc_locked = 1'b1, x_text = 10'd0, align = 1'b0;
`else
    wire        vic_sel = vic_row;
    vic_scaler #(.EXT(1'b1)) scaler (
        .vclk(sys_clk), .pix(pix_color), .px(pix_x), .py(pix_y),
        .clk(pix_clk), .rst(pix_rst),
        .pal_clk(cpu_clk), .pal_we(pal_we), .pal_addr(pal_addr), .pal_wdata(pal_wdata),
        .rgb(v_rgb), .de(v_de), .hs(v_hs), .vs(v_vs), .cx(v_cx), .cy(v_cy), .locked(sc_locked),
        .blank(c64_halted), .x_text(x_text), .v60(v60), .scan(scanlines), .relock(relock),
        .en(vic_row), .t_de(t_de), .t_hs(t_hs), .t_vs(t_vs), .t_cx(t_cx), .t_cy(t_cy), .xact0(m_xact0), .yact0(m_yact0), .align(align)
    );
`endif
    wire [23:0] s_rgb = vic_sel ? v_rgb : t_rgb;
    wire        s_de  = vic_sel ? v_de  : t_de;
    wire        s_hs  = vic_sel ? v_hs  : t_hs;
    wire        s_vs  = vic_sel ? v_vs  : t_vs;
    wire [11:0] s_cx  = vic_sel ? v_cx  : t_cx;
    wire [10:0] s_cy  = vic_sel ? v_cy  : t_cy;

    // ---- the app's menu (0x10140000) on top of the picture; the mode status is read over the overlay's data
    wire [7:0]  o_rdata;
    assign ovl_rdata = mr_rhit ? mr_rdata : o_rdata;
    wire [23:0] o_rgb;
    wire        o_de, o_hs, o_vs;
    wire [11:0] o_cx;
    wire [10:0] o_cy;
    overlay ovl (
        .clk_sys(cpu_clk), .we(ovl_we), .addr(ovl_addr), .wdata(ovl_wdata), .rdata(o_rdata),
        .clk(pix_clk), .ce(pce), .hact(m_hact), .vact(m_vact), .xact0(m_xact0), .yact0(m_yact0),
        .rgb_in(s_rgb), .de_in(s_de), .hs_in(s_hs), .vs_in(s_vs),
        .cx_in(s_cx), .cy_in(s_cy),
        .rgb(o_rgb), .de(o_de), .hs(o_hs), .vs(o_vs), .cx(o_cx), .cy(o_cy),
        .own_keyboard(ovl_own)
    );

    // ---- the pixel layer (DDR2) on top of that, and the still capture
    wire [6:0]   avc_ctrl;
    wire [15:0]  avc_w, avc_h, avc_stride;
    wire [31:0]  avc_front, avc_back;
    wire         avc_cfg, avc_fr, avc_bk;
    wire         a_rq_tgl, a_rq_two, a_rq_pair, a_done_tgl, a_we_a, a_we_b;
    wire [26:4]  a_rq_addr;
    wire [15:0]  a_rq_stride;
    wire [7:0]   a_rq_n;
    wire [8:0]   a_wa;
    wire [127:0] a_wd;
    wire [23:0] p_rgb;
    wire        p_de, p_hs, p_vs;
    wire [11:0] p_cx;
    wire [10:0] p_cy;
    pix_layer #(.SMOOTH(SMOOTH)) pxl (
        .clk_sys(cpu_clk), .we(px_we), .re(px_re), .addr(px_addr), .wdata(px_wdata),
        .rdata(pxl_rdata), .ev_vsync(px_ev_vsync), .ev_flip(px_ev_flip),
        .ui_clk(ui_clk), .ui_rst(ui_rst), .v_addr(v_addr), .v_cmd(v_cmd), .v_en(v_en),
        .v_rdy(v_rdy), .v_wdf_data(v_wdf_data), .v_wdf_mask(v_wdf_mask), .v_wdf_wren(v_wdf_wren),
        .v_rd_data(v_rd_data), .v_rd_data_valid(v_rd_data_valid), .v_urgent(v_urgent),
        .av_ctrl(avc_ctrl), .av_w(avc_w), .av_h(avc_h), .av_stride(avc_stride), .av_front(avc_front), .av_back(avc_back),
        .av_cfg_tgl(avc_cfg), .av_front_tgl(avc_fr), .av_back_tgl(avc_bk),
        .a_rq_tgl(a_rq_tgl), .a_rq_addr(a_rq_addr), .a_rq_stride(a_rq_stride), .a_rq_n(a_rq_n), .a_rq_two(a_rq_two), .a_rq_pair(a_rq_pair),
        .a_done_tgl(a_done_tgl), .a_we_a(a_we_a), .a_we_b(a_we_b), .a_wa(a_wa), .a_wd(a_wd),
        .vclk(sys_clk), .pix(pix_color), .px(pix_x), .py(pix_y), .v60(v60),
        .clk(pix_clk), .ce(pce), .hact(m_hact), .vact(m_vact), .xact0(m_xact0), .yact0(m_yact0),
        .rgb_in(o_rgb), .de_in(o_de), .hs_in(o_hs), .vs_in(o_vs), .cx_in(o_cx), .cy_in(o_cy),
        .rgb(p_rgb), .de(p_de), .hs(p_hs), .vs(p_vs), .cx(p_cx), .cy(p_cy)
    );

    // ---- the A/V port: the shown buffer at 15 kHz, always (game and menu; the overlay's start line and the freeze text are not on it). The standard is the
    // machine's rate (av_v60, top.v), not 0x4F0A b3:2 and not the scan-out's own pix_y measure
    av_rgb avr (
        .cpu_clk(cpu_clk), .r_mode(av_mode), .r_std(av_v60 ? 2'd2 : 2'd1), .r_col(av_col),
        .r_ctrl(avc_ctrl), .r_w(avc_w), .r_h(avc_h), .r_stride(avc_stride), .r_front(avc_front), .r_back(avc_back),
        .cfg_tgl(avc_cfg), .front_tgl(avc_fr), .back_tgl(avc_bk),
        .pix_y(pix_y), .vmode(vmode_sys),
        .a_rq_tgl(a_rq_tgl), .a_rq_addr(a_rq_addr), .a_rq_stride(a_rq_stride), .a_rq_n(a_rq_n), .a_rq_two(a_rq_two), .a_rq_pair(a_rq_pair),
        .a_done_tgl(a_done_tgl), .ui_clk(ui_clk), .a_we_a(a_we_a), .a_we_b(a_we_b), .a_wa(a_wa), .a_wd(a_wd),
        .clk(sys_clk), .r_o(av_r), .g_o(av_g), .b_o(av_b), .syn_n(av_syn_n), .fb(av_fb)
    );

    // ---- the freeze menu's C64 text on top: the still the app drew on the pixel layer stays below it
    wire [23:0] rgb;
    wire        de, hs, vs;
    wire [11:0] cx;
    wire [10:0] cy;
`ifdef NO_C64VIDEO
    // T164 console flat builds (NO_C64VIDEO): no C64 freeze text; the pixel layer's picture goes to the encoder, the text port reads 0 and asks for nothing
    assign rgb = p_rgb, de = p_de, hs = p_hs, vs = p_vs, cx = p_cx, cy = p_cy;
    assign tx_rdata = 8'd0, tx_req = 1'b0, tx_paddr = 16'd0, tx_rom = 1'b0, tx_cram_addr = 10'd0;
`else
    c64_text txt (
        .clk_sys(cpu_clk), .we(px_we), .re(px_re), .addr(px_addr), .wdata(px_wdata),
        .rdata(tx_rdata),
        .cclk(sys_clk), .halted(c64_halted), .vic_view(tx_view),
        .pal_clk(cpu_clk), .pal_we(pal_we), .pal_addr(pal_addr), .pal_wdata(pal_wdata),
        .port_req(tx_req), .port_addr(tx_paddr), .port_rom(tx_rom), .port_grant(tx_go),
        .port_rdata(ram_rdata), .cram_addr(tx_cram_addr), .cram_grant(cram_grant),
        .cram_rdata(cram_rdata),
        .clk(pix_clk), .ce(pce), .hact(m_hact), .vact(m_vact), .xact0(m_xact0), .yact0(m_yact0),
        .rgb_in(p_rgb), .de_in(p_de), .hs_in(p_hs), .vs_in(p_vs), .cx_in(p_cx), .cy_in(p_cy),
        .rgb(rgb), .de(de), .hs(hs), .vs(vs), .cx(cx), .cy(cy)
    );
`endif

    // ---- audio: the samples held in the mclk domain, taken over here (the encoder sends them at its own 48 kHz; a pair is repeated or
    // skipped now and then, the two clocks being 0.005 % apart)
    (* ASYNC_REG = "TRUE" *) reg [2:0] snd_tgl_s = 3'b000;
    reg [47:0] hdmi_snd;
    always @(posedge pix_clk) begin
        snd_tgl_s <= {snd_tgl_s[1:0], snd_tgl};
        if (snd_tgl_s[2] != snd_tgl_s[1]) hdmi_snd <= snd_hold;
    end
    wire hdmi_sample_en;

    // ---- the encoder: the chain's outputs are registers that change on the edge ending a `ce` clock; the frame constants are the mode's, in
    // pixels. ce_enc also runs while the timing is reset (ce is low then) so that the encoder's reset reaches its registers.
    wire [9:0] tmds_0, tmds_1, tmds_2;
    wire [11:0] e_sx = m_xact0;
    wire [11:0] e_fwm1 = m_xact0 + m_hact - 12'd1;
    wire [10:0] e_sy = m_yact0;
    wire [10:0] e_ey = m_yact0 + m_vact;
    hdmi #(
        .DVI_OUTPUT(1'b0), .IT_CONTENT(1'b1), .VIDEO_ID_CODE(0), .VIDEO_RATE(165_000_000), .RUNTIME(1), .MAX_PACKETS(3),
        .AUDIO_RATE(48_000), .AUDIO_BIT_WIDTH(24),
        .BIT_WIDTH(12), .BIT_HEIGHT(11),
        .VENDOR_NAME(64'h5452583634000000),                        // "TRX64"
        .PRODUCT_DESCRIPTION(128'h43363420556C74696D61746500000000), // "C64 Ultimate"
        .SOURCE_DEVICE_INFORMATION(8'h08)
    ) hdmi_enc (
        .clk_pixel_x5(1'b0), .clk_pixel(pix_clk), .ce(pce | pix_rst), .reset(pix_rst),
        .rgb(rgb), .hsync(hs), .vsync(vs), .cx(cx), .cy(cy), .de(de),
        .vic_code(m_vic), .video_rate(m_rate), .aspect(m_aspect),
        .sx_e(e_sx), .fw_m1(e_fwm1), .sy_e(e_sy), .ey_e(e_ey),
        .audio_sample_word_0(hdmi_snd[47:24]), .audio_sample_word_1(hdmi_snd[23:0]),
        .audio_sample_en(hdmi_sample_en),
        .tmds_0(tmds_0), .tmds_1(tmds_1), .tmds_2(tmds_2)
    );

    // ---- the bit repeater and the GTPs
    wire [19:0] w0, w1, w2, wc;
    tmds_rep rep (
        .clk(pix_clk), .usrclk(usrclk), .rst(pix_rst), .ce(pce), .gear(m_gear),
        .sym0(tmds_0), .sym1(tmds_1), .sym2(tmds_2), .w0(w0), .w1(w1), .w2(w2), .wc(wc)
    );
    hdmi_gtp gtp (
        .sysclk(clk50), .reset(gt_rst),
        .refclk_p(refclk_p), .refclk_n(refclk_n),
        // Lane 2 (TMDS 0, blue) is wired with P and N swapped on the board.
        .tx0(w2), .tx1(w1), .tx2(~w0),
        .tx3(wc),
        .usrclk(usrclk), .ready(gt_ready),
        .txp({clk_p, data_p[0], data_p[1], data_p[2]}),
        .txn({clk_n, data_n[0], data_n[1], data_n[2]})
    );

    // ---- T40: the HDMI output as measured: frames per second (clk50 window) and pixel clocks per frame, from the timing's vsync
    wire video_locked = running && (!(c64_type && vic_row) || sc_locked);
    reg        hm_vs_q = 1'b0, hm_tgl = 1'b0;
    reg [23:0] hm_pc = 24'd0, hm_pcf = 24'd0;
    always @(posedge pix_clk) begin
        hm_vs_q <= t_vs;
        hm_pc   <= hm_pc + 24'd1;
        if (t_vs && !hm_vs_q) begin hm_pcf <= hm_pc; hm_pc <= 24'd1; hm_tgl <= ~hm_tgl; end
    end
    (* ASYNC_REG = "TRUE" *) reg [2:0] hm_tgl_s = 3'b000;
    (* ASYNC_REG = "TRUE" *) reg [2:0] hm_lk1 = 3'b000, hm_lk = 3'b000;
    reg [25:0] hm_sec = 26'd0;
    reg [11:0] hm_fc = 12'd0, hm_fps = 12'd0;
    always @(posedge clk50) begin
        hm_tgl_s <= {hm_tgl_s[1:0], hm_tgl};
        hm_lk1 <= {gt_ready, pix_locked, video_locked}; hm_lk <= hm_lk1;
        hm_sec <= (hm_sec == 26'd49_999_999) ? 26'd0 : hm_sec + 26'd1;
        if (hm_sec == 26'd49_999_999) begin hm_fps <= hm_fc; hm_fc <= 12'd0; end
        else if (hm_tgl_s[2] != hm_tgl_s[1]) hm_fc <= hm_fc + 12'd1;
    end
    always @(posedge sys_clk) hdmi_meas <= {hm_lk, 1'b0, hm_fps, hm_pcf[23:8]};

    (* ASYNC_REG = "TRUE" *) reg [1:0] vlock_sync = 2'b00;
    always @(posedge clk50) vlock_sync <= {vlock_sync[0], video_locked};  // pix_clk -> clk50
    assign video_locked_s = vlock_sync[1];
endmodule
