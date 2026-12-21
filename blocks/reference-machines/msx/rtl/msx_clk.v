// SPDX-License-Identifier: GPL-3.0-or-later
// The MSX core's clock, its gate and the crossings into the machine's clock (docs/specs/msx-architecture.md 2.3, 3.3, 9.5). Own file of this core.
//
// Three clocks meet here:
//   cpu_clk    the host's 100 MHz: the register window (msx_regs.v), CTRL, the crossings' request sides.
//   msx_free   the fifth MMCM of the XC7A50T (the host uses four) from cpu_clk, DIVCLK 5, MULT_F 47.25, CLKOUT0_DIVIDE_F 44: VCO 945 MHz, 21.477273 MHz
//              = 6 x 315 / 88 MHz exactly, so 0 ppm against cpu_clk (core-guide, "A clock of the core's own": RST = cpu_rst, the domain held in
//              reset until LOCKED, two flops). Never stopped while the MMCM runs: the gate, the status word's capture, the statistics.
//   msx_clk    a BUFGCE copy of the same MMCM output, CE = `run`: the machine's clock, which stops while the machine is held (the pattern of the
//              host's own gates, blocks/host/top.v:198-202). Everything of msx_top, the ends of the key and load-hold crossings.
// The gate (3.3):  run = locked && !stall && !(halt && !hold && !dev_win), combinational from msx_free's flops (and `stall`, the cache's miss and the
// write queue, WP3b and WP7, tied 0 until they exist). `halt` is the layer2's halt line (never app_pause), `hold` = CTRL b0 or b2: a machine in reset
// keeps its clock under the menu's freeze, because a reset needs clocks to reach it and the device SRAMs need >= 2,048 of them to be filled with FFh (9.5).
// `dev_win` is WP-R2's term (tied 0).
//
// The crossings, each for what it carries:
//   halt, hold   cpu_clk -> msx_free, two flops each; `ack_f` is halt_f once more, so it rises after the gate has seen the halt (ack_c back on cpu_clk).
//   CTRL b0, b2  cpu_clk -> msx_clk, two flops each (m_reset_hold = status[0], m_load_hold = upload_reset): quasi-static, the machine is in reset.
//   KEY / RAWKEY a toggle and ten bits from msx_regs.v (the data is set a cpu_clk before the toggle moves), three flops on msx_clk, an acknowledge back:
//                the next event is sent when the acknowledge has come, so none is lost whatever the gate does (the gate is shut under the menu's freeze).
//                ps2_key[10] is flipped by every event (hps_io's toggle); [9:0] is the KEY register's, the meaning is WP-R3's. A RAWKEY event arrives as
//                ps2_key[9:0] = {~release, 2'b00, code[6:0]} (msx_regs.v makes it: the vendored keyboard's {pressed, 00, code}).
//   status word  a request/acknowledge pair onto msx_free: the word is copied into sw_m when the request toggle is seen, whatever the gate does, and
//                the machine reads sw_m on msx_clk (the same clock, gated), so the whole word changes between two machine edges. msx_regs.v does not
//                send a second request before the acknowledge: a commit in flight is merged there. Bits that are not the app's are forced here: 0 is
//                CTRL b0, 27 the pause (our halt replaces it), 10 and 21 reset the machine directly (eject and reset are app actions), 38 starts the
//                save of nvram (R2's); all but bit 0 read 0.
//   RTC          as the status word: rt_x set a cpu_clk before rt_tgl moves, the pair onto msx_free, rtc[64] flips with the data (WP17).
//   statistics   msx_free counts its own edges and those with the gate shut; msx_regs.v's window of FREQ_WIN cpu_clk (1 s) asks for a snapshot of both
//                with a toggle; the snapshot goes back by a toggle: MSX_HZ = msx_free edges in that window (21,477,273 +- 1) and HELD = those with run low.
//                The counter keeps the MMCM and its buffers in the design until msx_top is in the flat flow (WP-M1); the machine-side load counter
//                keeps the BUFGCE.
// Machine-side STATUS b3 (load done) is set after >= 4,096 advanced msx_clk edges with m_load_hold high (twice the 2,048 that Matsushita's init_cnt
// needs, matsushita.sv:111-116) and cleared after two advanced edges with it low (msx_system.sv:188-189: sram_init is upload_reset registered once).
// A clock that does not advance counts nothing: the counters are on msx_clk itself.
`timescale 1ns / 1ps
module msx_clk #(
    parameter integer FREQ_WIN = 100000000          // cpu_clk clocks of the statistics window: 1 s at 100 MHz
) (
    input  wire         cpu_clk,
    input  wire         cpu_rst,
    // ---- cpu_clk side
    input  wire         halt,                       // registered halt line of the layer2
    input  wire         reset_hold,                 // CTRL b0
    input  wire         load_hold,                  // CTRL b2
    output wire         locked_c,                   // the MMCM has locked
    output wire         ack_c,                      // the gate has seen the halt
    output wire         load_done_c,                // STATUS b3
    output reg  [31:0]  msx_hz = 32'd0,
    output reg  [31:0]  held_clks = 32'd0,
    input  wire [9:0]   kx_data,                    // the key event on its way (msx_regs.v), valid while kx_tgl has not moved for a clock
    input  wire         kx_tgl,
    output wire         kx_ack_tgl,
    input  wire [127:0] sw_x,                       // the status word on its way
    input  wire         sw_tgl,
    output wire         sw_ack_tgl,
    input  wire [63:0]  rt_x,                       // the RTC on its way (msx_regs.v)
    input  wire         rt_tgl,
    output wire         rt_ack_tgl,
    // ---- msx_free side
    input  wire         stall,                      // WP3b / WP7: lookup && miss, or the write queue full (combinational from the compare)
    input  wire         dev_win,                    // WP-R2: the device-RAM window
    output wire         msx_free,
    output wire         msx_clk,
    output wire         rst_core,                   // msx_top's rst_core_async: the MMCM is not locked
    // ---- msx_clk side
    output wire         m_load_hold,                // upload_reset
    output wire         m_reset_hold,
    output reg  [10:0]  ps2_key = 11'd0,
    output wire [127:0] status,
    output wire [64:0]  rtc                         // hps_io's RTC word: [63:0] BCD, [64] flips with every set
);
    // ---------------------------------------------------------------- the clock
    wire fb, mmcm_o, locked;
    MMCME2_ADV #(
        .CLKIN1_PERIOD(10.0), .DIVCLK_DIVIDE(5), .CLKFBOUT_MULT_F(47.25),   // VCO 945 MHz
        .CLKOUT0_DIVIDE_F(44.0)                                            // 21.477273 MHz
    ) mmcm_msx (
        .CLKIN1(cpu_clk), .CLKIN2(1'b0), .CLKINSEL(1'b1), .CLKFBIN(fb), .CLKFBOUT(fb),
        .CLKOUT0(mmcm_o), .LOCKED(locked), .RST(cpu_rst), .PWRDWN(1'b0),
        .CLKOUT0B(), .CLKOUT1(), .CLKOUT1B(), .CLKOUT2(), .CLKOUT2B(), .CLKOUT3(),
        .CLKOUT3B(), .CLKOUT4(), .CLKOUT5(), .CLKOUT6(), .CLKFBOUTB(),
        .DCLK(1'b0), .DADDR(7'd0), .DI(16'd0), .DO(), .DEN(1'b0), .DWE(1'b0), .DRDY(),
        .PSCLK(1'b0), .PSEN(1'b0), .PSINCDEC(1'b0), .PSDONE(),
        .CLKINSTOPPED(), .CLKFBSTOPPED()
    );
    BUFG bg_free (.I(mmcm_o), .O(msx_free));

    // ---------------------------------------------------------------- msx_free: the gate
    // held in reset (async) until LOCKED, released through two flops: no lock, no run
    (* ASYNC_REG = "TRUE" *) reg [1:0] lk_f = 2'b00;
    always @(posedge msx_free or negedge locked)
        if (!locked) lk_f <= 2'b00;
        else lk_f <= {lk_f[0], 1'b1};
    (* ASYNC_REG = "TRUE" *) reg [1:0] halt_s = 2'b00, hold_s = 2'b00;
    reg  ack_f = 1'b0;
    wire halt_f = halt_s[1], hold_f = hold_s[1];
    always @(posedge msx_free) begin
        halt_s <= {halt_s[0], halt};
        hold_s <= {hold_s[0], reset_hold | load_hold};
        ack_f <= halt_f;
    end
    wire run = lk_f[1] & ~stall & ~(halt_f & ~hold_f & ~dev_win);
    BUFGCE bg_msx (.I(mmcm_o), .CE(run), .O(msx_clk));
    assign rst_core = ~lk_f[1];

    // back onto cpu_clk
    (* ASYNC_REG = "TRUE" *) reg [1:0] ack_s = 2'b00, lkc_s = 2'b00;
    always @(posedge cpu_clk) begin
        ack_s <= {ack_s[0], ack_f};
        lkc_s <= {lkc_s[0], locked};
    end
    assign ack_c = ack_s[1];
    assign locked_c = lkc_s[1];

    // ---------------------------------------------------------------- the status word (request / acknowledge onto msx_free)
    reg  [2:0]   st_s = 3'b000;
    reg  [127:0] sw_m = 128'd0;
    reg          sack = 1'b0;
    always @(posedge msx_free) begin
        st_s <= {st_s[1:0], sw_tgl};
        if (st_s[2] != st_s[1]) begin
            sw_m <= sw_x;                           // set a cpu_clk clock before sw_tgl moved: stable here
            sack <= st_s[1];
        end
    end
    assign sw_ack_tgl = sack;
    // the RTC: the same request / acknowledge pair as the status word, onto msx_free; rtc[64] flips with the data, which the machine reads on msx_clk
    // (the same clock, gated), so the word changes between two machine edges (rtc.sv samples the toggle on its own clock enable)
    reg  [2:0]   rs_s = 3'b000;
    reg  [64:0]  rt_m = 65'd0;
    reg          rack = 1'b0;
    always @(posedge msx_free) begin
        rs_s <= {rs_s[1:0], rt_tgl};
        if (rs_s[2] != rs_s[1]) begin
            rt_m <= {~rt_m[64], rt_x};              // set a cpu_clk clock before rt_tgl moved: stable here
            rack <= rs_s[1];
        end
    end
    assign rt_ack_tgl = rack;
    assign rtc = rt_m;
    // 0 CTRL b0 (m_reset_hold, below), 10 and 21 reset directly, 27 the pause, 38 the save of nvram
    localparam [127:0] FORCE0 = (128'd1 << 0) | (128'd1 << 10) | (128'd1 << 21) | (128'd1 << 27) | (128'd1 << 38);
    assign status = (sw_m & ~FORCE0) | {127'd0, m_reset_hold};

    // ---------------------------------------------------------------- msx_clk: the holds, the load counter, the key event
    (* ASYNC_REG = "TRUE" *) reg [1:0] rh_s = 2'b00, lh_s = 2'b00;
    (* ASYNC_REG = "TRUE" *) reg [2:0] kt_s = 3'b000;
    reg         kack = 1'b0, ld_done = 1'b0;
    reg  [12:0] lc = 13'd0;                         // advanced clocks with the load hold high, to 4,096
    reg  [1:0]  lo = 2'd0;                          // advanced clocks with it low, to 2
    always @(posedge msx_clk) begin
        rh_s <= {rh_s[0], reset_hold};
        lh_s <= {lh_s[0], load_hold};
        if (m_load_hold) begin
            lo <= 2'd0;
            if (lc != 13'd4096) lc <= lc + 13'd1;
            if (lc == 13'd4095) ld_done <= 1'b1;
        end else begin
            lc <= 13'd0;
            if (lo != 2'd2) lo <= lo + 2'd1;
            if (lo == 2'd1) ld_done <= 1'b0;
        end
        kt_s <= {kt_s[1:0], kx_tgl};
        if (kt_s[2] != kt_s[1]) begin
            ps2_key <= {~ps2_key[10], kx_data};     // set a cpu_clk clock before kx_tgl moved: stable here
            kack <= kt_s[1];
        end
    end
    assign m_load_hold = lh_s[1];
    assign m_reset_hold = rh_s[1];
    assign kx_ack_tgl = kack;
    (* ASYNC_REG = "TRUE" *) reg [1:0] ld_s = 2'b00;
    always @(posedge cpu_clk) ld_s <= {ld_s[0], ld_done};
    assign load_done_c = ld_s[1];

    // ---------------------------------------------------------------- statistics
    // cpu_clk: a window of FREQ_WIN clocks from the lock on, a toggle at its start and end; msx_free: the snapshot; cpu_clk: the difference
    reg  [26:0] wc = 27'd0;
    reg         m_tgl = 1'b0, lk_q = 1'b0, have_prev = 1'b0;
    (* ASYNC_REG = "TRUE" *) reg [2:0] dn_s = 3'b000;
    reg  [31:0] prev_f = 32'd0, prev_h = 32'd0;
    reg  [31:0] snap_f = 32'd0, snap_h = 32'd0;
    reg         dn_tgl = 1'b0;
    always @(posedge cpu_clk) begin
        lk_q <= locked_c;
        if (locked_c && !lk_q) begin
            m_tgl <= ~m_tgl; wc <= 27'd0; have_prev <= 1'b0;
        end else if (locked_c) begin
            wc <= wc + 27'd1;
            if (wc == FREQ_WIN - 1) begin m_tgl <= ~m_tgl; wc <= 27'd0; end
        end
        dn_s <= {dn_s[1:0], dn_tgl};
        if (dn_s[2] != dn_s[1]) begin
            if (have_prev) begin
                msx_hz <= snap_f - prev_f;
                held_clks <= snap_h - prev_h;
            end
            prev_f <= snap_f; prev_h <= snap_h; have_prev <= 1'b1;
        end
    end
    reg  [31:0] fcnt = 32'd0, hcnt = 32'd0;
    (* ASYNC_REG = "TRUE" *) reg [2:0] mt_s = 3'b000;
    reg         dn_go = 1'b0;
    always @(posedge msx_free) begin
        fcnt <= fcnt + 32'd1;
        if (!run) hcnt <= hcnt + 32'd1;
        mt_s <= {mt_s[1:0], m_tgl};
        dn_go <= 1'b0;
        if (mt_s[2] != mt_s[1]) begin
            snap_f <= fcnt; snap_h <= hcnt;         // stable until the next window's toggle
            dn_go <= 1'b1;
        end
        if (dn_go) dn_tgl <= ~dn_tgl;               // one msx_free after the snapshot
    end
endmodule
