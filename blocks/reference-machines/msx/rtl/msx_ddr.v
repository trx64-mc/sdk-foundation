// SPDX-License-Identifier: GPL-3.0-or-later
// The DDR2 hub of the MSX core (docs/specs/msx-architecture.md 3.4, 3.5). Own file of this core.
//
// One client of the host's real-time port c_* (ui_clk, blocks/host/ddr2_port.v:148-153: c_* beats the video and the RISC-V whenever c_en is up, `c_rdy` =
// `c_wdf_rdy` = `cart` = ok && c_en). The hub takes one command at a time from three clients, in this fixed priority:
//   0  the cache's command FIFO (msx_mem.v, written on msx_free): line writes with a byte mask, and line fills (reads), strictly in the order of the
//      machine's accesses
//   1  the tape adapter (msx_avl.sv, ui_clk): one 16-byte line read or masked write
//   2  the sector buffer of R4a (rtl/own/msx_secbuf.sv, ui_clk): the same port as the tape's (docs/handover/m1-mem.md, 1)
// c_en drops for at least two ui_clk after every command (the S_GAP state and the idle clock): the video client and the RISC-V get their turn while
// the machine runs from the DDR2. A command is one 128-bit word of 16 bytes (c_addr = {0, line[22:0], 3'b000}: 16-bit word address, low 3 bits 0).
//
// The command FIFO: 16 entries x 168 bits in distributed RAM (block RAM is spent: 9.2 / 6.2), written on `fclk` (msx_free) and read asynchronously on
// ui_clk; two gray pointers of 5 bits cross by two flops each. An entry is written at the same fclk edge as its pointer moves; the read side sees the new
// pointer only through wp_s1 and wp_s2 and reads the entry in the clock after wp_s2 changed, so the entry has two ui_clk to settle before it is taken (the
// margin is the synchroniser's, msx.xdc times no path between the clocks). It is not overwritten before the read pointer has come back (the writer counts
// entries with the synchronised read pointer, so its count is never lower than the real one).
//   entry[167]      1 = fill (read a line), 0 = write
//   entry[166:144]  system line = sysaddr[26:4]; the DDR2 line is that + 0x200000 (0x02000000 + sysaddr, 3.2)
//   entry[143:16]   write data
//   entry[15:0]     write byte enables, 1 = write the byte (inverted into c_wdf_mask here)
// A fill's answer comes back as cc_line with a toggle (cc_done_tgl, ui_clk): the line register is its own, so no other client overwrites it before msx_mem
// has taken it. A fill leaves the FIFO when its data has come (a ui_rst in between replays it); a write when the port took it.
`timescale 1ns / 1ps
module msx_ddr (
    input  wire         fclk,                   // msx_free
    input  wire         ui_clk,
    input  wire         ui_rst,
    // ---- cache client (msx_mem.v)
    input  wire         fq_we,                  // fclk: push fq_wd
    input  wire [167:0] fq_wd,
    output wire [4:0]   fq_cnt,                 // fclk: entries pushed and not yet taken (written pointer - synchronised read pointer), 0..16
    output reg          cc_done_tgl = 1'b0,     // ui_clk: a fill's line is in cc_line (toggle)
    output reg  [127:0] cc_line = 128'd0,
    // ---- tape adapter (msx_avl.sv), sector buffer (R4a); ui_clk
    input  wire         tp_req,
    input  wire         tp_we,
    input  wire [22:0]  tp_line,
    input  wire [127:0] tp_wdata,
    input  wire [15:0]  tp_mask,                // 1 = byte not written (c_wdf_mask polarity)
    output wire         tp_done,
    input  wire         sb_req,
    input  wire         sb_we,
    input  wire [22:0]  sb_line,
    input  wire [127:0] sb_wdata,
    input  wire [15:0]  sb_mask,
    output wire         sb_done,
    output reg  [127:0] rd_line = 128'd0,       // the last read of client 1 or 2, valid in the clock of its done
    // ---- the host's port, ui_clk
    output reg  [26:0]  c_addr = 27'd0,
    output reg  [2:0]   c_cmd = 3'd0,
    output wire         c_en,
    input  wire         c_rdy,
    output reg  [127:0] c_wdf_data = 128'd0,
    output reg  [15:0]  c_wdf_mask = 16'hFFFF,
    output wire         c_wdf_wren,
    input  wire         c_wdf_rdy,
    input  wire [127:0] c_rd_data,
    input  wire         c_rd_valid
);
    // ------------------------------------------------------------------ the FIFO, write side (fclk)
    (* ram_style = "distributed" *) reg [167:0] fmem [0:15];
    reg  [4:0] wp = 5'd0;
    reg  [4:0] wpg = 5'd0;                       // gray of wp, registered with it
    wire [4:0] wp_n = wp + 5'd1;
    always @(posedge fclk) begin
        if (fq_we) begin
            fmem[wp[3:0]] <= fq_wd;
            wp  <= wp_n;
            wpg <= wp_n ^ {1'b0, wp_n[4:1]};
        end
    end
    reg  [4:0] rpg = 5'd0;
    (* ASYNC_REG = "TRUE" *) reg [4:0] rp_s1 = 5'd0, rp_s2 = 5'd0;       // gray of the read pointer, on fclk
    always @(posedge fclk) begin rp_s1 <= rpg; rp_s2 <= rp_s1; end
    wire [4:0] rp_f = {rp_s2[4], ^rp_s2[4:3], ^rp_s2[4:2], ^rp_s2[4:1], ^rp_s2[4:0]};   // gray to binary
    assign fq_cnt = wp - rp_f;

    // ------------------------------------------------------------------ the FIFO, read side (ui_clk)
    reg  [4:0] rp = 5'd0;
    (* ASYNC_REG = "TRUE" *) reg [4:0] wp_s1 = 5'd0, wp_s2 = 5'd0;
    always @(posedge ui_clk) begin wp_s1 <= wpg; wp_s2 <= wp_s1; end
    wire [4:0] wp_u = {wp_s2[4], ^wp_s2[4:3], ^wp_s2[4:2], ^wp_s2[4:1], ^wp_s2[4:0]};
    wire         nonempty = (wp_u != rp);
    wire [167:0] ent = fmem[rp[3:0]];
    wire [4:0]   rp_n = rp + 5'd1;

    // ------------------------------------------------------------------ the command engine (ui_clk)
    localparam [1:0] S_IDLE = 2'd0, S_ISSUE = 2'd1, S_WAITR = 2'd2, S_GAP = 2'd3;
    reg  [1:0] st = S_IDLE;
    reg  [1:0] who = 2'd0;                       // 0 FIFO, 1 tape, 2 sector buffer
    reg        c_en_r = 1'b0, c_wr_r = 1'b0;
    reg        tp_done_r = 1'b0, sb_done_r = 1'b0;
    assign c_en       = c_en_r;
    assign c_wdf_wren = c_wr_r;
    assign tp_done    = tp_done_r;
    assign sb_done    = sb_done_r;
    wire [22:0] ent_line = ent[166:144] + 23'h200000;
    wire        taken    = c_en_r && c_rdy && (!c_wr_r || c_wdf_rdy);
    always @(posedge ui_clk) begin
        tp_done_r <= 1'b0;
        sb_done_r <= 1'b0;
        if (ui_rst) begin
            st <= S_IDLE; c_en_r <= 1'b0; c_wr_r <= 1'b0;
        end else begin
            case (st)
            S_IDLE: begin
                if (nonempty) begin
                    who        <= 2'd0;
                    c_addr     <= {1'b0, ent_line, 3'b000};
                    c_cmd      <= ent[167] ? 3'b001 : 3'b000;
                    c_wdf_data <= ent[143:16];
                    c_wdf_mask <= ~ent[15:0];
                    c_wr_r     <= !ent[167];
                    c_en_r     <= 1'b1;
                    st         <= S_ISSUE;
                end else if (tp_req) begin
                    who        <= 2'd1;
                    c_addr     <= {1'b0, tp_line, 3'b000};
                    c_cmd      <= tp_we ? 3'b000 : 3'b001;
                    c_wdf_data <= tp_wdata;
                    c_wdf_mask <= tp_mask;
                    c_wr_r     <= tp_we;
                    c_en_r     <= 1'b1;
                    st         <= S_ISSUE;
                end else if (sb_req) begin
                    who        <= 2'd2;
                    c_addr     <= {1'b0, sb_line, 3'b000};
                    c_cmd      <= sb_we ? 3'b000 : 3'b001;
                    c_wdf_data <= sb_wdata;
                    c_wdf_mask <= sb_mask;
                    c_wr_r     <= sb_we;
                    c_en_r     <= 1'b1;
                    st         <= S_ISSUE;
                end
            end
            S_ISSUE: if (taken) begin
                c_en_r <= 1'b0;
                c_wr_r <= 1'b0;
                if (c_cmd == 3'b000) begin           // a write is done when the port has it
                    case (who)
                    2'd0: begin rp <= rp_n; rpg <= rp_n ^ {1'b0, rp_n[4:1]}; end
                    2'd1: tp_done_r <= 1'b1;
                    default: sb_done_r <= 1'b1;
                    endcase
                    st <= S_GAP;
                end else st <= S_WAITR;
            end
            S_WAITR: if (c_rd_valid) begin
                case (who)
                2'd0: begin
                    cc_line     <= c_rd_data;
                    cc_done_tgl <= ~cc_done_tgl;
                    rp          <= rp_n;
                    rpg         <= rp_n ^ {1'b0, rp_n[4:1]};
                end
                2'd1: begin rd_line <= c_rd_data; tp_done_r <= 1'b1; end
                default: begin rd_line <= c_rd_data; sb_done_r <= 1'b1; end
                endcase
                st <= S_GAP;
            end
            S_GAP: st <= S_IDLE;                     // c_en has been low for this clock; the next command may go out in the one after
            default: st <= S_IDLE;
            endcase
        end
    end
endmodule
