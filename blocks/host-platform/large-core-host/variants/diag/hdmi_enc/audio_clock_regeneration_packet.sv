// T275: the diag core's copy (cores/diag/mono/host/FROM): N, the samples per CTS measurement and the CTS source are run-time inputs (fs_sel, cts_fix_en, cts_fix).
// Implementation of HDMI audio clock regeneration packet
// By Sameer Puri https://github.com/sameer

// See HDMI 1.4b Section 5.3.3
module audio_clock_regeneration_packet
(
    input logic clk_pixel,
    input logic ce,                     // T164 WP4: clk_pixel is the TMDS clock; the CTS counts pixel clocks (ce), audio_sample_en is read on ce
    input logic reset,
    input logic audio_sample_en,
    input logic [1:0] fs_sel,           // T275 D2: the sample rate, 0 48 kHz, 1 44.1 kHz, 2 32 kHz (N and the number of samples per CTS measurement follow)
    input logic cts_fix_en,             // T275 D2 V1: the CTS sent is cts_fix, not the measured one
    input logic [19:0] cts_fix,
    output logic [19:0] n_sent,         // what the packet carries now
    output logic [19:0] cts_sent,
    output logic clk_audio_counter_wrap,
    output logic [23:0] header,
    output logic [55:0] sub_0,
    output logic [55:0] sub_1,
    output logic [55:0] sub_2,
    output logic [55:0] sub_3
);

logic [55:0] sub [3:0];

assign sub_0 = sub[0];
assign sub_1 = sub[1];
assign sub_2 = sub[2];
assign sub_3 = sub[3];

// See Section 7.2.3, the recommended N of the "Other" rows of Tables 7-1, 7-2, 7-3: 128 fs / 1000 for 48 kHz and 32 kHz, 6272 for 44.1 kHz. One CTS is measured over N / 128 samples.
wire [19:0] N = fs_sel == 2'd1 ? 20'd6272 : fs_sel == 2'd2 ? 20'd4096 : 20'd6144;
wire [5:0] CLK_AUDIO_COUNTER_END = fs_sel == 2'd1 ? 6'd48 : fs_sel == 2'd2 ? 6'd31 : 6'd47;

logic [5:0] clk_audio_counter;
logic [1:0] fs_q;                       // T275 review: fs_sel of the last clock; a change restarts the measurement at the next sample (the counter would run past its new END, CTS about 2x)
logic resync;
wire resync_now = resync || fs_sel != fs_q;

localparam int CYCLE_TIME_STAMP_COUNTER_WIDTH = 20;

logic [19:0] cycle_time_stamp;
logic [CYCLE_TIME_STAMP_COUNTER_WIDTH-1:0] cycle_time_stamp_counter;

always_ff @(posedge clk_pixel) if (ce)
begin
    if (reset)
    begin
        clk_audio_counter <= 6'd0;
        clk_audio_counter_wrap <= 1'b0;
        fs_q <= fs_sel;
        resync <= 1'b0;

        cycle_time_stamp <= 20'd0;
        cycle_time_stamp_counter <= CYCLE_TIME_STAMP_COUNTER_WIDTH'(0);
    end
    else
    begin
        cycle_time_stamp_counter <= cycle_time_stamp_counter + CYCLE_TIME_STAMP_COUNTER_WIDTH'(1);

        fs_q <= fs_sel;
        resync <= resync_now && !audio_sample_en;

        if (audio_sample_en)
        begin
            if (resync_now)
            begin   // the first sample after a rate change opens a new measurement: counter and pixel counter from 0, no CTS taken, no packet requested
                clk_audio_counter <= 6'd0;
                cycle_time_stamp_counter <= CYCLE_TIME_STAMP_COUNTER_WIDTH'(0);
            end
            else if (clk_audio_counter == CLK_AUDIO_COUNTER_END)
            begin
                clk_audio_counter <= 6'd0;
                clk_audio_counter_wrap <= !clk_audio_counter_wrap;

                cycle_time_stamp <= cycle_time_stamp_counter + CYCLE_TIME_STAMP_COUNTER_WIDTH'(1);
                cycle_time_stamp_counter <= CYCLE_TIME_STAMP_COUNTER_WIDTH'(0);
            end
            else
                clk_audio_counter <= clk_audio_counter + 6'd1;
        end
    end
end

// "An HDMI Sink shall ignore bytes HB1 and HB2 of the Audio Clock Regeneration Packet header."
assign header = {8'd0, 8'd0, 8'd1};   // T164 WP4: 0, not X (the sink ignores them; the bench decodes the ECC)

// "The four Subpackets each contain the same Audio Clock regeneration Subpacket."
assign n_sent = N;
assign cts_sent = cts_fix_en ? cts_fix : cycle_time_stamp;

genvar i;
generate
    for (i = 0; i < 4; i++)
    begin: same_packet
        assign sub[i] = {N[7:0], N[15:8], {4'd0, N[19:16]}, cts_sent[7:0], cts_sent[15:8], {4'd0, cts_sent[19:16]}, 8'd0};
    end
endgenerate

endmodule
