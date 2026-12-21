// SPDX-License-Identifier: CERN-OHL-S-2.0
// The cartridge's memory: ROM (to 8 MiB) and cartridge RAM (to 128 KiB) in the DDR2, behind a cache in block RAM. Written for this core.
//
// Machine side (clk, the machine's 8 MHz clock): TrxCartridge's dataAccess. `req` pulses with rom/write/addr/wdata; `valid` pulses when the
// access is done, `rdata` holds until the next request. A read that hits the cache is done two clocks after `req` (the machine waits for
// nothing: single speed allows 7 clocks, double speed and HDMA 3). A miss asks the DDR2 side for the line and looks again when it is there.
// A write updates the cache line if it holds it and always goes through to the DDR2; `valid` comes when the DDR2 side has handed the
// write to the arbiter.
//
// DDR2 side (ui_clk): the c_ port of mig_arb (host/ddr2_port.v): MIG commands, 128-bit words, addresses in 16-bit units, reads come back
// in order on c_rd_valid. One access at a time. `rom_base` and `ram_base` are DDR2 byte addresses (16-byte aligned) of the images the
// app put there; `rom_mask` and `ram_mask` are the image sizes minus 1 (a power of two minus 1).
//
// The cache: 1024 lines of 16 bytes, direct-mapped by addr[13:4]; the tag is {rom, addr[22:14]} and a valid bit. `flush` (ui_clk, a
// level) clears every line (after a new cartridge image); `busy` stays high until the sweep is done.
`timescale 1ns / 1ps
module gb_cartmem (
    // machine side
    input  wire         clk,
    input  wire         req,
    input  wire         rom,
    input  wire         write,
    input  wire [22:0]  addr,
    input  wire [7:0]   wdata,
    output reg  [7:0]   rdata = 8'hFF,
    output reg          valid = 1'b0,
    output reg  [31:0]  misses = 32'd0,         // clk: lines fetched since the last flush (statistics for the app)
    // DDR2 side
    input  wire         ui_clk,
    input  wire         ui_rst,
    input  wire [31:0]  rom_base,               // quasi-static: written by the app while the machine is held
    input  wire [22:0]  rom_mask,
    input  wire [31:0]  ram_base,
    input  wire [16:0]  ram_mask,
    input  wire         flush,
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
    // ------------------------------------------------------------------ the cache memories
    // data: 1024 x 128, port a = machine (read, byte write), port b = DDR2 side (line fill)
    (* ram_style = "block" *) reg [127:0] dat [0:1023];
    // tag: 1024 x 11 {valid, rom, addr[22:14]}, port a = machine (read), port b = DDR2 side (fill, flush)
    (* ram_style = "block" *) reg [10:0]  tag [0:1023];
    integer i;
    initial for (i = 0; i < 1024; i = i + 1) begin dat[i] = 128'd0; tag[i] = 11'd0; end

    // ------------------------------------------------------------------ machine side
    localparam M_IDLE = 3'd0, M_LOOK = 3'd1, M_CMP = 3'd2, M_WAIT = 3'd3, M_WWAIT = 3'd4;
    reg  [2:0]   ms = M_IDLE;
    reg          q_rom = 1'b0, q_write = 1'b0;
    reg  [22:0]  q_addr = 23'd0;
    reg  [7:0]   q_wdata = 8'd0;
    reg  [127:0] a_dat = 128'd0;
    reg  [10:0]  a_tag = 11'd0;
    reg          a_we = 1'b0;
    reg  [15:0]  a_be = 16'd0;
    wire [9:0]   a_idx = q_addr[13:4];
    // the request towards the DDR2 side: a toggle, the fields stable while it is open
    reg          rq_tgl = 1'b0;                 // clk
    (* ASYNC_REG = "TRUE" *) reg [1:0] dn_s = 2'd0;   // the DDR2 side's done toggle, synchronised
    reg          dn_ack = 1'b0;
    wire         dn = dn_s[1] != dn_ack;        // a done that this side has not taken yet
    always @(posedge clk) begin
        dn_s <= {dn_s[0], dn_tgl};
        a_dat <= dat[a_idx];
        a_tag <= tag[a_idx];
        if (a_we) begin
            for (i = 0; i < 16; i = i + 1)
                if (a_be[i]) dat[a_idx][i*8 +: 8] <= q_wdata;
        end
    end
    wire         hit = a_tag[10] && a_tag[9] == q_rom && a_tag[8:0] == q_addr[22:14];
    wire [7:0]   hit_byte = a_dat[q_addr[3:0]*8 +: 8];
    always @(posedge clk) begin
        valid <= 1'b0;
        a_we <= 1'b0;
        case (ms)
        M_IDLE: if (req) begin
            q_rom <= rom; q_write <= write; q_addr <= addr; q_wdata <= wdata;
            ms <= M_LOOK;                        // the memories read a_idx of the new address in the next clock
        end
        M_LOOK: ms <= M_CMP;
        M_CMP: begin
            if (q_write) begin
                if (hit) begin a_we <= 1'b1; a_be <= 16'd1 << q_addr[3:0]; end
                rq_tgl <= ~rq_tgl; ms <= M_WWAIT;
            end else if (hit) begin
                rdata <= hit_byte; valid <= 1'b1; ms <= M_IDLE;
            end else begin
                rq_tgl <= ~rq_tgl; misses <= misses + 32'd1; ms <= M_WAIT;
            end
        end
        M_WAIT: if (dn) begin dn_ack <= dn_s[1]; ms <= M_LOOK; end   // the line is in: look again (the tag memory has it now)
        M_WWAIT: if (dn) begin dn_ack <= dn_s[1]; rdata <= q_wdata; valid <= 1'b1; ms <= M_IDLE; end
        default: ms <= M_IDLE;
        endcase
    end

    // ------------------------------------------------------------------ DDR2 side
    (* ASYNC_REG = "TRUE" *) reg [1:0] rq_s = 2'd0;
    reg          rq_ack = 1'b0;
    reg          dn_tgl = 1'b0;                 // ui_clk
    wire         rq = rq_s[1] != rq_ack;        // a request that this side has not taken yet (kept while it flushes)
    localparam U_FLUSH = 3'd0, U_IDLE = 3'd1, U_RD = 3'd3, U_FILL = 3'd4, U_WR = 3'd5;
    reg  [2:0]   us = U_FLUSH;
    reg  [9:0]   fl = 10'd0;
    reg  [127:0] line = 128'd0;
    reg          b_we = 1'b0;
    reg  [9:0]   b_idx = 10'd0;
    reg  [10:0]  b_tag = 11'd0;
    reg  [127:0] b_dat = 128'd0;
    reg          b_dwe = 1'b0;
    // the request's fields cross as they are: stable from the toggle until done
    wire [31:0]  byte_a = q_rom ? rom_base + {9'd0, q_addr & rom_mask} : ram_base + {15'd0, q_addr[16:0] & ram_mask};
    always @(posedge ui_clk) begin
        if (b_we) tag[b_idx] <= b_tag;
        if (b_dwe) dat[b_idx] <= b_dat;
    end
    assign c_wdf_wren = c_en && c_cmd == 3'b000;
    always @(posedge ui_clk) begin
        rq_s <= {rq_s[0], rq_tgl};
        b_we <= 1'b0; b_dwe <= 1'b0;
        if (ui_rst) begin
            us <= U_FLUSH; fl <= 10'd0; busy <= 1'b1; c_en <= 1'b0;
        end else case (us)
        U_FLUSH: begin                           // clear every tag
            b_we <= 1'b1; b_idx <= fl; b_tag <= 11'd0; fl <= fl + 10'd1;
            if (fl == 10'd1023) begin busy <= 1'b0; us <= U_IDLE; end
        end
        U_IDLE: if (flush) begin
            busy <= 1'b1; fl <= 10'd0; us <= U_FLUSH;
        end else if (rq) begin
            rq_ack <= rq_s[1];
            c_addr <= {byte_a[27:4], 3'd0};      // 16-bit units of the 16-byte line: byte address / 2, the low 3 bits 0
            if (q_write) begin
                c_cmd <= 3'b000;
                c_wdf_data <= {16{q_wdata}};
                c_wdf_mask <= ~(16'd1 << byte_a[3:0]);   // MIG: a 1 keeps the byte
                us <= U_WR;
            end else begin
                c_cmd <= 3'b001;
                us <= U_RD;
            end
            c_en <= 1'b1;
        end
        U_WR: if (c_rdy && c_wdf_rdy) begin c_en <= 1'b0; dn_tgl <= ~dn_tgl; us <= U_IDLE; end
        U_RD: begin
            if (c_rdy) c_en <= 1'b0;
            if (c_rd_valid) begin line <= c_rd_data; us <= U_FILL; end
        end
        U_FILL: begin                            // the line and its tag into the cache, then done
            b_dwe <= 1'b1; b_dat <= line; b_we <= 1'b1; b_idx <= q_addr[13:4]; b_tag <= {1'b1, q_rom, q_addr[22:14]};
            dn_tgl <= ~dn_tgl; us <= U_IDLE;
        end
        default: us <= U_IDLE;
        endcase
    end
endmodule
