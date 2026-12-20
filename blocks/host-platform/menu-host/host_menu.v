// T284 D5: what the menu of the host has of a machine. Until T284 the null core gave the host this, in the partition; now the host has it itself.
//
// The register block at 0x101A0000 (the window cw_*, the bytes the boot ROM and the application read; the layout of the former null core's null_regs.v):
//   000-003 ID        "TRX2" (the boot ROM takes the block for ours only with it)
//   004 CAPS 0xC0     b6 page 6 (the pixel layer), b7 the pixel layer is RGB565
//   005 CAPS2 0x0E    b1 BUILD is there, b2 page 0xC (the AES-GCM block, T330 D5), b3 page 0xD (the ECC block, T330 D6)
//   008-00B BUILD     the bitstream's build stamp (usr_access: the host key the bitstream carries in AXSS)
//   010 IRQ_EN RW, 014 IRQ_CAUSE R/W1C   b7 page flip done (px_ev_flip), b6 video frame start (px_ev_vsync)
//   page 6 (0x6000-0x6FFF)   forwarded to the pixel layer: px_we / px_re at once, its read data back (px_rdata) with the ack
//   page 0xC (0xC000-0xCFFF)  crypto_aesgcm.v (T330 D5): AES-128 block and GHASH product, registers in its header; read data registered like q
//   page 0xD (0xD000-0xDFFF)  crypto_ecc.v (T330 D6): operand RAM and modular add / subtract / Montgomery product for P-256 and P-384, registers in its header
//   everything else, the EEPROM window (addr[16]) included, reads 0 and is acknowledged, so no access runs into the bus timeout.
// The block runs in cpu_clk, the clock of the window and of the pixel layer's events; nothing crosses a clock here.
//
// The raster: 504 dots of 4 sys_clk, 312 lines, colour 0, free-running and tied to no machine. vic_scaler locks to it and the pixel layer
// takes its frame events from it (pix_x / pix_y).
`timescale 1ns / 1ps
module host_menu (
    input  wire        cpu_clk,
    input  wire        sys_clk,
    input  wire        cw_we,
    input  wire        cw_re,
    input  wire [16:0] cw_addr,
    input  wire [7:0]  cw_wdata,
    output wire [7:0]  cw_rdata,
    output wire        cw_ack,
    output wire        cw_irq,
    input  wire [31:0] usr_access,
    output wire        px_we,
    output wire        px_re,
    input  wire [7:0]  px_rdata,
    input  wire        px_ev_vsync,
    input  wire        px_ev_flip,
    output wire [3:0]  pix_color,
    output wire [9:0]  pix_x,
    output wire [8:0]  pix_y
);
    reg [7:0] irq_en = 8'd0, cause = 8'd0;
    reg [7:0] q = 8'd0;
    reg       q_p6 = 1'b0, q_pc = 1'b0, q_pd = 1'b0, ack_r = 1'b0;
    wire [7:0] cr_rdata, ce_rdata;
    wire        win  = cw_addr[16];
    wire  [3:0] page = cw_addr[15:12];
    wire [11:0] off  = cw_addr[11:0];
    wire  [7:0] ev   = {px_ev_flip, px_ev_vsync, 6'b000000};

    assign px_we    = cw_we & ~win & (page == 4'h6);
    assign px_re    = cw_re & ~win & (page == 4'h6);
    assign cw_ack   = ack_r;
    assign cw_irq   = |(irq_en & cause);
    assign cw_rdata = q_p6 ? px_rdata : q_pc ? cr_rdata : q_pd ? ce_rdata : q;

    crypto_aesgcm crypto (
        .clk(cpu_clk), .we(cw_we & ~win & (page == 4'hC)), .addr(off), .wdata(cw_wdata), .rdata(cr_rdata)
    );

    crypto_ecc ecc (
        .clk(cpu_clk), .we(cw_we & ~win & (page == 4'hD)), .addr(off), .wdata(cw_wdata), .rdata(ce_rdata)
    );

    always @(posedge cpu_clk) begin
        cause <= cause | ev;
        ack_r <= 1'b0;
        if (cw_re | cw_we) ack_r <= 1'b1;           // one clock after the address
        q_p6 <= cw_re && !win && page == 4'h6;
        q_pc <= cw_re && !win && page == 4'hC;
        q_pd <= cw_re && !win && page == 4'hD;

        if (cw_we && !win && page == 4'h0) begin
            if (off == 12'h010) irq_en <= cw_wdata;
            if (off == 12'h014) cause <= (cause & ~cw_wdata) | ev;
        end

        q <= 8'h00;
        if (!win && page == 4'h0) begin
            case (off)
                12'h000: q <= 8'h54;                // ID0 "T"
                12'h001: q <= 8'h52;                // "R"
                12'h002: q <= 8'h58;                // "X"
                12'h003: q <= 8'h32;                // "2"
                12'h004: q <= 8'hC0;                // CAPS
                12'h005: q <= 8'h0E;                // CAPS2
                12'h008: q <= usr_access[7:0];
                12'h009: q <= usr_access[15:8];
                12'h00A: q <= usr_access[23:16];
                12'h00B: q <= usr_access[31:24];
                12'h010: q <= irq_en;
                12'h014: q <= cause;
                default: ;
            endcase
        end
    end

    reg [1:0] dph = 2'd0;
    reg [8:0] dx = 9'd0, dy = 9'd0;
    always @(posedge sys_clk) begin
        dph <= dph + 2'd1;
        if (dph == 2'd3) begin
            if (dx == 9'd503) begin
                dx <= 9'd0;
                dy <= (dy == 9'd311) ? 9'd0 : dy + 9'd1;
            end else dx <= dx + 9'd1;
        end
    end
    assign pix_color = 4'd0;
    assign pix_x = {1'b0, dx};
    assign pix_y = dy;
endmodule
