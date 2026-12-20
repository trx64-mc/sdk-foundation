// T284: the pins of the hardware the host does not use (nothing in this design drives a machine): the expansion port, the cassette
// port, the paddle lines, the SID sockets and the serial bus. They are held in the state the host has held them in while no core runs:
//   - the port's transceivers off with their direction towards the port, the strobes high, BA high, A0-A11 high, A12-A15, R/W and
//     the data lines released, the port's power on (as in Gideon's design);
//   - the port's RESET pulled low and PHI2 / DOTCLK running at the C64 rate from sys_clk (dot4x / 32 and dot4x / 4, as on a C64 with
//     the reset held, so a cartridge in the port sees a machine in reset and not a dead bus); the phases are those of a C64's own port
//     (PHI2 high in tk 1..16, DOTCLK = tk[1]);
//   - the SID sockets deselected, the cassette lines and the paddle lines released, the serial bus not pulled.
`timescale 1ns / 1ps
module host_pins (
    input  wire        sys_clk,
    inout  wire [15:0] SLOT_ADDR,
    inout  wire [7:0]  SLOT_DATA,
    inout  wire        SLOT_RWn,
    output wire        SLOT_ADDRDIR, SLOT_ADDROEn, SLOT_DATADIR, SLOT_DATAOEn,
    output wire        SLOT_ROMLn, SLOT_ROMHn, SLOT_IO1n, SLOT_IO2n,
    output wire        SLOT_PHI2, SLOT_DOTCLK, SLOT_BA,
    output wire        SLOT_RST_O,
    output wire        SLOT_SID1n, SLOT_SID2n, SLOT_SID_ADDR, SLOT_PWR,
    inout  wire        C2N_MOTOR, C2N_SENSE, C2N_READ, C2N_WRITE,
    output wire        PADDLE_DIS, PADDLE_ADJ,
    output wire        IEC_ATN_O, IEC_CLOCK_O, IEC_DATA_O, IEC_RESET_O, IEC_SRQ_O
);
    reg [4:0] cnt = 5'd0;
    always @(posedge sys_clk) cnt <= cnt + 5'd1;

    // The released pins keep their output buffers, switched off (T = 1): a pin with no buffer at all would lose the pull-ups of pins.xdc.
    assign SLOT_ADDR[11:0]  = 12'hFFF;
    genvar i;
    generate
        for (i = 0; i < 4; i = i + 1) begin : g_ahi
            (* DONT_TOUCH = "TRUE" *) OBUFT b (.O(SLOT_ADDR[12 + i]), .I(1'b1), .T(1'b1));
        end
        for (i = 0; i < 8; i = i + 1) begin : g_d
            (* DONT_TOUCH = "TRUE" *) OBUFT b (.O(SLOT_DATA[i]), .I(1'b1), .T(1'b1));
        end
    endgenerate
    (* DONT_TOUCH = "TRUE" *) OBUFT b_rw (.O(SLOT_RWn), .I(1'b1), .T(1'b1));
    assign SLOT_ADDRDIR = 1'b1;
    assign SLOT_ADDROEn = 1'b1;
    assign SLOT_DATADIR = 1'b1;
    assign SLOT_DATAOEn = 1'b1;
    assign SLOT_ROMLn   = 1'b1;
    assign SLOT_ROMHn   = 1'b1;
    assign SLOT_IO1n    = 1'b1;
    assign SLOT_IO2n    = 1'b1;
    assign SLOT_BA      = 1'b1;
    assign SLOT_PHI2    = (cnt >= 5'd1) && (cnt <= 5'd16);
    assign SLOT_DOTCLK  = cnt[1];
    assign SLOT_RST_O   = 1'b1;                 // 1 = pull the port's RESET low
    assign SLOT_SID1n   = 1'b1;
    assign SLOT_SID2n   = 1'b1;
    assign SLOT_SID_ADDR = 1'b0;
    assign SLOT_PWR     = 1'b1;
    (* DONT_TOUCH = "TRUE" *) OBUFT b_c2n_motor (.O(C2N_MOTOR), .I(1'b0), .T(1'b1));
    (* DONT_TOUCH = "TRUE" *) OBUFT b_c2n_sense (.O(C2N_SENSE), .I(1'b0), .T(1'b1));
    (* DONT_TOUCH = "TRUE" *) OBUFT b_c2n_read  (.O(C2N_READ),  .I(1'b0), .T(1'b1));
    (* DONT_TOUCH = "TRUE" *) OBUFT b_c2n_write (.O(C2N_WRITE), .I(1'b0), .T(1'b1));
    (* DONT_TOUCH = "TRUE" *) OBUFT b_pad_dis (.O(PADDLE_DIS), .I(1'b0), .T(1'b1));
    (* DONT_TOUCH = "TRUE" *) OBUFT b_pad_adj (.O(PADDLE_ADJ), .I(1'b0), .T(1'b1));
    assign IEC_ATN_O    = 1'b0;
    assign IEC_CLOCK_O  = 1'b0;
    assign IEC_DATA_O   = 1'b0;
    assign IEC_RESET_O  = 1'b0;
    assign IEC_SRQ_O    = 1'b0;
endmodule
