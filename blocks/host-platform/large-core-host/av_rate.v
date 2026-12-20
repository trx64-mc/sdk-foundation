// T259 D34: the standard of the A/V port's scan-out for a core whose machine can sit in reset (no cartridge, no medium): the machine's configured rate
// (cfg60, the core's own system / region register, any clock, quasi static) stands until the machine has shown one complete frame since the register
// last changed, then the measured rate stands (meas60 at each vertical sync: the lines of the frame just ended are fewer than 288). The first sync after a
// change only arms the count (the line counter began somewhere inside that frame), the second one hands over.
module av_rate (
    input  wire clk,
    input  wire cfg60,
    input  wire vs_edge,        // one clk pulse per vertical sync of the machine
    input  wire meas60,         // sampled on vs_edge: the frame just ended was a 60 Hz frame
    output wire v60
);
    (* ASYNC_REG = "TRUE" *) reg [1:0] cs = 2'b00;
    reg cd = 1'b0, armed = 1'b0, seen = 1'b0, m = 1'b0;
    always @(posedge clk) begin
        cs <= {cs[0], cfg60};
        cd <= cs[1];
        if (cs[1] != cd) begin
            armed <= 1'b0;
            seen  <= 1'b0;
        end else if (vs_edge) begin
            armed <= 1'b1;
            if (armed) begin
                seen <= 1'b1;
                m    <= meas60;
            end
        end
    end
    // registered: the output is a flop of clk, not the mux of the three state bits, so it crosses into another clock domain as a plain level
    reg v60r = 1'b0;
    always @(posedge clk) v60r <= seen ? m : cs[1];
    assign v60 = v60r;
endmodule
