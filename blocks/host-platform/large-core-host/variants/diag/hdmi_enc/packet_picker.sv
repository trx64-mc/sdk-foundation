// Implementation of HDMI packet choice logic.
// By Sameer Puri https://github.com/sameer

module packet_picker
#(
    parameter int VIDEO_ID_CODE = 4,
    parameter bit IT_CONTENT = 1'b0,
    parameter int AUDIO_BIT_WIDTH = 0,
    parameter bit [8*8-1:0] VENDOR_NAME = 0,
    parameter bit [8*16-1:0] PRODUCT_DESCRIPTION = 0,
    parameter bit [7:0] SOURCE_DEVICE_INFORMATION = 0
)
(
    input logic clk_pixel,
    input logic ce,                     // T164 WP4: every register changes only when ce is high (one pixel)
    input logic reset,
    input logic [6:0] vic,              // TRX64 (T40): the VIC code for the AVI InfoFrame
    input logic [1:0] aspect,           // T164 WP4: AVI picture aspect (M1:M0)
    input logic video_field_end,
    input logic packet_enable,
    input logic [4:0] packet_pixel_counter,
    input logic [AUDIO_BIT_WIDTH-1:0] audio_sample_word_0,
    input logic [AUDIO_BIT_WIDTH-1:0] audio_sample_word_1,
    input logic audio_sample_en,
    input logic [1:0] fs_sel,           // T275 D2 (the diag core's copy): 0 48 kHz, 1 44.1 kHz, 2 32 kHz
    input logic cts_fix_en,             // V1: the ACR's CTS is cts_fix
    input logic [19:0] cts_fix,
    input logic ainfo_off,              // V4: no audio InfoFrame
    output logic acr_sent,              // one ce: an ACR packet is chosen; acr_n / acr_cts are what it carries
    output logic [19:0] acr_n,
    output logic [19:0] acr_cts,
    output logic [23:0] header,
    output logic [55:0] sub_0,
    output logic [55:0] sub_1,
    output logic [55:0] sub_2,
    output logic [55:0] sub_3
);

// Connect the current packet type's data to the output.
logic [2:0]  packet_type;
logic [23:0] headers [5:0];
logic [55:0] subs [5:0] [3:0];

assign header = headers[packet_type];

assign sub_0 = subs[packet_type][0];
assign sub_1 = subs[packet_type][1];
assign sub_2 = subs[packet_type][2];
assign sub_3 = subs[packet_type][3];

// NULL packet
// "An HDMI Sink shall ignore bytes HB1 and HB2 of the Null Packet Header and all bytes of the Null Packet Body."
assign headers[0] = {8'd0, 8'd0, 8'd0};   // T164 WP4: 0, not X (the sink ignores them; the bench decodes the ECC)
assign subs[0][0] = 56'd0;
assign subs[0][1] = 56'd0;
assign subs[0][2] = 56'd0;
assign subs[0][3] = 56'd0;

// Audio Clock Regeneration Packet
logic clk_audio_counter_wrap;
audio_clock_regeneration_packet audio_clock_regeneration_packet (.clk_pixel(clk_pixel), .ce(ce), .reset(reset), .audio_sample_en(audio_sample_en), .fs_sel(fs_sel), .cts_fix_en(cts_fix_en), .cts_fix(cts_fix), .n_sent(acr_n), .cts_sent(acr_cts), .clk_audio_counter_wrap(clk_audio_counter_wrap), .header(headers[1]), .sub_0(subs[1][0]), .sub_1(subs[1][1]), .sub_2(subs[1][2]), .sub_3(subs[1][3]));

// Audio Sample packet
wire [3:0] sampling_frequency = fs_sel == 2'd1 ? 4'b0000 : fs_sel == 2'd2 ? 4'b0011 : 4'b0010;   // IEC 60958-3 channel status bits 24..27: 44.1 kHz, 32 kHz, 48 kHz
localparam int AUDIO_BIT_WIDTH_COMPARATOR = AUDIO_BIT_WIDTH < 20 ? 20 : AUDIO_BIT_WIDTH == 20 ? 25 : AUDIO_BIT_WIDTH < 24 ? 24 : AUDIO_BIT_WIDTH == 24 ? 29 : -1;
localparam bit [2:0] WORD_LENGTH = 3'(AUDIO_BIT_WIDTH_COMPARATOR - AUDIO_BIT_WIDTH);
localparam bit WORD_LENGTH_LIMIT = AUDIO_BIT_WIDTH <= 20 ? 1'b0 : 1'b1;

logic sample_buffer_current = 1'b0;
logic [1:0] samples_count = 2'd0;
logic [23:0] audio_sample_word_buffer [1:0] [3:0] [1:0];

logic sample_buffer_used = 1'b0;
logic sample_buffer_ready = 1'b0;

always_ff @(posedge clk_pixel) if (ce)
begin
    if (sample_buffer_used)
        sample_buffer_ready <= 1'b0;

    if (audio_sample_en)
    begin
        audio_sample_word_buffer[sample_buffer_current][samples_count][0] <=  24'(audio_sample_word_0)<<(24-AUDIO_BIT_WIDTH);
        audio_sample_word_buffer[sample_buffer_current][samples_count][1] <=  24'(audio_sample_word_1)<<(24-AUDIO_BIT_WIDTH);

        if (samples_count == 2'd3)
        begin
            samples_count <= 2'd0;
            sample_buffer_ready <= 1'b1;
            sample_buffer_current <= !sample_buffer_current;
        end
        else
            samples_count <= samples_count + 1'd1;
    end
end

logic [23:0] audio_sample_word_packet [3:0] [1:0];
logic [3:0] audio_sample_word_present_packet;

logic [7:0] frame_counter = 8'd0;
int k;
always_ff @(posedge clk_pixel) if (ce)
begin
    if (reset)
    begin
        frame_counter <= 8'd0;
    end
    else if (packet_pixel_counter == 5'd31 && packet_type == 3'd2) // Keep track of current IEC 60958 frame
    begin
        // T275 (#189, Mikey351AU's patch): wrap on the new value (frame_counter + 4). The old test on the current value let the counter
        // reach 192, which repeats frames 0..3: every IEC 60958 channel status block was 196 frames long and carried two B (block start)
        // flags 4 frames apart.
        if (frame_counter >= 8'd188)
            frame_counter <= frame_counter - 8'd188;
        else
            frame_counter <= frame_counter + 8'd4;
    end
end

audio_sample_packet #(.WORD_LENGTH({{WORD_LENGTH[0], WORD_LENGTH[1], WORD_LENGTH[2]}, WORD_LENGTH_LIMIT})) audio_sample_packet (.sampling_frequency(sampling_frequency), .frame_counter(frame_counter), .valid_bit_0(2'b00), .valid_bit_1(2'b00), .valid_bit_2(2'b00), .valid_bit_3(2'b00), .user_data_bit_0(2'b00), .user_data_bit_1(2'b00), .user_data_bit_2(2'b00), .user_data_bit_3(2'b00), .audio_sample_word_0_0(audio_sample_word_packet[0][0]), .audio_sample_word_1_0(audio_sample_word_packet[1][0]), .audio_sample_word_2_0(audio_sample_word_packet[2][0]), .audio_sample_word_3_0(audio_sample_word_packet[3][0]), .audio_sample_word_0_1(audio_sample_word_packet[0][1]), .audio_sample_word_1_1(audio_sample_word_packet[1][1]), .audio_sample_word_2_1(audio_sample_word_packet[2][1]), .audio_sample_word_3_1(audio_sample_word_packet[3][1]), .audio_sample_word_present(audio_sample_word_present_packet), .header(headers[2]), .sub_0(subs[2][0]), .sub_1(subs[2][1]), .sub_2(subs[2][2]), .sub_3(subs[2][3]));

auxiliary_video_information_info_frame #(
    .VIDEO_ID_CODE(7'(VIDEO_ID_CODE)),
    .IT_CONTENT(IT_CONTENT)
) auxiliary_video_information_info_frame(.vic(vic), .aspect(aspect), .header(headers[3]), .sub_0(subs[3][0]), .sub_1(subs[3][1]), .sub_2(subs[3][2]), .sub_3(subs[3][3]));

source_product_description_info_frame #(.VENDOR_NAME(VENDOR_NAME), .PRODUCT_DESCRIPTION(PRODUCT_DESCRIPTION), .SOURCE_DEVICE_INFORMATION(SOURCE_DEVICE_INFORMATION)) source_product_description_info_frame(.header(headers[4]), .sub_0(subs[4][0]), .sub_1(subs[4][1]), .sub_2(subs[4][2]), .sub_3(subs[4][3]));

audio_info_frame audio_info_frame(.header(headers[5]), .sub_0(subs[5][0]), .sub_1(subs[5][1]), .sub_2(subs[5][2]), .sub_3(subs[5][3]));

// "A Source shall always transmit... [an InfoFrame] at least once per two Video Fields"
logic audio_info_frame_sent = 1'b0;
logic auxiliary_video_information_info_frame_sent = 1'b0;
logic source_product_description_info_frame_sent = 1'b0;
logic last_clk_audio_counter_wrap = 1'b0;
always_ff @(posedge clk_pixel) if (ce)
begin
    if (sample_buffer_used)
        sample_buffer_used <= 1'b0;
    acr_sent <= 1'b0;

    if (reset || video_field_end)
    begin
        audio_info_frame_sent <= 1'b0;
        auxiliary_video_information_info_frame_sent <= 1'b0;
        source_product_description_info_frame_sent <= 1'b0;
        packet_type <= 3'd0;
    end
    else if (packet_enable)
    begin
        if (last_clk_audio_counter_wrap ^ clk_audio_counter_wrap)
        begin
            packet_type <= 3'd1;
            acr_sent <= 1'b1;
            last_clk_audio_counter_wrap <= clk_audio_counter_wrap;
        end
        else if (sample_buffer_ready)
        begin
            packet_type <= 3'd2;
            audio_sample_word_packet[0][0] <= audio_sample_word_buffer[!sample_buffer_current][0][0];
            audio_sample_word_packet[1][0] <= audio_sample_word_buffer[!sample_buffer_current][1][0];
            audio_sample_word_packet[2][0] <= audio_sample_word_buffer[!sample_buffer_current][2][0];
            audio_sample_word_packet[3][0] <= audio_sample_word_buffer[!sample_buffer_current][3][0];

            audio_sample_word_packet[0][1] <= audio_sample_word_buffer[!sample_buffer_current][0][1];
            audio_sample_word_packet[1][1] <= audio_sample_word_buffer[!sample_buffer_current][1][1];
            audio_sample_word_packet[2][1] <= audio_sample_word_buffer[!sample_buffer_current][2][1];
            audio_sample_word_packet[3][1] <= audio_sample_word_buffer[!sample_buffer_current][3][1];

            audio_sample_word_present_packet <= 4'b1111;
            sample_buffer_used <= 1'b1;
        end
        else if (!audio_info_frame_sent && !ainfo_off)
        begin
            packet_type <= 3'd5;
            audio_info_frame_sent <= 1'b1;
        end
        else if (!auxiliary_video_information_info_frame_sent)
        begin
            packet_type <= 3'd3;
            auxiliary_video_information_info_frame_sent <= 1'b1;
        end
        else if (!source_product_description_info_frame_sent)
        begin
            packet_type <= 3'd4;
            source_product_description_info_frame_sent <= 1'b1;
        end
        else
            packet_type <= 3'd0;
    end
end

endmodule
