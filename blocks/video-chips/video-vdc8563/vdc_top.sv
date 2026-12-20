/********************************************************************************
 * Commodore 128 VDC
 *
 * for the C128 MiSTer FPGA core, by Erik Scheffers
 ********************************************************************************/

module vdc_top #(
	parameter RAM_ADDR_BITS = 16,
	parameter C_LATCH_WIDTH = 8,
	parameter S_LATCH_WIDTH = 82
)(
	input          version,   // 0=8563R9, 1=8568
	input          ram64k,    // 0=16K RAM, 1=64K RAM
	input          initRam,   // 1=initialize RAM on reset
	input          debug,     // 1=enable debug video output

	input          clk,
	input    [1:0] vmode,     // T257 D12: System Mode (0 PAL, 1 NTSC, 2 PAL-60, 3 NTSC-50), selects the 16 MHz divider of the dot enable
	input          enableBus,
	input          reset,
	input          ctl_reset,
	input          init,

	input          cs,        // chip select
	input          rs,        // register select
	input          we,        // write enable
	input    [7:0] db_in,     // data in
	output reg [7:0] db_out,    // data out

	input          lp_n,      // light pen

	output         vsync,
	output         hsync,
	output reg     pixel_ce,
	output reg     active_h,
	output reg     active_v,
	output   [3:0] rgbi,
	output   [1:0] ilace,       // T113 D11: {R8[1:0] == 3, field being drawn}; T257 fault 10: the field as the sync sees it (1 = vsync half a line after hsync)
	output         sync_h,      // T257 fault 9: hsync / vsync as they are in the chip (high = sync), whatever R24 says about the polarity of the outputs
	output         sync_v,
	output   [3:0] hmode,       // T257 fault 5: R25[7:4] (text/bitmap, attributes, semigraphics, double width) as written, read by c128_x.v to tell a mode change from a scroll value
	output   [4:0] hps,         // T257 fault 5: the start offset ps of the line being drawn (R25[3:0] of the line, double-width rule); a line's first dot is (geometry) + ps

	// T257: read-back without side effects (the MEGA65 core's vdc_top.sv dbg_addr / dbg_ram / dbg_reg, Stefan Eilers and Jeff Flitton, GPL v3)
	input          dbg_clk,     // the read-back's clock: ungated, of the same MMCM output as clk, so the read-back works while clk is stopped (§5 fault 3)
	input   [15:0] dbg_addr,    // [5:0] selects the register (0-37 R0-R37, 38 the status byte, 39 the selected register), [15:0] the VRAM address
	output   [7:0] dbg_ram,     // the VRAM byte at dbg_addr, one dbg_clk after dbg_addr is stable
	output reg [7:0] dbg_reg    // the register selected by dbg_addr[5:0], one dbg_clk after dbg_addr is stable
);

reg enable = 1'b0;
// These enables describe the registered RGBI pixel, including double width
// modes. Export display bounds instead of guessing them from sync timings.
always @(posedge clk) begin
	pixel_ce <= enable && !reset;
	if (reset) begin
		active_h <= 0;
		active_v <= 0;
	end else if (enable) begin
		active_h <= hVisible;
		active_v <= vVisible;
	end
end
// T257 D12: the dot enable is 16.000 MHz, the chip's dot clock, by an exact rational accumulator on the machine clock: a dot every f_sys / 16 MHz clocks, i.e.
// every 1 or 2 clocks at PAL (31.5278 MHz: 1.9705), 2 or 3 at NTSC (2.0454). Per System Mode, N / D = 16 MHz / f_sys with f_sys = 50 MHz x M / (3 x O0) from
// host/mode_ctl.v (PAL M 56.75 D 3 O 30, NTSC 47.125 / 3 / 24, PAL-60 43.25 / 3 / 22, NTSC-50 35.375 / 2 / 28), reduced:
//   0 PAL 576 / 1135   1 NTSC 4608 / 9425   2 PAL-60 2112 / 4325   3 NTSC-50 3584 / 7075
// (before: every second clock, 15.764 MHz at PAL). Double width keeps half the dot rate (every second dot of the accumulator). A change of System Mode restarts the
// accumulator; vmode is the machine's registered System Mode, which changes on the first ce clock after the clock gate reopens on the new clock, in step
// with the VIC's restart (c64_core_c128.v `vm`).
reg [1:0]  vm_q = 2'd0;
reg [13:0] facc = 14'd0;
reg        ftog = 1'b0;
reg [13:0] fn, fd;
always @* case (vmode)
	2'd1:    begin fn = 14'd4608; fd = 14'd9425; end
	2'd2:    begin fn = 14'd2112; fd = 14'd4325; end
	2'd3:    begin fn = 14'd3584; fd = 14'd7075; end
	default: begin fn = 14'd576;  fd = 14'd1135; end
endcase
wire [14:0] fsum  = {1'b0, facc} + {1'b0, fn};
wire        ffire = fsum >= {1'b0, fd};
always @(posedge clk) begin
	vm_q <= vmode;
	if (vm_q != vmode) begin
		facc <= 14'd0; ftog <= 1'b0; enable <= 1'b0;
	end
	else begin
		facc   <= ffire ? 14'(fsum - {1'b0, fd}) : 14'(fsum);
		if (ffire) ftog <= ~ftog;
		enable <= ffire & (~reg_dbl | ftog);
	end
end

// Register file

                            // Reg      Init value   Description
reg   [7:0] reg_ht;         // R0      7E/7F 126/127 Horizontal total (minus 1) [126 for original ROM, 127 for PAL on DCR]
reg   [7:0] reg_hd;         // R1         50 80      Horizontal displayed
reg   [7:0] reg_hp;         // R2         66 102     Horizontal sync position
reg   [3:0] reg_vw;         // R3[7:4]     4 4       Vertical sync width
reg   [3:0] reg_hw;         // R3[3:0]     9 9       Horizontal sync width (plus 1)
reg   [7:0] reg_vt;         // R4      20/27 32/39   Vertical total (minus 1) [32 for NTSC, 39 for PAL]
reg   [4:0] reg_va;         // R5         00 0       Vertical total adjust
reg   [7:0] reg_vd;         // R6         19 25      Vertical displayed
reg   [7:0] reg_vp;         // R7      1D/20 29/32   Vertical sync position (plus 1) [29 for NTSC, 32 for PAL]
reg   [1:0] reg_im;         // R8          0 off     Interlace mode
reg   [4:0] reg_ctv;        // R9         07 7       Character Total Vertical (minus 1)
reg   [1:0] reg_cm;         // R10[6:5]    1 none    Cursor mode
reg   [4:0] reg_cs;         // R10[4:0]    0 0       Cursor scanline start
reg   [4:0] reg_ce;         // R11        07 7       Cursor scanline end (plus 1?)
reg  [15:0] reg_ds;         // R12/R13  0000 0000    Display start
reg  [15:0] reg_cp;         // R14/R15  0000 0000    Cursor position
reg   [7:0] reg_lpv;        // R16                   Light pen V position
reg   [7:0] reg_lph;        // R17                   Light pen H position
reg  [15:0] reg_ua;         // R18/R19       -       Update address
reg  [15:0] reg_aa;         // R20/R21  0800 0800    Attribute start address
reg   [3:0] reg_cth;        // R22[7:4]    7 7       Character total horizontal (minus 1)
reg   [3:0] reg_cdh;        // R22[3:0]    8 8       Character displayed horizontal (plus 1 in double width mode)
reg   [4:0] reg_cdv;        // R23        08 8       Character displayed vertical (minus 1)
reg         reg_copy;       // R24[7]      0 off     Block copy mode
reg         reg_rvs;        // R24[6]      0 off     Reverse screen
reg         reg_cbrate;     // R24[5]      1 1/30    Character blink rate
reg   [4:0] reg_vss;        // R24[4:0]   00 0       Vertical smooth scroll
reg         reg_text;       // R25[7]      0 text    Mode select (0=text/1=bitmap)
reg         reg_atr;        // R25[6]      1 on      Attribute enable
reg         reg_semi;       // R25[5]      0 off     Semi-graphic mode
reg         reg_dbl;        // R25[4]      0 off     Pixel double width
reg   [3:0] reg_hss;        // R25[3:0]  0/7 0/7     Smooth horizontal scroll [0 for v0, 7 for v1]
reg   [3:0] reg_fg;         // R26[7:4]    F white   Foreground RGBI
reg   [3:0] reg_bg;         // R26[3:0]    0 black   Background RGBI
reg   [7:0] reg_ai;         // R27        00 0       Address increment per row
reg   [2:0] reg_cb;         // R28[7:5]    1 2000    Character set start address
reg         reg_ram;        // R28[4]      0 4416    RAM type (0=16k accessible, 1=64k accessible)
reg   [4:0] reg_ul;         // R29        07 7       Underline scan line
reg   [7:0] reg_wc;         // R30                   Word count
reg   [7:0] reg_da;         // R31                   Data (in)
reg  [15:0] reg_ba;         // R32/R33               Block copy source address
reg   [7:0] reg_deb;        // R34        7D 125     Display enable begin
reg   [7:0] reg_dee;        // R35        64 100     Display enable end
reg   [3:0] reg_drr;        // R36         5 5       Ram refresh/scan line
reg         reg_hspol = 0;  // R37[7]                [v2 only], HSYnc polarity
reg         reg_vspol = 0;  // R37[6]                [v2 only], VSYnc polarity

reg   [5:0] regSel;         // selected internal register (write to $D600)

wire        fetchFrame;
wire        fetchLine;
wire        fetchRow, lastRow;
wire        cursorV;
wire        newCol, endCol;
wire        rowbuf;
reg   [7:0] col, row;
reg   [3:0] pixel;
reg   [4:0] line;
reg   [1:0] blink;        // The 2 blink rates: 0=16 frames, 1=30 frames

reg  [15:0] dispaddr;

(* ramstyle = "no_rw_check" *) reg [7:0] scrnbuf[2][S_LATCH_WIDTH];
(* ramstyle = "no_rw_check" *) reg [7:0] attrbuf[2][S_LATCH_WIDTH];
(* ramstyle = "no_rw_check" *) reg [7:0] charbuf[C_LATCH_WIDTH];

reg         lpStatus;
wire        vsync_pos;
wire	      hsync_pos;

wire        busy;
wire  		hVisible, vVisible, hdispen;
wire        vfield;
// the row parity of the field in a woven picture, as a monitor sees it (T257 fault 10): 0 = this field's vsync began on an hsync edge, 1 = it began half a
// line after one (the lower field of the interlace). The VDC puts the even character lines in the field whose vsync is on an hsync edge or in the other one,
// depending on the half-line parity of the frame (vdc_signals_v.sv `cfield`: R4 $33 / R5 7 draws them in cfield 1, Rogue's R4 $20 / R5 0 in cfield 0), so the
// counter field `vfield` says nothing about the rows of the woven picture; the sync does, as it does on the monitor and in VICE.
reg   vs_d = 1'b0, hs_d = 1'b0, vmid = 1'b0;
always @(posedge clk) begin
	vs_d <= vsync_pos; hs_d <= hsync_pos;
	if (vsync_pos && !vs_d) vmid <= !(hsync_pos && !hs_d);
end
assign ilace = {&reg_im, vmid};
// T257 fault 9: the syncs without the polarity bits, for the frame writer's window (c128_x.v)
assign sync_h = hsync_pos;
assign sync_v = vsync_pos;

assign      vsync = vsync_pos ^ (~version & reg_vspol);
assign      hsync = hsync_pos ^ (~version & reg_hspol);

// T257 fault 5: the smooth scroll R25[3:0] the line is drawn with is the value at the end of the previous line, not the live register: an R25 write
// in the middle of a row (the CREST part of Risen from Oblivion writes it once per line, its loop drifting through the line) moved the rest of the row
// by the difference (tb_c128_vdcsw.sv). Read-back of R25 stays the live register.
reg   [3:0] hss_l;
always @(posedge clk) begin
	if (reset)
		hss_l <= 0;
	else if (enable && endCol && col == reg_ht)
		hss_l <= reg_hss;
end

vdc_signals signals (
	.clk(clk),
	.reset(reset || init),
	.enable(enable),

	.db_in(db_in),

	.reg_ht(reg_ht),
	.reg_hd(reg_hd),
	.reg_hp(reg_hp),
	.reg_vw(reg_vw),
	.reg_hw(reg_hw),
	.reg_vt(reg_vt),
	.reg_va(reg_va),
	.reg_vd(reg_vd),
	.reg_vp(reg_vp),
	.reg_im(reg_im),
	.reg_ctv(reg_ctv),
	.reg_cs(reg_cs),
	.reg_ce(reg_ce),
	.reg_cth(reg_cth),
	.reg_cdh(reg_cdh),
	.reg_hss(hss_l),
	.reg_vss(reg_vss),
	.reg_text(reg_text),
	.reg_atr(reg_atr),
	.reg_dbl(reg_dbl),
	.reg_ai(reg_ai),
	.reg_deb(reg_deb),
	.reg_dee(reg_dee),

	.fetchFrame(fetchFrame),
	.fetchLine(fetchLine),
	.fetchRow(fetchRow),
	.cursorV(cursorV),
	.lastRow(lastRow),
	.newCol(newCol),
	.endCol(endCol),

	.col(col),
	.row(row),
	.pixel(pixel),
	.line(line),

	.hVisible(hVisible),
	.vVisible(vVisible),
	.field(vfield),
	.hdispen(hdispen),
	.blink(blink),

	.vsync(vsync_pos),
	.hsync(hsync_pos),
	.hps(hps)
);

assign hmode = {reg_text, reg_atr, reg_semi, reg_dbl};

vdc_ramiface #(
	.RAM_ADDR_BITS(RAM_ADDR_BITS),
	.S_LATCH_WIDTH(S_LATCH_WIDTH),
	.C_LATCH_WIDTH(C_LATCH_WIDTH)
) ram (
	.dbg_clk(dbg_clk),
	.dbg_addr(dbg_addr),
	.dbg_do(dbg_ram),
	.ram64k(ram64k),
	.initRam(initRam),
	.ctl_reset(ctl_reset),
	.debug(debug),

	.clk(clk),
	.reset(reset),
	.enable(enable),

	.regA(regSel),
	.db_in(db_in),
	.enableBus(enableBus),
	.cs(cs),
	.rs(rs),
	.we(we),

	.reg_ht(reg_ht),
	.reg_hd(reg_hd),
	.reg_ai(reg_ai),
	.reg_copy(reg_copy),
	.reg_ram(reg_ram),
	.reg_atr(reg_atr),
	.reg_text(reg_text),
	.reg_ctv(reg_ctv),
	.reg_ds(reg_ds),
	.reg_aa(reg_aa),
	.reg_cb(reg_cb),
	.reg_drr(reg_drr),

	.reg_ua(reg_ua),
	.reg_wc(reg_wc),
	.reg_da(reg_da),
	.reg_ba(reg_ba),

	.fetchFrame(fetchFrame),
	.fetchLine(fetchLine),
	.fetchRow(fetchRow),
	.lastRow(lastRow),
	.newCol(newCol),
	.endCol(endCol),
	.col(col),
	.line(line),

	.busy(busy),
	.rowbuf(rowbuf),
	.attrbuf(attrbuf),
	.charbuf(charbuf),
	.dispaddr(dispaddr)

);

vdc_video #(
	.S_LATCH_WIDTH(S_LATCH_WIDTH),
	.C_LATCH_WIDTH(C_LATCH_WIDTH)
) video (
	.debug(debug),

	.clk(clk),
	.reset(reset),
	.enable(enable),

	.reg_hd(reg_hd),
	.reg_cth(reg_cth),
	.reg_cdh(reg_cdh),
	.reg_cdv(reg_cdv),
	.reg_hss(hss_l),

	.reg_ul(reg_ul),
	.reg_cbrate(reg_cbrate),
	.reg_text(reg_text),
	.reg_atr(reg_atr),
	.reg_semi(reg_semi),
	.reg_dbl(reg_dbl),
	.reg_rvs(reg_rvs),
	.reg_fg(reg_fg),
	.reg_bg(reg_bg),

	.reg_cm(reg_cm),
	.reg_cp(reg_cp),

	.fetchFrame(fetchFrame),
	.fetchLine(fetchLine),
	.fetchRow(fetchRow),
	.cursorV(cursorV),

	.hVisible(hVisible),
	.vVisible(vVisible),
	.hdispen(hdispen),
	.blink(blink),
	.rowbuf(rowbuf),
	.col(col),
	.pixel(pixel),
	.line(line),
	.attrbuf(attrbuf),
	.charbuf(charbuf),
	.dispaddr(dispaddr),

	.rgbi(rgbi)
);

// T257: the registers as the CPU reads them, without a CPU read's side effects (a read of R16/R17 clears the light pen flag). The function and
// the dbg_reg process are the MEGA65 core's (vdc_top.sv regval(), Stefan Eilers and Jeff Flitton); the values equal the db_out case below.
wire  [7:0] status = {~busy, lpStatus, ~vVisible, 3'b000, version, ~version};

function [7:0] regval(input [5:0] sel);
	case (sel)
		 0: regval = reg_ht;
		 1: regval = reg_hd;
		 2: regval = reg_hp;
		 3: regval = {reg_vw, reg_hw};
		 4: regval = reg_vt;
		 5: regval = {3'b111, reg_va};
		 6: regval = reg_vd;
		 7: regval = reg_vp;
		 8: regval = {6'b111111, reg_im};
		 9: regval = {3'b111, reg_ctv};
		10: regval = {1'b1, reg_cm, reg_cs};
		11: regval = {3'b111, reg_ce};
		12: regval = reg_ds[15:8];
		13: regval = reg_ds[7:0];
		14: regval = reg_cp[15:8];
		15: regval = reg_cp[7:0];
		16: regval = reg_lpv;
		17: regval = reg_lph;
		18: regval = reg_ua[15:8];
		19: regval = reg_ua[7:0];
		20: regval = reg_aa[15:8];
		21: regval = reg_aa[7:0];
		22: regval = {reg_cth, reg_cdh};
		23: regval = {3'b111, reg_cdv};
		24: regval = {reg_copy, reg_rvs, reg_cbrate, reg_vss};
		25: regval = {reg_text, reg_atr, reg_semi, reg_dbl, reg_hss};
		26: regval = {reg_fg, reg_bg};
		27: regval = reg_ai;
		28: regval = {reg_cb, reg_ram, 4'b1111};
		29: regval = {3'b111, reg_ul};
		30: regval = reg_wc;
		31: regval = reg_da;
		32: regval = reg_ba[15:8];
		33: regval = reg_ba[7:0];
		34: regval = reg_deb;
		35: regval = reg_dee;
		36: regval = {4'b1111, reg_drr};
		37: regval = {reg_hspol|~version, reg_vspol|~version, 6'b111111};
		default: regval = 8'b11111111;
	endcase
endfunction

always @(posedge dbg_clk)
	case (dbg_addr[5:0])
		38: dbg_reg <= status;
		39: dbg_reg <= {2'b00, regSel};
		default: dbg_reg <= regval(dbg_addr[5:0]);
	endcase

// Registers
always @(posedge clk) begin
	reg lp_n0;

	if (reset) begin
		regSel <= 0;

		reg_ht <= 0;
		reg_hd <= 0;
		reg_hp <= 0;
		reg_vw <= 0;
		reg_hw <= 0;
		reg_vt <= 0;
		reg_va <= 0;
		reg_vd <= 0;
		reg_vp <= 0;
		reg_im <= 0;
		reg_ctv <= 0;
		reg_cm <= 0;
		reg_cs <= 0;
		reg_ce <= 0;
		reg_ds <= 0;
		reg_cp <= 0;
		reg_lpv <= 0;
		reg_lph <= 0;
		reg_aa <= 0;
		reg_cth <= 0;
		reg_cdh <= 0;
		reg_cdv <= 0;
		reg_copy <= 0;
		reg_rvs <= 0;
		reg_cbrate <= 0;
		reg_vss <= 0;
		reg_text <= 0;
		reg_atr <= 0;
		reg_semi <= 0;
		reg_dbl <= 0;
		reg_hss <= 0;
		reg_fg <= 0;
		reg_bg <= 0;
		reg_ai <= 0;
		reg_cb <= 0;
		reg_ram <= 0;
		reg_ul <= 0;
		reg_deb <= 0;
		reg_dee <= 0;
		reg_drr <= 0;
		reg_hspol <= 0;
		reg_vspol <= 0;

		lp_n0 <= 0;
	end
	else if (cs)
		if (we) begin
			if (enableBus) begin
				if (!rs)
					regSel <= db_in[5:0];
				else
					case (regSel)
						0: reg_ht       <= db_in;
						1: reg_hd       <= db_in;
						2: reg_hp       <= db_in;
						3: begin
								reg_vw    <= db_in[7:4];
								reg_hw    <= db_in[3:0];
							end
						4: reg_vt       <= db_in;
						5: reg_va       <= db_in[4:0];
						6: reg_vd       <= db_in;
						7: reg_vp       <= db_in;
						8: reg_im       <= db_in[1:0];
						9: reg_ctv      <= db_in[4:0];
						10: begin
								reg_cm     <= db_in[6:5];
								reg_cs     <= db_in[4:0];
							end
						11: reg_ce       <= db_in[4:0];
						12: reg_ds[15:8] <= db_in;
						13: reg_ds[7:0]  <= db_in;
						14: reg_cp[15:8] <= db_in;
						15: reg_cp[7:0]  <= db_in;
						// R16-R17 are read-only
						// writes to R18-R19 are handled by vdc_ramiface
						20: reg_aa[15:8] <= db_in;
						21: reg_aa[7:0]  <= db_in;
						22: begin
								reg_cth    <= db_in[7:4];
								reg_cdh    <= db_in[3:0];
							end
						23: reg_cdv      <= db_in[4:0];
						24: begin
								reg_copy   <= db_in[7];
								reg_rvs    <= db_in[6];
								reg_cbrate <= db_in[5];
								reg_vss    <= db_in[4:0];
							end
						25: begin
								reg_text   <= db_in[7];
								reg_atr    <= db_in[6];
								reg_semi   <= db_in[5];
								reg_dbl    <= db_in[4];
								reg_hss    <= db_in[3:0];
							end
						26: begin
								reg_fg     <= db_in[7:4];
								reg_bg     <= db_in[3:0];
							end
						27: reg_ai       <= db_in;
						28: begin
								reg_cb     <= db_in[7:5];
								reg_ram    <= db_in[4];
							end
						29: reg_ul       <= db_in[4:0];
						// writes to R30-R33 are handled by vdc_ramiface
						34: reg_deb      <= db_in;
						35: reg_dee      <= db_in;
						36: reg_drr      <= db_in[3:0];
						// R37 only exists in 8568
						37: if (version) begin
								reg_hspol  <= db_in[7];
								reg_vspol  <= db_in[6];
							end
					endcase
			end
		end
		else begin
			if (!rs)
				db_out <= {~busy, lpStatus, ~vVisible, 3'b000, version, ~version};
			else
				case (regSel)
					 0: db_out <= reg_ht;
					 1: db_out <= reg_hd;
					 2: db_out <= reg_hp;
					 3: db_out <= {reg_vw, reg_hw};
					 4: db_out <= reg_vt;
					 5: db_out <= {3'b111, reg_va};
					 6: db_out <= reg_vd;
					 7: db_out <= reg_vp;
					 8: db_out <= {6'b111111, reg_im};
					 9: db_out <= {3'b111, reg_ctv};
					10: db_out <= {1'b1, reg_cm, reg_cs};
					11: db_out <= {3'b111, reg_ce};
					12: db_out <= reg_ds[15:8];
					13: db_out <= reg_ds[7:0];
					14: db_out <= reg_cp[15:8];
					15: db_out <= reg_cp[7:0];
					16: begin db_out <= reg_lpv; if (enableBus) lpStatus <= 0; end
					17: begin db_out <= reg_lph; if (enableBus) lpStatus <= 0; end
					18: db_out <= reg_ua[15:8];
					19: db_out <= reg_ua[7:0];
					20: db_out <= reg_aa[15:8];
					21: db_out <= reg_aa[7:0];
					22: db_out <= {reg_cth, reg_cdh};
					23: db_out <= {3'b111, reg_cdv};
					24: db_out <= {reg_copy, reg_rvs, reg_cbrate, reg_vss};
					25: db_out <= {reg_text, reg_atr, reg_semi, reg_dbl, reg_hss};
					26: db_out <= {reg_fg, reg_bg};
					27: db_out <= reg_ai;
					28: db_out <= {reg_cb, reg_ram, 4'b1111};
					29: db_out <= {3'b111, reg_ul};
					30: db_out <= reg_wc;
					31: db_out <= reg_da;
					32: db_out <= reg_ba[15:8];
					33: db_out <= reg_ba[7:0];
					34: db_out <= reg_deb;
					35: db_out <= reg_dee;
					36: db_out <= {4'b1111, reg_drr};
					37: db_out <= {reg_hspol|~version, reg_vspol|~version, 6'b111111};
					default: db_out <= 8'b11111111;
				endcase
		end

	// Light pen
	lp_n0 <= lp_n;
	if (~lp_n0 && lp_n && ~lpStatus) begin
		reg_lph <= col;
		reg_lpv <= row;
		lpStatus <= 1;
	end
end

endmodule
