// SPDX-License-Identifier: GPL-3.0-or-later
// Made from the example core's file (cores/example/rtl/example_jrd.v). Owned by this core, yours to change; it is not part of the host contract.
//
// The core's register window read over JTAG (MultiCore's tools/trxdbg.sh trx <off>), read only: trxdbg reads the registers of the running core
// on the board, the ident too (T321 P6; first written as the GameBoy fork's cores/gameboy/rtl/trx_jrd.v, audit A31).
// The host's side (the staged host/): jtag_dbg.v pulses `re` for one sys_clk and takes `rdata` at the first clock `rvalid` is high after it; top.v
// selects this core for the debug addresses 0x101000-0x101FFF (dbg_trx_sel) and registers that selection one clock after `re` (dbg_is_trx),
// so an `rvalid` left high from an earlier read would be taken at once: `j_rvalid` is low in the clock of `re` and while a read runs.
// trxdbg's convention (MultiCore tools/trxdbg.py _trx_page): a write of the page (0-15) to 0x101400, then a read of 0x101000 + (off & 0xFFF) / 4
// gives the 32-bit word at window offset page * 0x1000 + (off & 0xFFC), byte `off` in bits 7:0.
// The word is read as the app reads it: four byte reads through the register block's read port (re / addr of @CORE_ID@_regs, the data one
// cpu_clk after `re`), each in a clock the app does not use the port, and their `ack` hidden from the app (layer2_@CORE_ID@.v). Page 6 (the host's
// pixel layer, which @CORE_ID@_regs forwards) and a write other than the page are left alone: the read changes nothing in the core.
// What this file fixes: one register block behind the port, whose read has no side effect (@CORE_ID@_regs: IRQ_CAUSE is cleared by a write only).
// Built in when the host's debug master is (core.toml `features` with "jtag"; tools/build_core.tcl defines NO_JTAG_DBG without it): a release
// that leaves "jtag" out of `features` drops both.
`timescale 1ns / 1ps
module @CORE_ID@_jrd (
    input  wire         sys_clk,
    input  wire [23:0]  dbg_addr,
    input  wire         dbg_re,
    input  wire         dbg_we,
    input  wire [31:0]  dbg_wdata,
    input  wire         dbg_trx_sel,
    output reg  [31:0]  j_rdata = 32'd0,
    output wire         j_rvalid,
    input  wire         cpu_clk,
    input  wire         cw_re,                  // the app's access this clock: no read of ours then
    input  wire         cw_we,
    output wire         j_re,                   // into the register block's read port, with j_addr
    output wire [16:0]  j_addr,
    input  wire [7:0]   rdata,                  // the block's read data, one clock after the read
    output wire         j_ack                   // the block's ack this clock answers a read of ours: not the app's
);
`ifdef NO_JTAG_DBG
    always @(posedge sys_clk) j_rdata <= 32'd0;
    assign j_rvalid = 1'b1;
    assign j_re = 1'b0;
    assign j_addr = 17'd0;
    assign j_ack = 1'b0;
`else
    // ---------------------------------------------------------------- sys_clk: the debug master's side
    // The two clocks are asynchronous groups, so nothing times a path between them: each side sets its data one clock of its own before it moves
    // its toggle (rq_go, dn_go), and the other side takes the data only after the toggle came through two flops.
    reg  [3:0]  page = 4'd0;
    reg         busy = 1'b0, rq_go = 1'b0, rq_tgl = 1'b0, dn_seen = 1'b0;
    reg  [15:0] rq_off = 16'd0;
    reg  [31:0] word = 32'd0;                   // cpu_clk; set a cpu_clk clock before dn_tgl moves
    reg         dn_tgl = 1'b0;
    (* ASYNC_REG = "TRUE" *) reg [1:0] dn_s = 2'd0;
    wire        rd = dbg_re && dbg_trx_sel;
    always @(posedge sys_clk) begin
        dn_s <= {dn_s[0], dn_tgl};
        rq_go <= 1'b0;
        if (rq_go) rq_tgl <= ~rq_tgl;           // one sys_clk after rq_off was set
        if (dbg_we && dbg_addr == 24'h101400) page <= dbg_wdata[3:0];
        if (rd) begin
            if (dbg_addr[11:10] == 2'b00 && page != 4'h6) begin
                rq_off <= {page, dbg_addr[9:0], 2'b00};
                rq_go <= 1'b1;
                busy <= 1'b1;
            end else
                j_rdata <= dbg_addr[11:0] == 12'h400 ? {28'd0, page} : 32'd0;
        end else if (busy && dn_s[1] != dn_seen) begin
            dn_seen <= dn_s[1];
            j_rdata <= word;
            busy <= 1'b0;
        end
    end
    assign j_rvalid = !rd && !busy;

    // ---------------------------------------------------------------- cpu_clk: four byte reads through the block's port
    (* ASYNC_REG = "TRUE" *) reg [1:0] rq_s = 2'd0;
    reg         rq_seen = 1'b0, act = 1'b0, got = 1'b0, dn_go = 1'b0;
    reg  [1:0]  bi = 2'd0;
    reg  [15:0] off = 16'd0;
    always @(posedge cpu_clk) begin
        rq_s <= {rq_s[0], rq_tgl};
        got <= j_re;
        dn_go <= 1'b0;
        if (dn_go) dn_tgl <= ~dn_tgl;           // one cpu_clk after the word's last byte
        if (!act && rq_s[1] != rq_seen) begin
            rq_seen <= rq_s[1];
            off <= rq_off;                      // set a sys_clk clock before rq_tgl moved: stable here
            bi <= 2'd0;
            act <= 1'b1;
        end
        if (got) begin
            word[8 * bi +: 8] <= rdata;
            bi <= bi + 2'd1;
            if (bi == 2'd3) begin act <= 1'b0; dn_go <= 1'b1; end
        end
    end
    assign j_re = act && !got && !cw_re && !cw_we;
    assign j_addr = {1'b0, off[15:2], bi};
    assign j_ack = got;
`endif
endmodule
