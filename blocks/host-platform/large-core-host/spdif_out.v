// T385 D9-D15: the optical S/PDIF output in the 3.5 mm audio jack (pin H22): IEC 60958 consumer, linear PCM, 24 bit.
//
// mclk is 256 x the sample rate (12.28879 MHz: 48,003 Hz, D10). A frame is two subframes (left, then right) of 32 time slots;
// a slot is two cells of 2 mclk, so a frame is 128 cells = 256 mclk. Slots: 0-3 preamble (B = left of frame 0 of a block,
// M = left, W = right), 4-27 the sample, LSB first, 28 validity 0, 29 user bit 0, 30 channel status, 31 even parity over 4-31.
// Data is biphase mark: the level toggles at the start of every slot, and once more in its middle for a 1. A block is 192 frames;
// the channel status of both channels is 04 00 00 02 0B, then 0 (D12): PCM, copying allowed, no emphasis, category general,
// 48 kHz, 1000 ppm, 24 bit.
//
// The pair is taken at each frame start from the words HDMI and the codec get (mclk); they change once per 256 mclk, so none is
// skipped or sent twice. Muted or held: the words are 0 and the stream goes on. In reset the pin is low, and the first frame
// after it starts a block.
// Written for this project. GPL-3.0-or-later.
module spdif_out (
    input  wire        mclk,
    input  wire        rst,                 // mclk
    input  wire [23:0] in_l, in_r,
    (* IOB = "TRUE" *) output reg spdif = 1'b0
);
    reg  [7:0] c = 8'd0;                    // c[7] subframe, c[6:2] slot, c[1] half of the slot, c[0] clock of the cell
    reg  [7:0] frame = 8'd0;                // 0..191
    reg [47:0] sr = 48'd0;                  // the sample bits still to send
    reg        par = 1'b0, lvl = 1'b0;

    wire       right = c[7];
    wire [4:0] slot  = c[6:2];
    // the preamble's cells, the first one in bit 7; the level before it is always 0 (even parity, D12)
    wire [7:0] pre   = right ? 8'b11100100 : (frame == 8'd0 ? 8'b11101000 : 8'b11100010);
    wire       audio = slot >= 5'd4 && slot <= 5'd27;
    wire       cs    = frame == 8'd2 || frame == 8'd25 || frame == 8'd32 || frame == 8'd33 || frame == 8'd35;
    wire       bit_d = audio ? sr[0] : slot == 5'd30 ? cs : slot == 5'd31 ? par : 1'b0;

    always @(posedge mclk) begin
        spdif <= lvl;
        c <= c + 8'd1;
        if (c == 8'd0) sr <= {in_r, in_l};
        if (!c[0]) begin                    // a cell starts
            if (slot < 5'd4) lvl <= pre[~c[3:1]];
            else             lvl <= lvl ^ (!c[1] || bit_d);
        end else if (c[1]) begin            // a slot ends
            par <= slot >= 5'd4 && (par ^ bit_d);
            if (audio) sr <= {1'b0, sr[47:1]};
        end
        if (c == 8'd255) frame <= frame == 8'd191 ? 8'd0 : frame + 8'd1;
        if (rst) begin
            c <= 8'd0; frame <= 8'd0; par <= 1'b0; lvl <= 1'b0; spdif <= 1'b0;
        end
    end
endmodule
