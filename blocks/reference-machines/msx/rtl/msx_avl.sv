// SPDX-License-Identifier: GPL-3.0-or-later
// The tape's DDR2 path of the MSX core (docs/specs/msx-architecture.md 3.5). Own file of this core.
//
// ddram.sv (vendored, unchanged, inside msx_top on msx_clk) is the cassette's memory: tape.sv reads the .CAS through it. This module is the Avalon side
// ddram.sv talks to (DDRAM_*) on msx_clk and the client of the hub (msx_ddr.v) on ui_clk. Requests and answers cross by toggles; the data beside a toggle moves
// at the same edge as the toggle and is held until the answer. The receiver takes the data when its three-flop synchroniser shows the edge (flops 2 and 3
// differ), i.e. two of its clocks after the first flop saw the toggle: that is the data's time to settle (msx.xdc times no path between the clocks). A stopped
// msx_clk loses nothing.
//
// Avalon (ddram.sv:101-143): ddram raises RD or WE for one clock when BUSY is low; BUSY here rises in the clock after, stays up until the request is
// answered; a read's 64 bits come with one clock of DOUT_READY (ddram.sv:96-100 takes them while BUSY is high or low).
// The address: DDRAM_ADDR = {4'b0011, ram_address[27:3]}, a 64-bit word of the 256 MB at 0x30000000. Only the cassette area is served: ram_address in
// [DDR3_CAS, DDR3_CAS + 1 MiB) (msx_package.sv: 0x1700000), mapped to the staging of 3.2 at 0x01000000. Any other address reads FF and sets the sticky error.
// The loader no longer reads through ddram (R1), nothing else lives behind it. A write is served as well (a masked 8-byte write of the line), though
// tape.sv never writes.
//
// Download emulation, index 5 only (3.5): the app writes the .CAS into the cassette area, the size into TAPE_SIZE (cpu_clk), then toggles tape_go_tgl: ioctl_download
// is high for 4 machine clocks with ioctl_index = 5 and ioctl_addr = SIZE, then low (msx_system.sv:569-581 takes the size while it is high and `cas_load`
// on the fall). tape_stat b1 stays up from the toggle until the fall has happened on msx_clk.
`timescale 1ns / 1ps
module msx_avl (
    input  logic        msx_clk,
    input  logic        ui_clk,
    input  logic        ui_rst,
    input  logic        cpu_clk,
    // ---- ddram.sv's Avalon master (msx_top DDRAM_*), msx_clk
    output logic        DDRAM_BUSY,
    input  logic [7:0]  DDRAM_BURSTCNT,
    input  logic [28:0] DDRAM_ADDR,
    output logic [63:0] DDRAM_DOUT,
    output logic        DDRAM_DOUT_READY,
    input  logic        DDRAM_RD,
    input  logic [63:0] DDRAM_DIN,
    input  logic [7:0]  DDRAM_BE,
    input  logic        DDRAM_WE,
    // ---- the download emulation into msx_top, msx_clk
    output logic        ioctl_download = 1'b0,
    output logic [15:0] ioctl_index,
    output logic [26:0] ioctl_addr,
    // ---- the TAPE registers (msx_mem.v), cpu_clk
    input  logic [26:0] tape_size,
    input  logic        tape_go_tgl,
    input  logic        tape_clr_tgl,
    output logic [7:0]  tape_stat,
    // ---- the hub's tape client, ui_clk
    output logic        tp_req = 1'b0,
    output logic        tp_we = 1'b0,
    output logic [22:0] tp_line = 23'd0,
    output logic [127:0] tp_wdata = 128'd0,
    output logic [15:0] tp_mask = 16'hFFFF,
    input  logic        tp_done,
    input  logic [127:0] rd_line
);
    wire unused_burst = &{1'b0, DDRAM_BURSTCNT};      // always 1 (ddram.sv)

    // ------------------------------------------------------------------ msx_clk: the Avalon slave
    logic        busy_r = 1'b0;
    logic        req_tgl = 1'b0;                      // msx_clk -> ui_clk
    (* ASYNC_REG = "TRUE" *) logic [2:0] dn_s = 3'b000;     // ui_clk -> msx_clk
    logic        dn_tgl = 1'b0;                       // ui_clk
    logic [24:0] a_w = 25'd0;                         // 64-bit word index of the request
    logic        a_we = 1'b0;
    logic [7:0]  a_be = 8'd0;
    logic [63:0] a_din = 64'd0;
    logic [63:0] rd64 = 64'd0;                        // ui_clk: the half of the answer
    logic        err = 1'b0;
    logic        dout_rdy = 1'b0;
    logic [63:0] dout_r = 64'd0;
    // ddram.sv's cassette area: byte 0x1700000 + 1 MiB = 64-bit words 0x2E0000 + 0x20000
    wire         in_rng = (DDRAM_ADDR[24:17] == 8'h17);
    (* ASYNC_REG = "TRUE" *) logic [2:0] clr_s = 3'b000;
    logic        clr_seen = 1'b0;
    always_ff @(posedge msx_clk) begin
        dn_s <= {dn_s[1:0], dn_tgl};
        clr_s <= {clr_s[1:0], tape_clr_tgl};
        dout_rdy <= 1'b0;
        if (clr_s[2] != clr_s[1]) err <= 1'b0;
        if (!busy_r && (DDRAM_RD || DDRAM_WE)) begin
            a_w  <= DDRAM_ADDR[24:0];
            a_we <= DDRAM_WE;
            a_be <= DDRAM_BE;
            a_din <= DDRAM_DIN;
            if (in_rng) begin
                busy_r  <= 1'b1;
                req_tgl <= ~req_tgl;
            end else begin
                err <= 1'b1;
                if (DDRAM_RD) begin dout_r <= 64'hFFFF_FFFF_FFFF_FFFF; dout_rdy <= 1'b1; end
            end
        end
        if (busy_r && (dn_s[2] != dn_s[1])) begin
            busy_r <= 1'b0;
            if (!a_we) begin dout_r <= rd64; dout_rdy <= 1'b1; end
        end
    end
    assign DDRAM_BUSY       = busy_r;
    assign DDRAM_DOUT       = dout_r;
    assign DDRAM_DOUT_READY = dout_rdy;

    // ------------------------------------------------------------------ ui_clk: the hub's client
    (* ASYNC_REG = "TRUE" *) logic [2:0] rq_s = 3'b000;
    always_ff @(posedge ui_clk) begin
        rq_s <= {rq_s[1:0], req_tgl};
        if (ui_rst) tp_req <= 1'b0;
        else begin
            if (!tp_req && (rq_s[2] != rq_s[1])) begin
                // the request's fields moved with the toggle on msx_clk (two ui_clk ago at least: rq_s) and stay until the answer
                tp_req   <= 1'b1;
                tp_we    <= a_we;
                tp_line  <= {3'b001, 4'd0, a_w[16:1]};          // 0x01000000 >> 4 = 0x100000, the cassette area's line
                tp_wdata <= {a_din, a_din};
                tp_mask  <= a_we ? ~({8'd0, a_be} << (a_w[0] ? 4'd8 : 4'd0)) : 16'hFFFF;
            end
            if (tp_req && tp_done) begin
                tp_req <= 1'b0;
                if (!tp_we) rd64 <= a_w[0] ? rd_line[127:64] : rd_line[63:0];
                dn_tgl <= ~dn_tgl;                               // with rd64; msx_clk takes rd64 two clocks after dn_s[0] saw the toggle
            end
        end
    end

    // ------------------------------------------------------------------ the download emulation (msx_clk)
    (* ASYNC_REG = "TRUE" *) logic [2:0] go_s = 3'b000;
    logic        go_seen = 1'b0;
    logic        go_ack = 1'b0;                       // toggles when an event is through
    logic [2:0]  dl_cnt = 3'd0;
    logic [26:0] size_m = 27'd0;
    always_ff @(posedge msx_clk) begin
        go_s <= {go_s[1:0], tape_go_tgl};
        if (dl_cnt != 3'd0) begin
            dl_cnt <= dl_cnt - 3'd1;
            if (dl_cnt == 3'd1) begin ioctl_download <= 1'b0; go_ack <= ~go_ack; end
        end else if (go_s[1] != go_seen) begin
            go_seen        <= go_s[1];
            size_m         <= tape_size;                // set well before the toggle (the app writes SIZE, then CTL): stable
            ioctl_download <= 1'b1;
            dl_cnt         <= 3'd4;
        end
    end
    assign ioctl_index = 16'd5;
    assign ioctl_addr  = size_m;

    // ------------------------------------------------------------------ the status on cpu_clk
    (* ASYNC_REG = "TRUE" *) logic [1:0] err_s = 2'b00, ack_s = 2'b00;
    always_ff @(posedge cpu_clk) begin
        err_s <= {err_s[0], err};
        ack_s <= {ack_s[0], go_ack};
    end
    // an event is open from the app's toggle until the machine side has taken it through: the toggles agree again when go_ack has followed
    // (go_ack flips once per event, tape_go_tgl once per strobe)
    assign tape_stat = {6'd0, (ack_s[1] != tape_go_tgl), err_s[1]};
endmodule
