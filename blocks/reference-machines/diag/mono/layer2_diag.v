// T175 / T260: the layer 2 of the diag core (Alex 2026-11-02, T175 Q6: "a measuring core": no machine). Register block (cores/diag/rtl/diag_regs.v), the probe engine v2
// (rtl/probe.v), the capture (rtl/diag_cap.v: a ring in the DDR2 through the engine client e_*), a raster for the host's scaler and the pixel layer (page 6, forwarded) the core
// application draws on. Built from the ports of layer2_null.v plus the pin bank (T260): dg_in (every pin of the bank, index = pins.toml), dg_en / dg_o / dg_z (what the engine drives; mono/top.v
// puts them on the pads) and dg_dc (the decouple, cpu_clk). mono/top.v is the only user; the file is not a layer-2 contract file (the contract check reads cores/<id>/layer2_<id>.v)
// because it has these ports. The build renames the module "layer2" (mono/build_mono.tcl).
`timescale 1ns / 1ps
module layer2_diag (
    input  wire IEC_ATN_I,
    output wire IEC_ATN_O,
    input  wire IEC_CLOCK_I,
    output wire IEC_CLOCK_O,
    input  wire IEC_DATA_I,
    output wire IEC_DATA_O,
    output wire SLOT_ADDRDIR,
    output wire SLOT_ADDROEn,
    output wire SLOT_BA,
    input  wire [7:0] SLOT_DATA,
    output wire SLOT_DATADIR,
    output wire SLOT_DATAOEn,
    input  wire SLOT_DMAn,
    output wire SLOT_DOTCLK,
    input  wire SLOT_EXROMn,
    input  wire SLOT_GAMEn,
    output wire SLOT_IO1n,
    output wire SLOT_IO2n,
    input  wire SLOT_IRQn,
    input  wire SLOT_NMIn,
    output wire SLOT_PHI2,
    output wire SLOT_ROMHn,
    output wire SLOT_ROMLn,
    input  wire SLOT_RST_I,
    output wire [15:0] ap_addr,
    input  wire ap_gnt,
    output wire ap_req,
    output wire [7:0] ap_wdata,
    input  wire app_cart_force_tgl,
    input  wire app_cart_kill_tgl,
    input  wire app_pause,
    input  wire [5:0] app_s2,
    input  wire app_stop,
    output wire signed [23:0] audio_l,
    output wire signed [23:0] audio_r,
    input  wire audio_sample_en,
    input  wire [7:0] bus_m_s2,
    output wire c64_atn_o,
    output wire c64_ce,
    output wire c64_clk_o,
    output wire c64_data_o,
    input  wire c64_freeze,
    input  wire c64_gclk,
    input  wire c64_halt_req,
    output wire c64_halted,
    input  wire [4:0] c64_joy1,
    input  wire [4:0] c64_joy2,
    input  wire [63:0] c64_keys,
    output wire [4:0] c64_leds,
    input  wire c64_restore,
    output wire [26:0] c_addr,
    output wire [2:0] c_cmd,
    output wire c_en,
    input  wire [127:0] c_rd_data,
    input  wire c_rd_valid,
    input  wire c_rdy,
    output wire [127:0] c_wdf_data,
    output wire [15:0] c_wdf_mask,
    input  wire c_wdf_rdy,
    output wire c_wdf_wren,
    output wire cart_active,
    input  wire [7:0] cart_type_s2,
    input  wire core_reset_req,
    input  wire cpu_clk,
    input  wire cpu_rst,
    input  wire [9:0] cram_addr,
    output wire [3:0] cram_rdata,
    output wire cw_ack,
    input  wire [16:0] cw_addr,
    output wire cw_irq,
    output wire [7:0] cw_rdata,
    input  wire cw_re,
    input  wire [7:0] cw_wdata,
    input  wire cw_we,
    output wire [7:0] d7ff_data,
    output wire d7ff_ev,
    input  wire [23:0] dbg_addr,
    output wire dbg_ev,
    output wire dbg_own,
    input  wire dbg_re,
    output wire dbg_stop,
    input  wire dbg_trx_sel,
    input  wire [31:0] dbg_wdata,
    input  wire dbg_we,
    input  wire [63:0] ddr_cal,
    input  wire ddr_calib,
    input  wire [15:0] dma_addr,
    input  wire dma_bus,
    output wire dma_done_tgl,
    output wire [7:0] dma_rdata_q,
    input  wire dma_req_tgl,
    input  wire dma_rom,
    input  wire [7:0] dma_wdata,
    input  wire dma_we,
    output wire [255:0] drive_dbg,
    output wire [2:0] drive_leds_n,
    output wire [25:0] drv_addr,
    output wire [3:0] drv_be,
    input  wire drv_c64_rst_n,
    input  wire drv_c64_stop,
    output wire drv_clk_o,
    output wire drv_data_o,
    input  wire [127:0] drv_done_rdata,
    input  wire drv_done_tgl,
    input  wire [1:0] drv_halt_s,
    output wire drv_io_ack,
    input  wire [23:0] drv_io_addr,
    output wire drv_io_nc,
    input  wire drv_io_rd,
    output wire [7:0] drv_io_rdata,
    input  wire [7:0] drv_io_wdata,
    input  wire drv_io_wr,
    input  wire drv_t16,
    input  wire drv_t1k,
    input  wire drv_t4,
    output wire drv_tgl,
    output wire [31:0] drv_wdata,
    output wire drv_we,
    output wire [26:0] e_addr,
    output wire [2:0] e_cmd,
    output wire e_en,
    input  wire e_rd_valid,
    input  wire e_rdy,
    output wire [127:0] e_wdf_data,
    output wire [15:0] e_wdf_mask,
    output wire e_wdf_wren,
    output wire gate_frz,
    output wire gcr_io_ack,
    input  wire [23:0] gcr_io_addr,
    output wire gcr_io_nc,
    input  wire gcr_io_rd,
    output wire [7:0] gcr_io_rdata,
    input  wire [7:0] gcr_io_wdata,
    input  wire gcr_io_wr,
    input  wire iec_port_off,
    input  wire iec_rst_n_cpu,
    input  wire [4:0] machine_ctl,
    input  wire [1:0] mc_halt_s,
    input  wire mclk,
    // T275: the HDMI audio variants and the encoder's snapshot (diag_regs 0E0-0F5; hdmi_out.v aud_*)
    output wire [4:0] aud_cfg,
    output wire aud_req_tgl,
    output wire aud_clr_tgl,
    input  wire aud_ack_tgl,
    input  wire [143:0] aud_hold,
    input  wire mclk_rst,
    output wire [3:0] pix_color,
    output wire [9:0] pix_x,
    output wire [8:0] pix_y,
    input  wire [15:0] port_addr,
    input  wire port_req,
    input  wire port_rom,
    input  wire [7:0] port_wdata,
    input  wire port_we,
    input  wire px_ev_flip,
    input  wire px_ev_vsync,
    input  wire [7:0] px_rdata,
    output wire px_re,
    output wire px_we,
    output wire [7:0] ram_rdata,
    output wire [23:0] reu_cmd_addr,
    input  wire reu_cmd_ready,
    output wire reu_cmd_valid,
    output wire reu_cmd_we,
    input  wire [15:0] reu_rdata,
    input  wire reu_rdata_valid,
    input  wire [3:0] reu_s2,
    output wire [15:0] reu_wdata,
    output wire [1:0] reu_wdata_we,
    input  wire sid2x_clk,
    input  wire [15:0] sid_base,
    input  wire [3:0] sid_digi,
    input  wire [31:0] sid_gains,
    input  wire [31:0] sid_gains2,
    input  wire [4:0] sid_lv_addr,
    output wire [7:0] sid_lv_data,
    input  wire [15:0] sid_mask,
    input  wire [1:0] sid_res,
    input  wire [2:0] sid_split,
    input  wire [1:0] sid_waves,
    input  wire [11:0] sidcv_addr,
    input  wire [7:0] sidcv_wdata,
    input  wire sidcv_we,
    output wire [15:0] slot_a,
    output wire slot_ahi_t,
    output wire [7:0] slot_d_o,
    output wire slot_d_t,
    output wire slot_rst_o,
    output wire slot_rw,
    input  wire smp_en,
    output wire [26:0] smp_f_addr,
    input  wire [31:0] smp_f_data,
    input  wire smp_f_done_tgl,
    output wire smp_f_tgl,
    input  wire [25:0] snp_addr,
    input  wire [3:0] snp_be,
    input  wire [7:0] snp_dack_tag,
    input  wire snp_rack,
    input  wire [7:0] snp_rack_tag,
    input  wire [31:0] snp_rdata,
    input  wire snp_req,
    input  wire snp_rwn,
    input  wire [7:0] snp_tag,
    input  wire [31:0] snp_wdata,
    input  wire stop_tgl,
    input  wire sys_clk,
    input  wire sys_rst,
    output wire [31:0] trx_j_rdata,
    output wire trx_j_rvalid,
    input  wire [7:0] turbo_en,
    input  wire [7:0] turbo_prefer,
    input  wire turbo_upd,
    output wire [15:0] tx_view,
    input  wire adc_bclk,
    input  wire adc_lrck,
    input  wire adc_sdo,
    input  wire c2n_motor_i,
    output wire c2n_motor_en,
    output wire c2n_motor_o,
    input  wire c2n_read_i,
    output wire c2n_read_en,
    output wire c2n_read_o,
    input  wire c2n_sense_i,
    output wire c2n_sense_o,
    input  wire c2n_write_i,
    output wire c2n_write_en,
    output wire c2n_write_o,
    input  wire [31:0] host_caps,
    input  wire [3:0] paddle_cmp_i,
    output wire paddle_adj_en,
    output wire paddle_adj_o,
    output wire paddle_dis_en,
    output wire paddle_dis_o,
    output wire [7:0] pp_data,
    output wire pp_eof,
    input  wire pp_grant,
    input  wire pp_ready,
    output wire pp_req,
    output wire pp_valid,
    output wire sid_sock1_n,
    output wire sid_sock2_n,
    output wire sid_sock_addr,
    input  wire ui_clk,
    input  wire ui_rst,
    input  wire [31:0] usr_access,
    input  wire [1:0] vmode_sys,
    output wire [9:0] win_cram_addr,
    output wire win_cram_use,
    output wire [15:0] win_port_addr,
    output wire win_port_rom,
    output wire win_port_use,
    output wire [7:0] win_port_wdata,
    output wire win_port_we,
    input  wire [127:0] dg_in,
    output wire [127:0] dg_en, dg_o, dg_z,
    input  wire dg_dc,
    output wire [7:0] av_ga, av_gb, av_gc,           // T201: the A/V test picture's three group words (diag_avout.v); mono/top.v puts them on the balls
    output wire av_syn_n, av_fb                      // T259: AVID_SYNCn and AVID_FB
);

    // ---------------------------------------------------------------- the window the application reads
    wire        e_run, e_abort, e_go, e_clr, e_stwe, e_rd, e_ev, e_caprst;
    wire [7:0]  e_staddr, e_pc, e_refpc, e_refcnt;
    wire [31:0] e_stdata, e_fq;
    wire [9:0]  e_lvl;
    wire [127:0] e_live;
    wire        e_running, e_waiting, e_done, e_ovf, e_err, e_refused, e_gtrip, e_gnow;
    wire [92:0] av_cfg;
    wire        r_we, r_wack;                           // the engine's WRITE_REG
    wire [11:0] r_off;
    wire [7:0]  r_wd;
    wire        c_go, c_refused, c_sampling, c_idle, c_over, c_stop, c_rdstart, c_rdbusy, c_rdvalid;
    wire [23:0] c_k;
    wire [31:0] c_m, c_count, c_lost;
    wire [19:0] c_lines;
    wire [18:0] c_rdix;
    wire [127:0] c_rddata;
    wire [223:0] c_sel;
    // T277: the POT measurement block takes PADDLE_DIS / PADDLE_ADJ from the probe engine's pin bank while its enable bit is set (D1, D2); otherwise the engine's values go through (pot_pin_mux, pot_meas.v)
    wire [127:0] eg_en, eg_o;                           // the engine's own dg_en / dg_o
    wire [6:0]  pot_c;
    wire [31:0] pot_cnt;
    wire [3:0]  pot_xing, pot_disend, pot_live;
    wire [7:0]  pot_periods;
    wire        pot_phase, pot_dis_o, pot_dis_en, pot_adj_o, pot_adj_en;
    pot_pin_mux potmux (.use_pot(pot_c[0]), .e_en(eg_en), .e_o(eg_o), .dis_o(pot_dis_o), .dis_en(pot_dis_en), .adj_o(pot_adj_o), .adj_en(pot_adj_en), .o_en(dg_en), .o_o(dg_o));
    pot_meas pot (
        .clk(cpu_clk), .en(pot_c[0]), .dis_lvl(pot_c[1]), .adj(pot_c[3:2]), .ntsc(pot_c[4]), .dis_rel(pot_c[5]), .pol(pot_c[6]), .cmp_i(paddle_cmp_i),
        .dis_o(pot_dis_o), .dis_en(pot_dis_en), .adj_o(pot_adj_o), .adj_en(pot_adj_en),
        .cnt(pot_cnt), .xing(pot_xing), .disend(pot_disend), .periods(pot_periods), .live(pot_live), .phase(pot_phase)
    );
    // T275 S4: the test noise of the HDMI audio test, in the mclk domain, one new pair per I2S frame; it is the core's audio, so the master volume and the tone preset apply as for every core.
    // A 32 bit LFSR (taps 32, 22, 2, 1); the left channel takes its low 16 bits, the right its high 16, at -18 dBFS.
    wire [1:0] aud_noise;
    (* ASYNC_REG = "TRUE" *) reg [1:0] nz_a = 2'd0, nz_b = 2'd0;
    reg [31:0] nz = 32'h1ACE1234;
    always @(posedge mclk) begin
        nz_a <= aud_noise;
        nz_b <= nz_a;
        if (audio_sample_en) nz <= {nz[30:0], nz[31] ^ nz[21] ^ nz[1] ^ nz[0]};
    end
    assign audio_l = nz_b[0] ? $signed({{3{nz[15]}}, nz[15:0], 5'd0}) : 24'sd0;
    assign audio_r = nz_b[1] ? $signed({{3{nz[31]}}, nz[31:16], 5'd0}) : 24'sd0;
    diag_regs regs (
        .clk(cpu_clk), .we(cw_we), .re(cw_re), .addr(cw_addr), .wdata(cw_wdata), .rdata(cw_rdata), .ack(cw_ack), .irq(cw_irq),
        .build(usr_access), .px_we(px_we), .px_re(px_re), .px_rdata(px_rdata),
        .ev_vsync(px_ev_vsync), .ev_flip(px_ev_flip), .ev_eng(e_ev),
        .run(e_run), .abort(e_abort), .go(e_go), .fifo_clr(e_clr), .st_we(e_stwe), .st_addr(e_staddr), .st_wdata(e_stdata),
        .status({e_gtrip, c_sampling, e_refused, e_err, e_ovf, e_done, e_waiting, e_running}), .pc(e_pc), .ref_pc(e_refpc), .ref_cnt(e_refcnt),
        .fifo_q(e_fq), .fifo_level(e_lvl), .fifo_rd(e_rd),
        .live(e_live), .drv_en(dg_en), .guard_now(e_gnow), .cap_rst(e_caprst), .av_cfg(av_cfg),
        .e_we(r_we), .e_off(r_off), .e_wd(r_wd), .e_wack(r_wack),
        .aud_cfg(aud_cfg), .aud_noise(aud_noise), .aud_req_tgl(aud_req_tgl), .aud_clr_tgl(aud_clr_tgl), .aud_ack_tgl(aud_ack_tgl), .aud_hold(aud_hold),
        .pot_ctrl(pot_c), .pot_cnt(pot_cnt), .pot_xing(pot_xing), .pot_disend(pot_disend), .pot_live(pot_live), .pot_phase(pot_phase), .pot_periods(pot_periods),
        .cap_sel(c_sel), .cap_st({3'b000, c_rdvalid, c_rdbusy, c_over, c_idle, c_sampling}), .cap_count(c_count), .cap_lost(c_lost), .cap_lines({12'd0, c_lines}),
        .rd_start(c_rdstart), .rd_line_ix(c_rdix), .rd_valid_i(c_rdvalid), .rd_data(c_rddata)
    );
    diag_avout avout (.clk(sys_clk), .av_cfg(av_cfg), .ga(av_ga), .gb(av_gb), .gc(av_gc), .syn_n(av_syn_n), .fb(av_fb));
    probe eng (
        .clk(cpu_clk), .rst(cpu_rst), .run(e_run), .abort(e_abort), .go(e_go), .fifo_clr(e_clr), .dc(dg_dc),
        .st_we(e_stwe), .st_addr(e_staddr), .st_wdata(e_stdata),
        .pins_async(dg_in), .dg_en(eg_en), .dg_o(eg_o), .dg_z(dg_z),
        .fifo_rd(e_rd), .fifo_q(e_fq), .fifo_level(e_lvl), .live(e_live),
        .running(e_running), .waiting(e_waiting), .done(e_done), .ovf(e_ovf), .err(e_err), .refused(e_refused), .guard_trip(e_gtrip), .guard_now(e_gnow),
        .ref_pc(e_refpc), .ref_cnt(e_refcnt), .pc_o(e_pc), .ev(e_ev),
        .reg_we(r_we), .reg_addr(r_off), .reg_wdata(r_wd), .reg_wack(r_wack),
        .cap_go(c_go), .cap_k(c_k), .cap_m(c_m), .cap_refused(c_refused), .cap_sampling(c_sampling), .cap_stop(c_stop)
    );
    diag_cap cap (
        .clk(cpu_clk), .rst(cpu_rst), .live(e_live), .sel(c_sel), .go(c_go), .k(c_k), .m(c_m), .stop(c_stop), .ring_rst(e_caprst),
        .refused(c_refused), .sampling(c_sampling), .idle_all(c_idle), .overrun(c_over), .count(c_count), .lost(c_lost), .lines(c_lines),
        .rd_start(c_rdstart), .rd_line_ix(c_rdix), .rd_busy(c_rdbusy), .rd_valid(c_rdvalid), .rd_data(c_rddata),
        .ui_clk(ui_clk), .ui_rst(ui_rst), .calib(ddr_calib),
        .e_en(e_en), .e_addr(e_addr), .e_cmd(e_cmd), .e_wdf_data(e_wdf_data), .e_wdf_mask(e_wdf_mask), .e_wdf_wren(e_wdf_wren),
        .e_rdy(e_rdy), .e_rd_valid(e_rd_valid), .e_rd_data(c_rd_data)
    );

    // the drive and GCR windows: nothing behind them, they answer at once with 0 (a stray access is no bus timeout)
    reg drv_ack_r = 1'b0, gcr_ack_r = 1'b0;
    always @(posedge cpu_clk) begin
        drv_ack_r <= drv_io_rd | drv_io_wr;
        gcr_ack_r <= gcr_io_rd | gcr_io_wr;
    end
    assign drv_io_ack = drv_ack_r;
    assign gcr_io_ack = gcr_ack_r;
    assign drv_io_rdata = 8'd0;
    assign gcr_io_rdata = 8'd0;
    assign drv_io_nc = 1'b0;
    assign gcr_io_nc = 1'b0;

    // ---------------------------------------------------------------- the raster the host's scaler locks to
    // 504 dots of 4 sys_clk, 312 lines, colour 0; not tied to any machine, never stops (the raster of the NES and ZX cores)
    reg [1:0] dph = 2'd0;
    reg [8:0] dx = 9'd0, dy = 9'd0;
    always @(posedge sys_clk) begin
        dph <= dph + 2'd1;
        if (dph == 2'd3) begin
            if (dx == 9'd503) begin
                dx <= 9'd0;
                dy <= (dy == 9'd311) ? 9'd0 : dy + 9'd1;
            end else dx <= dx + 9'd1;
        end
    end
    assign pix_color = 4'd0;
    assign pix_x = {1'b0, dx};
    assign pix_y = dy;

    // ---------------------------------------------------------------- idle values (the decoupler's, host/top.v)
    assign IEC_ATN_O = 1'b0;
    assign IEC_CLOCK_O = 1'b0;
    assign IEC_DATA_O = 1'b0;
    assign c64_atn_o = 1'b1;
    assign c64_clk_o = 1'b1;
    assign c64_data_o = 1'b1;
    assign drv_clk_o = 1'b1;
    assign drv_data_o = 1'b1;
    assign SLOT_ADDRDIR = 1'b1;
    assign SLOT_ADDROEn = 1'b1;
    assign SLOT_BA = 1'b1;
    assign SLOT_DATADIR = 1'b1;
    assign SLOT_DATAOEn = 1'b1;
    assign SLOT_DOTCLK = 1'b0;
    assign SLOT_IO1n = 1'b1;
    assign SLOT_IO2n = 1'b1;
    assign SLOT_PHI2 = 1'b0;
    assign SLOT_ROMHn = 1'b1;
    assign SLOT_ROMLn = 1'b1;
    assign slot_a = {16{1'b1}};
    assign slot_ahi_t = 1'b1;
    assign slot_d_o = {8{1'b1}};
    assign slot_d_t = 1'b1;
    assign slot_rst_o = 1'b0;
    assign slot_rw = 1'b1;
    assign ap_addr = 16'd0;
    assign ap_req = 1'b0;
    assign ap_wdata = 8'd0;
    assign c64_ce = 1'b1;               // the enable of the host's c64_gclk gate: 0 would stop that clock
    assign c64_halted = 1'b0;
    assign c64_leds = 5'd0;
    assign c_addr = 27'd0;
    assign c_cmd = 3'd0;
    assign c_en = 1'b0;
    assign c_wdf_data = 128'd0;
    assign c_wdf_mask = 16'd0;
    assign c_wdf_wren = 1'b0;
    assign cart_active = 1'b0;
    assign cram_rdata = 4'd0;
    assign d7ff_data = 8'd0;
    assign d7ff_ev = 1'b0;
    assign dbg_ev = 1'b0;
    assign dbg_own = 1'b0;
    assign dbg_stop = 1'b0;
    assign dma_done_tgl = 1'b0;
    assign dma_rdata_q = 8'd0;
    assign drive_dbg = 256'd0;
    assign drive_leds_n = 3'b111;
    assign drv_addr = 26'd0;
    assign drv_be = 4'd0;
    assign drv_tgl = 1'b0;
    assign drv_we = 1'b0;
    assign drv_wdata = 32'd0;
    assign gate_frz = 1'b0;
    assign pp_data = 8'd0;
    assign pp_eof = 1'b0;
    assign pp_req = 1'b0;
    assign pp_valid = 1'b0;
    assign ram_rdata = 8'd0;
    assign reu_cmd_addr = 24'd0;
    assign reu_cmd_valid = 1'b0;
    assign reu_cmd_we = 1'b0;
    assign reu_wdata = 16'd0;
    assign reu_wdata_we = 2'd0;
    assign sid_lv_data = 8'd0;
    assign sid_sock1_n = 1'b1;
    assign sid_sock2_n = 1'b1;
    assign sid_sock_addr = 1'b0;
    assign smp_f_addr = 27'd0;
    assign smp_f_tgl = 1'b0;
    assign paddle_adj_en = 1'b0;
    assign paddle_adj_o = 1'b0;
    assign paddle_dis_en = 1'b0;
    assign paddle_dis_o = 1'b0;
    assign c2n_motor_en = 1'b0;
    assign c2n_motor_o = 1'b0;
    assign c2n_read_en = 1'b0;
    assign c2n_read_o = 1'b0;
    assign c2n_sense_o = 1'b0;
    assign c2n_write_en = 1'b0;
    assign c2n_write_o = 1'b0;
    assign trx_j_rdata = 32'd0;
    assign trx_j_rvalid = 1'b1;         // the JTAG read of the TRX window completes at once (the decoupler's value)
    assign tx_view = 16'd0;
    assign win_cram_addr = 10'd0;
    assign win_cram_use = 1'b0;
    assign win_port_addr = 16'd0;
    assign win_port_rom = 1'b0;
    assign win_port_use = 1'b0;
    assign win_port_wdata = 8'd0;
    assign win_port_we = 1'b0;

endmodule
