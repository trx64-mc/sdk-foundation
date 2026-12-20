// T239 D7, T239.4.2 P3 (S6): the true random generator of the host gateware, read by the host app (host/app/lib/trng_board.cc).
//
// Noise source: four free-running ring oscillators of 3, 5, 7 and 9 inverters (LUT1 primitives), each sampled by its own two
// flip-flops in clk. Every clock the four samples are XORed and the XOR is accumulated; every SAMPLE_DIV clocks the parity of
// those SAMPLE_DIV values is one raw sample. Placement, DONT_TOUCH and ALLOW_COMBINATORIAL_LOOPS of the rings: host/trng.xdc.
//
// Health tests (NIST SP 800-90B 4.4) on every raw sample, in trng_core: the repetition count test (RCT_C) and the adaptive
// proportion test (window APT_W, cut-off APT_C). The defaults assume a min-entropy of H = 0.5 bit per raw sample and a false
// positive probability of alpha = 2^-40 per test: RCT_C = 1 + ceil(40 / 0.5) = 81, APT_C = 1 + CRITBINOM(1024, 2^-0.5, 1 - 2^-40)
// = 824. The first APT_W samples after reset are the start-up test: no word is delivered before they passed. A failure of
// either test sets a flag that only rst clears; while it is set no word is delivered and the data bytes read 0.
//
// Registers (the app: 0x10060920 + addr, region r_trng of ultimate_sys.vhd; rdata is valid the clock after re; read only):
//   +0 0x52 (ID)         +1 version (2: b5 of +2 added)
//   +2 status: b0 READY (a word is in +4..+7), b1 FAIL (b2 | b3), b2 RCT failed, b3 APT failed, b4 start-up test passed,
//      b5 GAP: samples were lost between the word taken last and the word now collected or in +4..+7 (a sample that comes while
//      READY waits for the reader is dropped); the take of +7 sets it from the samples lost while the taken word waited, so it
//      stays the same from one take to the next, and a reader that polls +2 before +4..+7 sees the bit of the word it then reads
//   +4..+7 the word, little endian; reading +7 takes it (READY falls, the next 32 samples make the next word)
//   +8 RCT_C, +9 / +A APT_C (little endian); every other address reads 0
module trng #(
    parameter integer SAMPLE_DIV = 128,
    parameter integer RCT_C      = 81,
    parameter integer APT_W      = 1024,
    parameter integer APT_C      = 824
) (
    input  wire       clk,
    input  wire       rst,
    input  wire       re,
    input  wire [3:0] addr,
    output wire [7:0] rdata
);
    wire [3:0] q;
    trng_ro #(.LEN(3)) ro0 (.clk(clk), .q(q[0]));
    trng_ro #(.LEN(5)) ro1 (.clk(clk), .q(q[1]));
    trng_ro #(.LEN(7)) ro2 (.clk(clk), .q(q[2]));
    trng_ro #(.LEN(9)) ro3 (.clk(clk), .q(q[3]));

    localparam integer DW = $clog2(SAMPLE_DIV);
    reg [DW-1:0] div = {DW{1'b0}};
    reg          acc = 1'b0, raw = 1'b0, raw_stb = 1'b0;
    wire         x = ^q;
    always @(posedge clk) begin
        raw_stb <= 1'b0;
        if (div == SAMPLE_DIV - 1) begin
            div     <= {DW{1'b0}};
            raw     <= acc ^ x;
            acc     <= 1'b0;
            raw_stb <= 1'b1;
        end else begin
            div <= div + 1'b1;
            acc <= acc ^ x;
        end
    end

    trng_core #(.RCT_C(RCT_C), .APT_W(APT_W), .APT_C(APT_C)) core (
        .clk(clk), .rst(rst), .raw(raw), .raw_stb(raw_stb), .re(re), .addr(addr), .rdata(rdata));
endmodule

// One ring of LEN inverters (LEN odd) and its two-flip-flop sampler. The stages sit in generate blocks named by the slice that
// host/trng.xdc gives them: stages 0-3 slice_a, 4-7 slice_b, 8-11 slice_c.
module trng_ro #(parameter integer LEN = 3) (
    input  wire clk,
    output wire q
);
    (* ALLOW_COMBINATORIAL_LOOPS = "TRUE", KEEP = "TRUE", DONT_TOUCH = "TRUE" *) wire [LEN-1:0] ro_loop;
    genvar i;
    generate
        for (i = 0; i < LEN; i = i + 1) begin : g_st
            if (i < 4) begin : slice_a
                (* DONT_TOUCH = "TRUE" *) LUT1 #(.INIT(2'b01)) inv (.O(ro_loop[(i + 1) % LEN]), .I0(ro_loop[i]));
            end else if (i < 8) begin : slice_b
                (* DONT_TOUCH = "TRUE" *) LUT1 #(.INIT(2'b01)) inv (.O(ro_loop[(i + 1) % LEN]), .I0(ro_loop[i]));
            end else begin : slice_c
                (* DONT_TOUCH = "TRUE" *) LUT1 #(.INIT(2'b01)) inv (.O(ro_loop[(i + 1) % LEN]), .I0(ro_loop[i]));
            end
        end
    endgenerate
    wire tap = ro_loop[0];
    (* ASYNC_REG = "TRUE" *) reg [1:0] smp = 2'b00;
    always @(posedge clk) smp <= {smp[0], tap};
    assign q = smp[1];
endmodule

// The health tests, the word and the registers, on raw samples (one per raw_stb). The bench drives it with model sources.
module trng_core #(
    parameter integer RCT_C = 81,
    parameter integer APT_W = 1024,
    parameter integer APT_C = 824
) (
    input  wire       clk,
    input  wire       rst,
    input  wire       raw,
    input  wire       raw_stb,
    input  wire       re,
    input  wire [3:0] addr,
    output reg  [7:0] rdata = 8'h00
);
    localparam integer RW = $clog2(RCT_C + 1);
    localparam integer IW = $clog2(APT_W);
    localparam integer BW = $clog2(APT_W + 1);
    localparam [15:0]  APT_C16 = APT_C;
    localparam [7:0]   RCT_C8  = RCT_C;

    // repetition count test: rct_a the last sample, rct_b the length of its run
    reg          rct_a = 1'b0, rct_go = 1'b0, rct_fail = 1'b0;
    reg [RW-1:0] rct_b = {RW{1'b0}};
    // adaptive proportion test: apt_i the sample's place in the window, apt_a the window's first sample, apt_b how often it came
    reg          apt_a = 1'b0, apt_fail = 1'b0;
    reg [IW-1:0] apt_i = {IW{1'b0}};
    reg [BW-1:0] apt_b = {BW{1'b0}};
    reg          started = 1'b0;
    wire         fail = rct_fail | apt_fail;
    // this sample fails a test (the count reaches the cut-off with it)
    wire         rct_hit = rct_go && raw == rct_a && rct_b >= RCT_C - 1;
    wire         apt_hit = apt_i != 0 && raw == apt_a && apt_b >= APT_C - 1;
    // the word: 32 samples after the start-up test, the first in bit 0
    reg   [31:0] word = 32'd0;
    reg    [5:0] cnt = 6'd0;
    reg          ready = 1'b0;
    wire         take = re && addr == 4'd7 && ready;
    // GAP (+2 b5): lost = a sample came while the word waited (READY, the take's own clock included), gap = lost at the last take
    reg          lost = 1'b0, gap = 1'b0;
    wire         drop = raw_stb && ready;

    always @(posedge clk) begin
        if (rst) begin
            rct_a <= 1'b0; rct_go <= 1'b0; rct_fail <= 1'b0; rct_b <= {RW{1'b0}};
            apt_a <= 1'b0; apt_fail <= 1'b0; apt_i <= {IW{1'b0}}; apt_b <= {BW{1'b0}};
            started <= 1'b0; word <= 32'd0; cnt <= 6'd0; ready <= 1'b0; lost <= 1'b0; gap <= 1'b0;
        end else begin
            if (raw_stb) begin
                if (rct_go && raw == rct_a) begin
                    if (rct_b != RCT_C) rct_b <= rct_b + 1'b1;
                end else begin
                    rct_a <= raw; rct_b <= 1; rct_go <= 1'b1;
                end
                if (rct_hit) rct_fail <= 1'b1;
                if (apt_i == 0) begin
                    apt_a <= raw; apt_b <= 1;
                end else if (raw == apt_a) begin
                    apt_b <= apt_b + 1'b1;
                end
                if (apt_hit) apt_fail <= 1'b1;
                if (apt_i == APT_W - 1) begin
                    apt_i <= {IW{1'b0}};
                    if (!fail && !rct_hit && !apt_hit) started <= 1'b1;
                end else begin
                    apt_i <= apt_i + 1'b1;
                end
                if (started && !ready && !rct_hit && !apt_hit) begin
                    word <= {raw, word[31:1]};
                    cnt  <= cnt + 1'b1;
                    if (cnt == 6'd31) ready <= 1'b1;
                end
            end
            if (take) begin
                ready <= 1'b0; cnt <= 6'd0;
                gap <= lost | drop; lost <= 1'b0;
            end else if (drop) begin
                lost <= 1'b1;
            end
            if (fail) ready <= 1'b0;
        end
        if (re) begin
            case (addr)
            4'd0:    rdata <= 8'h52;
            4'd1:    rdata <= 8'h02;
            4'd2:    rdata <= {2'd0, gap, started, apt_fail, rct_fail, fail, ready & ~fail};
            4'd4:    rdata <= (ready & ~fail) ? word[7:0]   : 8'h00;
            4'd5:    rdata <= (ready & ~fail) ? word[15:8]  : 8'h00;
            4'd6:    rdata <= (ready & ~fail) ? word[23:16] : 8'h00;
            4'd7:    rdata <= (ready & ~fail) ? word[31:24] : 8'h00;
            4'd8:    rdata <= RCT_C8;
            4'd9:    rdata <= APT_C16[7:0];
            4'd10:   rdata <= APT_C16[15:8];
            default: rdata <= 8'h00;
            endcase
        end
    end
endmodule
