// SPDX-License-Identifier: GPL-3.0-or-later
// Made from the example core's file (cores/example/layer2_example.v). Owned by this core, yours to change; it is not part of the host contract.
//
// The MSX core's layer2: the register window and the machine's clock (docs/specs/msx-architecture.md 9.5, 2.3, 3.3), the machine (msx_top) with its blocks: memory (msx_mem, msx_ddr, msx_avl),
// sector buffer (msx_secbuf), picture, sound and input (msx_fbw, msx_audio, msx_input). The picture is four RGB565 frame buffers of 576 x 576 in the DDR2, which the host's pixel layer
// shows on HDMI and the host's A/V port scans out at 15 kHz (blocks/host/hdmi_out.v, av_rgb.v).
// What is the host's contract here: the port list of this module (blocks/contract/layer2_ports.txt, `tools/layer2_ports.py check msx`),
// the register window cw_* at 0x101A0000, the e_* DDR2 port, the halt rule below, and the `[video]` rules of the frame buffer
// (docs/upstream/core-guide.md, "The frame buffer the host reads"). Everything else is this core's: the register block (rtl/msx_regs.v), the clock, its gate
// and the crossings into the machine's clock (rtl/msx_clk.v), the frame writer (rtl/msx_fbw.v), the JTAG read of the window (rtl/msx_jrd.v), the clock loads, the idle values below.
// What this file fixes: a 576 x 576 picture, which stands in four places that change together: msx_fbw's COLS and ROWS, msx_regs' PIX_W and GEOM_LINES, app/desc.toml [video] w and h,
// and W and H of app/lib/msx.cc. ID "MSXC", four buffers. VARIANT 1 (MSX1); the generator of core msx2 (WP-V) writes ID "MSX2" and VARIANT 2 here.
// msx_top (the machine) is in the flat build (WP-M1: the define MSX_V_MEASURE and the measuring of msx_top out of context are gone).
// tools/build_core.sh renames the module to `layer2`, the module the host top instantiates, and builds host and core flat as one bitstream
// (a large core). What the core does not use sits at the idle value of the host's decoupler: no drive, no IEC, no cartridge port. The sound is the machine's (msx_audio).
// Network, USB and SD are the host's (the app uses them through the base); the way back to the host menu is the ICAP loader of the host top.
`timescale 1ns / 1ps
`default_nettype none                                 // a net used before its declaration is an error here (review m1-turn4 R5); reset to wire at the end
module layer2_msx (
    input  wire IEC_ATN_I,
    input  wire IEC_CLOCK_I,
    input  wire IEC_DATA_I,
    input  wire SLOT_DMAn,
    input  wire SLOT_EXROMn,
    input  wire SLOT_GAMEn,
    input  wire SLOT_IRQn,
    input  wire SLOT_NMIn,
    input  wire SLOT_RST_I,
    input  wire adc_bclk,
    input  wire adc_lrck,
    input  wire adc_sdo,
    input  wire ap_gnt,
    input  wire app_cart_force_tgl,
    input  wire app_cart_kill_tgl,
    input  wire app_pause,
    input  wire app_stop,
    input  wire audio_sample_en,
    input  wire c2n_motor_i,
    input  wire c2n_read_i,
    input  wire c2n_sense_i,
    input  wire c2n_write_i,
    input  wire c64_freeze,
    input  wire c64_gclk,
    input  wire c64_halt_req,
    input  wire c64_restore,
    input  wire c_rd_valid,
    input  wire c_rdy,
    input  wire c_wdf_rdy,
    input  wire core_reset_req,
    input  wire cpu_clk,
    input  wire cpu_rst,
    input  wire cw_re,
    input  wire cw_we,
    input  wire dbg_re,
    input  wire dbg_trx_sel,
    input  wire dbg_we,
    input  wire ddr_calib,
    input  wire dma_bus,
    input  wire dma_req_tgl,
    input  wire dma_rom,
    input  wire dma_we,
    input  wire drv_c64_rst_n,
    input  wire drv_c64_stop,
    input  wire drv_done_tgl,
    input  wire drv_io_rd,
    input  wire drv_io_wr,
    input  wire drv_t16,
    input  wire drv_t1k,
    input  wire drv_t4,
    input  wire e_rd_valid,
    input  wire e_rdy,
    input  wire gcr_io_rd,
    input  wire gcr_io_wr,
    input  wire iec_port_off,
    input  wire iec_rst_n_cpu,
    input  wire mclk,
    input  wire mclk_rst,
    input  wire port_req,
    input  wire port_rom,
    input  wire port_we,
    input  wire pp_grant,
    input  wire pp_ready,
    input  wire px_ev_flip,
    input  wire px_ev_vsync,
    input  wire reu_cmd_ready,
    input  wire reu_rdata_valid,
    input  wire sid2x_clk,
    input  wire sidcv_we,
    input  wire smp_en,
    input  wire smp_f_done_tgl,
    input  wire snp_rack,
    input  wire snp_req,
    input  wire snp_rwn,
    input  wire stop_tgl,
    input  wire sys_clk,
    input  wire sys_rst,
    input  wire turbo_upd,
    input  wire ui_clk,
    input  wire ui_rst,
    input  wire [11:0] sidcv_addr,
    input  wire [127:0] c_rd_data,
    input  wire [127:0] drv_done_rdata,
    input  wire [15:0] dma_addr,
    input  wire [15:0] port_addr,
    input  wire [15:0] reu_rdata,
    input  wire [15:0] sid_base,
    input  wire [15:0] sid_mask,
    input  wire [16:0] cw_addr,
    input  wire [1:0] drv_halt_s,
    input  wire [1:0] mc_halt_s,
    input  wire [1:0] sid_res,
    input  wire [1:0] sid_waves,
    input  wire [1:0] vmode_sys,
    input  wire [23:0] dbg_addr,
    input  wire [23:0] drv_io_addr,
    input  wire [23:0] gcr_io_addr,
    input  wire [25:0] snp_addr,
    input  wire [2:0] sid_split,
    input  wire [31:0] dbg_wdata,
    input  wire [31:0] host_caps,
    input  wire [31:0] sid_gains,
    input  wire [31:0] sid_gains2,
    input  wire [31:0] smp_f_data,
    input  wire [31:0] snp_rdata,
    input  wire [31:0] snp_wdata,
    input  wire [31:0] usr_access,
    input  wire [3:0] paddle_cmp_i,
    input  wire [3:0] reu_s2,
    input  wire [3:0] sid_digi,
    input  wire [3:0] snp_be,
    input  wire [4:0] c64_joy1,
    input  wire [4:0] c64_joy2,
    input  wire [4:0] machine_ctl,
    input  wire [4:0] sid_lv_addr,
    input  wire [5:0] app_s2,
    input  wire [63:0] c64_keys,
    input  wire [63:0] ddr_cal,
    input  wire [7:0] SLOT_DATA,
    input  wire [7:0] bus_m_s2,
    input  wire [7:0] cart_type_s2,
    input  wire [7:0] cw_wdata,
    input  wire [7:0] dma_wdata,
    input  wire [7:0] drv_io_wdata,
    input  wire [7:0] gcr_io_wdata,
    input  wire [7:0] port_wdata,
    input  wire [7:0] px_rdata,
    input  wire [7:0] sidcv_wdata,
    input  wire [7:0] snp_dack_tag,
    input  wire [7:0] snp_rack_tag,
    input  wire [7:0] snp_tag,
    input  wire [7:0] turbo_en,
    input  wire [7:0] turbo_prefer,
    input  wire [9:0] cram_addr,
    output wire IEC_ATN_O,
    output wire IEC_CLOCK_O,
    output wire IEC_DATA_O,
    output wire SLOT_ADDRDIR,
    output wire SLOT_ADDROEn,
    output wire SLOT_BA,
    output wire SLOT_DATADIR,
    output wire SLOT_DATAOEn,
    output wire SLOT_DOTCLK,
    output wire SLOT_IO1n,
    output wire SLOT_IO2n,
    output wire SLOT_PHI2,
    output wire SLOT_ROMHn,
    output wire SLOT_ROMLn,
    output wire ap_req,
    output wire c2n_motor_en,
    output wire c2n_motor_o,
    output wire c2n_read_en,
    output wire c2n_read_o,
    output wire c2n_sense_o,
    output wire c2n_write_en,
    output wire c2n_write_o,
    output wire c64_atn_o,
    output wire c64_ce,
    output wire c64_clk_o,
    output wire c64_data_o,
    output wire c64_halted,
    output wire c_en,
    output wire c_wdf_wren,
    output wire cart_active,
    output wire cw_ack,
    output wire cw_irq,
    output wire d7ff_ev,
    output wire dbg_ev,
    output wire dbg_own,
    output wire dbg_stop,
    output wire dma_done_tgl,
    output wire drv_clk_o,
    output wire drv_data_o,
    output wire drv_io_ack,
    output wire drv_io_nc,
    output wire drv_tgl,
    output wire drv_we,
    output wire e_en,
    output wire e_wdf_wren,
    output wire gate_frz,
    output wire gcr_io_ack,
    output wire gcr_io_nc,
    output wire paddle_adj_en,
    output wire paddle_adj_o,
    output wire paddle_dis_en,
    output wire paddle_dis_o,
    output wire pp_eof,
    output wire pp_req,
    output wire pp_valid,
    output wire px_re,
    output wire px_we,
    output wire reu_cmd_valid,
    output wire reu_cmd_we,
    output wire sid_sock1_n,
    output wire sid_sock2_n,
    output wire sid_sock_addr,
    output wire slot_ahi_t,
    output wire slot_d_t,
    output wire slot_rst_o,
    output wire slot_rw,
    output wire smp_f_tgl,
    output wire trx_j_rvalid,
    output wire win_cram_use,
    output wire win_port_rom,
    output wire win_port_use,
    output wire win_port_we,
    output wire [127:0] c_wdf_data,
    output wire [127:0] e_wdf_data,
    output wire [15:0] ap_addr,
    output wire [15:0] c_wdf_mask,
    output wire [15:0] e_wdf_mask,
    output wire [15:0] reu_wdata,
    output wire [15:0] slot_a,
    output wire [15:0] tx_view,
    output wire [15:0] win_port_addr,
    output wire [1:0] reu_wdata_we,
    output wire [23:0] reu_cmd_addr,
    output wire [255:0] drive_dbg,
    output wire [25:0] drv_addr,
    output wire [26:0] c_addr,
    output wire [26:0] e_addr,
    output wire [26:0] smp_f_addr,
    output wire [2:0] c_cmd,
    output wire [2:0] drive_leds_n,
    output wire [2:0] e_cmd,
    output wire [31:0] drv_wdata,
    output wire [31:0] trx_j_rdata,
    output wire [3:0] cram_rdata,
    output wire [3:0] drv_be,
    output wire [3:0] pix_color,
    output wire [4:0] c64_leds,
    output wire [7:0] ap_wdata,
    output wire [7:0] cw_rdata,
    output wire [7:0] d7ff_data,
    output wire [7:0] dma_rdata_q,
    output wire [7:0] drv_io_rdata,
    output wire [7:0] gcr_io_rdata,
    output wire [7:0] pp_data,
    output wire [7:0] ram_rdata,
    output wire [7:0] sid_lv_data,
    output wire [7:0] slot_d_o,
    output wire [7:0] win_port_wdata,
    output wire [8:0] pix_y,
    output wire [9:0] pix_x,
    output wire [9:0] win_cram_addr,
    output wire signed [23:0] audio_l,
    output wire signed [23:0] audio_r
);

    // ---------------------------------------------------------------- the machine: the clock and its gate, the registers
    // CTRL (0x0A0): b0 reset hold (the app's init hook sets it, its release hook clears it: Reset and Restart Core, app/lib/msx.cc), b1 halt, b2 load hold
    // (the load sequence of docs/specs/msx-architecture.md 9.5). PICTURE (0x0A2): kept by msx_regs, no consumer since msx_fbw (the app stops binding it).
    // VMODE (0x0A1) b0: the 60 Hz raster (below).
    // The halt line is the host's rule: c64_halt_req carries the app's stop (blocks/host/top.v: c64_halt_req = machine_ctl[3] | (app_stop & app_pause)),
    // so never OR app_pause (a permission, 1 on the board the whole time) or app_stop into it: the machine would be held from power-on.
    // The line meets the machine in rtl/msx_clk.v: its gate stops msx_clk under it, unless the machine is held in reset (CTRL b0 or b2), and STATUS b1 and
    // c64_halted (the base's freeze waits for them, coreapp freeze.cc) say "held" only when the gate has seen the halt: halt && (acknowledged || no lock).
    localparam [7:0] VARIANT = 8'd1;                   // 1 MSX1 (this core), 2 MSX2/2+ (msx2: the generator's literal)
    wire [7:0]  ctrl, vmode, picture;
    wire        halt = c64_halt_req | mc_halt_s[1] | machine_ctl[1] | ctrl[1];
    reg         halt_q = 1'b0;
    always @(posedge cpu_clk) halt_q <= halt;
    wire        msx_free, msx_clk, rst_core, m_load_hold, m_reset_hold, locked_c, ack_c, load_done_c;
    wire [31:0] msx_hz, held_clks, frames;
    wire [9:0]  kx_data;
    wire        kx_tgl, kx_ack_tgl, sw_tgl, sw_ack_tgl;
    wire [127:0] sw_x, ms_status;
    wire [10:0] ps2_key;
    wire [63:0] rt_x;
    wire        rt_tgl, rt_ack_tgl;
    wire [64:0] rtc;
    wire        mem_stall, mem_idle_c;                 // block 5 (msx_mem, below): the cache's miss / the write queue, and STATUS b7
    wire        dev_win;                               // block 7 (msx_devram inside msx_top, below): the device-RAM window keeps the gate open
    wire        held = halt_q & (ack_c | ~locked_c);
    msx_clk clk_i (
        .cpu_clk(cpu_clk), .cpu_rst(cpu_rst),
        .halt(halt_q), .reset_hold(ctrl[0]), .load_hold(ctrl[2]), .locked_c(locked_c), .ack_c(ack_c), .load_done_c(load_done_c),
        .msx_hz(msx_hz), .held_clks(held_clks),
        .kx_data(kx_data), .kx_tgl(kx_tgl), .kx_ack_tgl(kx_ack_tgl), .sw_x(sw_x), .sw_tgl(sw_tgl), .sw_ack_tgl(sw_ack_tgl),
        .stall(mem_stall), .dev_win(dev_win),              // WP3b / WP7: the cache's miss and the write queue; WP-R2: the device-RAM window (msx_devram, msx_free)
        .msx_free(msx_free), .msx_clk(msx_clk), .rst_core(rst_core),
        .rt_x(rt_x), .rt_tgl(rt_tgl), .rt_ack_tgl(rt_ack_tgl),
        .m_load_hold(m_load_hold), .m_reset_hold(m_reset_hold), .ps2_key(ps2_key), .status(ms_status), .rtc(rtc)
    );
    wire        led_kana, led_caps;                    // msx_top's LEDs (machine)
    (* ASYNC_REG = "TRUE" *) reg [1:0] kana_s = 2'b00, caps_s = 2'b00;      // the LEDs of the machine, on msx_clk: quasi-static
    always @(posedge cpu_clk) begin kana_s <= {kana_s[0], led_kana}; caps_s <= {caps_s[0], led_caps}; end
    assign c64_halted = held;
    assign c64_leds = 5'd0;
    // STATUS (0x0A4): b0 in reset, b1 held, b2 locked, b3 load done, [b4 key busy: msx_regs.v], b5 KANA, b6 CAPS, b7 no machine write in flight and no invalidate under way (msx_mem)
    wire [7:0] status = {mem_idle_c, caps_s[1], kana_s[1], 1'b0, load_done_c, locked_c, held, ctrl[0] | ctrl[2] | ~locked_c};

    // ---------------------------------------------------------------- the window the app reads (0x101A0000, app/gateware.toml)
    wire [31:0] fb_base, fb_stride;
    wire [7:0]  fb_latest, fb_seq;
    wire [15:0] fb_over;
    // the register block's read port is shared with the JTAG read of the window (rtl/msx_jrd.v): it reads in clocks the app leaves free,
    // and the ack of its reads is not the app's
    wire        j_re, j_ack, regs_ack;
    wire [16:0] j_addr;
    // the loader bus of 9.5 (cpu_clk; the byte map is WP-R1's) and INVAL (WP7)
    // the forwarded ranges of 9.5 (msx_regs.v header): each block owns its registers on its bus, on cpu_clk. The read data of a block that is not merged yet
    // is 0 (reserved offsets read 0); docs/handover/integrator-plan.md says where each bus lands.
    wire        fw_pend;
    wire [12:0] fw_addr;
    wire [7:0]  fw_wdata;
    wire        ms_we, ms_re, mm_we, mm_re, dk_we, dk_re, nv_we, nv_re;
    wire [7:0]  nv_rdata;
    wire [7:0]  ms_rdata;
    wire [7:0]  dk_rdata;
    wire [7:0]  mm_rdata;
    wire        ld_we, inval;
    wire [11:0] ld_addr;
    wire [7:0]  ld_wdata;
    msx_regs #(.ID(32'h4358534D), .VARIANT(VARIANT), .GEOM_LINES(16'd576), .PIX_W(16'd576)) regs (     // ID "MSXC", byte 0 first
        .clk(cpu_clk), .we(cw_we), .re(cw_re | j_re), .addr(j_re ? j_addr : cw_addr), .wdata(cw_wdata), .rdata(cw_rdata), .ack(regs_ack), .irq(cw_irq),
        .build(usr_access), .ddr_cal(ddr_cal), .px_we(px_we), .px_re(px_re), .px_rdata(px_rdata),
        .ev_vsync(px_ev_vsync), .ev_flip(px_ev_flip), .ctrl(ctrl), .vmode(vmode), .picture(picture), .status(status), .info(frames),
        .fb_latest(fb_latest), .fb_seq(fb_seq), .fb_over(fb_over), .fb_base(fb_base), .fb_stride(fb_stride),
        .inval(inval), .ld_we(ld_we), .ld_addr(ld_addr), .ld_wdata(ld_wdata),
        .kx_data(kx_data), .kx_tgl(kx_tgl), .kx_ack_tgl(kx_ack_tgl), .sw_x(sw_x), .sw_tgl(sw_tgl), .sw_ack_tgl(sw_ack_tgl),
        .msx_hz(msx_hz), .held_clks(held_clks),
        .rt_x(rt_x), .rt_tgl(rt_tgl), .rt_ack_tgl(rt_ack_tgl),
        .jtag_rd(j_re), .fw_pend(fw_pend), .fw_addr(fw_addr), .fw_wdata(fw_wdata),
        .ms_we(ms_we), .ms_re(ms_re), .ms_rdata(ms_rdata), .mm_we(mm_we), .mm_re(mm_re), .mm_rdata(mm_rdata),
        .dk_we(dk_we), .dk_re(dk_re), .dk_rdata(dk_rdata), .nv_we(nv_we), .nv_re(nv_re), .nv_rdata(nv_rdata)
    );
    assign cw_ack = regs_ack & ~j_ack;
    // trxdbg's `trx <off>` (MultiCore tools/trxdbg.sh): the window over JTAG, read only; out with the host's debug master (features without "jtag")
    msx_jrd jrd (
        .sys_clk(sys_clk), .dbg_addr(dbg_addr), .dbg_re(dbg_re), .dbg_we(dbg_we), .dbg_wdata(dbg_wdata), .dbg_trx_sel(dbg_trx_sel),
        .j_rdata(trx_j_rdata), .j_rvalid(trx_j_rvalid),
        .cpu_clk(cpu_clk), .cw_re(cw_re | fw_pend), .cw_we(cw_we), .j_re(j_re), .j_addr(j_addr), .rdata(cw_rdata), .j_ack(j_ack)
    );

    wire        video_ce_pix, video_hblank, video_vblank, video_interlace, video_f1;
    wire [7:0]  video_r, video_g, video_b;
    wire [15:0] audio_l16, audio_r16;
    wire [5:0]  joy_a, joy_b;
    wire [24:0] ps2_mouse;
    // ---------------------------------------------------------------- block 5: the memory (rtl/msx_mem.v cache + write queue, rtl/msx_ddr.v hub, rtl/msx_avl.sv Avalon slave of ddram.sv)
    wire        dd_fq_we, dd_cc_tgl, cpu_acc_start;
    wire [167:0] dd_fq_wd;  wire [4:0] dd_fq_cnt;  wire [127:0] dd_cc_line;
    wire [26:0] t_size;  wire t_go, t_clr;  wire [7:0] t_stat;
    wire        tp_req, tp_we, tp_done;  wire [22:0] tp_line;  wire [127:0] tp_wdata, rd_line;  wire [15:0] tp_mask;
    wire [26:0] c1_addr, c2_addr;  wire [7:0] c1_data, c2_data, c1_q, c2_q, c3_q;  wire c1_rnw, c2_rnw, c1_ram_cs, c2_ram_cs, c1_ready, c2_ready, c3_ready, c1_done, c2_done, c3_done;
    wire        ddram_busy, ddram_dout_ready, ddram_rd, ddram_we, io_dl;  wire [7:0] ddram_burst, ddram_be;  wire [28:0] ddram_addr;  wire [63:0] ddram_dout, ddram_din;
    wire [15:0] io_idx;  wire [26:0] io_addr;
    // the sector buffer's hub client (block 8, R4a): msx_secbuf's sb_* below
    wire        sb_req, sb_we, sb_done;  wire [22:0] sb_line;  wire [127:0] sb_wdata;  wire [15:0] sb_mask;
    msx_mem mem (.fclk(msx_free), .cpu_clk(cpu_clk),
        .ch1_addr(c1_addr), .ch1_data(c1_data), .ch1_rnw(c1_rnw), .ch1_ram_cs(c1_ram_cs), .ch1_q(c1_q), .ch1_ready(c1_ready), .ch1_done(c1_done),
        .ch2_addr(c2_addr), .ch2_data(c2_data), .ch2_rnw(c2_rnw), .ch2_ram_cs(c2_ram_cs), .ch2_q(c2_q), .ch2_ready(c2_ready), .ch2_done(c2_done),
        .ch3_q(c3_q), .ch3_ready(c3_ready), .ch3_done(c3_done),
        .acc_start(cpu_acc_start), .stall(mem_stall),
        .bypass_c(ctrl[3]), .inval_c(inval), .wr_idle_c(mem_idle_c),
        .mm_we(mm_we), .mm_re(mm_re), .fw_addr(fw_addr), .fw_wdata(fw_wdata), .mm_rdata(mm_rdata),
        .tape_size(t_size), .tape_go_tgl(t_go), .tape_clr_tgl(t_clr), .tape_stat(t_stat),
        .fq_we(dd_fq_we), .fq_wd(dd_fq_wd), .fq_cnt(dd_fq_cnt), .cc_done_tgl(dd_cc_tgl), .cc_line(dd_cc_line));
    msx_ddr ddr (.fclk(msx_free), .ui_clk(ui_clk), .ui_rst(ui_rst),
        .fq_we(dd_fq_we), .fq_wd(dd_fq_wd), .fq_cnt(dd_fq_cnt), .cc_done_tgl(dd_cc_tgl), .cc_line(dd_cc_line),
        .tp_req(tp_req), .tp_we(tp_we), .tp_line(tp_line), .tp_wdata(tp_wdata), .tp_mask(tp_mask), .tp_done(tp_done),
        .sb_req(sb_req), .sb_we(sb_we), .sb_line(sb_line), .sb_wdata(sb_wdata), .sb_mask(sb_mask), .sb_done(sb_done), .rd_line(rd_line),
        .c_addr(c_addr), .c_cmd(c_cmd), .c_en(c_en), .c_rdy(c_rdy), .c_wdf_data(c_wdf_data), .c_wdf_mask(c_wdf_mask), .c_wdf_wren(c_wdf_wren),
        .c_wdf_rdy(c_wdf_rdy), .c_rd_data(c_rd_data), .c_rd_valid(c_rd_valid));
    msx_avl avl (.msx_clk(msx_clk), .ui_clk(ui_clk), .ui_rst(ui_rst), .cpu_clk(cpu_clk),
        .DDRAM_BUSY(ddram_busy), .DDRAM_BURSTCNT(ddram_burst), .DDRAM_ADDR(ddram_addr), .DDRAM_DOUT(ddram_dout), .DDRAM_DOUT_READY(ddram_dout_ready),
        .DDRAM_RD(ddram_rd), .DDRAM_DIN(ddram_din), .DDRAM_BE(ddram_be), .DDRAM_WE(ddram_we),
        .ioctl_download(io_dl), .ioctl_index(io_idx), .ioctl_addr(io_addr),
        .tape_size(t_size), .tape_go_tgl(t_go), .tape_clr_tgl(t_clr), .tape_stat(t_stat),
        .tp_req(tp_req), .tp_we(tp_we), .tp_line(tp_line), .tp_wdata(tp_wdata), .tp_mask(tp_mask), .tp_done(tp_done), .rd_line(rd_line));

    // ---------------------------------------------------------------- block 8: the sector buffer (rtl/own/msx_secbuf.sv) and, in dev_FDC, the WD279x face (rtl/own/msx_wdface.sv)
    // msx_secbuf: the engine on msx_free, the page RAM and the faces' port on msx_clk, the DISK registers (100-13F, the dk bus) on cpu_clk, the hub client on ui_clk
    wire        fd_t_ms, fd_t_byte, fd_t_rot0, fd_t_idxw, fd_sp_req, fd_sp_drv, fd_sp_ack, fd_sp_we;
    wire [1:0]  fd_en, fd_d_present, fd_d_ds, fd_d_spt8, fd_d_ro, fd_d_gen, fd_sp_op;
    wire [11:0] fd_sp_lba;  wire [8:0] fd_sp_ra, fd_sp_wa;  wire [7:0] fd_sp_rq, fd_sp_wd;
    wire [127:0] sb_rdata = rd_line;
    msx_secbuf sb (
        .clk(msx_clk), .clk_free(msx_free), .rst_free(rst_core),
        .t_ms(fd_t_ms), .t_byte(fd_t_byte), .t_rot0(fd_t_rot0), .t_idxw(fd_t_idxw),
        .fdd_en(fd_en), .d_present(fd_d_present), .d_ds(fd_d_ds), .d_spt8(fd_d_spt8), .d_ro(fd_d_ro), .d_gen(fd_d_gen),
        .f_req(fd_sp_req), .f_op(fd_sp_op), .f_drv(fd_sp_drv), .f_lba(fd_sp_lba), .f_ack(fd_sp_ack),
        .f_ra(fd_sp_ra), .f_rq(fd_sp_rq), .f_we(fd_sp_we), .f_wa(fd_sp_wa), .f_wd(fd_sp_wd),
        .cpu_clk(cpu_clk), .dk_we(dk_we), .dk_re(dk_re), .fw_addr(fw_addr[5:0]), .fw_wdata(fw_wdata), .dk_rdata(dk_rdata),
        .ui_clk(ui_clk), .ui_rst(ui_rst),
        .sb_req(sb_req), .sb_we(sb_we), .sb_line(sb_line), .sb_wdata(sb_wdata), .sb_mask(sb_mask), .sb_done(sb_done), .sb_rdata(sb_rdata)
    );

    // ---------------------------------------------------------------- the machine (msx_top) and the bundle of 9.5
    // Every block of milestone 1 is merged: the clock, the reset, the status word, the key event, the loader bus and the load hold, the LEDs and the RTC (WP3a's bundle), the memory channels and the
    // DDR2 staging (block 5), video, audio, joysticks and mouse (block 6), the NV port (block 7), the sector side (blocks 8/9). The two inputs the host has no source for are 0: osd_status, tape_adc.
    msx_top machine (
        .clk(msx_clk), .rst_core_async(rst_core), .reset(),
        .cpu_clk(cpu_clk), .ld_we(ld_we), .ld_addr(ld_addr), .ld_wdata(ld_wdata), .load_hold(m_load_hold),
        .status(ms_status), .status_menumask(), .info_req(), .info(),
        .ps2_key(ps2_key), .ps2_mouse(ps2_mouse), .joy_a(joy_a), .joy_b(joy_b),
        .ioctl_download(io_dl), .ioctl_index(io_idx), .ioctl_addr(io_addr), .rtc(rtc), .osd_status(1'b0), .tape_adc(1'b0),
        .video_r(video_r), .video_g(video_g), .video_b(video_b), .video_de(), .video_hs(), .video_vs(), .video_hblank(video_hblank), .video_vblank(video_vblank), .video_ce_pix(video_ce_pix),
        .video_interlace(video_interlace), .video_f1(video_f1), .audio_l(audio_l16), .audio_r(audio_r16),
        .led_turbo(), .led_pause(), .led_fdd(), .led_caps(led_caps), .led_kana(led_kana), .led_r800(), .pause(),
        .ch1_addr(c1_addr), .ch1_data(c1_data), .ch1_rnw(c1_rnw), .ch1_sram_cs(), .ch1_ram_cs(c1_ram_cs), .ch1_q(c1_q), .ch1_ready(c1_ready), .ch1_done(c1_done),
        .ch2_addr(c2_addr), .ch2_data(c2_data), .ch2_rnw(c2_rnw), .ch2_sram_cs(), .ch2_ram_cs(c2_ram_cs), .ch2_q(c2_q), .ch2_ready(c2_ready), .ch2_done(c2_done),
        .ch3_addr(), .ch3_data(), .ch3_rnw(), .ch3_sram_cs(), .ch3_ram_cs(), .ch3_q(c3_q), .ch3_ready(c3_ready), .ch3_done(c3_done),
        .cpu_phase(), .cpu_phase_next(), .cpu_acc_start(cpu_acc_start), .cpu_mem_free(),
        .DDRAM_BUSY(ddram_busy), .DDRAM_BURSTCNT(ddram_burst), .DDRAM_ADDR(ddram_addr), .DDRAM_DOUT(ddram_dout), .DDRAM_DOUT_READY(ddram_dout_ready),
        .DDRAM_RD(ddram_rd), .DDRAM_DIN(ddram_din), .DDRAM_BE(ddram_be), .DDRAM_WE(ddram_we),
        .nv_we(nv_we), .nv_re(nv_re), .nv_addr(fw_addr), .nv_wdata(fw_wdata), .nv_rdata(nv_rdata), .msx_free(msx_free), .dev_win(dev_win),
        .nv_busy(), .upload_busy(), .nv_dirty(),
        .fdd_en(fd_en),
        .fdd_t_ms(fd_t_ms), .fdd_t_byte(fd_t_byte), .fdd_t_rot0(fd_t_rot0), .fdd_t_idxw(fd_t_idxw),
        .fdd_d_present(fd_d_present), .fdd_d_ds(fd_d_ds), .fdd_d_spt8(fd_d_spt8), .fdd_d_ro(fd_d_ro), .fdd_d_gen(fd_d_gen),
        .fdd_sp_req(fd_sp_req), .fdd_sp_op(fd_sp_op), .fdd_sp_drv(fd_sp_drv), .fdd_sp_lba(fd_sp_lba), .fdd_sp_ack(fd_sp_ack),
        .fdd_sp_ra(fd_sp_ra), .fdd_sp_rq(fd_sp_rq), .fdd_sp_we(fd_sp_we), .fdd_sp_wa(fd_sp_wa), .fdd_sp_wd(fd_sp_wd)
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

    // ---------------------------------------------------------------- block 6: the picture, the sound, the input (rtl/msx_fbw.v, msx_audio.v, msx_input.v)
    // msx_fbw takes the machine's video bus on msx_clk and writes the four RGB565 buffers of 576 x 576 into the DDR2 through the port e_* (ui_clk). Its reset is msx_clk-synchronous: rst_core
    // (msx_free, asynchronous) goes through two flops of msx_clk (ASYNC_REG) and meets the machine's resets.
    (* ASYNC_REG = "TRUE" *) reg [1:0] fbw_rs = 2'b11;
    always @(posedge msx_clk or posedge rst_core)
        if (rst_core) fbw_rs <= 2'b11;
        else fbw_rs <= {fbw_rs[0], 1'b0};
    wire        fbw_rst = fbw_rs[1] | m_reset_hold | m_load_hold;
    msx_fbw #(.COLS(576), .ROWS(576)) fbw (
        .clk(msx_clk), .rst(fbw_rst),
        .ce_pix(video_ce_pix), .vr(video_r), .vg(video_g), .vb(video_b), .hblank(video_hblank), .vblank(video_vblank),
        .interlace(video_interlace), .f1(video_f1),
        .frames(frames), .overruns(fb_over),
        .fb_base(fb_base), .fb_stride(fb_stride),
        .ui_clk(ui_clk), .ui_rst(ui_rst), .fb_latest(fb_latest), .fb_seq(fb_seq),
        .e_addr(e_addr), .e_cmd(e_cmd), .e_en(e_en), .e_rdy(e_rdy),
        .e_wdf_data(e_wdf_data), .e_wdf_mask(e_wdf_mask), .e_wdf_wren(e_wdf_wren)
    );
    msx_audio aud (.clk(msx_clk), .l_in(audio_l16), .r_in(audio_r16), .mute(held), .mclk(mclk), .asen(audio_sample_en), .audio_l(audio_l), .audio_r(audio_r));
    msx_input inp (
        .cpu_clk(cpu_clk), .cpu_rst(cpu_rst), .we(ms_we), .re(ms_re), .addr(fw_addr[3:0]), .wdata(fw_wdata), .rdata(ms_rdata),
        .c64_joy1(c64_joy1), .c64_joy2(c64_joy2), .clk(msx_clk), .joy_a(joy_a), .joy_b(joy_b), .ps2_mouse(ps2_mouse)
    );

    // ---------------------------------------------------------------- the raster signal on pix_color / pix_x / pix_y (host wiring, not the machine's)
    // Colour 0, never stops. It is not the machine's raster (the VDP's is) and not tied to the picture. The picture reaches HDMI only through
    // the frame buffer (msx_fbw.v -> DDR2 -> the host's pixel layer), at the HDMI rate of Picture, whatever rate the machine runs at; nothing on HDMI
    // locks to this raster (the VIC path that does is the C64 cores': top.v passes c64_type 0). What reads it: the A/V port with its standard on Auto
    // counts the lines per frame of pix_y (av_rgb.v, s60): 288 or more = 50 Hz, fewer = 60 Hz (the menu on the A/V port too); and the pixel layer's still.
    // It follows VMODE b0 (the app's "Video system", app/lib/msx.cc), not vmode_sys: the app sets the System Mode with picture_set_system alone and
    // writes no C64_VIDEOFORMAT (that moves sys_clk, the HDMI synthesizer's reference: HDMI at 62 Hz or 52 Hz; core-example #8), so vmode_sys stays PAL
    // and sys_clk at PAL's 31.53 MHz. 60 Hz: 501 x 263 dots of 4 sys_clk = 2004 x 263 = 59.82 Hz, the line av_rgb.v makes for (s60, vmode 0) (HT4 2004);
    // 50 Hz: 504 x 312 = 2016 x 312 = 50.12 Hz. VMODE is cpu_clk's: two flops into sys_clk. dx is 10 bits, so a longer line (520 dots) is not cut.
    (* ASYNC_REG = "TRUE" *) reg [1:0] r60_s = 2'b00;
    always @(posedge sys_clk) r60_s <= {r60_s[0], vmode[0]};
    wire       r60 = r60_s[1];
    reg [1:0] dph = 2'd0;
    reg [9:0] dx = 10'd0;
    reg [8:0] dy = 9'd0;
    always @(posedge sys_clk) begin
        dph <= dph + 2'd1;
        if (dph == 2'd3) begin
            if (dx >= (r60 ? 10'd500 : 10'd503)) begin
                dx <= 10'd0;
                dy <= (dy >= (r60 ? 9'd262 : 9'd311)) ? 9'd0 : dy + 9'd1;
            end else dx <= dx + 10'd1;
        end
    end
    assign pix_color = 4'd0;
    assign pix_x = dx;
    assign pix_y = dy;

    // ---------------------------------------------------------------- a load on every clock port (MultiCore's DDT cores do the same)
    msx_clk_load ld_gclk (.clk(c64_gclk));
    msx_clk_load ld_sid2 (.clk(sid2x_clk));
    msx_clk_load ld_adc  (.clk(adc_bclk));

    assign c64_ce = 1'b1;               // the enable of the host's c64_gclk gate: 0 would stop that clock
    assign gate_frz = 1'b1;             // the app's C64_STOP may pause the core (top.v: app_pause = gate_frz & !machine_ctl[4])

    // ---------------------------------------------------------------- idle values (the host decoupler's, MultiCore host/top.v)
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
    assign paddle_adj_en = 1'b0;
    assign paddle_adj_o = 1'b0;
    assign paddle_dis_en = 1'b0;
    assign paddle_dis_o = 1'b0;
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
    assign c2n_motor_en = 1'b0;
    assign c2n_motor_o = 1'b0;
    assign c2n_read_en = 1'b0;
    assign c2n_read_o = 1'b0;
    assign c2n_sense_o = 1'b0;
    assign c2n_write_en = 1'b0;
    assign c2n_write_o = 1'b0;
    assign tx_view = 16'd0;
    assign win_cram_addr = 10'd0;
    assign win_cram_use = 1'b0;
    assign win_port_addr = 16'd0;
    assign win_port_rom = 1'b0;
    assign win_port_use = 1'b0;
    assign win_port_wdata = 8'd0;
    assign win_port_we = 1'b0;

endmodule
`default_nettype wire
