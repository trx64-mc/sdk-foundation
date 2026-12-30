// The TRX64 multi-core host (layer 1 of the whole device, T284): the menu machine and nothing else. A full bitstream with no
// partition: Gideon's RISC-V (rvlite, 100 MHz) with the stubs the U64-II "ultimate" app needs to boot (ultimate_sys.vhd), DDR2,
// SD, flash, Ethernet, WiFi/ESP, USB, the keyboards, the I2C buses, HDMI out (hdmi_out.v: timing, menu overlay, pixel layer, A/V
// port) and the audio path. A machine core is a large core: its own full bitstream, started by IPROG from the host's menu.
//
// What the menu has of a machine (host_menu.v): the identity block at 0x101A0000 (ID, CAPS, BUILD, interrupt), the pixel layer's
// register page, and a free-running 504 x 312 raster on pix_x / pix_y so that vic_scaler and pix_layer keep their frame events.
//   - clock: dot4x, 31.53 MHz (PAL); the app's System Mode switches it live (mode_ctl.v).
//   - The pixel clock comes from the board's CDCEL824, fed with 37.89 MHz = 125/104 of dot4x from a second MMCM; it is also the GTP
//     reference, so picture and raster stay locked.
// The RISC-V's boot ROM takes the app over JTAG, or from flash when the bitstream in flash is this one (T15); its console UART goes
// to the UART pins and into a ring that tools/trxdbg.py reads (`console`). The app's menu overlay (overlay.v) is drawn over the
// scaled picture and the pixel layer (pix_layer.v) over that.
//
// The expansion port, the cassette port, the paddle lines, the SID sockets and the serial bus have no user in this design: their
// pins are held in the state the host has always held them in while no core runs (host_pins below).
//
// The host's settings LED 1 to 3 (0x10100410 to 0x10100412, case_leds.v) win over the paragraph below, LED by LED (T385).
// LEDs: board LED off. The case LEDs show what the app selects (case_leds.v); until it does, case LED 1 = off, case LED 2 on =
// transmitters running and the picture up. The keyboard board's bytes and the keyboard chain's 71st LED (power lamp, SHIFT LOCK)
// are bling_io.v.
module top #(
    // capability bits 29:28 (itu.h CAPAB_FPGA_TYPE): 2 = XC7A50T (C64 Ultimate),
    // 3 = XC7A100T (Ultimate 64 Elite II). The app and the boot ROM take the
    // flash layout from it; build.tcl sets it from the part (T53).
    parameter [1:0] FPGA_TYPE = 2'd2
) (
    input  wire       RMII_REFCLK,          // 50 MHz from the Ethernet PHY
    input  wire       HDMI_REFCLK_P, HDMI_REFCLK_N,
    output wire [2:0] HDMI_DATA_P, HDMI_DATA_N,
    output wire       HDMI_CLK_P, HDMI_CLK_N,
    output wire       HDMI_CLK_SYNTH,       // reference into the HDMI synthesizer
    output wire       CLOCK_C64_SYNTH,      // reference into the C64 synthesizer
    inout  wire       I2C18_SCL, I2C18_SDA,
    inout  wire       HDMI_SCL, HDMI_SDA,
    inout  wire       I2C33_SCL, I2C33_SDA,
    output wire       HDMI_DDC_EN,
    input  wire       HDMI_HPD,
    output wire       LED_BOARDn, LED_CASE1n, LED_CASE2n,
    output wire       LED_CASE3n,           // third case LED line: off until the host gives it a source (T385)
    // expansion port and SID sockets (T16 §3.1, §13.1)
    inout  wire [15:0] SLOT_ADDR,           // A0-A11 behind the address transceiver, A12-A15 direct
    inout  wire [7:0] SLOT_DATA,
    output wire       SLOT_ADDRDIR, SLOT_ADDROEn, SLOT_DATADIR, SLOT_DATAOEn,
    output wire       SLOT_ROMLn, SLOT_ROMHn, SLOT_IO1n, SLOT_IO2n,
    output wire       SLOT_PHI2, SLOT_DOTCLK, SLOT_BA,
    inout  wire       SLOT_RWn,
    input  wire       SLOT_GAMEn, SLOT_EXROMn, SLOT_DMAn, SLOT_IRQn, SLOT_NMIn,
    input  wire       SLOT_RST_I,               // 1 = the port's RESET is low
    output wire       SLOT_RST_O,               // 1 = pull the port's RESET low
    input  wire       CIA_RSTn,                 // not driven (§13.6)
    output wire       SLOT_SID1n, SLOT_SID2n, SLOT_SID_ADDR, SLOT_PWR,
    input  wire [4:0] KBJOY_1_JOY, KBJOY_2_JOY, // up, down, left, right, fire; low = pressed
    input  wire       KBJOY_RESTORE,            // low = pressed
    input  wire       KBJOY_INT,                // keyboard controller interrupt (1.8 V)
    input  wire       BLING_KEYB,               // serial line from the keyboard (Bling) board
    output wire       CIA_BUFFER_EN, CIA_PWR_EN, // C64-side port buffers and their supply
    output wire       AUDIO_MCLK, AUDIO_BCLK, AUDIO_LRCLK, AUDIO_SDI,  // I2S to the codec
    output wire       SPEAKER_DATA,         // I2S data to the speaker amplifier (same BCLK/LRCK)
    output wire       AUDIO_SPDIF,          // optical S/PDIF in the 3.5 mm audio jack (spdif_out.v, T385 D9-D15)
    input  wire       AUDIO_SDO,            // codec ADC data (the SID sockets' audio), passed to the core (T103)
    // pins only for the cores (T103): the cassette port, the POT comparators of the joystick ports, the SID sockets' selects
    inout  wire       C2N_MOTOR, C2N_SENSE, C2N_READ, C2N_WRITE,    // direction of MOTOR unknown: released unless the core enables it; SENSE open drain; READ and WRITE released unless enabled
    input  wire [3:0] PADDLE_CMP,           // 1.8 V
    output wire       PADDLE_DIS, PADDLE_ADJ,            // high-Z unless the core enables them
    output wire       UART_TXD,             // RISC-V console, 115200 8N1
    input  wire       UART_RXD,
    // Ethernet PHY (KSZ8081, RMII; its 50 MHz reference is RMII_REFCLK)
    input  wire       RMII_CRS_DV,
    input  wire [1:0] RMII_RX_DATA,
    output wire       RMII_TX_EN,
    output wire [1:0] RMII_TX_DATA,
    output wire       MDIO_CLK,
    output wire       ETH_LED_YELn,         // T62 G19: low = on (Ethernet carrier seen in the last 2.7 s)
    inout  wire       MDIO_DATA,
    // ESP32 (control module) UART, for the app's WiFi/power/rocker link
    output wire       WIFI_TXD, WIFI_RTS,
    output wire       WIFI_BOOT, WIFI_DIS,  // T152 S8: ESP32 GPIO0 / EN, high-Z until esp_ctl is armed
    output wire       SD_SSn, SD_CLK, SD_MOSI,  // SD card, SPI mode
    input  wire       SD_MISO, SD_CARDDETn,
    output wire       FLASH_CSn, FLASH_MOSI,    // configuration flash; SCK is CCLK
    input  wire       FLASH_MISO,
    input  wire       WIFI_RXD, WIFI_CTS,
    input  wire [2:0] UI_BUTTON,            // T195: the board's three buttons (left, middle, right), low = pressed, pull-ups in pins.xdc
    input  wire       ULPI_CLOCK, ULPI_NXT, ULPI_DIR,   // USB PHY (usb_phy.v)
    output wire       ULPI_STP, ULPI_RESET, ULPI_REFCLK,
    inout  wire [7:0] ULPI_DATA,
    output wire       HUB_RESETn, HUB_CLOCK,
    // serial bus (IEC) port: _O = 1 pulls the line low, _I = 1 while it is low
    input  wire       IEC_ATN_I, IEC_CLOCK_I, IEC_DATA_I, IEC_RESET_I,   // IEC_RESET_I: T62 G19, 1 while the bus RESET line is low
    output wire       IEC_ATN_O, IEC_CLOCK_O, IEC_DATA_O, IEC_RESET_O, IEC_SRQ_O,
    // DDR2 (constrained in pins.xdc: Gideon's HSTL standards, bank 35)
    inout  wire [15:0] ddr2_dq,
    inout  wire [1:0]  ddr2_dqs_n, ddr2_dqs_p,
    output wire [12:0] ddr2_addr,
    output wire        SDRAM_A13,
    output wire [2:0]  ddr2_ba,
    output wire        ddr2_ras_n, ddr2_cas_n, ddr2_we_n,
    output wire [0:0]  ddr2_ck_p, ddr2_ck_n, ddr2_cke, ddr2_cs_n, ddr2_odt,
    output wire [1:0]  ddr2_dm,
    output wire        BLING_LED,           // keyboard LEDs, WS2812 chain
    output wire        LED_DATA, LED_CLOCK, // case LED strip, WS2812 or APA102
    // T265 P4, T259 P5: the A/V port's THS8136 DAC, RGB or S-Video and composite out of the host (hdmi_out's av_rgb). Three 8 bit words, MSB first, names map (T259 5)
    output wire [9:2]  AVID_R, AVID_G, AVID_B,
    output wire        AVID_CLK, AVID_SYNCn, AVID_FB
);
    // What the host has, in the capability word: the ITU word the bootloader and the application read (ultimate_sys)
    localparam [31:0] HOST_CAPS = {2'b00, FPGA_TYPE, 28'h5E40202};

    // The expansion port, the cassette port, the paddles, the SID sockets, the serial bus: no user here (host_pins.v).
    host_pins hp (
        .sys_clk(sys_clk),
        .SLOT_ADDR(SLOT_ADDR), .SLOT_DATA(SLOT_DATA), .SLOT_RWn(SLOT_RWn),
        .SLOT_ADDRDIR(SLOT_ADDRDIR), .SLOT_ADDROEn(SLOT_ADDROEn), .SLOT_DATADIR(SLOT_DATADIR), .SLOT_DATAOEn(SLOT_DATAOEn),
        .SLOT_ROMLn(SLOT_ROMLn), .SLOT_ROMHn(SLOT_ROMHn), .SLOT_IO1n(SLOT_IO1n), .SLOT_IO2n(SLOT_IO2n),
        .SLOT_PHI2(SLOT_PHI2), .SLOT_DOTCLK(SLOT_DOTCLK), .SLOT_BA(SLOT_BA), .SLOT_RST_O(SLOT_RST_O),
        .SLOT_SID1n(SLOT_SID1n), .SLOT_SID2n(SLOT_SID2n), .SLOT_SID_ADDR(SLOT_SID_ADDR), .SLOT_PWR(SLOT_PWR),
        .C2N_MOTOR(C2N_MOTOR), .C2N_SENSE(C2N_SENSE), .C2N_READ(C2N_READ), .C2N_WRITE(C2N_WRITE),
        .PADDLE_DIS(PADDLE_DIS), .PADDLE_ADJ(PADDLE_ADJ),
        .IEC_ATN_O(IEC_ATN_O), .IEC_CLOCK_O(IEC_CLOCK_O), .IEC_DATA_O(IEC_DATA_O), .IEC_RESET_O(IEC_RESET_O), .IEC_SRQ_O(IEC_SRQ_O)
    );
    // Gideon's design holds both high (JTAG SAMPLE, 2026-09-30); without them
    // the joystick and keyboard lines never reach the FPGA.
    assign CIA_BUFFER_EN = 1'b1;
    assign CIA_PWR_EN    = 1'b1;
    assign SDRAM_A13    = 1'b0;             // 1 Gbit part: A13 unused

    // ---- 50 MHz and power-on reset -------------------------------------------
    wire clk50_ibuf, clk50;
    IBUF  ib50 (.I(RMII_REFCLK), .O(clk50_ibuf));
    BUFG  bg50 (.I(clk50_ibuf), .O(clk50));
    reg [15:0] por = 0;
    wire por_rst = ~por[15];
    always @(posedge clk50) if (!por[15]) por <= por + 1;

    // ---- sys = dot4x -------------------------------------------------------------
    // PAL from power-on: 50 x 56.75 / 3 / 30 = 31.5278 MHz. The other
    // System Modes (T40) reprogram it through its DRP (mode_ctl.v). While that
    // runs, sys is stopped by its BUFGCE (the MMCM's output is
    // not clean until it has locked); the enable is taken over on an ungated
    // copy of the output (sys_free).
    wire fb1, sys_mmcm, sys_clk, sys_locked, sys_free;
    wire        mmcm_drst, mmcm_den, mmcm_dwe, mmcm_drdy;
    wire  [6:0] mmcm_daddr;
    wire [15:0] mmcm_di, mmcm_do;
    MMCME2_ADV #(
        .CLKIN1_PERIOD(20.0), .DIVCLK_DIVIDE(3), .CLKFBOUT_MULT_F(56.75),   // VCO 945.833 MHz
        .CLKOUT0_DIVIDE_F(30.0),                                           // 31.5278 MHz
        .CLKOUT1_DIVIDE(15)                                                // 63.0556 MHz: no load; mode_ctl's DRP sequence writes its registers (kept as it was)
    ) mmcm_sys (
        .CLKIN1(clk50_ibuf), .CLKIN2(1'b0), .CLKINSEL(1'b1), .CLKFBIN(fb1), .CLKFBOUT(fb1),
        .CLKOUT0(sys_mmcm), .LOCKED(sys_locked), .RST(por_rst | mmcm_drst), .PWRDWN(1'b0),
        .CLKOUT0B(), .CLKOUT1(), .CLKOUT1B(), .CLKOUT2(), .CLKOUT2B(), .CLKOUT3(),
        .CLKOUT3B(), .CLKOUT4(), .CLKOUT5(), .CLKOUT6(), .CLKFBOUTB(),
        .DCLK(clk50), .DADDR(mmcm_daddr), .DI(mmcm_di), .DO(mmcm_do), .DEN(mmcm_den),
        .DWE(mmcm_dwe), .DRDY(mmcm_drdy),
        .PSCLK(1'b0), .PSEN(1'b0), .PSINCDEC(1'b0), .PSDONE(),
        .CLKINSTOPPED(), .CLKFBSTOPPED()
    );
    wire mc_sys_en;                     // mode_ctl (clk50)
    BUFG bg_sysfree (.I(sys_mmcm), .O(sys_free));
    (* ASYNC_REG = "TRUE" *) reg [2:0] sys_en_s = 3'b111;
    always @(posedge sys_free) sys_en_s <= {sys_en_s[1:0], mc_sys_en};
    BUFGCE bg_sys (.I(sys_mmcm), .CE(sys_en_s[2]), .O(sys_clk));

    // synthesizer reference: 125/104 of dot4x; the HDMI synthesizer makes x4.
    // Fed from the ungated copy: during a mode switch it must lock again
    // while sys itself is still stopped (mode_ctl.v waits for both locks).
    wire fb2, ref_mmcm, ref_clk, ref_locked;
    MMCME2_BASE #(
        .CLKIN1_PERIOD(31.718), .DIVCLK_DIVIDE(1), .CLKFBOUT_MULT_F(31.25), // VCO 985.24 MHz
        .CLKOUT0_DIVIDE_F(26.0)                                            // 37.894 MHz
    ) mmcm_ref (
        .CLKIN1(sys_free), .CLKFBIN(fb2), .CLKFBOUT(fb2), .CLKOUT0(ref_mmcm),
        .LOCKED(ref_locked), .RST(~sys_locked), .PWRDWN(1'b0),
        .CLKOUT0B(), .CLKOUT1(), .CLKOUT1B(), .CLKOUT2(), .CLKOUT2B(), .CLKOUT3(),
        .CLKOUT3B(), .CLKOUT4(), .CLKOUT5(), .CLKOUT6(), .CLKFBOUTB()
    );
    BUFG bg_ref (.I(ref_mmcm), .O(ref_clk));
    ODDR #(.DDR_CLK_EDGE("SAME_EDGE")) fwd_hdmi (.Q(HDMI_CLK_SYNTH), .C(ref_clk), .CE(1'b1),
        .D1(1'b1), .D2(1'b0), .R(1'b0), .S(1'b0));
    ODDR #(.DDR_CLK_EDGE("SAME_EDGE")) fwd_c64 (.Q(CLOCK_C64_SYNTH), .C(ref_clk), .CE(1'b1),
        .D1(1'b1), .D2(1'b0), .R(1'b0), .S(1'b0));

    wire clocks_ok = sys_locked & ref_locked;
    wire mc_reconf;

    // ---- DDR2 ------------------------------------------------------------------
    // 200 MHz for ddr2_lean's PLL and IDELAYCTRL, the audio MCLK (1000 / 81.375 =
    // 12.2887 MHz, 256 x 48.003 kHz) and the RISC-V's 100 MHz: they share one
    // MMCM (the 50T has five; mmcm_sys, mmcm_ref, mmcm_pix and this one are ours,
    // the fifth was the MIG's and is free since OPT-ddr2 §9).
    wire fb3, clk200_mmcm, clk200, clk200_locked, mclk_mmcm, mclk, cpu_mmcm, cpu_clk;
    MMCME2_BASE #(
        .CLKIN1_PERIOD(20.0), .DIVCLK_DIVIDE(1), .CLKFBOUT_MULT_F(20.0),   // VCO 1000 MHz
        .CLKOUT0_DIVIDE_F(81.375),                                        // 12.2887 MHz
        .CLKOUT1_DIVIDE(5),                                               // 200 MHz
        .CLKOUT2_DIVIDE(10)                                               // 100 MHz
    ) mmcm_ddr (
        .CLKIN1(clk50_ibuf), .CLKFBIN(fb3), .CLKFBOUT(fb3), .CLKOUT0(mclk_mmcm),
        .LOCKED(clk200_locked), .RST(por_rst), .PWRDWN(1'b0),
        .CLKOUT0B(), .CLKOUT1(clk200_mmcm), .CLKOUT1B(), .CLKOUT2(cpu_mmcm), .CLKOUT2B(), .CLKOUT3(),
        .CLKOUT3B(), .CLKOUT4(), .CLKOUT5(), .CLKOUT6(), .CLKFBOUTB()
    );
    BUFG bg200 (.I(clk200_mmcm), .O(clk200));
    BUFG bgmclk (.I(mclk_mmcm), .O(mclk));
    BUFG bgcpu (.I(cpu_mmcm), .O(cpu_clk));

    wire         ui_clk, ui_rst, ddr_calib;
    wire [26:0]  app_addr;
    wire [2:0]   app_cmd;
    wire         app_en, app_rdy, app_wdf_wren, app_wdf_rdy, app_rd_data_valid;
    wire [127:0] app_wdf_data, app_rd_data;
    wire [15:0]  app_wdf_mask;
    // the read data of the video client (pix_layer, v_) comes on c_rd_data (mig_arb)
    wire [127:0] c_rd_data;
    // the video client's (pix_layer, v_)
    wire [26:0]  v_addr;
    wire [2:0]   v_cmd;
    wire         v_en, v_rdy, v_wdf_wren, v_rd_valid, v_urgent;
    wire [127:0] v_wdf_data;
    wire [15:0]  v_wdf_mask;
    // our DDR2 controller (ddr2_lean + the calibration sequence cal_seq, ddr2_ctrl.v):
    // MIG's app_* interface, ui_clk 75 MHz from the PLL inside ddr2_lean. ddr_calib rises
    // when the calibration ended ok and never when it found no window; ddr_cal is the
    // result (ddr2_ctrl.v: CAL0 and CAL1, done / ok are bits of CAL0) for trx_io page 0
    // and the JTAG registers 0x100050-0x100052.
    wire [63:0]  ddr_cal;
    ddr2_ctrl ddr (
        .ddr2_dq(ddr2_dq), .ddr2_dqs_n(ddr2_dqs_n), .ddr2_dqs_p(ddr2_dqs_p),
        .ddr2_addr(ddr2_addr), .ddr2_ba(ddr2_ba), .ddr2_ras_n(ddr2_ras_n),
        .ddr2_cas_n(ddr2_cas_n), .ddr2_we_n(ddr2_we_n), .ddr2_ck_p(ddr2_ck_p),
        .ddr2_ck_n(ddr2_ck_n), .ddr2_cke(ddr2_cke), .ddr2_cs_n(ddr2_cs_n),
        .ddr2_dm(ddr2_dm), .ddr2_odt(ddr2_odt),
        .sys_clk_i(clk200), .sys_rst(~clk200_locked),
        .app_addr(app_addr), .app_cmd(app_cmd), .app_en(app_en),
        .app_wdf_data(app_wdf_data), .app_wdf_mask(app_wdf_mask),
        .app_wdf_wren(app_wdf_wren),
        .app_rd_data(app_rd_data), .app_rd_data_valid(app_rd_data_valid),
        .app_rdy(app_rdy), .app_wdf_rdy(app_wdf_rdy),
        .ui_clk(ui_clk), .ui_clk_sync_rst(ui_rst), .init_calib_complete(ddr_calib),
        .cal_done(), .cal_ok(), .cal_res(ddr_cal)
    );

    // DDR2 map: the RISC-V app's 64 MB at the bottom (its own addresses). mig_arb serves the RISC-V (cpu_mem_bridge), the JTAG
    // debug window (ddr2_port) and the video client (pix_layer); the clients of the machine cores (cart_fill, the drive, the
    // trace engine) are not in this design, their inputs are tied off at the arbiter.
    reg         ddr_req = 1'b0;
    reg  [25:0] ddr_addr;
    reg         ddr_we;
    reg  [31:0] ddr_wdata;
    reg  [3:0]  ddr_be;
    reg         ddr_wide;               // JTAG 32-bit access
    wire        ddr_ack;
    wire [31:0] ddr_rdata;
    wire [15:0] ddr_rdata16 = ddr_addr[0] ? ddr_rdata[31:16] : ddr_rdata[15:0];

    reg         jtag_ddr_pending = 1'b0;
    reg         jtag_ddr_we;
    reg         jtag_ddr_wide;
    reg  [25:0] jtag_ddr_addr;
    reg  [31:0] jtag_ddr_wdata;
    reg         jtag_ddr_done;
    reg  [31:0] jtag_ddr_rdata;

    always @(posedge sys_clk) begin
        jtag_ddr_done   <= 1'b0;
        if (!ddr_req) begin
            if (jtag_ddr_pending) begin
                ddr_req <= 1'b1; ddr_wide <= jtag_ddr_wide;
                ddr_addr  <= jtag_ddr_addr;
                ddr_we    <= jtag_ddr_we;
                ddr_wdata <= jtag_ddr_wide ? jtag_ddr_wdata : {2{jtag_ddr_wdata[15:0]}};
                ddr_be    <= jtag_ddr_wide ? 4'b1111 : jtag_ddr_addr[0] ? 4'b1100 : 4'b0011;
            end
        end else if (ddr_ack) begin
            ddr_req <= 1'b0;
            jtag_ddr_done  <= 1'b1;
            jtag_ddr_rdata <= ddr_wide ? ddr_rdata : {16'd0, ddr_rdata16};
        end
    end

    wire        port_tgl, port_done_tgl;
    wire [31:0] port_done_rdata;
    ddr2_port ddr_port (
        .clk(sys_clk), .req(ddr_req), .addr(ddr_addr), .we(ddr_we), .wdata(ddr_wdata),
        .be(ddr_be), .ack(ddr_ack), .rdata(ddr_rdata),
        .req_tgl(port_tgl), .done_tgl(port_done_tgl), .done_rdata(port_done_rdata)
    );

    // ---- the RISC-V (Ultimate app) ----------------------------------------------
    wire        cpu_rst;
    reg         rv_reset_hold = 1'b0;       // JTAG register 9 bit 2 (below), sys_clk: the RISC-V's reset, held while set
    wire mclk_rst;
    rst_sync rs_mclk (.clk(mclk), .arst(~clk200_locked), .rst(mclk_rst));
    rst_sync rs_cpu (.clk(cpu_clk), .arst(~clk200_locked | rv_reset_hold), .rst(cpu_rst));
    (* ASYNC_REG = "TRUE" *) reg [1:0] calib_cpu = 2'b00;
    always @(posedge cpu_clk) calib_cpu <= {calib_cpu[0], ddr_calib};

    wire        m_request, m_rwn, m_rack;
    wire [7:0]  m_tag, m_rack_tag, m_dack_tag;
    wire [25:0] m_address;
    wire [3:0]  m_byte_en;
    wire [31:0] m_wdata, m_rdata;
    wire        con_valid;
    wire [7:0]  con_data;
    wire [31:0] con_rdata, con_count;       // con_ring, after the debug port
    wire        mdio_in, mdio_out, eth_rst;
    // ports of ultimate_sys: Ethernet byte streams
    wire [7:0] erx_data, mac_tx_data;
    wire       erx_sof, erx_eof, erx_valid;
    wire       mac_tx_eof, mac_tx_valid;
    wire       mac_tx_ready;
    wire       app_mdc;
    reg [31:0] mdio_ovr = 32'd0;            // sys_clk; static levels for the pins
    // the app's I2C master (T14): register port from ultimate_sys, bus side below
    wire        ai2c_we, ai2c_re, ai2c_own, ai2c_scan, kb_pause, kb_parked;
    wire        mc_i2c_hold, ai2c_parked, mc_kb_pause;   // T40 mode switch (mode_ctl)
    wire        mc_halt;
    wire  [1:0] vmode;                      // System Mode in use (mode_ctl, clk50)
    wire        v60 = (vmode == 2'd1) || (vmode == 2'd2);   // 65 x 263: NTSC, PAL-60
    wire  [7:0] video_fmt;                  // C64_VIDEOFORMAT (ultimate_sys, cpu_clk): the one machine register the host keeps, the System Mode's input
    wire [31:0] mc_status, mc_status2;
    wire [3:0]  ai2c_addr;
    wire        wifi_boot_u, wifi_enable_u, esp_we, esp_re, esp_boot_o, esp_dis_o, esp_oe;   // T152 S8
    wire [3:0]  esp_addr;
    wire [7:0]  esp_wdata, esp_rdata;
    wire        trng_re;                    // T239.4.2 P3: the true random generator (trng.v), region r_trng of ultimate_sys
    wire [3:0]  trng_addr;
    wire [7:0]  trng_rdata;
    wire [7:0]  ai2c_wdata, ai2c_rdata;
    wire [2:0]  ai2c_scl_lo, ai2c_sda_lo;
    wire        speaker_en;
    wire  [3:0] speaker_vol;            // U2PIO_SPEAKER_EN volume, unused (the mixer sets it)
    wire  [7:0] mix_spk;
    wire  [7:0] master_vol;             // T160, cpu_clk, quasi static
    wire  [7:0] tone_sel;               // T189, cpu_clk, quasi static: 0 Flat, 1 Bass boost, 2 Treble boost
    // SD card detect into the CPU clock; the flash clock leaves through the
    // configuration clock pin (the first three edges after startup are lost,
    // the app's flash probe begins with a dummy byte)
    // the key matrix for the menu's scan (bits change slowly)
    (* ASYNC_REG = "TRUE" *) reg [63:0] keys_cpu_s1, keys_cpu_s2;
    (* ASYNC_REG = "TRUE" *) reg [1:0] sd_detectn_s = 2'b11;
    always @(posedge cpu_clk) sd_detectn_s <= {sd_detectn_s[0], SD_CARDDETn};
    wire flash_sck;
    STARTUPE2 #(.PROG_USR("FALSE")) startup (
        .CFGCLK(), .CFGMCLK(), .EOS(), .PREQ(),
        .CLK(1'b0), .GSR(1'b0), .GTS(1'b0), .KEYCLEARB(1'b1), .PACK(1'b0),
        .USRCCLKO(flash_sck), .USRCCLKTS(1'b0), .USRDONEO(1'b1), .USRDONETS(1'b1));
    // the build stamp (pins.xdc USR_ACCESS TIMESTAMP) for the boot ROM's
    // identity check (trx_io BUILD, T15 §4.2); static once configured
    wire [31:0] usr_access;
    USR_ACCESSE2 usr (.CFGCLK(), .DATA(usr_access), .DATAVALID());

    wire        ovl_we;
    wire [14:0] ovl_addr;
    wire [7:0]  ovl_wdata, ovl_rdata;
    wire        ovl_own;                // the menu has the keyboard (cpu_clk)
    // LEDs and the keyboard board's bytes (bling_io.v), case LED selector
    wire        bl_we, bl_irq, caseled_set, busy_any, busy_usb;
    wire [11:0] bl_addr;
    wire [7:0]  bl_wdata, bl_rdata, caseled_sel;
    wire [23:0] caseled_host;                   // T385 D3: the host's choice for LED 1..3
    // our IO block 0x101A0000 and the EEPROM window (host_menu.v): the identity block and the pixel layer's page
    wire        cw_we, cw_re, cw_ack, cw_irq;
    wire [16:0] cw_addr;
    wire  [7:0] cw_wdata, cw_rdata;
    // T79.1 (run 721: the app CPU's address -> decode -> register path was timed across the former partition
    // in 10 levels): one register stage on the request side of the cw window. The window answers with ack, so the extra
    // clock of latency is harmless.
    wire        cw_we_u, cw_re_u;
    wire [16:0] cw_addr_u;
    wire [7:0]  cw_wdata_u;
    reg         cw_we_r = 1'b0, cw_re_r = 1'b0;
    reg  [16:0] cw_addr_r = 17'd0;
    reg  [7:0]  cw_wdata_r = 8'd0;
    always @(posedge cpu_clk) begin
        cw_we_r <= cw_we_u; cw_re_r <= cw_re_u; cw_addr_r <= cw_addr_u; cw_wdata_r <= cw_wdata_u;
    end
    assign cw_we = cw_we_r;
    assign cw_re = cw_re_r;
    assign cw_addr = cw_addr_r;
    assign cw_wdata = cw_wdata_r;
    wire        px_we, px_re, px_ev_vsync, px_ev_flip;  // the pixel layer's register page (host_menu.v)
    wire [7:0]  px_rdata;
    wire        ulpi_clk, ulpi_nxt, ulpi_dir, ulpi_stp, ulpi_data_t, ulpi_reset_req, hub_reset_n;
    wire [7:0]  ulpi_data_i, ulpi_data_o;
    wire [31:0] usb_khz;
    wire [15:0] usb_dir_edges;
    reg  [1:0]  usb_ctl = 2'b00;            // JTAG register 0x10 (sys_clk)
    usb_phy usb (
        .clk50(clk50), .pll_rst(por_rst), .cpu_clk(cpu_clk), .cpu_rst(cpu_rst),
        .ULPI_CLOCK(ULPI_CLOCK), .ULPI_NXT(ULPI_NXT), .ULPI_DIR(ULPI_DIR), .ULPI_STP(ULPI_STP),
        .ULPI_DATA(ULPI_DATA), .ULPI_RESET(ULPI_RESET), .ULPI_REFCLK(ULPI_REFCLK),
        .HUB_RESETn(HUB_RESETn), .HUB_CLOCK(HUB_CLOCK),
        .ulpi_clk(ulpi_clk), .ulpi_nxt(ulpi_nxt), .ulpi_dir(ulpi_dir), .ulpi_data_i(ulpi_data_i),
        .ulpi_stp(ulpi_stp), .ulpi_data_o(ulpi_data_o), .ulpi_data_t(ulpi_data_t),
        .ulpi_reset_req(ulpi_reset_req), .hub_reset_n(hub_reset_n),
        .ctl(usb_ctl), .khz(usb_khz), .dir_edges(usb_dir_edges)
    );
    wire [127:0] rv_tap;                    // the RISC-V's state (ultimate_sys, cpu_clk)
    // T62: RESTORE level for U64_RESTORE_REG (G04), into the cpu clock
    (* ASYNC_REG = "TRUE" *) reg restore_cpu_s1, restore_cpu_s2;
    // ETH_LED_YELn: on while a carrier start (RMII_CRS_DV) was seen in the last 2^27 clk50 cycles
    reg        eth_crs_d = 1'b0;
    reg [27:0] eth_age = {28{1'b1}};
    always @(posedge clk50) begin
        eth_crs_d <= RMII_CRS_DV;
        if (RMII_CRS_DV && !eth_crs_d) eth_age <= 28'd0;
        else if (!eth_age[27]) eth_age <= eth_age + 1'b1;
    end
    assign ETH_LED_YELn = eth_age[27];
    wire        tick_1ms;                // ultimate_sys' 1 ms tick
    wire  [2:0] ui_btn;                 // T195: UI_BUTTON debounced, high = pressed (ui_buttons.v, cpu_clk)
    // The ICAP is for IPROG, the start of a large core: the RISC-V writes the command words through
    // ultimate_sys 0x10060610. icap_data holds the file's 32-bit word (first byte in 31:24); ICAPE2
    // wants every byte bit-reversed (UG470, the bitstream file is MSB first, the port is not).
    wire        icap_we;
    wire [31:0] icap_data;
    wire [31:0] icap_i;
    genvar      icap_g;
    generate for (icap_g = 0; icap_g < 4; icap_g = icap_g + 1) begin : icap_swap
        assign icap_i[8*icap_g +: 8] = {icap_data[8*icap_g], icap_data[8*icap_g+1], icap_data[8*icap_g+2],
                                        icap_data[8*icap_g+3], icap_data[8*icap_g+4], icap_data[8*icap_g+5],
                                        icap_data[8*icap_g+6], icap_data[8*icap_g+7]};
    end endgenerate
    ICAPE2 #(.ICAP_WIDTH("X32")) icap_i0 (.CLK(cpu_clk), .CSIB(~icap_we), .RDWRB(1'b0), .I(icap_i), .O());
    wire [31:0] dc_data;                // T133 debug: selected data cache counter (cpu_clk)
    reg  [15:0] dc_ctl = 16'h0007;      // T133 control, JTAG 0x100060 (sys_clk); default: cache, snoop and ext walk ON, check mode off
    wire dc_ext_tgl;                    // T133: writes into the RISC-V's cacheable window from outside its bus (ui_clk)
    ultimate_sys #(.g_capabilities(HOST_CAPS), .g_net(1)) ult (
        .clock(cpu_clk), .reset(cpu_rst), .dc_ext_tgl(dc_ext_tgl), .dc_ctl(dc_ctl), .dc_data(dc_data), .dc_line(dc_line), .dc_line_adr(dc_line_adr),
        .mem_request(m_request), .mem_tag(m_tag), .mem_read_writen(m_rwn),
        .mem_address(m_address), .mem_byte_en(m_byte_en), .mem_wdata(m_wdata),
        .mem_rdata(m_rdata), .mem_rack(m_rack), .mem_rack_tag(m_rack_tag),
        .mem_dack_tag(m_dack_tag),
        .ddr_ready(calib_cpu[1]),
        .uart_txd(UART_TXD), .uart_rxd(UART_RXD),
        .con_valid(con_valid), .con_data(con_data),
        .eth_clock(clk50), .eth_reset(eth_rst),
        .eth_tx_data(mac_tx_data), .eth_tx_eof(mac_tx_eof), .eth_tx_valid(mac_tx_valid),
        .eth_tx_ready(mac_tx_ready),
        .eth_rx_data(erx_data), .eth_rx_sof(erx_sof), .eth_rx_eof(erx_eof), .eth_rx_valid(erx_valid),
        .mdc(app_mdc), .mdio_i(mdio_in), .mdio_o(mdio_out),
        .wifi_txd(WIFI_TXD), .wifi_rxd(WIFI_RXD), .wifi_rts(WIFI_RTS), .wifi_cts(WIFI_CTS),
        .sd_ssn(SD_SSn), .sd_clk(SD_CLK), .sd_mosi(SD_MOSI), .sd_miso(SD_MISO),
        .sd_detectn(sd_detectn_s[1]),
        .keys(keys_cpu_s2), .joys(joys_cpu_s2),
        .restore_pin(restore_cpu_s2), .ui_btn(ui_btn),
        .hdmi_hpd(HDMI_HPD), .hdmi_ddc_en(HDMI_DDC_EN),
        .flash_csn(FLASH_CSn), .flash_sck(flash_sck), .flash_mosi(FLASH_MOSI),
        .flash_miso(FLASH_MISO),
        .video_fmt(video_fmt),
        .speaker_en(speaker_en), .speaker_vol(speaker_vol),
        .mix_spk(mix_spk), .master_vol(master_vol), .tone_sel(tone_sel),
        .i2c_we(ai2c_we), .i2c_re(ai2c_re), .i2c_addr(ai2c_addr), .i2c_wdata(ai2c_wdata),
        .i2c_rdata(ai2c_rdata),
        .wifi_boot(wifi_boot_u), .wifi_enable(wifi_enable_u),
        .esp_we(esp_we), .esp_re(esp_re), .esp_addr(esp_addr), .esp_wdata(esp_wdata), .esp_rdata(esp_rdata),
        .trng_re(trng_re), .trng_addr(trng_addr), .trng_rdata(trng_rdata),
        .ovl_we(ovl_we), .ovl_addr(ovl_addr), .ovl_wdata(ovl_wdata), .ovl_rdata(ovl_rdata),
        .bl_we(bl_we), .bl_addr(bl_addr), .bl_wdata(bl_wdata), .bl_rdata(bl_rdata), .bl_irq(bl_irq),
        .cw_we(cw_we_u), .cw_re(cw_re_u), .cw_addr(cw_addr_u), .cw_wdata(cw_wdata_u), .cw_rdata(cw_rdata),
        .cw_ack(cw_ack),
        .cw_irq(cw_irq),
        .caseled_sel(caseled_sel), .caseled_set(caseled_set), .caseled_host(caseled_host), .busy_any(busy_any), .busy_usb(busy_usb),
        .ulpi_clock(ulpi_clk), .ulpi_nxt(ulpi_nxt), .ulpi_dir(ulpi_dir), .ulpi_stp(ulpi_stp),
        .ulpi_data_i(ulpi_data_i), .ulpi_data_o(ulpi_data_o), .ulpi_data_t(ulpi_data_t),
        .ulpi_reset_req(ulpi_reset_req), .hub_reset_n(hub_reset_n),
        .rv_tap(rv_tap),
        .tick_1kHz_o(tick_1ms),
        .icap_we(icap_we), .icap_data(icap_data)
    );

    // MDIO: open drain, released = pulled high. Debug register 7 can take
    // MDC/MDIO over from the app (tools/trxdbg.py mdio).
    IOBUF b_mdio (.IO(MDIO_DATA), .I(1'b0), .T(mdio_ovr[31] ? mdio_ovr[1] : mdio_out), .O(mdio_in));
    assign MDIO_CLK = mdio_ovr[31] ? mdio_ovr[0] : app_mdc;
    rst_sync rs_eth (.clk(clk50), .arst(cpu_rst), .rst(eth_rst));

    // ---- Ethernet: the RMII transceiver and the MAC's frame arbiter ----
    wire [7:0] x_data;
    wire       x_eof, x_valid, x_ready;
    rmii_transceiver rmii (
        .clock(clk50), .reset(eth_rst),
        .rmii_crs_dv(RMII_CRS_DV), .rmii_rxd(RMII_RX_DATA),
        .rmii_tx_en(RMII_TX_EN), .rmii_txd(RMII_TX_DATA),
        .eth_rx_data(erx_data), .eth_rx_sof(erx_sof), .eth_rx_eof(erx_eof), .eth_rx_valid(erx_valid),
        .eth_tx_data(x_data), .eth_tx_eof(x_eof), .eth_tx_valid(x_valid), .eth_tx_ready(x_ready),
        .ten_meg_mode(1'b0)
    );
    // whole frames: the MAC gets the transmitter when it has one waiting and keeps it until its last byte is taken
    reg own_mac = 1'b0;
    always @(posedge clk50)
        if (eth_rst) own_mac <= 1'b0;
        else if (!own_mac) begin
            if (mac_tx_valid) own_mac <= 1'b1;
        end else if (mac_tx_valid && mac_tx_eof && x_ready)
            own_mac <= 1'b0;
    assign x_data  = mac_tx_data;
    assign x_eof   = mac_tx_eof;
    assign x_valid = own_mac & mac_tx_valid;
    assign mac_tx_ready = own_mac & x_ready;

    // counters for the debug port (clk50; read across clocks, for a look only)
    reg [15:0] cnt_rx = 0, cnt_rx_ok = 0, cnt_tx = 0, cnt_crs = 0;
    reg        crs_d;
    always @(posedge clk50) begin
        crs_d <= RMII_CRS_DV;
        if (RMII_CRS_DV && !crs_d) cnt_crs <= cnt_crs + 1'b1;
        if (erx_valid && erx_eof) begin
            cnt_rx <= cnt_rx + 1'b1;
            if (erx_data[0]) cnt_rx_ok <= cnt_rx_ok + 1'b1;
        end
        if (own_mac && mac_tx_valid && mac_tx_eof && x_ready) cnt_tx <= cnt_tx + 1'b1;
    end


    wire        cpu_tgl, cpu_done_tgl, cpu_we;
    wire [25:0] cpu_addr;
    wire [31:0] cpu_wdata, cpu_done_rdata;
    wire [127:0] cpu_done_rline, dc_line;      // T133: client 0's whole 128-bit word (ui_clk), and the bridge's copy for the caches (cpu_clk)
    wire [21:0]  dc_line_adr;
    wire [3:0]  cpu_be;
    cpu_mem_bridge bridge (
        .clk(cpu_clk), .rst(cpu_rst),
        .request(m_request), .tag(m_tag), .read_writen(m_rwn), .address(m_address),
        .byte_en(m_byte_en), .wdata(m_wdata), .rdata(m_rdata), .rack(m_rack),
        .rack_tag(m_rack_tag), .dack_tag(m_dack_tag),
        .req_tgl(cpu_tgl), .a_addr(cpu_addr), .a_we(cpu_we), .a_wdata(cpu_wdata), .a_be(cpu_be),
        .done_tgl(cpu_done_tgl), .done_rdata(cpu_done_rdata),
        .done_rline(cpu_done_rline), .line(dc_line), .line_adr(dc_line_adr)
    );

    // client 0: RISC-V, client 1: the JTAG debug window, client 2: unused (the drive of the machine cores); the video client v_ is pix_layer.
    // The cart_fill (c_) and engine (e_) clients are not in this design: no request, no data. The arbiter's read data bus c_rd_data
    // carries the video client's reads.
    wire        done_tgl_c2;
    mig_arb arb (
        .ext_wr_tgl(dc_ext_tgl),
        .ui_clk(ui_clk), .ui_rst(ui_rst), .calib_done(ddr_calib),
        .req_tgl({1'b0, port_tgl, cpu_tgl}), .addr({26'd0, ddr_addr, cpu_addr}),
        .we({1'b0, ddr_we, cpu_we}), .wdata({32'd0, ddr_wdata, cpu_wdata}),
        .be({4'd0, ddr_be, cpu_be}),
        .done_tgl({done_tgl_c2, port_done_tgl, cpu_done_tgl}), .rdata({port_done_rdata, cpu_done_rdata}), .rline0(cpu_done_rline),
        .rdata_line(),
        .c_addr(27'd0), .c_cmd(3'd0), .c_en(1'b0), .c_rdy(), .c_wdf_data(128'd0),
        .c_wdf_mask(16'd0), .c_wdf_wren(1'b0), .c_wdf_rdy(),
        .c_rd_data(c_rd_data), .c_rd_data_valid(),
        .v_addr(v_addr), .v_cmd(v_cmd), .v_en(v_en), .v_rdy(v_rdy), .v_wdf_data(v_wdf_data),
        .v_wdf_mask(v_wdf_mask), .v_wdf_wren(v_wdf_wren), .v_wdf_rdy(), .v_rd_data_valid(v_rd_valid),
        .v_urgent(v_urgent),
        .e_addr(27'd0), .e_cmd(3'd0), .e_en(1'b0), .e_rdy(), .e_wdf_data(128'd0),
        .e_wdf_mask(16'd0), .e_wdf_wren(1'b0), .e_rd_data_valid(),
        .app_addr(app_addr), .app_cmd(app_cmd), .app_en(app_en), .app_rdy(app_rdy),
        .app_wdf_data(app_wdf_data), .app_wdf_mask(app_wdf_mask), .app_wdf_wren(app_wdf_wren),
        .app_wdf_rdy(app_wdf_rdy), .app_rd_data(app_rd_data), .app_rd_data_valid(app_rd_data_valid)
    );

    // ---- program both synthesizers -------------------------------------------
    wire scl_low, sda_low, i2c_done;
    wire mc_cdce_v60;
    // (the sequencer is cdce_mode in hdmi_out.v: the PLL registers of the HDMI mode, T164 WP8)
    // The synthesizer master drives the 1.8 V and the HDMI bus until i2c_done (the
    // two PLLs change between those two with the board revision: u64ii_init.cc,
    // hw_version 0x15). After i2c_done the keyboard scan has the 1.8 V bus only:
    // the keyboard expander 0x21 is there on every revision (u64ii_init.cc writes
    // it on I2C_CHANNEL_1V8 with no condition). The HDMI bus (the monitor's DDC)
    // and the 3.3 V bus are released, as before the scan ran (T253 D1).
    wire kb_scl_low, kb_sda_low, sda18_in, sdahd_in, sda33_in;
    wire bus_scl_low = i2c_done ? kb_scl_low : scl_low;
    wire bus_sda_low = i2c_done ? kb_sda_low : sda_low;
    // JTAG register 10 can take the buses over for exploring them by hand
    // (tools/trxdbg.py i2c): bit 31 on, bits 2:0 pull SCL low, bits 5:3 pull
    // SDA low, per bus {3.3 V, HDMI, 1.8 V}. Reading it gives the line levels.
    reg  [31:0] i2c_ovr = 32'd0;            // sys_clk; static levels, no sync needed
    wire        ovr = i2c_ovr[31];
    // The app's master has them while it owns them (app_i2c.v: claimed with
    // scan_enable 0 once the keyboard scan stands between two transactions).
    wire [2:0]  scl_lo = ovr ? i2c_ovr[2:0] : (ai2c_own & i2c_done) ? ai2c_scl_lo :
                         {1'b0, ~i2c_done & scl_low, bus_scl_low};
    wire [2:0]  sda_lo = ovr ? i2c_ovr[5:3] : (ai2c_own & i2c_done) ? ai2c_sda_lo :
                         {1'b0, ~i2c_done & sda_low, bus_sda_low};
    wire scl18_in, sclhd_in, scl33_in;
    IOBUF b_scl18 (.IO(I2C18_SCL), .I(1'b0), .T(~scl_lo[0]), .O(scl18_in));
    IOBUF b_sda18 (.IO(I2C18_SDA), .I(1'b0), .T(~sda_lo[0]), .O(sda18_in));
    IOBUF b_sclhd (.IO(HDMI_SCL),  .I(1'b0), .T(~scl_lo[1]), .O(sclhd_in));
    IOBUF b_sdahd (.IO(HDMI_SDA),  .I(1'b0), .T(~sda_lo[1]), .O(sdahd_in));
    IOBUF b_scl33 (.IO(I2C33_SCL), .I(1'b0), .T(~scl_lo[2]), .O(scl33_in));
    IOBUF b_sda33 (.IO(I2C33_SDA), .I(1'b0), .T(~sda_lo[2]), .O(sda33_in));
    wire kb_sda_in = sda18_in;                  // the expander answers on the 1.8 V bus only (T253 D1)
    app_i2c ai2c (
        .clk(cpu_clk), .rst(cpu_rst), .we(ai2c_we), .re(ai2c_re), .addr(ai2c_addr),
        .wdata(ai2c_wdata), .rdata(ai2c_rdata), .scan_en(ai2c_scan),
        .i2c_done(i2c_done), .kb_pause(kb_pause), .kb_parked(kb_parked), .own(ai2c_own),
        .scl_lo(ai2c_scl_lo), .sda_lo(ai2c_sda_lo),
        .scl_in({scl33_in, sclhd_in, scl18_in}), .sda_in({sda33_in, sdahd_in, sda18_in}),
        .hold(mc_i2c_hold), .parked(ai2c_parked)
    );

    // System Mode (T40): the app's C64_VIDEOFORMAT picks PAL, NTSC, PAL-60 or
    // NTSC-50; mode_ctl switches the system clock (mmcm_sys DRP), the
    // synthesizers and with them the HDMI frame, live. There is no machine to halt: the switch does not wait for one
    // (the "machine is in reset" input: tied to 1, the flat host runs no machine, T284).
    mode_ctl mctl (
        .clk(clk50), .rst(por_rst), .fmt(video_fmt),
        .halt_req(mc_halt), .halted(1'b0), .in_reset(1'b1),
        .i2c_hold(mc_i2c_hold), .i2c_parked(ai2c_parked), .kb_pause(mc_kb_pause), .kb_parked(kb_parked),
        .i2c_done(i2c_done), .cdce_v60(mc_cdce_v60), .sys_en(mc_sys_en), .reconf(mc_reconf),
        .mmcm_rst(mmcm_drst), .daddr(mmcm_daddr), .di(mmcm_di), .dout(mmcm_do), .den(mmcm_den),
        .dwe(mmcm_dwe), .drdy(mmcm_drdy), .sys_locked(sys_locked), .ref_locked(ref_locked),
        .vmode(vmode), .status(mc_status), .status2(mc_status2)
    );

    // give the synthesizer PLL 50 ms to settle before the transmitters start
    reg [21:0] settle = 0;
    wire gt_rst = ~settle[21];
    always @(posedge clk50)
        if (!i2c_done) settle <= 0;
        else if (!settle[21]) settle <= settle + 1;

    // ---- keyboard, joysticks, RESTORE ------------------------------------------
    wire [63:0] kb_keys;                // I2C expander behind P7 (an original C64 keyboard)
    wire [63:0] bl_keys;                // the C64U keyboard on J8 (bling_keyboard, below)
    wire  [7:0] bl_last, bl_other;
    wire        bl_restore;
    wire [15:0] kb_status;
    wire  [9:0] x_text;                 // from vic_scaler (below)
    c64u_keyboard kb (.clk(clk50), .rst(~i2c_done), .sda_in(kb_sda_in),
                      .scl_low(kb_scl_low), .sda_low(kb_sda_low), .keys(kb_keys),
                      .status(kb_status), .pause(kb_pause | mc_kb_pause), .parked(kb_parked));
    // Into the C64 clock. The key bits change slowly (one column every 0.7 ms),
    // so bits of one scan arriving a clock apart do no harm.
    (* ASYNC_REG = "TRUE" *) reg [63:0] keys_s1, keys_s2;
    // line levels for register 10: bit 6 KBJOY_INT, 5:3 SDA, 2:0 SCL {3.3 V, HDMI, 1.8 V};
    // bit 13 the app owns the buses, bit 12 its scan_enable
    (* ASYNC_REG = "TRUE" *) reg [11:0] i2c_lv_s1, i2c_lv_s;
    always @(posedge sys_clk) begin
        i2c_lv_s1 <= {5'd0, KBJOY_INT, sda33_in, sdahd_in, sda18_in, scl33_in, sclhd_in, scl18_in};
        i2c_lv_s  <= i2c_lv_s1;
    end
    (* ASYNC_REG = "TRUE" *) reg [10:0] pins_s1, pins_s2;
    always @(posedge sys_clk) begin
        keys_s1 <= kb_keys | bl_keys;  keys_s2 <= keys_s1;
        pins_s1 <= ~{KBJOY_RESTORE, KBJOY_2_JOY, KBJOY_1_JOY};
        pins_s2 <= pins_s1;
    end
    // the app's own scans (KEYB_ROW, KEYB_JOY, ultimate_sys.vhd) in the CPU's clock
    (* ASYNC_REG = "TRUE" *) reg [9:0] joys_cpu_s1, joys_cpu_s2;
    always @(posedge cpu_clk) begin
        restore_cpu_s1 <= pins_s2[10] | bl_restore;
        restore_cpu_s2 <= restore_cpu_s1;
    end
    always @(posedge cpu_clk) begin
        keys_cpu_s1 <= keys_s2; keys_cpu_s2 <= keys_cpu_s1;
        joys_cpu_s1 <= pins_s2[9:0]; joys_cpu_s2 <= joys_cpu_s1;
    end

    // ---- audio ------------------------------------------------------------------
    // The host has no sound of its own: the samples are 0 (the menu has no machine), and the path stays: tone preset, master volume,
    // I2S to the codec and the speaker, the HDMI audio packets.
    wire        audio_sample_en;            // mclk, once per I2S frame (48 kHz)
    wire signed [23:0] audio_l = 24'sd0, audio_r = 24'sd0;    // mclk
    // T160: the master volume of every core, sat24(audio * master_vol / 128), before HDMI and I2S (trx_gain.v)
    wire signed [23:0] gain_l, gain_r;
    // T189: the tone preset (Flat / Bass boost / Treble boost) in front of it, 25 bit out: the gain's sat stays the only clip point (trx_tone.v)
    wire signed [24:0] tone_l, tone_r;
    trx_tone mtone (.clk(mclk), .frame_en(audio_sample_en), .sel(tone_sel), .in_l(audio_l), .in_r(audio_r), .out_l(tone_l), .out_r(tone_r));
    trx_gain mgain (.clk(mclk), .vol(master_vol), .in_l(tone_l), .in_r(tone_r), .out_l(gain_l), .out_r(gain_r));
    reg signed [23:0] snd_l, snd_r;
    always @(posedge mclk) begin
        snd_l <= gain_l;
        snd_r <= gain_r;
    end
    wire [3:0] pix_color;
    wire [9:0] pix_x;
    wire [8:0] pix_y;
    // ---- debug over JTAG (tools/trxdbg.py) -------------------------------------
    // 0x000000-0x3FFFFF below the registers read 0 (no C64 RAM, no TRX window since T284); 0x100000 + n: registers
    //   0 'TRX1', 1 x_text, 2 keyboard status {J8: other codes, last byte;
    //     P7 expander: nacks, rows}, 3/4 keys low/high,
    //   5 {DDR2 calibrated, synthesizers done, RESTORE, joystick 2, joystick 1},
    //   6 RISC-V console: bytes written so far,
    //   7 MDIO by hand: write bit 31 = take MDC/MDIO from the app, bit 0 MDC,
    //     bit 1 MDIO (1 = released); read bit 2 = MDIO pin,
    //   8 DDR2 window (16 MB units, bits 2:0);
    //   9 control: bit 2 RISC-V reset (held while set), the other bits read 0;
    //   10 I2C by hand (tools/i2cx.py), 11 {0};
    //   12 Ethernet frames received {CRC ok, all}, 13 {0, frames the MAC
    //   sent}, 14 {0, PHY carrier edges}, 15 {0};
    //   0x10 USB: read ULPI_CLOCK in kHz, write bit 0 inverts ULPI_RESET, bit 1
    //   lets the app's ULPI reset reach the PHY; 0x11 {DIR edges, ULPI_RESET,
    //   HUB_RESETn, those two bits} (usb_phy.v);
    //   0x20-0x2F read 0 (the drive, the serial bus and the partition control were the machine cores', T284);
    //   0x30 System Mode (T40, mode_ctl.v status), 0x31 its status2 (DRP
    //   check value, last switch in 20.48 us units), 0x32 the VIC as measured
    //   {lines per frame (9), dot4x clocks per line (12)}, 0x33 dot4x clocks
    //   per frame (sys_clk counts between two line-0 starts); 0x34 HDMI
    //   {gt_ready, pix_locked, scaler locked, 0, output frames in the last
    //   second (12), pixel clocks per frame / 256 (16)};
    //   0x40-0x47 RISC-V tap (rv_dbg.v, below), 0x50-0x52 DDR2 calibration,
    //   0x60/0x61 data cache (T133);
    //   (registers answer only at 0x100000-0x10006F, groups 0-6 of bits 7:4;
    //   the rest of 0x100000-0x100FFF reads 0)
    // 0x101000-0x1FFFFF reads 0 (the TRX window belonged to the machine cores, T284)
    // 0x200000-0x2FFFFF: RISC-V console ring, 4 KiB repeated (4 bytes per read,
    //   address bits 11:2, see con_ring.v)
    // 0x300000-0x3FFFFF: reads 0
    // 0x400000-0x7FFFFF: DDR2, 32-bit words, window + word address bits 21:0
    // 0x800000-0xFFFFFF: DDR2, 16-bit words, window + address bits 22:0
    wire [23:0] dbg_addr;
    wire [31:0] dbg_wdata;
    wire        dbg_re, dbg_we;
    reg  [31:0] dbg_reg;
    (* ASYNC_REG = "TRUE" *) reg [31:0] dc_data_s1, dc_data_s2;   // T133: cpu_clk -> sys_clk
    wire [255:0] rv_hold;                   // rv_dbg.v, below
    (* ASYNC_REG = "TRUE" *) reg [255:0] rv_hold_s1, rv_hold_s2;   // still between snapshots
    reg         dbg_is_reg, dbg_is_ddr, dbg_is_con, dbg_rvalid_fast;

    wire        bl_led_frame;                // bling_io's WS2812 output, gated onto BLING_LED below
    // T290 D4: the host's keyboard LED chain stays dark from its configuration until its application enables it (a write of 0xB1 to the last byte of the bling
    // board's window, IO 0x1010 09FF; any other value takes it away). The keyboard board announces itself once per power-on to the first light it sees; a host that
    // sent frames from the start took that announce from the stock firmware started after it (#285). cpu_clk, like bling_io.
    reg         bl_app_en = 1'b0;
    reg         bl_led_gated = 1'b0;
    always @(posedge cpu_clk) begin
        if (bl_we && bl_addr == 12'h9FF) bl_app_en <= (bl_wdata == 8'hB1);
        bl_led_gated <= bl_app_en & bl_led_frame;
    end
    // BLING_KEYB into sys_clk for bling_keyboard
    (* ASYNC_REG = "TRUE" *) reg [1:0] bk_s = 2'b11;
    always @(posedge sys_clk) bk_s <= {bk_s[0], BLING_KEYB};
    wire        bl_rx_tgl, bl_locked, bl_lock_off;
    (* ASYNC_REG = "TRUE" *) reg [1:0] bl_lock_off_s = 2'b00;
    always @(posedge sys_clk) bl_lock_off_s <= {bl_lock_off_s[0], bl_lock_off};
    bling_keyboard bkb (.clk(sys_clk), .v60(v60), .rx(bk_s[1]), .keys(bl_keys), .restore(bl_restore),
                        .last(bl_last), .other(bl_other),
                        .rx_tgl(bl_rx_tgl), .locked(bl_locked), .lock_off(bl_lock_off_s[1]));
    (* ASYNC_REG = "TRUE" *) reg [2:0] cled_s1, cled_s2;   // declared here: bling_io's lamp reads cled_s2[2] (the drive LED: no drive here, 0)
    bling_io bio (.clk(cpu_clk), .rst(cpu_rst), .we(bl_we), .addr(bl_addr), .wdata(bl_wdata),
                  .rdata(bl_rdata), .irq(bl_irq),
                  .rx_tgl(bl_rx_tgl), .rx_byte(bl_last), .locked(bl_locked), .lock_off(bl_lock_off),
                  .drive_act(cled_s2[2]), .hd_act(1'b0), .lamp_en(caseled_set && caseled_sel[3:0] == 4'd4),
                  .bling_led(bl_led_frame));
    assign BLING_LED = bl_led_gated;
    // T152 S8: the ESP32's GPIO0 (BOOT) and EN (DIS); z until the app arms esp_ctl at 0x10060910
    esp_ctl esp (.clk(cpu_clk), .rst(cpu_rst), .we(esp_we), .re(esp_re), .addr(esp_addr), .wdata(esp_wdata), .rdata(esp_rdata),
                 .boot_i(wifi_boot_u), .enable_i(wifi_enable_u), .boot_o(esp_boot_o), .dis_o(esp_dis_o), .oe(esp_oe));
    // T239.4.2 P3: the true random generator at 0x10060920 (ring oscillators and the SP 800-90B health tests; placement in trng.xdc)
    trng trng (.clk(cpu_clk), .rst(cpu_rst), .re(trng_re), .addr(trng_addr), .rdata(trng_rdata));
    // T195: the board's buttons; the debounce counts ultimate_sys's 1 ms tick
    ui_buttons ubtn (.clk(cpu_clk), .tick_1ms(tick_1ms), .pin_n(UI_BUTTON), .btn(ui_btn));
    assign WIFI_BOOT = esp_oe ? esp_boot_o : 1'bz;
    assign WIFI_DIS  = esp_oe ? esp_dis_o  : 1'bz;
    assign LED_DATA  = 1'b0;            // case LED strip: out (OPT-bling), idle level
    assign LED_CLOCK = 1'b0;
    wire [31:0] hdmi_meas_s;              // T40: HDMI as measured (below, LEDs section)
    // T40: mode_ctl's status (clk50, static between switches) and the VIC's
    // frame as it runs: raster lines, dot4x clocks per line and per frame
    reg  [31:0] mc_status_s, mc_status2_s;
    reg  [8:0]  vm_lines = 9'd0, vm_py_d = 9'd0;
    reg  [11:0] vm_line_clk = 12'd0, vm_lc = 12'd0;
    reg  [19:0] vm_frame_clk = 20'd0, vm_fc = 20'd0;
    reg  [9:0]  vm_px_d = 10'd0;
    always @(posedge sys_clk) begin
        mc_status_s  <= mc_status;
        mc_status2_s <= mc_status2;
        vm_py_d <= pix_y;
        vm_px_d <= pix_x;
        vm_lc <= vm_lc + 12'd1;
        vm_fc <= vm_fc + 20'd1;
        if (pix_x == 10'd0 && vm_px_d != 10'd0) begin vm_line_clk <= vm_lc; vm_lc <= 12'd1; end
        if (pix_y == 9'd0 && vm_py_d != 9'd0) begin
            vm_lines <= vm_py_d + 9'd1; vm_frame_clk <= vm_fc; vm_fc <= 20'd1;
        end
    end
    reg  [2:0]  ddr_window = 3'd0;
    wire        dbg_ddr_sel = dbg_addr[23] | dbg_addr[22];
    (* ASYNC_REG = "TRUE" *) reg [1:0] calib_s;
    always @(posedge sys_clk) begin
        calib_s <= {calib_s[0], ddr_calib};
        dbg_rvalid_fast <= dbg_re && !dbg_ddr_sel;
        if (dbg_re || dbg_we) begin
            dbg_is_reg <= dbg_addr[23:12] == 12'h100;
            dbg_is_con <= dbg_addr[23:20] == 4'h2;
            dbg_is_ddr <= dbg_ddr_sel;
        end
        if (dbg_we && dbg_addr == 24'h100008) ddr_window <= dbg_wdata[2:0];
        if (dbg_we && dbg_addr == 24'h100009) rv_reset_hold <= dbg_wdata[2];
        if (dbg_we && dbg_addr == 24'h10000A) i2c_ovr <= dbg_wdata;
        if (dbg_we && dbg_addr == 24'h100007) mdio_ovr <= dbg_wdata;
        if (dbg_we && dbg_addr == 24'h100010) usb_ctl <= dbg_wdata[1:0];
        // DDR2 accesses from the debug port, queued for the DDR2 arbiter
        if ((dbg_re || dbg_we) && dbg_ddr_sel) begin
            jtag_ddr_pending <= 1'b1;
            jtag_ddr_wide    <= !dbg_addr[23];
            jtag_ddr_addr    <= dbg_addr[23] ? {ddr_window, dbg_addr[22:0]}
                                             : {ddr_window, dbg_addr[21:0], 1'b0};
            jtag_ddr_we      <= dbg_we;
            jtag_ddr_wdata   <= dbg_wdata;
        end else if (ddr_req)
            jtag_ddr_pending <= 1'b0;
        case (dbg_addr[3:0])
            4'd0: dbg_reg <= 32'h54525831;
            4'd1: dbg_reg <= {22'd0, x_text};
            4'd2: dbg_reg <= {bl_other, bl_last, kb_status};
            4'd3: dbg_reg <= keys_s2[31:0];
            4'd4: dbg_reg <= keys_s2[63:32];
            4'd5: dbg_reg <= {19'd0, calib_s[1], i2c_done, pins_s2};
            4'd6: dbg_reg <= con_count;
            4'd8: dbg_reg <= {29'd0, ddr_window};
            4'd7: dbg_reg <= {mdio_ovr[31], 28'd0, mdio_in, mdio_ovr[1:0]};  // MDIO by hand
            4'd9: dbg_reg <= {29'd0, rv_reset_hold, 2'd0};
            4'd10: dbg_reg <= {i2c_ovr[31], 17'd0, ai2c_own, ai2c_scan, i2c_lv_s[11:0]};
            4'd12: dbg_reg <= {cnt_rx_ok, cnt_rx};         // Ethernet frames received: CRC ok, all
            4'd13: dbg_reg <= {16'd0, cnt_tx};             // sent: MAC frames
            4'd14: dbg_reg <= {16'd0, cnt_crs};            // PHY carrier edges
            4'd15: dbg_reg <= 32'd0;
            default: dbg_reg <= 32'd0;
        endcase
        if (dbg_addr[7:4] == 4'h1)
            dbg_reg <= dbg_addr[0] ? {usb_dir_edges, 12'd0, ULPI_RESET, HUB_RESETn, usb_ctl} : usb_khz;
        if (dbg_addr[7:4] == 4'h2) dbg_reg <= 32'd0;
        if (dbg_addr[7:4] == 4'h3)
            case (dbg_addr[2:0])
                3'd0: dbg_reg <= mc_status_s;
                3'd1: dbg_reg <= mc_status2_s;
                3'd2: dbg_reg <= {11'd0, vm_lines, vm_line_clk};
                3'd3: dbg_reg <= {12'd0, vm_frame_clk};
                3'd4: dbg_reg <= hdmi_meas_s;
                default: dbg_reg <= 32'd0;
            endcase
        if (dbg_addr[7:4] == 4'h4) dbg_reg <= rv_hold_s2[dbg_addr[2:0] * 32 +: 32];
        // T133 data cache debug: 0x100060 control (r/w), 0x100061 the counter selected by ctl[15:12]
        if (dbg_addr[7:4] == 4'h6) dbg_reg <= dbg_addr[0] ? dc_data_s2 : {16'd0, dc_ctl};
        // DDR2 calibration (ddr2_ctrl.v): the id, then the result words; they are final
        // once CAL0 bit 29 (done) is set, no synchronizer in front (static from then on)
        if (dbg_addr[7:4] == 4'h5)
            case (dbg_addr[3:0])
                4'd0: dbg_reg <= 32'hDD2C0001;
                4'd1: dbg_reg <= ddr_cal[31:0];
                4'd2: dbg_reg <= ddr_cal[63:32];
                default: dbg_reg <= 32'd0;
            endcase
        if (dbg_addr[11:8] != 4'h0 || dbg_addr[7:4] > 4'h6) dbg_reg <= 32'd0;   // not ours
        if (dbg_we && dbg_addr == 24'h100060) dc_ctl <= {dbg_wdata[15:5], dc_ctl[4] ^ dbg_wdata[4], dbg_wdata[3:0]};
        dc_data_s1 <= dc_data; dc_data_s2 <= dc_data_s1;
    end
    // RISC-V tap (rv_dbg.v): a write to 0x100040 takes a snapshot, to 0x100041
    // clears the longest-stall record; the words are read at 0x100040-0x100047
    reg         rv_snap_tgl = 1'b0, rv_clr_tgl = 1'b0;
    always @(posedge sys_clk) begin
        rv_hold_s1 <= rv_hold; rv_hold_s2 <= rv_hold_s1;
        if (dbg_we && dbg_addr == 24'h100040) rv_snap_tgl <= ~rv_snap_tgl;
        if (dbg_we && dbg_addr == 24'h100041) rv_clr_tgl  <= ~rv_clr_tgl;
    end
    rv_dbg rvd (.clk(cpu_clk), .rst(cpu_rst), .tap(rv_tap), .snap_req(rv_snap_tgl),
                .clr_req(rv_clr_tgl), .hold(rv_hold));
`ifdef NO_JTAG_DBG
    // T79 (Alex, 2026-10-11: "behind a flag"): no JTAG debug master (TRX_FEATURES without jtag);
    // every debug register, the console read-out and the JTAG DDR2 port fall away with it
    assign dbg_addr = 24'd0;
    assign dbg_wdata = 32'd0;
    assign dbg_re = 1'b0;
    assign dbg_we = 1'b0;
`else
    jtag_dbg dbg (
        .clk(sys_clk), .addr(dbg_addr), .wdata(dbg_wdata), .re(dbg_re), .we(dbg_we),
        .rdata(dbg_is_ddr ? jtag_ddr_rdata : dbg_is_reg ? dbg_reg :
               dbg_is_con ? con_rdata : 32'd0),
        .rvalid(dbg_rvalid_fast || (dbg_is_ddr && jtag_ddr_done))
    );
`endif

    // the RISC-V console, read through the debug port
    con_ring con (
        .wclk(cpu_clk), .we(con_valid), .wdata(con_data),
        .rclk(sys_clk), .raddr(dbg_addr[11:2]), .rdata(con_rdata), .count(con_count)
    );

    // the System Mode in use, in sys_clk (hdmi_out's A/V port: the subcarrier)
    (* ASYNC_REG = "TRUE" *) reg [1:0] vmode_s1 = 2'd0, vmode_sys = 2'd0;
    always @(posedge sys_clk) begin
        vmode_s1  <= vmode;
        vmode_sys <= vmode_s1;
    end

    // the audio samples for HDMI: held in the mclk domain, a toggle per sample; taken over in the pixel clock by hdmi_out.v
    reg [47:0] snd_hold;
    reg        snd_tgl = 1'b0;
    always @(posedge mclk)
        if (audio_sample_en) begin
            snd_hold <= {snd_l, snd_r};
            snd_tgl  <= ~snd_tgl;
        end

    // ---- the menu's window of the machine (host_menu.v): identity block, pixel layer page, the raster ---------------------------
    host_menu menu (
        .cpu_clk(cpu_clk), .sys_clk(sys_clk),
        .cw_we(cw_we), .cw_re(cw_re), .cw_addr(cw_addr), .cw_wdata(cw_wdata), .cw_rdata(cw_rdata), .cw_ack(cw_ack), .cw_irq(cw_irq),
        .usr_access(usr_access),
        .px_we(px_we), .px_re(px_re), .px_rdata(px_rdata), .px_ev_vsync(px_ev_vsync), .px_ev_flip(px_ev_flip),
        .pix_color(pix_color), .pix_x(pix_x), .pix_y(pix_y)
    );

    // ---- HDMI: hdmi_out.v (T164 WP8, G1) holds the mode request, the synthesizer sequencer, mmcm_pix, the timing generator, the raster path
    // (vic_scaler on the timing's counters), the menu overlay, the pixel layer, the encoder, the TMDS bit repeater and the
    // GTPs. c64_type 0: the request is not held to the System Mode's family (no machine here).
    wire        gt_ready, video_locked_s;
    hdmi_out #(.SMOOTH(1)) hout (
        .clk50(clk50), .cpu_clk(cpu_clk), .sys_clk(sys_clk), .vmode_sys(vmode_sys),
        .cdce_rst(por_rst | ~clocks_ok), .gt_rst(gt_rst), .c64_type(1'b0), .fam_v60(mc_cdce_v60),
        .refclk_p(HDMI_REFCLK_P), .refclk_n(HDMI_REFCLK_N),
        .data_p(HDMI_DATA_P), .data_n(HDMI_DATA_N), .clk_p(HDMI_CLK_P), .clk_n(HDMI_CLK_N),
        .scl_low(scl_low), .sda_low(sda_low), .i2c_done(i2c_done),
        .ovl_we(ovl_we), .ovl_addr(ovl_addr), .ovl_wdata(ovl_wdata), .ovl_rdata(ovl_rdata), .ovl_own(ovl_own),
        .px_we(px_we), .px_re(px_re), .px_addr(cw_addr[11:0]), .px_wdata(cw_wdata), .pxl_rdata(px_rdata),
        .px_ev_vsync(px_ev_vsync), .px_ev_flip(px_ev_flip),
        .ui_clk(ui_clk), .ui_rst(ui_rst || !ddr_calib), .v_addr(v_addr), .v_cmd(v_cmd), .v_en(v_en),
        .v_rdy(v_rdy), .v_wdf_data(v_wdf_data), .v_wdf_mask(v_wdf_mask), .v_wdf_wren(v_wdf_wren),
        .v_rd_data(c_rd_data), .v_rd_data_valid(v_rd_valid), .v_urgent(v_urgent),
        .av_r(AVID_R), .av_g(AVID_G), .av_b(AVID_B), .av_syn_n(AVID_SYNCn), .av_fb(AVID_FB),
        .pix_color(pix_color), .pix_x(pix_x), .pix_y(pix_y), .v60(v60), .x_text(x_text),
        .snd_hold(snd_hold), .snd_tgl(snd_tgl),
        .gt_ready(gt_ready), .video_locked_s(video_locked_s), .hdmi_meas(hdmi_meas_s)
    );
    // T265 P4: the DAC takes the words on its CLK, the inverted sys_clk, half a clock after they change (the words are IOB flops in sys_clk)
    ODDR #(.DDR_CLK_EDGE("SAME_EDGE")) fwd_avid (.Q(AVID_CLK), .C(sys_clk), .CE(1'b1),
        .D1(1'b0), .D2(1'b1), .R(1'b0), .S(1'b0));

    // ---- analog audio: the samples to the codec over I2S -------------
    wire i2s_bclk, i2s_lrck, i2s_data, i2s_spk;
    i2s_out i2s (
        .mclk(mclk), .frame_en(audio_sample_en), .in_l(snd_l), .in_r(snd_r),
        .spk_en(speaker_en), .spk_gain(mix_spk),
        .bclk(i2s_bclk), .lrck(i2s_lrck), .sdata(i2s_data), .spk(i2s_spk)
    );

    ODDR #(.DDR_CLK_EDGE("SAME_EDGE")) fwd_mclk (.Q(AUDIO_MCLK), .C(mclk), .CE(1'b1),
        .D1(1'b1), .D2(1'b0), .R(1'b0), .S(1'b0));
    assign AUDIO_BCLK  = i2s_bclk;
    assign AUDIO_LRCLK = i2s_lrck;
    assign AUDIO_SDI   = i2s_data;
    assign SPEAKER_DATA = i2s_spk;

    // ---- optical S/PDIF in the audio jack (T385 D9-D14): the words HDMI and the codec get, always on; muted = zeros, the stream goes on
    spdif_out spdif (.mclk(mclk), .rst(mclk_rst), .in_l(snd_l), .in_r(snd_r), .spdif(AUDIO_SPDIF));

    // ---- LEDs ------------------------------------------------------------------
    reg [25:0] blink = 0;
    always @(posedge clk50) blink <= blink + 1;
    assign LED_BOARDn = 1'b0;               // off: active high despite the name (green, on the FPGA module)
    // case LEDs: no drive, no IRQ source; the selector's default for LED 2 is "transmitters running and the picture up"
    always @(posedge cpu_clk) begin
        cled_s1 <= {1'b0, gt_ready & video_locked_s, 1'b0};
        cled_s2 <= cled_s1;
    end
    wire led1n, led2n, led3n;
    case_leds cled (.clk(cpu_clk), .sel(caseled_sel), .sel_set(caseled_set),
                    .host(caseled_host), .hd_act(1'b0), .lamp(1'b0),
                    .def1(cled_s2[0]), .def2(cled_s2[1]),
                    .a_pwr(1'b1), .b_pwr(1'b0), .a_act(cled_s2[2]), .b_act(1'b0),
                    .usb_act(busy_usb), .any_act(busy_any | cled_s2[2]), .irq_line(1'b0),
                    .led1n(led1n), .led2n(led2n), .led3n(led3n));
    // The case LED pins are active high despite their names (Gideon's XDC):
    // boundary scan of his design shows H19/H17 high with the selector On and
    // low with Off (1541ultimate-tools pinmap notes, 2026-09-30).
    assign LED_CASE1n = !led1n;
    assign LED_CASE2n = !led2n;
    assign LED_CASE3n = !led3n;       // G17: what it lights and at which level is not measured (T385 D7)

endmodule

// Asynchronous assert, synchronous release.
module rst_sync (
    input  wire clk,
    input  wire arst,
    output wire rst
);
    (* ASYNC_REG = "TRUE" *) reg [2:0] rst_sync = 3'b111;
    always @(posedge clk or posedge arst)
        if (arst) rst_sync <= 3'b111;
        else      rst_sync <= {rst_sync[1:0], 1'b0};
    assign rst = rst_sync[2];
endmodule
