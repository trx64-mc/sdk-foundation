// T164 WP7 (G2, all cores): the HDMI mode request and its status, in the overlay window of the application (0x10144xxx, byte addresses 0x4Fxx).
//   write 0x4F00  request = family * 6 + hdmi (hdmi_modes.vh). A value with bits 7:4 set, above 11, or not a row of the table (hm_valid 0:
//                 family 0 with hdmi 3..5) is refused: nothing changes, the CDCE is not touched. A C64-type core (c64_type = 1) is held to
//                 its family: the family part of the request is replaced by fam_v60 (mode_ctl cdce_v60, the System Mode) and only a locked
//                 row (hm_locked, the 1080p rows) is accepted. A frame-buffer core (c64_type = 0) gets the request as it is.
//   read  0x4F04  magic 0x48
//         0x4F05  version 2 (1 = no A/V register)
//         0x4F06  {last request refused, A/V port present (T259 P5: 0x4F0A is the A/V register), 0, c64_type, row in use is locked, running, pix_locked, gt_ready}
//         0x4F07  the mode hdmi_timing runs (mode_q), 0..11
//         0x4F08  requests written (clk_sys count)
//         0x4F09  requests processed (clk50 count, crossed as 8 bits, so one read may be torn; equal to 0x4F08 = the refused bit is current)
//   write/read 0x4F0A  A/V port (T265 P4, T259 P5): b1:0 mode (0 off, 1 RGB, 2 S-Video: luma on G, chroma on B, composite on R at once; 3 reserved:
//                  reads back and switches the output off), b3:2 standard (0 follows the core's measured raster, 1 = 50 Hz, 2 = 60 Hz, 3 = as 0; 50 Hz
//                  goes out as PAL, 60 Hz as NTSC, T259 D8), b4 menu (T259 P7: 1 while the pixel layer is shown, written by the app, read back, reset 0;
//                  top.v then drives the A/V port from the pixel layer's scan-out), b7:5 read 0. Reset value 0x01 (RGB on, T265 D9), held in clk_sys (av_mode / av_std / av_menu).
//                  This copy (the C128 large core, T259 P5): the register starts at its reset value with the bitstream; the core's analogue output
//                  (mono/c128_avout.v) takes the mode and follows the VIC's raster, the standard bits are held and read back but not used.
// An accepted request (and any change of the effective row, e.g. the family bit) holds vm_rst for 8 clk50 clocks: cdce_mode starts its two
// writes again, the transmitters follow (top.v), the pixel clock moves, mmcm_pix relocks and hdmi_timing takes mode_pix while its reset is high.
// The connections to the overlay window are the write decode here and the read mux (rhit / rdata over overlay.v's rdata, one clk_sys after
// addr like overlay.v); overlay.v itself is not touched.
module mode_req (
    input  wire        clk_sys,
    input  wire        we,
    input  wire [14:0] addr,
    input  wire [7:0]  wdata,
    output reg  [7:0]  rdata = 8'd0,
    output reg         rhit = 1'b0,        // rdata is this module's (addr one clock before was 0x4F04..0x4F09)
    input  wire        clk50,
    input  wire        c64_type,           // static: the core is held to the VIC frame lock
    input  wire        fam_v60,            // clk50: the System Mode's family (mode_ctl cdce_v60)
    output reg  [3:0]  vm_mode = 4'd2,     // clk50: the row the synthesizer is written for (to cdce_mode)
    output wire        vm_rst,             // clk50: restart cdce_mode
    input  wire        clk_pix,
    output reg  [3:0]  mode_pix = 4'd2,    // clk_pix: vm_mode, for hdmi_timing (taken while its rst is high)
    input  wire        gt_ready,           // any clock
    input  wire        pix_locked,         // any clock
    input  wire        running,            // hdmi_timing.running (clk_pix)
    input  wire [3:0]  mode_q,              // hdmi_timing.mode_q (clk_pix)
    output wire [1:0]  av_mode,             // clk_sys: A/V port mode (0 off, 1 RGB, 2 S-Video, 3 off)
    output wire [1:0]  av_std,              // clk_sys: A/V standard (0 follow the core, 1 = 50 Hz, 2 = 60 Hz)
    output wire        av_menu              // clk_sys: T259 P7 the menu is shown (0x4F0A b4)
);
`include "hdmi_modes.vh"
    // ---- clk_sys: the write
    reg  [7:0] req_val = 8'd2;
    reg        req_tgl = 1'b0;
    reg  [7:0] wr_cnt = 8'd0;
    always @(posedge clk_sys)
        if (we && addr == 15'h4F00) begin req_val <= wdata; req_tgl <= ~req_tgl; wr_cnt <= wr_cnt + 8'd1; end
    reg  [4:0] av_reg = 5'b00001;         // T265 D9: RGB on at power-on; b4 = the menu (T259 P7)
    always @(posedge clk_sys) if (we && addr == 15'h4F0A) av_reg <= wdata[4:0];
    assign av_menu = av_reg[4];
    assign av_mode = av_reg[1:0];
    assign av_std  = av_reg[3:2];

    // ---- clk50: take, check, hold
    (* ASYNC_REG = "TRUE" *) reg [2:0] tgl_s = 3'b000;
    reg  [3:0] req_m = 4'd2;              // the accepted request
    reg  [3:0] hold = 4'd0;
    reg  [7:0] ack_cnt = 8'd0;
    reg        refused = 1'b0;
    assign vm_rst = hold != 4'd0;
    wire [3:0] fam_off = fam_v60 ? 4'd6 : 4'd0;
    wire [3:0] c_row   = ((req_val[3:0] >= 4'd6) ? req_val[3:0] - 4'd6 : req_val[3:0]) + fam_off;
    wire       in_rng  = req_val[7:4] == 4'd0 && req_val[3:0] < 4'd12;
    wire       ok      = in_rng && (c64_type ? hm_locked(c_row) : hm_valid(req_val[3:0]));
    wire       take    = tgl_s[2] != tgl_s[1];
    wire [3:0] req_n   = (take && ok) ? req_val[3:0] : req_m;
    wire [3:0] eff_n   = c64_type ? (((req_n >= 4'd6) ? req_n - 4'd6 : req_n) + fam_off) : req_n;
    always @(posedge clk50) begin
        tgl_s <= {tgl_s[1:0], req_tgl};
        if (hold != 4'd0) hold <= hold - 4'd1;
        req_m <= req_n;
        if (take) begin ack_cnt <= ack_cnt + 8'd1; refused <= ~ok; end
        if ((take && ok) || eff_n != vm_mode) begin vm_mode <= eff_n; hold <= 4'd8; end
    end

    // ---- clk_pix: the mode for hdmi_timing
    (* ASYNC_REG = "TRUE" *) reg [3:0] mp1 = 4'd2;
    always @(posedge clk_pix) begin mp1 <= vm_mode; mode_pix <= mp1; end

    // ---- clk_sys: the status
    (* ASYNC_REG = "TRUE" *) reg [2:0] gt_s = 3'd0, pl_s = 3'd0, ru_s = 3'd0;
    (* ASYNC_REG = "TRUE" *) reg [3:0] mq_a = 4'd0, mq_b = 4'd0;
    (* ASYNC_REG = "TRUE" *) reg [7:0] ack_a = 8'd0, ack_b = 8'd0;
    (* ASYNC_REG = "TRUE" *) reg       ref_a = 1'b0, ref_b = 1'b0;
    always @(posedge clk_sys) begin
        gt_s <= {gt_s[1:0], gt_ready};
        pl_s <= {pl_s[1:0], pix_locked};
        ru_s <= {ru_s[1:0], running};
        mq_a <= mode_q; mq_b <= mq_a;
        ack_a <= ack_cnt; ack_b <= ack_a;
        ref_a <= refused; ref_b <= ref_a;
        rhit <= addr[14:4] == 11'h4F0 && addr[3:0] >= 4'd4 && addr[3:0] <= 4'd10;
        case (addr[3:0])
        4'd4: rdata <= 8'h48;
        4'd5: rdata <= 8'd2;
        4'd6: rdata <= {ref_b, 1'b1, 1'b0, c64_type, hm_locked(mq_b), ru_s[2], pl_s[2], gt_s[2]};
        4'd7: rdata <= {4'd0, mq_b};
        4'd8: rdata <= wr_cnt;
        4'd10: rdata <= {3'd0, av_reg};
        default: rdata <= ack_b;
        endcase
    end
endmodule
