// T113 measurement skeleton: the VIC-IIe's two extra registers ($D02F, $D030) and the VDC at $D600/$D601.
//   `VDC_WHOLE : the whole MiSTer VDC (vdc/vdc_top.sv with its patches, PROVENANCE) incl. drawing -> pixel stream (variant 1)
//   `VDC_SPLIT : vdc/vdc_cpu.v, the CPU-visible part only; the application draws (variant 2)
//   neither    : no VDC (the baseline)
`timescale 1ns / 1ps
module c128_x (
    input  wire        clk, rst, warm, bus_en,
    input  wire  [1:0] vmode,                    // T257 D12: System Mode (0 PAL, 1 NTSC, 2 PAL-60, 3 NTSC-50): the VDC's 16 MHz dot enable is a fraction of this clock

    input  wire        vdc_cs, vdc_we, vdc_rs,
    input  wire  [7:0] vdc_din,
    output wire  [7:0] vdc_dout,
    input  wire        vicie_cs, vicie_we, vicie_a0,
    input  wire  [7:0] vicie_din,
    output wire  [7:0] vicie_dout,
    output wire  [2:0] k_sel,
    output wire        fast,
    output wire  [3:0] vdc_rgbi,
    output wire        vdc_ce, vdc_hb, vdc_vb,
    output wire  [1:0] vdc_il,                   // T113 D11: {R8[1:0] == 3, the field being drawn}
    input  wire        vd_clk,
    input  wire [15:0] vd_addr,
    input  wire        vd_we,
    input  wire  [7:0] vd_wdata,
    output wire  [7:0] vd_rdata,
    // T257: the read-back of the VDC's registers and VRAM without side effects (VDC_WHOLE only), a toggle handshake from cpu_clk (c128_regs.v):
    //   vk_req = {request toggle, 1 = VRAM / 0 = register, 16 bit address or register number}, stable from the toggle on until the answer;
    //   vk_ans = {answer toggle, the byte}
    //   vk_clk = the engine's clock: the ungated clock of the same MMCM output as clk (sys_clk; clk is the machine's gated copy, stopped while the
    //   machine is paused or the menu is open), so a read is answered with the machine stopped too (T257 §5 fault 3)
    input  wire        vk_clk,
    input  wire [17:0] vk_req,
    output wire  [8:0] vk_ans
);
    // $D02F: bits 2:0 select the extra keyboard lines K0-K2 (low = selected), reads back 1 in bits 7:3 .
    // $D030: bit 0 = 2 MHz, bit 1 = test; reads back 1 in bits 7:2. The 2 MHz clock itself (the 8502's enable at twice the
    // rate, the VIC blanked while it is on) is not in this skeleton: `fast` is the request.
    reg [2:0] d02f = 3'b111;
    reg [1:0] d030 = 2'b00;
    always @(posedge clk) begin
        if (rst) begin d02f <= 3'b111; d030 <= 2'b00; end
        else if (vicie_cs && vicie_we && bus_en) begin
            if (vicie_a0) d02f <= vicie_din[2:0]; else d030 <= vicie_din[1:0];       // $D02F is the odd address, $D030 the even one
        end
    end
    assign vicie_dout = vicie_a0 ? {5'b11111, d02f} : {6'b111111, d030};
    assign k_sel = d02f;
    assign fast  = d030[0];

`ifdef VDC64
 `define VCPU_BITS 16
`else
 `define VCPU_BITS 14
`endif
`ifdef VDC_WHOLE
    wire act_h, act_v, sy_h, sy_v;
    wire [4:0] hps;
    wire [3:0] hmode;
    wire [7:0] vk_ram_q, vk_reg_q;
    (* ASYNC_REG = "TRUE" *) reg [2:0] vk_s = 3'b000;
    reg [15:0] vk_a = 16'd0;
`ifdef VDC64
    localparam VBITS = 16, V64 = 1'b1;     // 64 KiB of VRAM (the real chip's maximum)
`else
    localparam VBITS = 14, V64 = 1'b0;     // 16 KiB
`endif
    vdc_top #(.RAM_ADDR_BITS(VBITS)) vdc (
        .version(1'b0), .ram64k(V64), .initRam(1'b1), .debug(1'b0),
        .clk(clk), .vmode(vmode), .enableBus(bus_en), .reset(rst), .ctl_reset(warm), .init(1'b0),
        .cs(vdc_cs), .rs(vdc_rs), .we(vdc_we), .db_in(vdc_din), .db_out(vdc_dout),
        .lp_n(1'b1), .vsync(), .hsync(), .sync_h(sy_h), .sync_v(sy_v), .pixel_ce(vdc_ce), .active_h(act_h), .active_v(act_v), .hps(hps), .hmode(hmode), .rgbi(vdc_rgbi), .ilace(vdc_il),
        .dbg_clk(vk_clk), .dbg_addr(vk_a), .dbg_ram(vk_ram_q), .dbg_reg(vk_reg_q));
    // The request crosses with the toggle (three flip-flops, the address is stable by then), the engine latches the address, waits for the block RAM and the
    // register mux (one clock after the address) and answers with the byte and a toggle; nothing here touches the CPU's side of the VDC. All of it runs on
    // vk_clk: the VDC's registers it reads are on clk, which is the same clock while the machine runs and stands still while it is stopped.
    reg        vk_isram = 1'b0, vk_tgl = 1'b0;
    reg  [1:0] vk_st = 2'd0;
    reg  [7:0] vk_d = 8'd0;
    always @(posedge vk_clk) begin
        vk_s <= {vk_s[1:0], vk_req[17]};
        case (vk_st)
        2'd0: if (vk_s[2] != vk_s[1]) begin vk_a <= vk_req[15:0]; vk_isram <= vk_req[16]; vk_st <= 2'd1; end
        2'd1: vk_st <= 2'd2;
        default: begin vk_d <= vk_isram ? vk_ram_q : vk_reg_q; vk_tgl <= ~vk_tgl; vk_st <= 2'd0; end
        endcase
    end
    assign vk_ans = {vk_tgl, vk_d};
    // T257 fault 9: the capture window of the frame writer is placed by the VDC's syncs, as a monitor places a picture: it opens a fixed number of dots after the
    // hsync's first dot (WIN_DH) and a fixed number of lines after the vsync (WIN_DV), COLS = 640 dots wide, so R1/R2 (width, hsync position) and R4-R7 (height, vsync
    // position) move a picture inside the window. The two distances are those of the standard screen (R0 $7F, R2 $66, R4 $26, R7 $20: 280 dots, 64 lines), which
    // therefore stays where it was. A picture that starts EARLIER than the window (R0 $7E: 272 dots, NTSC's R4 $20 / R7 $1D: 40 lines, interlace Busted Boulders 19
    // lines, hss 0) opens the window earlier: vertically on the line the picture starts, horizontally on the dot w_xr below (the earliest line start of the frame before, never
    // later than WIN_DH), a line that starts before w_xr on its own first dot. The window therefore never cuts the left column or the top line of a picture that sat at 0, 0 until
    // now. The frame ends where the picture ends (act_v falls), as before; only `vdc_hb` / `vdc_vb` change, `vdc_ce` and the pixels are the VDC's.
    // Distances and counts are in `vdc_ce` dots and in hsync edges. `vdc_ce` is the strobe of a new dot, the registers below move on it; the two outputs are
    // combinational: `vdc_hb` falls on the dot `w_hstart` names, so a window opens on that very dot (the rise of act_h, or the dot WIN_DH / w_xr, see w_hstart).
    localparam [9:0] WIN_DH = 10'd280;     // w_hx value of the dot that opens the window = the first dot of the standard picture (R0 $7F; hx 0 is the cycle after the one that saw the hsync)
    localparam [9:0] WIN_DV = 10'd64;      // w_vc value (hsync edges after the vsync, the one on the vsync's own edge counted as 1) the window's first line begins after
    reg        w_hs = 1'b0, w_vs = 1'b0, w_ah = 1'b0, w_av = 1'b0;
    reg  [9:0] w_hx = 10'h3FF, w_wc = 10'd0, w_vc = 10'h3FF;
    reg        w_hw = 1'b0, w_hd = 1'b0, w_vo = 1'b0, w_vd = 1'b0, w_sn = 1'b0;
    wire       w_hsr = sy_h & ~w_hs, w_vsr = sy_v & ~w_vs, w_ahr = act_h & ~w_ah;
    // T257 fault 5 (reopened): the window's left edge is decided once per FRAME, from the frames before, as w_xr = min(WIN_DH, base + held ps). A line's first dot is hx = base + ps: `ps` is the
    // start offset the VDC gives the line from R25[3:0] (vdc_signals_h.sv, output hps: earlier for a smaller value, so a tech-tech moves a line against the sync; with the window on the rise of every
    // line that offset was cancelled in the frame), `base` is what the geometry makes of it (R0/R2/R22, text or bitmap, double width), the same for every line of one geometry whatever its R25.
    // Per frame w_bm = the lowest (hx - ps) of the frame's lines (WIN_DH if none is lower) and w_pm = the lowest ps of its lines. A line that starts later than the anchor has the VDC's dots
    // in front of it and the window stays 640 dots, so within one geometry a line moved right loses up to 7 dots at its right. A line that starts before w_xr (a mode change, the frame after it) opens
    // at its own start, so a picture is never cut at its left column; before a whole frame has been seen (w_rv = 0) the rule is the old one (a line's own rise, or WIN_DH).
    // At a frame's end (the falling act_v; an interlaced picture ends once per FIELD, so a "frame" below is a field there):
    //   base: w_bm is taken at once (t_xr), so a geometry change (text to bitmap, R0/R2) moves the anchor in the next frame.
    //   ps:   w_pm <= w_pr (the lowest ps is the held one or lower), or R25[7:4] (text/bitmap, attributes, semigraphics, double width; hmode) differs from the last frame's: w_pr <= w_pm at once, the mode change is a geometry change. Else w_pr keeps its value and only after W_HOLD_N frames in a row above it does it rise, to the lowest w_pm
    //         of those frames (w_ph). A split screen under a scroller, a scroller that passes h = 0 and a sine that does not reach its minimum in every frame keep the anchor on the h = 0 start, so every
    //         line sits at its absolute R25[3:0] offset against the sync, as on the chip. A static screen that raises its R25[3:0] sits up to 7 dots right for W_HOLD_N frames, then moves back.
`ifndef W_HOLD_N
`define W_HOLD_N 50
`endif
    localparam [7:0] W_HOLD_N = `W_HOLD_N;     // frames (fields in interlace) w_pm has to stay above w_pr before w_pr rises: one second at PAL
    reg        w_rv = 1'b0;
    reg  [9:0] w_xr = 10'd0, w_bm = 10'd280, w_pm = 10'd31, w_pr = 10'd0, w_ph = 10'd0;
    reg  [7:0] w_hc = 8'd0;
    reg  [3:0] w_hm = 4'd0;
    reg  [9:0] t_pr, t_xr;
    wire       w_hstart = ~w_hw & ~w_hd & ((w_hx == WIN_DH) | (w_ahr & (w_hx < WIN_DH) & (~w_rv | (w_hx < w_xr))) | (w_rv & (w_hx == w_xr)));
    always @(posedge clk) if (vdc_ce) begin
        w_hs <= sy_h; w_vs <= sy_v; w_ah <= act_h; w_av <= act_v;
        // horizontal: hx = dots since the hsync; the window of one line opens once (w_hd) and is 640 dots wide
        if (act_v && !w_av) begin w_bm <= WIN_DH; w_pm <= 10'd31; end
        else if (act_v && w_ahr) begin
            if (w_hx - {5'd0, hps} < w_bm) w_bm <= w_hx - {5'd0, hps};
            if ({5'd0, hps} < w_pm) w_pm <= {5'd0, hps};
        end
        if (!act_v && w_av) begin
            w_rv <= 1'b1;
            w_hm <= hmode;
            if (!w_rv || w_pm <= w_pr || hmode != w_hm) begin t_pr = w_pm; w_hc <= 8'd0; end
            else begin
                if (w_hc == 8'd0 || w_pm < w_ph) w_ph <= w_pm;
                if (w_hc + 8'd1 >= W_HOLD_N) begin t_pr = (w_hc == 8'd0 || w_pm < w_ph) ? w_pm : w_ph; w_hc <= 8'd0; end
                else begin t_pr = w_pr; w_hc <= w_hc + 8'd1; end
            end
            w_pr <= t_pr;
            t_xr = w_bm + t_pr; w_xr <= (t_xr > WIN_DH) ? WIN_DH : t_xr;
        end
        if (w_hsr) begin w_hx <= 10'd0; w_hw <= 1'b0; w_hd <= 1'b0; end
        else begin
            if (w_hx != 10'h3FF) w_hx <= w_hx + 10'd1;
            if (w_hstart) begin w_hw <= 1'b1; w_wc <= 10'd1; end
            else if (w_hw) begin
                w_wc <= w_wc + 10'd1;
                if (w_wc == 10'd639) begin w_hw <= 1'b0; w_hd <= 1'b1; end
            end
        end
        // vertical: vc = hsync edges since the vsync (a vsync half a line after its hsync, the lower field, counts one less: both fields' pictures start on the same count)
        if (act_v) w_sn <= 1'b1;
        if (w_vsr) begin
            w_vc <= w_hsr ? 10'd1 : 10'd0;
            if (!act_v) begin w_vo <= 1'b0; w_vd <= 1'b0; w_sn <= 1'b0; end      // a vsync inside the picture (R7 not past R6) does not end the frame: it ends where the picture ends
        end
        else begin
            if (w_hsr && w_vc != 10'h3FF) w_vc <= w_vc + 10'd1;
            if (w_hsr && !w_vo && !w_vd && w_vc == WIN_DV - 10'd1) w_vo <= 1'b1;
            if (act_v && (!w_vd || !w_av)) w_vo <= 1'b1;           // a picture that starts always opens the frame (a vsync inside the previous one has not cleared w_vd)
            if (act_v && !w_av) w_vd <= 1'b0;
            if (w_sn && !act_v) begin w_vo <= 1'b0; w_vd <= 1'b1; end
        end
    end
    assign vdc_hb = ~(w_hw | w_hstart);
    assign vdc_vb = ~((w_vo | (act_v & (~w_vd | ~w_av))) & ~(w_sn & ~act_v));
    assign vd_rdata = 8'd0;
`elsif VDC_SPLIT
    vdc_cpu #(.RAM_BITS(`VCPU_BITS)) vdc (
        .clk(clk), .rst(rst), .bus_en(bus_en), .cs(vdc_cs), .rs(vdc_rs), .we(vdc_we), .db_in(vdc_din), .db_out(vdc_dout),
        .vd_clk(vd_clk), .vd_addr(vd_addr), .vd_we(vd_we), .vd_wdata(vd_wdata), .vd_rdata(vd_rdata));
    assign vdc_rgbi = 4'd0; assign vdc_ce = 1'b0; assign vdc_hb = 1'b1; assign vdc_vb = 1'b1; assign vdc_il = 2'b00;
    assign vk_ans = 9'd0;
`else
    assign vdc_dout = 8'hFF; assign vd_rdata = 8'd0; assign vk_ans = 9'd0;
    assign vdc_rgbi = 4'd0; assign vdc_ce = 1'b0; assign vdc_hb = 1'b1; assign vdc_vb = 1'b1; assign vdc_il = 2'b00;
`endif
endmodule
