// SPDX-License-Identifier: CERN-OHL-S-2.0
// The Game Boy Advance's outside memories in the DDR2: cartridge ROM (to 32 MiB), EWRAM (256 KiB) and the save memory (to 128 KiB),
// behind caches in block RAM. Written for this core, after ../../gameboy/rtl/gb_cartmem.v.
//
// Machine side (clk, the raw 18.44 MHz the machine takes its paced clocks from), three ports of Game Bub's machine (chisel/src/trx/TrxGba.scala):
//  - ROM: the emulated cartridge's PipelineMemoryInterface (lib/mem): a request (rom_en, rom_addr) is taken in a clock with rom_ready
//    high; its data is valid in the next clock with rom_ready high, which can take the next request. A hit answers in that next clock.
//    A halfword past `rom_last` (the image's last byte) reads as the low 16 bits of its halfword address (the bus's open value on the
//    real machine).
//  - EWRAM: Game Bub's MemoryInterface: `ew_en` held until `ew_done`; EwramController takes `done` only from the clock after the request
//    first shows, and a request shown again right after a done is a new one. A hit answers with done two clocks after it shows (the
//    controller's two wait states). A write updates the cached line if it holds it, goes into a 16-deep FIFO to the DDR2 and is done in
//    the same two clocks unless the FIFO is full. A read that misses waits until the FIFO is empty, so it never overtakes a write.
//  - Save: MemoryInterface of bytes, uncached (a game touches it a byte at a time, rarely); `bk_rdata` holds until the next request.
// A miss holds the machine (TrxGba's stall) until the line is in.
//
// ROM prefetch: when the machine enters a ROM line, the next two lines are fetched if the cache lacks them (code and DMA run forward).
//
// DDR2 side (ui_clk): the c_ port of mig_arb (host/ddr2_port.v): MIG commands, 128-bit words, addresses in 16-bit units, reads back in
// order on c_rd_valid. One DDR2 access at a time; the EWRAM write FIFO first, then the machine's demand (a miss, a save byte), then the
// prefetch. Every line fetch first looks at the tag: a line the prefetch brought in is not fetched twice.
//
// The caches: 16-byte lines, direct-mapped; ROM 2^RI lines, EWRAM 2^EI lines (8 KiB each: the block RAM left beside the host and
// Game Bub's own memories, spec docs/specs/gba.md G1). `flush` (a toggle, ui_clk) clears every tag (a new
// cartridge image); `busy` is high until the sweep is done. The bases are DDR2 byte addresses of what the app put there (16-byte aligned).
`timescale 1ns / 1ps
module gba_mem #(
    parameter integer RI = 9,                   // ROM cache: 512 lines, 8 KiB
    parameter integer EI = 9,                   // EWRAM cache: 512 lines, 8 KiB
    parameter [31:0]  ROM_BASE = 32'h02000000,
    parameter [31:0]  EW_BASE = 32'h01000000,
    parameter [31:0]  BK_BASE = 32'h01040000
) (
    // machine side
    input  wire         clk,
    input  wire         mrst,                   // the machine is reset: the three ports start idle
    input  wire         rom_en,
    input  wire [23:0]  rom_addr,               // halfword
    output wire         rom_ready,
    output wire [15:0]  rom_data,
    input  wire [24:0]  rom_last,               // quasi-static: the image's size - 1
    input  wire         ew_en,
    input  wire         ew_we,
    input  wire [16:0]  ew_addr,                // halfword
    input  wire [15:0]  ew_wdata,
    input  wire [1:0]   ew_strb,
    output reg  [15:0]  ew_rdata = 16'd0,
    output reg          ew_done = 1'b0,
    input  wire         bk_en,
    input  wire         bk_we,
    input  wire [16:0]  bk_addr,                // byte
    input  wire [7:0]   bk_wdata,
    output reg  [7:0]   bk_rdata = 8'hFF,
    output reg          bk_done = 1'b0,
    output reg  [31:0]  rom_misses = 32'd0,     // clk: statistics for the app
    output reg  [31:0]  ew_misses = 32'd0,
    // DDR2 side
    input  wire         ui_clk,
    input  wire         ui_rst,
    input  wire         flush,                  // toggle
    output reg          busy = 1'b1,
    output reg  [26:0]  c_addr = 27'd0,
    output reg  [2:0]   c_cmd = 3'd0,
    output reg          c_en = 1'b0,
    input  wire         c_rdy,
    output reg  [127:0] c_wdf_data = 128'd0,
    output reg  [15:0]  c_wdf_mask = 16'hFFFF,
    output wire         c_wdf_wren,
    input  wire         c_wdf_rdy,
    input  wire [127:0] c_rd_data,
    input  wire         c_rd_valid
);
    localparam integer RT = 24 - 3 - RI;        // ROM tag bits (halfword address above line and index)
    localparam integer ET = 17 - 3 - EI;
    integer i;

    // ================================================================== the cache memories (port a: machine, port b: DDR2 side)
    (* ram_style = "block" *) reg [127:0]  rdat [0:(1<<RI)-1];
    (* ram_style = "block" *) reg [RT:0]   rtag [0:(1<<RI)-1];          // {valid, tag}
    (* ram_style = "block" *) reg [15:0]   edat [0:(8<<EI)-1];          // halfwords: {line, halfword}; see the EWRAM side
    (* ram_style = "block" *) reg [ET:0]   etag [0:(1<<EI)-1];
    initial begin
        for (i = 0; i < (1<<RI); i = i + 1) begin rdat[i] = 128'd0; rtag[i] = 0; end
        for (i = 0; i < (1<<EI); i = i + 1) etag[i] = 0;
        for (i = 0; i < (8<<EI); i = i + 1) edat[i] = 16'd0;
    end

    // ================================================================== the channels between the two sides
    // demand: one request at a time from the machine side, a toggle; the fields stay until the DDR2 side's done toggle comes back
    localparam [1:0] K_ROM = 2'd0, K_EW = 2'd1, K_BKR = 2'd2, K_BKW = 2'd3;
    reg          dm_tgl = 1'b0;                 // clk
    reg  [1:0]   dm_kind = 2'd0;
    reg  [23:0]  dm_addr = 24'd0;               // ROM, EWRAM: the halfword address; save: the byte address
    reg  [7:0]   dm_wdata = 8'd0;
    reg          dd_tgl = 1'b0;                 // ui_clk: done
    reg  [7:0]   dd_byte = 8'hFF;               // the save byte read, stable from the done toggle on
    (* ASYNC_REG = "TRUE" *) reg [1:0] dd_s = 2'd0;
    reg          dd_ack = 1'b0;
    wire         dm_done = dd_s[1] != dd_ack;
    reg          dm_busy = 1'b0;
    // prefetch: a ROM line index request, a toggle; the DDR2 side takes it when idle and answers with its own toggle
    reg          pf_tgl = 1'b0;                 // clk
    reg  [20:0]  pf_line = 21'd0;               // the line (halfword address / 8) after which two lines are wanted
    reg          pd_tgl = 1'b0;                 // ui_clk
    (* ASYNC_REG = "TRUE" *) reg [1:0] pd_s = 2'd0;
    wire         pf_free = pd_s[1] == pf_tgl;
    // the EWRAM write FIFO: 16 x {addr 17, strb 2, data 16}, gray pointers
    reg  [34:0]  wf [0:15];
    reg  [4:0]   wf_wp = 5'd0, wf_wp_g = 5'd0;  // clk
    reg  [4:0]   wf_rp = 5'd0, wf_rp_g = 5'd0;  // ui_clk
    (* ASYNC_REG = "TRUE" *) reg [4:0] wf_rp_s1 = 5'd0, wf_rp_s2 = 5'd0;    // in clk
    (* ASYNC_REG = "TRUE" *) reg [4:0] wf_wp_s1 = 5'd0, wf_wp_s2 = 5'd0;    // in ui_clk
    wire         wf_full = wf_wp_g == {~wf_rp_s2[4:3], wf_rp_s2[2:0]};
    wire         wf_empty_m = wf_wp_g == wf_rp_s2;         // clk: every write so far is in the DDR2 side's hands or done
    wire         wf_empty_u = wf_rp_g == wf_wp_s2;         // ui_clk
    function [4:0] gray(input [4:0] b); gray = b ^ (b >> 1); endfunction

    // ================================================================== machine side: ROM
    localparam [1:0] R_IDLE = 2'd0, R_LOOK = 2'd1, R_MISS = 2'd2, R_RE = 2'd3;
    reg  [1:0]   rs = R_IDLE;
    reg  [23:0]  r_q = 24'd0;
    reg  [127:0] ra_dat = 128'd0;
    reg  [RT:0]  ra_tag = 0;
    reg          r_need = 1'b0;                 // a fill wanted from the demand channel
    reg          r_got = 1'b0;                  // its done
    reg  [20:0]  r_last = 21'h1FFFFF;           // the line the prefetch was last asked for
    wire         r_oob = {r_q, 1'b0} > rom_last;
    wire         r_hit = ra_tag == {1'b1, r_q[23:3+RI]};
    wire         r_ok = rs == R_LOOK && (r_hit || r_oob);
    assign       rom_ready = rs == R_IDLE || r_ok;
    assign       rom_data = r_oob ? r_q[15:0] : ra_dat[16 * r_q[2:0] +: 16];
    wire         r_take = rom_en && rom_ready;
    wire [23:0]  r_look = r_take ? rom_addr : r_q;
    always @(posedge clk) begin
        ra_dat <= rdat[r_look[2+RI:3]];
        ra_tag <= rtag[r_look[2+RI:3]];
    end
    always @(posedge clk) begin
        pd_s <= {pd_s[0], pd_tgl};
        if (mrst) begin rs <= R_IDLE; r_need <= 1'b0; r_last <= 21'h1FFFFF; end
        else case (rs)
        R_IDLE: if (rom_en) begin r_q <= rom_addr; rs <= R_LOOK; end
        R_LOOK: begin
            if (r_ok) begin
                if (rom_en) r_q <= rom_addr; else rs <= R_IDLE;
                if (!r_oob && r_q[23:3] != r_last && pf_free) begin  // a new line: the next two ahead
                    r_last <= r_q[23:3]; pf_line <= r_q[23:3]; pf_tgl <= ~pf_tgl;
                end
            end else begin
                r_need <= 1'b1; rom_misses <= rom_misses + 32'd1; rs <= R_MISS;
            end
        end
        R_MISS: if (r_got) begin r_need <= 1'b0; rs <= R_RE; end
        R_RE: rs <= R_LOOK;                      // the memories read r_q again: the line is in
        endcase
    end

    // ================================================================== machine side: EWRAM
    localparam [2:0] E_IDLE = 3'd0, E_LOOK = 3'd1, E_PUSH = 3'd2, E_DRAIN = 3'd3, E_MISS = 3'd4, E_RE = 3'd5;
    reg  [2:0]   es = E_IDLE;
    reg  [16:0]  e_q = 17'd0;
    reg          e_we = 1'b0;
    reg  [15:0]  e_wd = 16'd0;
    reg  [1:0]   e_st = 2'd0;
    reg  [15:0]  ea_dat = 16'd0;
    reg  [ET:0]  ea_tag = 0;
    reg          e_need = 1'b0, e_got = 1'b0;
    wire [16:0]  e_look = es == E_IDLE ? ew_addr : e_q;
    wire         e_hit = ea_tag == {1'b1, e_q[16:3+EI]};
    wire         ea_w = es == E_LOOK && e_we && e_hit;    // a write that hits: the cached halfword too (port a's one address: e_q)
    // The data memory is a halfword wide, as the machine reads and writes it: a memory written from both sides is a true dual-port
    // block RAM, at most 36 bits wide a port, so a 128-bit line would cost 4 RAMB36 at any depth. Byte write enables with constant
    // indices, the form Vivado maps to the block RAM's own (a part select at a variable position made it build 16 KiB from 128 RAMB18).
`ifdef GBA_MEM_STALE_TEST
    localparam   STALE = 1'b1;                  // the bench's control only (sim/run.sh mem, G4): a write that hits leaves the line stale
`else
    localparam   STALE = 1'b0;
`endif
    integer      eb;
    always @(posedge clk) begin
        ea_dat <= edat[e_look[2+EI:0]];
        ea_tag <= etag[e_look[2+EI:3]];
        for (eb = 0; eb < 2; eb = eb + 1)
            if (ea_w && !STALE && e_st[eb]) edat[e_look[2+EI:0]][8 * eb +: 8] <= e_wd[8 * eb +: 8];
    end
    always @(posedge clk) begin
        ew_done <= 1'b0;
        if (mrst) begin es <= E_IDLE; e_need <= 1'b0; end
        else case (es)
        E_IDLE: if (ew_en && !ew_done) begin
            e_q <= ew_addr; e_we <= ew_we; e_wd <= ew_wdata; e_st <= ew_strb; es <= E_LOOK;
        end
        E_LOOK: if (e_we) begin
            es <= E_PUSH;
            if (!wf_full) begin                  // into the FIFO now: done in time
                wf[wf_wp[3:0]] <= {e_q, e_st, e_wd}; wf_wp <= wf_wp + 5'd1; wf_wp_g <= gray(wf_wp + 5'd1);
                ew_done <= 1'b1; es <= E_IDLE;
            end
        end else if (e_hit) begin
            ew_rdata <= ea_dat; ew_done <= 1'b1; es <= E_IDLE;
        end else begin
            ew_misses <= ew_misses + 32'd1; es <= E_DRAIN;
        end
        E_PUSH: if (!wf_full) begin              // the FIFO was full: wait for room (the machine stalls)
            wf[wf_wp[3:0]] <= {e_q, e_st, e_wd}; wf_wp <= wf_wp + 5'd1; wf_wp_g <= gray(wf_wp + 5'd1);
            ew_done <= 1'b1; es <= E_IDLE;
        end
        E_DRAIN: if (wf_empty_m) begin e_need <= 1'b1; es <= E_MISS; end
        E_MISS: if (e_got) begin e_need <= 1'b0; es <= E_RE; end
        E_RE: es <= E_LOOK;
        default: es <= E_IDLE;
        endcase
    end
    always @(posedge clk) begin
        wf_rp_s1 <= wf_rp_g; wf_rp_s2 <= wf_rp_s1;
    end

    // ================================================================== machine side: save
    localparam [1:0] B_IDLE = 2'd0, B_WAIT = 2'd1;
    reg  [1:0]   bs = B_IDLE;
    reg          b_need = 1'b0, b_got = 1'b0, b_we = 1'b0;
    reg  [16:0]  b_q = 17'd0;
    reg  [7:0]   b_wd = 8'd0;
    always @(posedge clk) begin
        bk_done <= 1'b0;
        if (mrst) begin bs <= B_IDLE; b_need <= 1'b0; end
        else case (bs)
        B_IDLE: if (bk_en && !bk_done) begin
            b_q <= bk_addr; b_we <= bk_we; b_wd <= bk_wdata; b_need <= 1'b1; bs <= B_WAIT;
        end
        B_WAIT: if (b_got) begin
            b_need <= 1'b0; bk_done <= 1'b1; if (!b_we) bk_rdata <= dd_byte; bs <= B_IDLE;
        end
        default: bs <= B_IDLE;
        endcase
    end

    // ================================================================== machine side: the demand channel
    reg  [1:0]   dm_who = 2'd0;                 // 0 ROM, 1 EWRAM, 2 save
    always @(posedge clk) begin
        dd_s <= {dd_s[0], dd_tgl};
        r_got <= 1'b0; e_got <= 1'b0; b_got <= 1'b0;
        if (!dm_busy) begin
            if (r_need && !r_got) begin
                dm_kind <= K_ROM; dm_addr <= r_q; dm_who <= 2'd0; dm_tgl <= ~dm_tgl; dm_busy <= 1'b1;
            end else if (e_need && !e_got) begin
                dm_kind <= K_EW; dm_addr <= {7'd0, e_q}; dm_who <= 2'd1; dm_tgl <= ~dm_tgl; dm_busy <= 1'b1;
            end else if (b_need && !b_got) begin
                dm_kind <= b_we ? K_BKW : K_BKR; dm_addr <= {7'd0, b_q}; dm_wdata <= b_wd; dm_who <= 2'd2;
                dm_tgl <= ~dm_tgl; dm_busy <= 1'b1;
            end
        end else if (dm_done) begin
            dd_ack <= dd_s[1]; dm_busy <= 1'b0;
            case (dm_who) 2'd0: r_got <= 1'b1; 2'd1: e_got <= 1'b1; default: b_got <= 1'b1; endcase
        end
    end

    // ================================================================== DDR2 side
    (* ASYNC_REG = "TRUE" *) reg [1:0] dm_s = 2'd0, pf_s = 2'd0;
    reg          dm_ack = 1'b0;
    wire         dm_rq = dm_s[1] != dm_ack;
    wire         pf_rq = pf_s[1] != pd_tgl;
    (* ASYNC_REG = "TRUE" *) reg [1:0] fl_s = 2'd0;
    reg          fl_ack = 1'b0;
    localparam [3:0] U_FLUSH = 4'd0, U_IDLE = 4'd1, U_WR = 4'd2, U_TAG = 4'd3, U_CHK = 4'd4, U_RD = 4'd5, U_FILL = 4'd6, U_DONE = 4'd7,
                     U_TAG2 = 4'd8;
    reg  [3:0]   us = U_FLUSH;
    reg  [RI-1:0] fl = 0;
    reg          u_pf = 1'b0;                   // the access is the prefetch's
    reg          u_two = 1'b0;                  // the prefetch's second line is still to look at
    reg          u_rom = 1'b0;                  // the line is a ROM line (else EWRAM)
    reg          u_byte = 1'b0;                 // a save byte
    reg  [20:0]  u_line = 21'd0;                // the line: halfword address / 8
    reg  [127:0] u_dat = 128'd0;
    reg  [RT:0]  rb_tag = 0;
    reg  [ET:0]  eb_tag = 0;
    reg          rb_we = 1'b0, eb_we = 1'b0, rb_dwe = 1'b0, eb_dwe = 1'b0, rb_clr = 1'b0;
    reg  [RT:0]  rb_wtag = 0;
    reg  [ET:0]  eb_wtag = 0;
    reg  [RI-1:0] rb_idx = 0;
    reg  [EI-1:0] eb_idx = 0;
    reg  [2:0]   eb_hw = 3'd0, u_hw = 3'd0;     // the EWRAM line is filled a halfword a clock
    reg  [15:0]  eb_wd = 16'd0;
    // port b of each memory has one address, rb_idx / eb_idx: the line looked at, filled or cleared
    integer      ub;
    always @(posedge ui_clk) begin
        rb_tag <= rtag[rb_idx];
        eb_tag <= etag[eb_idx];
        if (rb_we) rtag[rb_idx] <= rb_wtag;
        if (rb_dwe) rdat[rb_idx] <= u_dat;
        if (eb_we) etag[eb_idx] <= eb_wtag;
        for (ub = 0; ub < 2; ub = ub + 1)
            if (eb_dwe) edat[{eb_idx, eb_hw}][8 * ub +: 8] <= eb_wd[8 * ub +: 8];
    end
    wire         u_present = u_rom ? rb_tag == {1'b1, u_line[20:RI]} : eb_tag == {1'b1, u_line[13:EI]};
    wire [34:0]  wf_head = wf[wf_rp[3:0]];
    wire [31:0]  w_byte_a = EW_BASE + {14'd0, wf_head[34:18], 1'b0};
    wire [31:0]  l_byte_a = u_rom ? ROM_BASE + {7'd0, u_line, 4'd0} : EW_BASE + {14'd0, u_line[13:0], 4'd0};
    wire [31:0]  b_byte_a = BK_BASE + {15'd0, dm_addr[16:0]};
    assign c_wdf_wren = c_en && c_cmd == 3'b000;
    always @(posedge ui_clk) begin
        dm_s <= {dm_s[0], dm_tgl};
        pf_s <= {pf_s[0], pf_tgl};
        fl_s <= {fl_s[0], flush};
        wf_wp_s1 <= wf_wp_g; wf_wp_s2 <= wf_wp_s1;
        rb_we <= 1'b0; eb_we <= 1'b0; rb_dwe <= 1'b0; eb_dwe <= 1'b0;
        if (ui_rst) begin
            us <= U_FLUSH; fl <= 0; busy <= 1'b1; c_en <= 1'b0;
        end else case (us)
        U_FLUSH: begin                           // clear every tag of both caches
            rb_we <= 1'b1; rb_idx <= fl; rb_wtag <= 0;
            eb_we <= 1'b1; eb_idx <= fl[EI-1:0]; eb_wtag <= 0;
            fl <= fl + 1'b1;
            if (&fl) begin busy <= 1'b0; us <= U_IDLE; end
        end
        U_IDLE: if (fl_s[1] != fl_ack) begin
            fl_ack <= fl_s[1]; busy <= 1'b1; fl <= 0; us <= U_FLUSH;
        end else if (!wf_empty_u) begin          // an EWRAM write: 2 bytes (or 1) into the DDR2
            c_addr <= {w_byte_a[27:4], 3'd0};
            c_cmd <= 3'b000;
            c_wdf_data <= {8{wf_head[15:0]}};
            c_wdf_mask <= ~((16'd1 << w_byte_a[3:0]) & {16{wf_head[16]}} | (16'd2 << w_byte_a[3:0]) & {16{wf_head[17]}});
            c_en <= 1'b1;
            wf_rp <= wf_rp + 5'd1; wf_rp_g <= gray(wf_rp + 5'd1);
            us <= U_WR; u_byte <= 1'b0; u_pf <= 1'b0;
        end else if (dm_rq) begin
            dm_ack <= dm_s[1]; u_pf <= 1'b0;
            if (dm_kind == K_ROM || dm_kind == K_EW) begin
                u_rom <= dm_kind == K_ROM; u_line <= dm_addr[23:3]; u_byte <= 1'b0; us <= U_TAG;
                rb_idx <= dm_addr[2+RI:3]; eb_idx <= dm_addr[2+EI:3];
            end else begin                       // a save byte
                u_byte <= 1'b1;
                c_addr <= {b_byte_a[27:4], 3'd0};
                c_cmd <= dm_kind == K_BKW ? 3'b000 : 3'b001;
                c_wdf_data <= {16{dm_wdata}};
                c_wdf_mask <= ~(16'd1 << b_byte_a[3:0]);
                c_en <= 1'b1;
                us <= dm_kind == K_BKW ? U_WR : U_RD;
            end
        end else if (pf_rq) begin
            u_pf <= 1'b1; u_two <= 1'b1; u_rom <= 1'b1; u_byte <= 1'b0; u_line <= pf_line + 21'd1; us <= U_TAG;
            rb_idx <= pf_line[RI-1:0] + 1'b1;
        end
        U_TAG: us <= U_CHK;                      // the tag memory reads the line's index (rb_idx / eb_idx)
        U_CHK: if (u_present) us <= U_DONE;
        else begin
            c_addr <= {l_byte_a[27:4], 3'd0}; c_cmd <= 3'b001; c_en <= 1'b1; us <= U_RD;
        end
        U_WR: if (c_rdy && c_wdf_rdy) begin c_en <= 1'b0; us <= u_byte ? U_DONE : U_IDLE; end
        U_RD: begin
            if (c_rdy) c_en <= 1'b0;
            if (c_rd_valid) begin
                u_dat <= c_rd_data; u_hw <= 3'd0;
                dd_byte <= c_rd_data[8 * b_byte_a[3:0] +: 8];
                us <= u_byte ? U_DONE : U_FILL;
            end
        end
        U_FILL: begin                            // the line and its tag into the cache (EWRAM: 8 clocks, the tag with the last halfword)
            if (u_rom) begin rb_dwe <= 1'b1; rb_we <= 1'b1; rb_wtag <= {1'b1, u_line[20:RI]}; us <= U_DONE; end
            else begin
                eb_dwe <= 1'b1; eb_hw <= u_hw; eb_wd <= u_dat[16 * u_hw +: 16]; u_hw <= u_hw + 3'd1;
                if (&u_hw) begin eb_we <= 1'b1; eb_wtag <= {1'b1, u_line[13:EI]}; us <= U_DONE; end
            end
        end
        U_DONE: begin
            if (u_pf && u_two) begin             // the prefetch's second line
                u_two <= 1'b0; u_line <= u_line + 21'd1; rb_idx <= rb_idx + 1'b1; us <= U_TAG2;
            end else begin
                if (u_pf) pd_tgl <= pf_s[1]; else dd_tgl <= ~dd_tgl;
                us <= U_IDLE;
            end
        end
        U_TAG2: if (dm_rq || !wf_empty_u) begin  // a demand or a write waits for no second prefetch line
            pd_tgl <= pf_s[1]; us <= U_IDLE;
        end else us <= U_CHK;                    // the tag memory read rb_idx in this clock
        default: us <= U_IDLE;
        endcase
    end
endmodule
