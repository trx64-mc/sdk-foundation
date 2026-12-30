// The three case LED lines. Two ways to a line:
//
// 1. The app's U64_CASELED_SELECT (0x1010040E), low nibble for output 1 (LED_CASE1n), high nibble for output 2 (LED_CASE2n);
//    until the app writes it, def1/def2 show (our bring-up meanings). Output 3 is off on this way.
// 2. The host's choice (T385 D3), one byte for each LED (0x10100410 to 0x10100412): bit 7 = the byte counts (else way 1),
//    bit 6 = inverted, bits 4:0 = source.
//
// Sources, 0 to 15 in the order of u64_config.cc ledselects[] (the only ones the selector of way 1 reaches):
//   0 on, 1 off, 2 drive A power, 3 A | B power, 4 drive A activity,
//   5 A | B activity, 6 A power ^ A activity, 7 USB activity, 8 any
//   activity, 9 !A act, 10 !(A | B act), 11 !USB, 12 !any, 13 IRQ line,
//   14 !IRQ, 15 drive B activity
// and of way 2 only: 16 hard disk access, 17 the machine's lamp (the Amiga's audio filter); 18 to 31 off.
// USB and any activity are stretched to 50 ms so that short accesses blink visibly; the others come as the top level gives them.
module case_leds #(
    parameter integer CLK_HZ = 100000000
) (
    input  wire       clk,
    input  wire [7:0] sel,
    input  wire       sel_set,              // the app has written sel
    input  wire [23:0] host,                // the host's bytes: LED 1 in 7:0, LED 2 in 15:8, LED 3 in 23:16 (T385 D3)
    input  wire       def1, def2,
    input  wire       a_pwr, b_pwr,         // levels, this clock
    input  wire       a_act, b_act, usb_act, any_act, irq_line,
    input  wire       hd_act, lamp,         // sources 16 and 17
    output reg        led1n = 1'b1,
    output reg        led2n = 1'b1,
    output reg        led3n = 1'b1
);
    localparam integer HOLD = CLK_HZ / 20;
    reg [22:0] hu = 0, ha = 0;
    wire usb = usb_act || hu != 0;
    wire any = any_act || ha != 0;
    always @(posedge clk) begin
        hu <= usb_act ? HOLD : (hu != 0 ? hu - 1'b1 : hu);
        ha <= any_act ? HOLD : (ha != 0 ? ha - 1'b1 : ha);
    end

    function src(input [4:0] s);
        case (s)
        5'd0:  src = 1'b1;
        5'd1:  src = 1'b0;
        5'd2:  src = a_pwr;
        5'd3:  src = a_pwr | b_pwr;
        5'd4:  src = a_act;
        5'd5:  src = a_act | b_act;
        5'd6:  src = a_pwr ^ a_act;
        5'd7:  src = usb;
        5'd8:  src = any;
        5'd9:  src = !a_act;
        5'd10: src = !(a_act | b_act);
        5'd11: src = !usb;
        5'd12: src = !any;
        5'd13: src = irq_line;
        5'd14: src = !irq_line;
        5'd15: src = b_act;
        5'd16: src = hd_act;
        5'd17: src = lamp;
        default: src = 1'b0;
        endcase
    endfunction

    always @(posedge clk) begin
        led1n <= !(host[7]  ? src(host[4:0])   ^ host[6]  : sel_set ? src({1'b0, sel[3:0]}) : def1);
        led2n <= !(host[15] ? src(host[12:8])  ^ host[14] : sel_set ? src({1'b0, sel[7:4]}) : def2);
        led3n <= !(host[23] ? src(host[20:16]) ^ host[22] : 1'b0);
    end
endmodule
