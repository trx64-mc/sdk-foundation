// T275 S3: what the diag core's HDMI encoder sends, measured in the pixel clock and handed to the register block as a snapshot. The application writes a request toggle (cpu_clk),
// this module copies the live values into `hold` and answers with ack_tgl; `hold` does not change until the next request, so the register block reads it without a synchroniser once
// the application saw the ack (the same hand-over as snd_hold / snd_tgl). clr_tgl restarts the CTS minimum and maximum.
//   hold[23:0] CTS of the last audio clock regeneration packet, [47:24] smallest, [71:48] largest since the last clear, [87:72] N, [103:88] audio samples taken from the SID side in the
//   last second, [119:104] audio samples the encoder sent in the last second, [127:120] mode (the mode request's row), [135:128] VIC, [143:136] flags {b2 the second counts are valid,
//   b1 an ACR packet was seen, b0 HDMI (wired to 1: the encoder is built with DVI_OUTPUT 0)}.
module aud_mon (
    input  wire         clk,                // pix_clk
    input  wire         ce,                 // one pixel
    input  wire [31:0]  rate,               // the pixel clock in Hz (the mode's), below 2^28
    input  wire         enc_en,             // the encoder took an audio sample (one ce)
    input  wire         src_ev,             // the SID side delivered a sample (one clk)
    input  wire         acr_sent,
    input  wire [19:0]  acr_n,
    input  wire [19:0]  acr_cts,
    input  wire [3:0]   mode,
    input  wire [6:0]   vic,
    input  wire         req_tgl,            // synchronised here
    input  wire         clr_tgl,
    output reg          ack_tgl = 1'b0,
    output reg  [143:0] hold = 144'd0
);
    (* ASYNC_REG = "TRUE" *) reg [2:0] req_s = 3'b000, clr_s = 3'b000;
    reg [19:0] cts_now = 20'd0, cts_min = 20'hFFFFF, cts_max = 20'd0, n_now = 20'd0;
    reg        acr_seen = 1'b0, rates_ok = 1'b0;
    reg [27:0] wcnt = 28'd0;
    reg [15:0] src_cnt = 16'd0, enc_cnt = 16'd0, src_rate = 16'd0, enc_rate = 16'd0;
    always @(posedge clk) begin
        req_s <= {req_s[1:0], req_tgl};
        clr_s <= {clr_s[1:0], clr_tgl};
        if (acr_sent) begin
            cts_now <= acr_cts;
            n_now <= acr_n;
            acr_seen <= 1'b1;
            if (acr_cts < cts_min) cts_min <= acr_cts;
            if (acr_cts > cts_max) cts_max <= acr_cts;
        end
        if (clr_s[2] != clr_s[1]) begin
            cts_min <= 20'hFFFFF;
            cts_max <= 20'd0;
        end
        if (src_ev) src_cnt <= src_cnt + 16'd1;
        if (ce) begin
            if (enc_en) enc_cnt <= enc_cnt + 16'd1;
            if (wcnt + 28'd1 >= rate[27:0]) begin      // one second of pixel clocks
                wcnt <= 28'd0;
                src_rate <= src_cnt + (src_ev ? 16'd1 : 16'd0);
                enc_rate <= enc_cnt + (enc_en ? 16'd1 : 16'd0);
                src_cnt <= 16'd0;
                enc_cnt <= 16'd0;
                rates_ok <= 1'b1;
            end else wcnt <= wcnt + 28'd1;
        end
        if (req_s[2] != ack_tgl) begin
            hold <= {5'd0, rates_ok, acr_seen, 1'b1, 1'b0, vic, 4'd0, mode, enc_rate, src_rate, n_now[15:0],
                     4'd0, cts_max, 4'd0, (cts_min == 20'hFFFFF) ? 20'd0 : cts_min, 4'd0, cts_now};
            ack_tgl <= req_s[2];
        end
    end
endmodule
