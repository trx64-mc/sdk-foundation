// T275 D2 V1: the CTS of the audio clock regeneration packet computed from the pixel clock of the mode instead of measured: CTS = rate * N / (128 fs), which is rate / 1000 for 48 kHz
// (N 6144) and 32 kHz (N 4096) and rate / 900 for 44.1 kHz (N 6272), rounded to the nearest integer. A restoring divider that runs all the time on clk (rate and div900 are static);
// cts is the last result.
module cts_fix_calc (
    input  logic        clk,
    input  logic [31:0] rate,        // the pixel clock in Hz (hdmi's video_rate), below 2^28
    input  logic        div900,      // 44.1 kHz
    output logic [19:0] cts
);
    wire [9:0] d = div900 ? 10'd900 : 10'd1000;
    logic [28:0] num, quo;
    logic [10:0] rem;
    logic [5:0] cnt = 6'd0;
    wire [10:0] rem_n = {rem[9:0], num[28]};
    wire ge = rem_n >= {1'b0, d};
    always_ff @(posedge clk) begin
        if (cnt == 6'd0) begin
            num <= rate[28:0] + {20'd0, d[9:1]};
            rem <= 11'd0;
            quo <= 29'd0;
            cnt <= 6'd1;
        end else if (cnt <= 6'd29) begin
            rem <= ge ? rem_n - {1'b0, d} : rem_n;
            quo <= {quo[27:0], ge};
            num <= {num[27:0], 1'b0};
            cnt <= cnt + 6'd1;
        end else begin
            cts <= quo[19:0];
            cnt <= 6'd0;
        end
    end
endmodule
