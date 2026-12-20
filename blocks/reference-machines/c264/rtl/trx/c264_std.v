// T316: the machine's standard (PAL / NTSC) in front of the TED. ted.v is a vendored file and its `pal` register is written only by a CPU
// write to $FF07 (bit 6); the TED's line count follows it (262 lines with pal 1, 312 with pal 0), the clock that makes the dot rate comes
// from c264_nco (the same bit).
//   - `ntsc` takes ntsc_req while `take` (the machine's reset) is high, so a change applies at the reset (T316 D5).
//   - Every CPU write to $FF07 reaches the TED with bit 6 replaced by `ntsc`: the program cannot change the standard (the real TED's divider
//     would change with it, which a PAL board cannot copy). A read of $FF07 gives the standard.
//   - While the machine's reset is high (and `take` is low), for the first 64 TED clocks after `take` fell, a write of {0, ntsc, 6'b001000} to $FF07 is
//     presented to the TED (the TED runs on every clock in reset, ted.v clk_en || reset, and registers the write at the end of each of its
//     16-clock cycles), so the TED has the standard before the CPU runs. No RAM write follows: the TED does not drive cas for a register
//     address (ted.v tedreg), and the RAM write strobe needs cas.
// Written for this project (TREX), no upstream code.
`timescale 1ns / 1ps
module c264_std (
    input  wire        clk,
    input  wire        take,        // the machine's reset request (sys_clk)
    input  wire        ntsc_req,    // 1 = NTSC, synchronised to clk by the caller
    input  wire        ted_en,
    input  wire        sreset,      // the machine's reset (stretched), high until the CPU may run
    input  wire [15:0] a,           // the bus as the TED sees it today
    input  wire        rnw,
    input  wire [7:0]  din,
    output reg         ntsc = 1'b0,
    output wire [15:0] t_addr,
    output wire        t_rnw,
    output wire [7:0]  t_din
);
    reg [6:0] cnt = 7'd0;
    wire      inj = sreset & ~take & ~cnt[6];
    always @(posedge clk) begin
        if (take) begin
            ntsc <= ntsc_req;
            cnt <= 7'd0;
        end else if (ted_en & ~cnt[6]) cnt <= cnt + 7'd1;
    end
    wire wr07 = (a == 16'hFF07) & ~rnw;
    assign t_addr = inj ? 16'hFF07 : a;
    assign t_rnw  = inj ? 1'b0 : rnw;
    assign t_din  = inj ? {1'b0, ntsc, 6'b001000} : (wr07 ? {din[7], ntsc, din[5:0]} : din);
endmodule
