// T277 D1, D2, D5: the POT measurement block of the diag core. Written for this project (TREX); the rhythm is the SID's (256 machine cycles discharge, 256 cycles count, one
// measurement per 512), nothing is copied from another core.
//   A cycle tick (PAL 985248 Hz or NTSC 1022727 Hz, a phase accumulator on clk = cpu_clk 100 MHz: exact on average, one clk of jitter) steps a 9 bit counter c. c[8] = 0: discharge
//   phase, PADDLE_DIS driven at dis_lvl (the level that discharges is a register bit: no guessed level, D5). c[8] = 1: count phase, DIS driven at ~dis_lvl (released instead when
//   dis_rel). PADDLE_ADJ is held while the block runs: adj 0 open (high-Z), 1 low, 2 high, 3 as 0 (D2).
//   In the count phase every tick samples the four comparators (2 FF synchronised); the first sample of line i that reads "crossed" (cmp high, or low when pol) latches the
//   index of that tick, 0..255, counted from the first tick after the discharge ended. A line that never crosses reads 0xFF with its cross flag 0 (a line crossed at tick 255 also
//   reads 0xFF, its flag 1). A line already crossed at the first tick reads 0 (flag 1). disend = the level of the comparators at the last tick of the discharge phase.
//   At the end of the count phase the four counts, flags and disend are copied to the outputs together (no tearing) and `periods` counts up (8 bit, wraps). en = 0 releases both pins and clears everything.
`timescale 1ns / 1ps
module pot_meas (
    input  wire       clk,
    input  wire       en,
    input  wire       dis_lvl,
    input  wire [1:0] adj,
    input  wire       ntsc,
    input  wire       dis_rel,
    input  wire       pol,
    input  wire [3:0] cmp_i,           // PADDLE_CMP[3:0], asynchronous
    output wire       dis_o, dis_en, adj_o, adj_en,
    output reg  [31:0] cnt = {4{8'hFF}},    // byte i = line i
    output reg  [3:0] xing = 4'd0,
    output reg  [3:0] disend = 4'd0,
    output reg  [7:0] periods = 8'd0,
    output wire [3:0] live,            // the synchronised comparators now
    output wire       phase            // 0 discharge, 1 count
);
    localparam [26:0] CLK_HZ = 27'd100000000;
    (* ASYNC_REG = "TRUE" *) reg [3:0] s1 = 4'd0, s2 = 4'd0;
    reg [26:0] acc = 27'd0;
    reg [8:0]  c = 9'd0;
    reg [3:0]  fnd = 4'd0, dend = 4'd0;
    reg [31:0] cw = {4{8'hFF}};
    wire [26:0] step = ntsc ? 27'd1022727 : 27'd985248;
    wire [26:0] sum  = acc + step;
    wire        tick = sum >= CLK_HZ;
    wire [3:0]  hit  = s2 ^ {4{pol}};
    assign live  = s2;
    assign phase = c[8];
    assign dis_o  = c[8] ? ~dis_lvl : dis_lvl;
    assign dis_en = en & ~(c[8] & dis_rel);
    assign adj_o  = adj[1:0] == 2'd2;
    assign adj_en = en & (adj[1:0] == 2'd1 || adj[1:0] == 2'd2);
    integer i;
    always @(posedge clk) begin
        s1 <= cmp_i;
        s2 <= s1;
        if (!en) begin
            acc <= 27'd0; c <= 9'd0; fnd <= 4'd0; dend <= 4'd0; cw <= {4{8'hFF}};
            cnt <= {4{8'hFF}}; xing <= 4'd0; disend <= 4'd0; periods <= 8'd0;
        end else begin
            acc <= tick ? sum - CLK_HZ : sum;
            if (tick) begin
                c <= c + 9'd1;
                if (!c[8]) dend <= s2;
                else begin
                    for (i = 0; i < 4; i = i + 1)
                        if (hit[i] && !fnd[i]) begin
                            fnd[i] <= 1'b1;
                            cw[8*i +: 8] <= c[7:0];
                        end
                    if (c[7:0] == 8'hFF) begin            // the last tick of the count phase: publish, start over
                        cnt <= cw; xing <= fnd | (hit & ~fnd); disend <= dend; periods <= periods + 8'd1;
                        fnd <= 4'd0; cw <= {4{8'hFF}};
                    end
                end
            end
        end
    end
endmodule

// The pin bank's two outputs of the block: while use_pot, the PADDLE_DIS and PADDLE_ADJ entries of the engine's dg_en / dg_o are replaced by the block's, every other pin passes.
module pot_pin_mux (
    input  wire         use_pot,
    input  wire [127:0] e_en, e_o,
    input  wire         dis_o, dis_en, adj_o, adj_en,
    output wire [127:0] o_en, o_o
);
    `include "diag_pintab.vh"
    wire [127:0] md = 128'd1 << IX_PADDLE_DIS, ma = 128'd1 << IX_PADDLE_ADJ;
    assign o_en = use_pot ? ((e_en & ~(md | ma)) | ({128{dis_en}} & md) | ({128{adj_en}} & ma)) : e_en;
    assign o_o  = use_pot ? ((e_o  & ~(md | ma)) | ({128{dis_o}}  & md) | ({128{adj_o}}  & ma)) : e_o;
endmodule
