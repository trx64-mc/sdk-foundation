// T259 D36: the app's press of one of the Next's special keys (the register bits of zxn_regs.v, F1-F10) reaches the machine as one clean pulse
// although the machine may be held (Freeze) while the press lasts. The machine samples i_SPKEY_FUNCTION only on its 28 MHz enable (r28), which stops
// with the hold; its edge detect is "sample now = 1 and the sample before = 0". A press that begins and ends between two r28 enables is never seen.
// Per key: the rising edge of `req` (one press, however long the register bit stays up) starts a pulse of its own: the line to the machine is high
// for two r28 enables, then low for two, then the next pulse may start (presses that came meanwhile wait in `pend`, up to three, one pulse each). The machine takes the edge
// at the first of the two high enables and sees the line low again afterwards, so the next press is an edge as well. Runs on the machine's clock (cpu_clk); r28 is the enable that is gated by the hold.
module zxn_keyhold #(
    parameter N = 10
) (
    input  wire         clk,
    input  wire         r28,
    input  wire [N-1:0] req,
    output wire [N-1:0] line
);
    reg [N-1:0] req_d = {N{1'b0}};
    reg [2*N-1:0] pend = {2*N{1'b0}};       // per key the presses waiting for a pulse (0 to 3, saturating)
    reg [N-1:0] hi = {N{1'b0}};
    reg [N-1:0] lo = {N{1'b0}};
    reg [N-1:0] cnt = {N{1'b0}};             // 0: first enable of the phase has not come, 1: it has; the second one ends the phase
    assign line = hi;
    integer i;
    reg [1:0] p;
    reg       start;
    always @(posedge clk) begin
        req_d <= req;
        for (i = 0; i < N; i = i + 1) begin
            p = pend[2*i +: 2];
            start = 1'b0;
            if (r28) begin
                if (hi[i]) begin
                    if (cnt[i]) begin hi[i] <= 1'b0; lo[i] <= 1'b1; cnt[i] <= 1'b0; end
                    else cnt[i] <= 1'b1;
                end else if (lo[i]) begin
                    if (cnt[i]) begin lo[i] <= 1'b0; cnt[i] <= 1'b0; end
                    else cnt[i] <= 1'b1;
                end else if (p != 2'd0) begin
                    hi[i] <= 1'b1; cnt[i] <= 1'b0; start = 1'b1;
                end
            end
            if (start) p = p - 2'd1;
            if (req[i] & ~req_d[i] & (p != 2'd3)) p = p + 2'd1;          // a press that comes with the pulse's start is not lost
            pend[2*i +: 2] <= p;
        end
    end
endmodule
