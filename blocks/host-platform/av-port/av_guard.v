// T259 P5 (D9 amended): the timing guard of the A/V port. A core that drives the port from its own raster puts it beside the foundation block
// (av_port.v): it measures the raster's line rate and field rate and lets the picture through only while both are inside the band its
// parameters name; outside it `ok` is low and the caller switches the port off (every word 0, SYNCn high, FB low), so a raster a 15 kHz set
// cannot take (31 kHz modes, odd rates, a raster that stopped) never reaches it. The band is the parameters, not a constant: the defaults are
// the 15 kHz television band (PAL 15.625 kHz / 50 Hz, NTSC 15.734 kHz / 59.94 Hz, the C64's 15.64 / 15.73 kHz with a margin).
//
//   F_CLK                the clock's rate in Hz the band edges are turned into clocks with. The System Modes run 31.53 to 32.77 MHz on one clock
//                        (mode_ctl.v), so a nominal 32 MHz moves each edge by at most 2.4 %.
//   LINE_MIN / LINE_MAX  the line rate band in Hz (line period = clocks between two rising edges of hs)
//   FIELD_MIN / _MAX     the field rate band in Hz (field period = clocks between two rising edges of vs)
//   SETTLE               fields in a row, every line of them in band, before ok rises (after start-up and after every fault)
//
// ok falls in the clock a line or field period leaves the band, or when an edge does not come within the band's longest period (a raster that
// stopped). It rises at the field start that ends the SETTLE-th good field in a row. hs is the line's sync once a line (not the equalizing
// pulses at the half line), vs the vertical sync (high in the vsync lines), both in clk.
module av_guard #(
    parameter integer F_CLK     = 32000000,
    parameter integer LINE_MIN  = 15000,
    parameter integer LINE_MAX  = 16500,
    parameter integer FIELD_MIN = 45,
    parameter integer FIELD_MAX = 65,
    parameter integer SETTLE    = 2
) (
    input  wire clk,
    input  wire hs,
    input  wire vs,
    output reg  ok = 1'b0
);
    localparam integer LMIN = F_CLK / LINE_MAX;          // line period band in clocks
    localparam integer LMAX = F_CLK / LINE_MIN;
    localparam integer FMIN = F_CLK / FIELD_MAX;         // field period band in clocks
    localparam integer FMAX = F_CLK / FIELD_MIN;
    localparam integer LW = $clog2(LMAX + 1);
    localparam integer FW = $clog2(FMAX + 1);

    reg hs_d = 1'b0, vs_d = 1'b0;
    reg [LW-1:0] lc = {LW{1'b0}};                         // clocks since the last line start (the period - 1 at the next one), saturated at LMAX
    reg [FW-1:0] fc = {FW{1'b0}};
    reg          run = 1'b0;                              // every line since the last field start was in band
    reg [3:0]    good = 4'd0;                             // good fields in a row
    wire h_e = hs && !hs_d, v_e = vs && !vs_d;
    wire l_in = lc >= LMIN - 1 && lc <= LMAX - 1;
    wire f_in = fc >= FMIN - 1 && fc <= FMAX - 1;
    wire l_bad = h_e ? !l_in : (lc == LMAX);
    wire f_bad = v_e ? !f_in : (fc == FMAX);
    always @(posedge clk) begin
        hs_d <= hs; vs_d <= vs;
        if (h_e) lc <= {LW{1'b0}}; else if (lc != LMAX) lc <= lc + 1'b1;
        if (v_e) fc <= {FW{1'b0}}; else if (fc != FMAX) fc <= fc + 1'b1;
        if (l_bad || f_bad) begin
            run <= 1'b0; good <= 4'd0; ok <= 1'b0;
        end else if (v_e) begin
            run <= 1'b1;
            if (run) begin
                if (good < SETTLE) good <= good + 4'd1;
                if (good + 4'd1 >= SETTLE) ok <= 1'b1;
            end else good <= 4'd0;
        end
    end
endmodule
