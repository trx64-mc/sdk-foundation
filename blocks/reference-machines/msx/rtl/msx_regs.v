// SPDX-License-Identifier: GPL-3.0-or-later
// Made from the example core's file (cores/example/rtl/example_regs.v). Owned by this core, yours to change; it is not part of the host contract.
//
// The register block of the MSX core: the bytes at 0x101A0000 in the app's window cw_*, the part of the host's TRX IO block (blocks/common/trx_io.v)
// that the generic core application uses. The offsets are the ones of app/gateware.toml (TOML A); change both together. The map is
// docs/specs/msx-architecture.md 9.5; a reserved offset reads 0 and takes no write, its package fills it (the marks below).
// What this file fixes: the ID and VARIANT parameters, the geometry parameters GEOM_LINES and PIX_W (the picture's size, 16 bit each; layer2 passes the
// same numbers as msx_pixw's COLS and LINES), four frame buffers (FB_LATEST holds a 2 bit buffer number) and the reset values of FB_BASE and FB_STRIDE.
//   000-003 ID        the core's ID (parameter ID: four ASCII characters, byte 0 first)
//   004 CAPS 0xC0     b6 page 6 (pixel layer), b7 RGB565 pixel layer: the host's, forwarded below
//   005 CAPS2 0x02    b1 BUILD is there
//   006 CONTRACT      the layer-2 contract this core was written for (2)
//   008-00B BUILD     the bitstream's build stamp (USR_ACCESS)
//   010 IRQ_EN, 014 IRQ_CAUSE (W1C)   b7 page flip done (px_ev_flip), b6 video frame start (px_ev_vsync)
//   020-027 DDR_CAL   the host's DDR2 calibration
//   035-036 GEOM_LINES  lines of the frame buffer (16 bit)    037-038 PIX_W pixels per line of it (16 bit)
//   0A0 CTRL     RW   b0 reset hold (the app's init hook sets it, its release hook clears it), b1 halt (Freeze), b2 load hold (the load sequence of 9.5:
//                     it drives upload_reset, and with b0 it keeps the machine's clock running under the freeze). The app changes its own bits only.
//   0A1 VMODE    RW   b0 the 60 Hz raster on pix_x / pix_y (the app's "Video system": layer2_msx.v)
//   0A2 PICTURE  RW   b1:0 the test picture (the menu's "Test picture", a reg_bind setting)
//   CTRL, VMODE and PICTURE are three registers on purpose: the base writes a register that a reg_bind setting names as a whole, composed from
//   the settings bound to it (MultiCore coreapp/src/regset.cc regset_commit), at every start and change; a hold or a mode bit beside them would be cleared.
//   0A4 STATUS   R    b0 in reset (CTRL b0 or b2, or no lock), b1 held (the gate has seen the freeze: msx_clk.v), b2 MMCM locked, b3 load done (the
//                     machine side's, 4,096 advanced clocks with the load hold: msx_clk.v), b4 key busy (a KEY event not yet taken by the machine, or
//                     RAWKEY's queue not empty), b5 KANA LED, b6 CAPS LED, b7 no machine write in flight (WP3b / WP7; reads 1 until then)
//   0A5 VARIANT  R    1 MSX1 (`msx`), 2 MSX2/2+ (`msx2`): the parameter VARIANT, set by the generator; the app learns its bitstream here
//   0A6 INVAL    W    any write: `inval` for one clock (WP7's cache drops every line)
//   0A8-0AB INFO R    the core's own 32 bit word (this core: the frame counter of the test picture)
//   0B0-0B1 KEY  W    the machine's key event ps2_key[9:0]: 0B0 the low byte, 0B1 b1:0 the high bits; the write of 0B1 sends the event (the meaning of the
//                     ten bits is WP-R3's). Poll STATUS b4 before the next event: one pending event is kept, a second
//                     write over it replaces it.
//   0B2 RAWKEY   RW   W: one event {release, code} of the base's [rawkeys] into a queue of 16 on cpu_clk; R b0: room for 8 more (count <= 8), the
//                     base writes up to 8 only then (MultiCore coreapp/src/rawkeys.cc flush). The queue drains one event at a time into KEY's crossing as
//                     ps2_key[9:0] = {~release, 00, code[6:0]} (the vendored keyboard's {pressed, 00, code}), a pending KEY event first; the event in flight counts until the machine has taken it.
//   0B4-0BB MOUSE, PAD  RW  forwarded to msx_input (coder V, WP16) on the mouse bus below: 0B4-0B6 BTN, DX, DY; 0B8-0BB the two pad words of the base's [pad]
//   0C0 FB_LATEST R   b7 valid, b1:0 the buffer of the newest complete frame
//   0C1 FRAME_SEQ R   8 bit counter that changes with every complete frame
//   0C2-0C3 FB_OVERRUNS R   lines that could not be handed to the DDR2 side in time
//   0C4-0C7 FB_BASE   RW  DDR2 byte address of frame buffer 0 (default 0x01C00000: the REU block of the host)
//   0C8-0CB FB_STRIDE RW  bytes between the four frame buffers (default 0x00100000)
//   0D0-0DF STATUS_WORD RW  status[127:0], byte i = bits 8i+7..8i, a shadow on cpu_clk until SW_COMMIT
//   0E0 SW_COMMIT  RW W: any write = request: the 16 bytes are copied and taken by a request/acknowledge handshake into msx_free (msx_clk.v); a request
//                     while one is in flight is merged: when the acknowledge returns, the newest word goes out. R b0: in flight or pending.
//   0E4-0EB RTC  RW   rtc[63:0] (BCD, as hps_io's), a shadow on cpu_clk until 0EC: W any write = request (the shadow goes out by a request/acknowledge
//                     handshake into msx_free (msx_clk.v) and rtc[64] flips with it); a request while one is in flight is merged. R b0: in flight or pending.
//   0F0-0F7 TAPE (WP13) and 188-1BF STATS, the rest: forwarded to msx_mem (block 5, coder M) on the `mm` bus; 100-13F DISK: to msx_secbuf (WP-R4a), the
//                     `dk` bus; 140-17F NV and page 2: to msx_devram (WP-R2), the `nv` bus
//   180-183 MSX_HZ R   msx_free edges in the last second of cpu_clk (21,477,273 +- 1; 0 until two windows after the lock)   184-187 HELD R  those of
//                     them with the gate shut; 188-1BF forwarded to msx_mem (fills, writes, queue high water)
//   page 1 (0x1000-0x1FFF)   the loader page, write only: a write is forwarded as ld_we, ld_addr[11:0], ld_wdata[7:0] (cpu_clk, one clock after it) while
//                     CTRL b2 is set and dropped otherwise, so a stray write cannot reach a running machine (the byte map is WP-R1's)
//   page 2 (0x2000-0x2FFF) forwarded to msx_devram (WP-R2, the `nv` bus), page 6 (0x6000-0x6FFF) forwarded to the host's pixel layer (px_we, px_re, px_rdata)
//   everything else reads 0 and is acknowledged.
//
// The forwarded ranges (mouse, mm, dk, nv): a block outside this file owns the registers. Each bus is on cpu_clk and registered here: `x_we` and `x_re` are
// one-clock pulses, `x_addr` and `fw_wdata` hold the access (x_addr is the offset inside page 0, with bit 12 set for page 2, and `x_re` / `x_we` of
// one bus never rise in the same clock as another's). A write is taken at the clock `x_we` is high. A read: the owner registers `x_rdata` at the clock
// `x_re` is high (it is valid the clock after; a read with a side effect, a FIFO pop, happens at that clock), and this file acknowledges the read one clock
// later than its own registers (two clocks after `re`). A block whose data lives on another clock keeps a cpu_clk copy of it (a snapshot, as MSX_HZ
// is) and reads that. The JTAG read of the window (msx_jrd.v) reads no forwarded range (it would change the block: `jtag_rd`), and waits while a
// forwarded read is in flight (`fw_pend`).
`timescale 1ns / 1ps
module msx_regs #(
    parameter [31:0] ID = 32'h4358534D,         // "MSXC", byte 0 first
    parameter [7:0]  VARIANT = 8'd1,            // 1 MSX1 (msx), 2 MSX2/2+ (msx2)
    parameter [15:0] GEOM_LINES = 16'd256,
    parameter [15:0] PIX_W = 16'd352
) (
    input  wire        clk,                         // cpu_clk
    input  wire        we,
    input  wire        re,
    input  wire [16:0] addr,
    input  wire [7:0]  wdata,
    output wire [7:0]  rdata,
    output wire        ack,
    output wire        irq,
    input  wire [31:0] build,
    input  wire [63:0] ddr_cal,
    output wire        px_we,
    output wire        px_re,
    input  wire [7:0]  px_rdata,
    input  wire        ev_vsync,
    input  wire        ev_flip,
    output wire [7:0]  ctrl,
    output wire [7:0]  vmode,
    output wire [7:0]  picture,
    input  wire [7:0]  status,                      // STATUS b7:0 but b4 (this file's)
    input  wire [31:0] info,
    input  wire [7:0]  fb_latest,                   // from the frame writer's clock: a value counts when two samples in a row agree
    input  wire [7:0]  fb_seq,
    input  wire [15:0] fb_over,
    output wire [31:0] fb_base,
    output wire [31:0] fb_stride,
    output reg         inval = 1'b0,                // INVAL, one clock
    // the loader bus (page 1), cpu_clk
    output reg         ld_we = 1'b0,
    output reg  [11:0] ld_addr = 12'd0,
    output reg  [7:0]  ld_wdata = 8'd0,
    // the key event path (msx_clk.v crosses it)
    output reg  [9:0]  kx_data = 10'd0,
    output reg         kx_tgl = 1'b0,
    input  wire        kx_ack_tgl,
    // the status word (msx_clk.v crosses it)
    output reg  [127:0] sw_x = 128'd0,
    output reg         sw_tgl = 1'b0,
    input  wire        sw_ack_tgl,
    // the statistics (msx_clk.v)
    input  wire [31:0] msx_hz,
    input  wire [31:0] held_clks,
    // the RTC (msx_clk.v crosses it)
    output reg  [63:0] rt_x = 64'd0,
    output reg         rt_tgl = 1'b0,
    input  wire        rt_ack_tgl,
    // the forwarded ranges
    input  wire        jtag_rd,                     // `re` is the JTAG read's: a forwarded range answers 0 and is not read
    output wire        fw_pend,                     // a forwarded read is in flight: the JTAG read waits
    output reg  [12:0] fw_addr = 13'd0,             // offset inside page 0 (bit 12 clear) or page 2 (bit 12 set)
    output reg  [7:0]  fw_wdata = 8'd0,
    output reg         ms_we = 1'b0,
    output reg         ms_re = 1'b0,  // MOUSE 0B4-0BB (msx_input)
    input  wire [7:0]  ms_rdata,
    output reg         mm_we = 1'b0,
    output reg         mm_re = 1'b0,  // TAPE 0F0-0F7, STATS 188-1BF (msx_mem)
    input  wire [7:0]  mm_rdata,
    output reg         dk_we = 1'b0,
    output reg         dk_re = 1'b0,  // DISK 100-13F (msx_secbuf)
    input  wire [7:0]  dk_rdata,
    output reg         nv_we = 1'b0,
    output reg         nv_re = 1'b0,  // NV 140-17F and page 2 (msx_devram)
    input  wire [7:0]  nv_rdata
);
    // the offsets of app/gateware.toml (TOML A), copied here by hand: a register moved there moves here
    localparam [11:0] R_IDENT_ID = 12'h000;
    localparam [11:0] R_IDENT_CAPS = 12'h004;
    localparam [11:0] R_IDENT_CAPS2 = 12'h005;
    localparam [11:0] R_IDENT_CONTRACT = 12'h006;
    localparam [11:0] R_IDENT_BUILD = 12'h008;
    localparam [11:0] R_IRQ_IRQ_EN = 12'h010;
    localparam [11:0] R_IRQ_IRQ_CAUSE = 12'h014;
    localparam [11:0] R_DDR_CAL_DDR_CAL0 = 12'h020;
    localparam [11:0] R_DDR_CAL_DDR_CAL1 = 12'h024;
    localparam [11:0] R_GEOM_LINES = 12'h035;
    localparam [11:0] R_GEOM_PIX_W = 12'h037;
    localparam [11:0] R_MACHINE_CTRL = 12'h0A0;
    localparam [11:0] R_MACHINE_VMODE = 12'h0A1;
    localparam [11:0] R_MACHINE_PICTURE = 12'h0A2;
    localparam [11:0] R_MACHINE_STATUS = 12'h0A4;
    localparam [11:0] R_MACHINE_VARIANT = 12'h0A5;
    localparam [11:0] R_MACHINE_INVAL = 12'h0A6;
    localparam [11:0] R_MACHINE_FRAMES = 12'h0A8;
    localparam [11:0] R_KEY_LO = 12'h0B0;
    localparam [11:0] R_KEY_HI = 12'h0B1;
    localparam [11:0] R_KEY_RAWKEY = 12'h0B2;
    localparam [11:0] R_VIDEO_FB_LATEST = 12'h0C0;
    localparam [11:0] R_VIDEO_FRAME_SEQ = 12'h0C1;
    localparam [11:0] R_VIDEO_FB_OVERRUNS = 12'h0C2;
    localparam [11:0] R_VIDEO_FB_BASE = 12'h0C4;
    localparam [11:0] R_VIDEO_FB_STRIDE = 12'h0C8;
    localparam [11:0] R_STATUS_WORD_W0 = 12'h0D0;
    localparam [11:0] R_STATUS_WORD_COMMIT = 12'h0E0;
    localparam [11:0] R_RTC_LO = 12'h0E4;
    localparam [11:0] R_RTC_COMMIT = 12'h0EC;
    localparam [11:0] R_STATS_MSX_HZ = 12'h180;
    localparam [11:0] R_STATS_HELD = 12'h184;
    reg [7:0]  ctrl_r = 8'h00, vmode_r = 8'h00, picture_r = 8'h00;
    reg [31:0] fbb_r = 32'h01C00000, fbs_r = 32'h00100000;
    reg [7:0]  l_a = 8'd0, l_b = 8'd0, l_q = 8'd0, n_a = 8'd0, n_b = 8'd0, n_q = 8'd0;
    reg [15:0] o_a = 16'd0, o_b = 16'd0, o_q = 16'd0;
    reg [31:0] i_a = 32'd0, i_b = 32'd0, i_q = 32'd0;
    reg [7:0]  s_a = 8'd0, s_b = 8'd0, s_q = 8'd0;
    reg [7:0]  irq_en = 8'd0, cause = 8'd0;
    reg [7:0]  q = 8'd0;
    reg        q_p6 = 1'b0, ack_r = 1'b0;
    wire       win  = addr[16];
    wire [3:0] page = addr[15:12];
    wire [11:0] off = addr[11:0];
    wire [7:0] ev = {ev_flip, ev_vsync, 6'b000000};
    wire       wr0 = we && !win && page == 4'h0;

    // ---------------------------------------------------------------- the key event path: KEY (one pending event) and RAWKEY (a queue of 16)
    // One event at a time is in flight to msx_clk.v: its data is set, one cpu_clk later kx_tgl moves, and the machine's acknowledge toggle comes back
    // (kx_ack_tgl, two flops). A pending KEY event goes first. The RAWKEY event in flight stays in the queue until it is acknowledged, so the count
    // the app reads covers it. KEY holds one event: a KEY_HI write while one is still pending replaces it, so the app writes KEY only with STATUS b4 low
    // (app/lib/msxkbd.cc does); a KEY_HI write in the clock the pending event leaves for the crossing stays pending (key_hi_w).
    reg [7:0]  kstage = 8'd0;
    reg [9:0]  kdata = 10'd0;
    reg        kpend = 1'b0;
    reg [7:0]  rk_q [0:15];
    reg [3:0]  rk_wp = 4'd0, rk_rp = 4'd0;
    reg [4:0]  rk_cnt = 5'd0;
    reg [1:0]  kx_st = 2'd0;                         // 0 idle, 1 data set (the toggle moves next), 2 waiting for the acknowledge
    reg        kx_raw = 1'b0;                        // the event in flight is the queue's
    (* ASYNC_REG = "TRUE" *) reg [1:0] ka_s = 2'b00;
    wire       key_hi_w = wr0 && off == R_KEY_HI;
    wire       rk_push = wr0 && off == R_KEY_RAWKEY && rk_cnt != 5'd16;
    wire       rk_done = kx_st == 2'd2 && ka_s[1] == kx_tgl && kx_raw;
    wire       key_busy = kpend || kx_st != 2'd0 || rk_cnt != 5'd0;
    wire       rk_room = rk_cnt <= 5'd8;

    // ---------------------------------------------------------------- the status word: a shadow, committed by request / acknowledge
    reg [127:0] sw_sh = 128'd0;
    reg        sw_pend = 1'b0, sw_busy = 1'b0, sw_st = 1'b0;
    (* ASYNC_REG = "TRUE" *) reg [1:0] sa_s = 2'b00;
    wire       sw_commit = wr0 && off == R_STATUS_WORD_COMMIT;

    // ---------------------------------------------------------------- the RTC: a shadow, committed by request / acknowledge (as the status word)
    reg [63:0] rt_sh = 64'd0;
    reg        rt_pend = 1'b0, rt_busy = 1'b0, rt_st = 1'b0;
    (* ASYNC_REG = "TRUE" *) reg [1:0] ra_s = 2'b00;
    wire       rt_commit = wr0 && off == R_RTC_COMMIT;

    // ---------------------------------------------------------------- the forwarded ranges
    wire       in_p0 = !win && page == 4'h0;
    wire       in_p2 = !win && page == 4'h2;
    wire       sel_ms = in_p0 && (off[11:2] == 10'h02D || off[11:2] == 10'h02E);        // 0B4-0BB
    wire       sel_mm = in_p0 && (off[11:3] == 9'h01E || (off >= 12'h188 && off < 12'h1C0));   // 0F0-0F7, 188-1BF
    wire       sel_dk = in_p0 && off[11:6] == 6'h04;                                    // 100-13F
    wire       sel_nv = (in_p0 && off[11:6] == 6'h05) || in_p2;                         // 140-17F, page 2
    wire       sel_fw = sel_ms | sel_mm | sel_dk | sel_nv;
    reg  [3:0] fw_sel = 4'd0;                         // which bus the read in flight is on
    reg        fw_rq = 1'b0, q_fw = 1'b0, ack_fw = 1'b0;
    assign fw_pend = fw_rq;

    assign px_we = we & ~win & (page == 4'h6);
    assign px_re = re & ~win & (page == 4'h6);
    assign ctrl = ctrl_r;
    assign vmode = vmode_r;
    assign picture = picture_r;
    assign fb_base = fbb_r;
    assign fb_stride = fbs_r;
    assign ack = ack_r | ack_fw;
    assign irq = |(irq_en & cause);
    assign rdata = q_p6 ? px_rdata : q_fw ? (fw_sel[0] ? ms_rdata : fw_sel[1] ? mm_rdata : fw_sel[2] ? dk_rdata : nv_rdata) : q;

    integer k;
    always @(posedge clk) begin
        l_a <= fb_latest; l_b <= l_a; if (l_a == l_b) l_q <= l_b;
        n_a <= fb_seq;    n_b <= n_a; if (n_a == n_b) n_q <= n_b;
        o_a <= fb_over;   o_b <= o_a; if (o_a == o_b) o_q <= o_b;
        i_a <= info;      i_b <= i_a; if (i_a == i_b) i_q <= i_b;
        s_a <= status;    s_b <= s_a; if (s_a == s_b) s_q <= s_b;
        cause <= cause | ev;
        ack_r <= 1'b0;
        if ((re | we) && !(re && sel_fw && !jtag_rd)) ack_r <= 1'b1;          // a forwarded read is acknowledged two clocks later
        // ---- the forwarded ranges: the access one clock later, on the owner's bus
        ms_we <= 1'b0; ms_re <= 1'b0; mm_we <= 1'b0; mm_re <= 1'b0; dk_we <= 1'b0; dk_re <= 1'b0; nv_we <= 1'b0; nv_re <= 1'b0;
        fw_rq <= 1'b0; q_fw <= fw_rq; ack_fw <= fw_rq;
        if (we && sel_fw) begin
            fw_addr <= {in_p2, off}; fw_wdata <= wdata;
            ms_we <= sel_ms; mm_we <= sel_mm; dk_we <= sel_dk; nv_we <= sel_nv;
        end
        if (re && sel_fw && !jtag_rd) begin
            fw_addr <= {in_p2, off};
            ms_re <= sel_ms; mm_re <= sel_mm; dk_re <= sel_dk; nv_re <= sel_nv;
            fw_sel <= {sel_nv, sel_dk, sel_mm, sel_ms};
            fw_rq <= 1'b1;
        end
        q_p6 <= 1'b0;
        if (re && !win && page == 4'h6) q_p6 <= 1'b1;
        inval <= 1'b0;
        ld_we <= 1'b0;

        // the loader page: forwarded under the load hold only
        if (we && !win && page == 4'h1 && ctrl_r[2]) begin
            ld_we <= 1'b1; ld_addr <= off; ld_wdata <= wdata;
        end

        if (wr0) begin
            case (off)
                R_IRQ_IRQ_EN: irq_en <= wdata;
                R_IRQ_IRQ_CAUSE: cause <= (cause & ~wdata) | ev;
                R_MACHINE_CTRL: ctrl_r <= wdata;
                R_MACHINE_VMODE: vmode_r <= wdata;
                R_MACHINE_PICTURE: picture_r <= wdata;
                R_MACHINE_INVAL: inval <= 1'b1;
                R_KEY_LO: kstage <= wdata;
                R_KEY_HI: begin kdata <= {wdata[1:0], kstage}; kpend <= 1'b1; end
                R_VIDEO_FB_BASE: fbb_r[7:0] <= wdata;
                R_VIDEO_FB_BASE + 12'd1: fbb_r[15:8] <= wdata;
                R_VIDEO_FB_BASE + 12'd2: fbb_r[23:16] <= wdata;
                R_VIDEO_FB_BASE + 12'd3: fbb_r[31:24] <= wdata;
                R_VIDEO_FB_STRIDE: fbs_r[7:0] <= wdata;
                R_VIDEO_FB_STRIDE + 12'd1: fbs_r[15:8] <= wdata;
                R_VIDEO_FB_STRIDE + 12'd2: fbs_r[23:16] <= wdata;
                R_VIDEO_FB_STRIDE + 12'd3: fbs_r[31:24] <= wdata;
                default: ;
            endcase
            for (k = 0; k < 16; k = k + 1)
                if (off == R_STATUS_WORD_W0 + k) sw_sh[8*k +: 8] <= wdata;
            for (k = 0; k < 8; k = k + 1)
                if (off == R_RTC_LO + k) rt_sh[8*k +: 8] <= wdata;
        end

        // ---- RAWKEY's queue and the event in flight
        ka_s <= {ka_s[0], kx_ack_tgl};
        if (rk_push) begin rk_q[rk_wp] <= wdata; rk_wp <= rk_wp + 4'd1; end
        rk_cnt <= rk_cnt + (rk_push ? 5'd1 : 5'd0) - (rk_done ? 5'd1 : 5'd0);
        case (kx_st)
            2'd0: begin
                if (kpend) begin                                 // a KEY_HI write in this clock keeps kpend: its event (the new kdata) goes next
                    kx_data <= kdata; kx_raw <= 1'b0; kx_st <= 2'd1;
                    if (!key_hi_w) kpend <= 1'b0;
                end else if (rk_cnt != 5'd0) begin
                    kx_data <= {~rk_q[rk_rp][7], 2'b00, rk_q[rk_rp][6:0]}; kx_raw <= 1'b1;   // the vendored keyboard's form {pressed, 00, code}
                     kx_st <= 2'd1;
                end
            end
            2'd1: begin kx_tgl <= ~kx_tgl; kx_st <= 2'd2; end         // one clock after the data
            default: if (ka_s[1] == kx_tgl) begin
                if (kx_raw) rk_rp <= rk_rp + 4'd1;
                kx_st <= 2'd0;
            end
        endcase

        // ---- the status word: request / acknowledge, a commit in flight is merged
        sa_s <= {sa_s[0], sw_ack_tgl};
        if (sw_commit) sw_pend <= 1'b1;
        if (sw_pend && !sw_busy) begin
            sw_x <= sw_sh; sw_pend <= 1'b0; sw_busy <= 1'b1; sw_st <= 1'b1;
        end else if (sw_st) begin
            sw_tgl <= ~sw_tgl; sw_st <= 1'b0;                          // one clock after the data
        end else if (sw_busy && sa_s[1] == sw_tgl) sw_busy <= 1'b0;

        // ---- the RTC: request / acknowledge, a commit in flight is merged
        ra_s <= {ra_s[0], rt_ack_tgl};
        if (rt_commit) rt_pend <= 1'b1;
        if (rt_pend && !rt_busy) begin
            rt_x <= rt_sh; rt_pend <= 1'b0; rt_busy <= 1'b1; rt_st <= 1'b1;
        end else if (rt_st) begin
            rt_tgl <= ~rt_tgl; rt_st <= 1'b0;                          // one clock after the data
        end else if (rt_busy && ra_s[1] == rt_tgl) rt_busy <= 1'b0;

        q <= 8'h00;
        if (!win && page == 4'h0) begin
            case (off)
                R_IDENT_ID: q <= ID[7:0];
                R_IDENT_ID + 12'd1: q <= ID[15:8];
                R_IDENT_ID + 12'd2: q <= ID[23:16];
                R_IDENT_ID + 12'd3: q <= ID[31:24];
                R_IDENT_CAPS: q <= 8'hC0;
                R_IDENT_CAPS2: q <= 8'h02;
                R_IDENT_CONTRACT: q <= 8'd2;
                R_IDENT_BUILD: q <= build[7:0];
                R_IDENT_BUILD + 12'd1: q <= build[15:8];
                R_IDENT_BUILD + 12'd2: q <= build[23:16];
                R_IDENT_BUILD + 12'd3: q <= build[31:24];
                R_IRQ_IRQ_EN: q <= irq_en;
                R_IRQ_IRQ_CAUSE: q <= cause;
                R_DDR_CAL_DDR_CAL0: q <= ddr_cal[7:0];
                R_DDR_CAL_DDR_CAL0 + 12'd1: q <= ddr_cal[15:8];
                R_DDR_CAL_DDR_CAL0 + 12'd2: q <= ddr_cal[23:16];
                R_DDR_CAL_DDR_CAL0 + 12'd3: q <= ddr_cal[31:24];
                R_DDR_CAL_DDR_CAL1: q <= ddr_cal[39:32];
                R_DDR_CAL_DDR_CAL1 + 12'd1: q <= ddr_cal[47:40];
                R_DDR_CAL_DDR_CAL1 + 12'd2: q <= ddr_cal[55:48];
                R_DDR_CAL_DDR_CAL1 + 12'd3: q <= ddr_cal[63:56];
                R_GEOM_LINES: q <= GEOM_LINES[7:0];
                R_GEOM_LINES + 12'd1: q <= GEOM_LINES[15:8];
                R_GEOM_PIX_W: q <= PIX_W[7:0];
                R_GEOM_PIX_W + 12'd1: q <= PIX_W[15:8];
                R_MACHINE_CTRL: q <= ctrl_r;
                R_MACHINE_VMODE: q <= vmode_r;
                R_MACHINE_PICTURE: q <= picture_r;
                R_MACHINE_STATUS: q <= {s_q[7:5], key_busy, s_q[3:0]};
                R_MACHINE_VARIANT: q <= VARIANT;
                R_MACHINE_FRAMES: q <= i_q[7:0];
                R_MACHINE_FRAMES + 12'd1: q <= i_q[15:8];
                R_MACHINE_FRAMES + 12'd2: q <= i_q[23:16];
                R_MACHINE_FRAMES + 12'd3: q <= i_q[31:24];
                R_KEY_RAWKEY: q <= {7'd0, rk_room};
                R_VIDEO_FB_LATEST: q <= l_q;
                R_VIDEO_FRAME_SEQ: q <= n_q;
                R_VIDEO_FB_OVERRUNS: q <= o_q[7:0];
                R_VIDEO_FB_OVERRUNS + 12'd1: q <= o_q[15:8];
                R_VIDEO_FB_BASE: q <= fbb_r[7:0];
                R_VIDEO_FB_BASE + 12'd1: q <= fbb_r[15:8];
                R_VIDEO_FB_BASE + 12'd2: q <= fbb_r[23:16];
                R_VIDEO_FB_BASE + 12'd3: q <= fbb_r[31:24];
                R_VIDEO_FB_STRIDE: q <= fbs_r[7:0];
                R_VIDEO_FB_STRIDE + 12'd1: q <= fbs_r[15:8];
                R_VIDEO_FB_STRIDE + 12'd2: q <= fbs_r[23:16];
                R_VIDEO_FB_STRIDE + 12'd3: q <= fbs_r[31:24];
                R_STATUS_WORD_COMMIT: q <= {7'd0, sw_pend | sw_busy};
                R_RTC_COMMIT: q <= {7'd0, rt_pend | rt_busy};
                R_STATS_MSX_HZ: q <= msx_hz[7:0];
                R_STATS_MSX_HZ + 12'd1: q <= msx_hz[15:8];
                R_STATS_MSX_HZ + 12'd2: q <= msx_hz[23:16];
                R_STATS_MSX_HZ + 12'd3: q <= msx_hz[31:24];
                R_STATS_HELD: q <= held_clks[7:0];
                R_STATS_HELD + 12'd1: q <= held_clks[15:8];
                R_STATS_HELD + 12'd2: q <= held_clks[23:16];
                R_STATS_HELD + 12'd3: q <= held_clks[31:24];
                default: begin
                    if (off[11:4] == R_STATUS_WORD_W0[11:4]) q <= sw_sh[{off[3:0], 3'b000} +: 8];
                    if (off >= R_RTC_LO && off < R_RTC_COMMIT) q <= rt_sh[{off[2:0] - R_RTC_LO[2:0], 3'b000} +: 8];
                end
            endcase
        end
    end
endmodule
