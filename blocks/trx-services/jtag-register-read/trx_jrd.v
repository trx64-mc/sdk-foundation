// SPDX-License-Identifier: GPL-3.0-or-later
// trx_jrd: the core's register window read over JTAG (tools/trxdbg.sh trx <off> of MultiCore), read only.
// The host's side (blocks/host): jtag_dbg.v:54-79 pulses `re` for one sys_clk and takes `rdata` the first clock `rvalid` is high after
// it; top.v:1080 selects this core for debug addresses 0x101000-0x101FFF (dbg_trx_sel), top.v:1142-1145 registers that selection one
// clock after `re`, so an `rvalid` left high from an earlier read would be taken at once: `j_rvalid` is low in the clock of `re` and
// while a read runs. trxdbg's convention (tools/trxdbg.py _trx_page): a write of the page (0-15) to 0x101400, then a read of
// 0x101000 + (off & 0xFFF) / 4 gives the 32-bit word at window offset page * 0x1000 + (off & 0xFFC), byte `off` in bits 7:0.
// The word is read as the app reads it: four byte reads through the register blocks' read port (cw_re / cw_addr, the data one cpu_clk
// after `re`), each in a clock the app does not use the port, and their `ack` hidden from the app. Page 6 (the host's pixel layer,
// which ddt_regs forwards) and a write other than the page are left alone: the read changes nothing in the core.
// Built in when the host's debug master is (core.toml `features` with "jtag"; tools/build_core.tcl defines NO_JTAG_DBG without it).
`timescale 1ns / 1ps
module trx_jrd (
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
    output wire         j_re,                   // into the register blocks' read port, with j_addr
    output wire [16:0]  j_addr,
    input  wire [7:0]   rdata,                  // the blocks' read data (ORed), one clock after the read
    output wire         j_ack                   // the blocks' ack this clock answers a read of ours: not the app's
);
`ifdef NO_JTAG_DBG
    always @(posedge sys_clk) j_rdata <= 32'd0;
    assign j_rvalid = 1'b1;
    assign j_re = 1'b0;
    assign j_addr = 17'd0;
    assign j_ack = 1'b0;
`else
    // ---------------------------------------------------------------- sys_clk: the debug master's side
    reg  [3:0]  page = 4'd0;
    reg         busy = 1'b0, rq_tgl = 1'b0, dn_seen = 1'b0;
    reg  [15:0] rq_off = 16'd0;
    reg  [31:0] word = 32'd0;                   // cpu_clk; stable when dn_tgl moves
    reg         dn_tgl = 1'b0;
    (* ASYNC_REG = "TRUE" *) reg [1:0] dn_s = 2'd0;
    wire        rd = dbg_re && dbg_trx_sel;
    always @(posedge sys_clk) begin
        dn_s <= {dn_s[0], dn_tgl};
        if (dbg_we && dbg_addr == 24'h101400) page <= dbg_wdata[3:0];
        if (rd) begin
            if (dbg_addr[11:10] == 2'b00 && page != 4'h6) begin
                rq_off <= {page, dbg_addr[9:0], 2'b00};
                rq_tgl <= ~rq_tgl;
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

    // ---------------------------------------------------------------- cpu_clk: four byte reads through the blocks' port
    (* ASYNC_REG = "TRUE" *) reg [1:0] rq_s = 2'd0;
    reg         rq_seen = 1'b0, act = 1'b0, got = 1'b0;
    reg  [1:0]  bi = 2'd0;
    reg  [15:0] off = 16'd0;
    always @(posedge cpu_clk) begin
        rq_s <= {rq_s[0], rq_tgl};
        got <= j_re;
        if (!act && rq_s[1] != rq_seen) begin
            rq_seen <= rq_s[1];
            off <= rq_off;                      // set a sys_clk clock before rq_tgl moved: stable here
            bi <= 2'd0;
            act <= 1'b1;
        end
        if (got) begin
            word[8 * bi +: 8] <= rdata;
            bi <= bi + 2'd1;
            if (bi == 2'd3) begin act <= 1'b0; dn_tgl <= ~dn_tgl; end
        end
    end
    assign j_re = act && !got && !cw_re && !cw_we;
    assign j_addr = {1'b0, off[15:2], bi};
    assign j_ack = got;
`endif
endmodule
