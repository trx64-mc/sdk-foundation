--------------------------------------------------------------------------------
-- ultimate_sys: Gideon's RISC-V (rvlite) with what the U64-II "ultimate" app
-- needs to get through its boot (docs/ultimate-app-hw-spec.md, step A).
--
--   - rvlite_wrapper, ITU (timers, IRQs, capabilities, console UART) and
--     u2p_io from vendor/gideon, unchanged.
--   - The memory bus leaves this entity flattened (Verilog cannot take VHDL
--     records); top.v bridges it onto the DDR2 controller (cpu_mem_bridge.v).
--   - Everything else the app touches is a stub (spec 4.7, 4.9, 6.1): register
--     pages that read back what was written, with the constants the boot polls
--     on. Every IO access is acked; what is not mapped reads 0 (spec 3b).
--   - Every byte written to the console UART also comes out on con_valid /
--     con_data, so the boot log can be read over JTAG.
--   - Step B: Gideon's RMII MAC (ethernet_interface) at 0x10060800, its DMA
--     next to the CPU on one memory bus (priority arbiter, the MAC first);
--     MDIO bit-banged through u2p_io. The byte streams go out to top.v, which
--     puts the RMII transceiver next to them.
--   - The registers of the machine cores (C64 control, cartridge, DMA window, ROM apertures, SID, drive and GCR windows) are not in
--     this host (T284): their regions read 0 and are acknowledged at once, as every region the host does not map.
--   - The WiFi DMA UART (uart_dma) at 0x10060900 on the ESP32's UART: the
--     app's link to the control module (identify, power, the rocker's
--     Menu/Reset/Freeze events). Its boot/enable/route outputs go nowhere:
--     the ESP32 runs the board's power and is never reset or rerouted.
--   - LEDs and the keyboard board's bytes, 0x10100600-0x101009FF, are in
--     bling_io.v (top.v; the app's LED registers read 0, OPT-bling); U64_CASELED_SELECT and the ITU busy bits go out
--     for case_leds.v.
--   - The app's I2C master (0x10100700) is a byte register port to top.v
--     (app_i2c.v), which shares the buses with our own I2C logic.
--   - USB: Gideon's usb_host_nano at 0x10080000 in the PHY's 60 MHz clock, its
--     DMA on the memory bus after the WiFi UART's; ULPI pins in usb_phy.v.
--   - Our IO block 0x101A0000-0x101AFFFF (host_menu.v in top.v; ID, interrupt, the pixel layer's page) and Gideon's GMod2
--     EEPROM window at 0x1004C000 (CAPAB_EEPROM), one port (cw_*) with addr b16 = the EEPROM window; its interrupt is ITU high
--     interrupt 2 (drive B's in ultimate_logic_32; we have no drive B).
--   - The UCI (T28) is not here: the old window 0x10044000-0x10045FFF acks with 0. The ITU word g_capabilities is unchanged.
--------------------------------------------------------------------------------
library ieee;
use ieee.std_logic_1164.all;
use ieee.numeric_std.all;

library work;
use work.mem_bus_pkg.all;
use work.io_bus_pkg.all;

entity ultimate_sys is
generic (
    -- spec 5: ULTIMATE64, type 2 (XC7A50T), CARTRIDGE, HARDWARE_IEC, DRIVE_1541_1,
    -- ETH_RMII, USB_HOST2, EEPROM (GMod2), COMMAND_INTF (the UCI)
    g_capabilities  : std_logic_vector(31 downto 0) := X"25C40222";
    -- T164 console flat builds (NO_NET in top.v): 0 leaves out the Ethernet interface; its I/O region (0x060800..) still acks with zeros
    -- so a read never hangs the RISC-V, its DMA port and interrupts are idle. The WiFi UART stays (it carries the ESP32 button events)
    g_net           : integer := 1;
    -- the clock in MHz (a multiple of 4) and the board's type, which the application reads (itu.vhd, board_info.h)
    g_clock_mhz     : integer := 100;
    g_board_type    : std_logic_vector(7 downto 0) := X"00" );
port (
    clock           : in  std_logic;            -- 100 MHz: the app's timers assume it
    reset           : in  std_logic;

    mem_request     : out std_logic;
    mem_tag         : out std_logic_vector(7 downto 0);
    mem_read_writen : out std_logic;
    mem_address     : out std_logic_vector(25 downto 0);
    mem_byte_en     : out std_logic_vector(3 downto 0);
    mem_wdata       : out std_logic_vector(31 downto 0);
    mem_rdata       : in  std_logic_vector(31 downto 0);
    mem_rack        : in  std_logic;
    mem_rack_tag    : in  std_logic_vector(7 downto 0);
    mem_dack_tag    : in  std_logic_vector(7 downto 0);

    ddr_ready       : in  std_logic;            -- DDR2 controller calibrated (synchronized)

    uart_txd        : out std_logic;
    uart_rxd        : in  std_logic;

    con_valid       : out std_logic;            -- a byte went to the console UART
    con_data        : out std_logic_vector(7 downto 0);

    -- Ethernet: frames as byte streams in the 50 MHz RMII clock (the
    -- transceiver is in top.v), MDIO bit-banged
    eth_clock       : in  std_logic;
    eth_reset       : in  std_logic;            -- sync to eth_clock
    eth_tx_data     : out std_logic_vector(7 downto 0);
    eth_tx_eof      : out std_logic;
    eth_tx_valid    : out std_logic;
    eth_tx_ready    : in  std_logic;
    eth_rx_data     : in  std_logic_vector(7 downto 0);
    eth_rx_sof      : in  std_logic;
    eth_rx_eof      : in  std_logic;
    eth_rx_valid    : in  std_logic;
    mdc             : out std_logic;
    mdio_i          : in  std_logic;
    mdio_o          : out std_logic;            -- 0 = pull low, 1 = release

    -- ESP32 UART (5 Mbit/s, RTS/CTS active low)
    wifi_txd        : out std_logic;
    wifi_rxd        : in  std_logic;
    wifi_rts        : out std_logic;
    wifi_cts        : in  std_logic;

    -- SD card (SPI mode) and the configuration flash (its SCK is CCLK, through
    -- STARTUPE2 in top.v); writes pass i_flash_gate (flash_gate.vhd)
    sd_ssn          : out std_logic;
    sd_clk          : out std_logic;
    sd_mosi         : out std_logic;
    sd_miso         : in  std_logic;
    sd_detectn      : in  std_logic;            -- synchronized
    flash_csn       : out std_logic;
    flash_sck       : out std_logic;
    flash_mosi      : out std_logic;
    flash_miso      : in  std_logic;

    -- the key matrix, bit col*8 + row = key down (synchronized), for the
    -- menu's own scan through KEYB_COL/KEYB_ROW; the physical joysticks (port 2 in
    -- 9:5, port 1 in 4:0; up, down, left, right, fire; 1 = pressed, synchronized)
    -- for KEYB_JOY
    keys            : in  std_logic_vector(63 downto 0);
    joys            : in  std_logic_vector(9 downto 0);
    -- T62 G04: RESTORE pressed (1), in this clock; U64_RESTORE_REG (0x10100402) reads it
    restore_pin     : in  std_logic := '0';

    -- HDMI: hot plug detect (pin, not synchronized) and the DDC enable the app
    -- sets around its EDID read (U64_HDMI_REG)
    hdmi_hpd        : in  std_logic;
    hdmi_ddc_en     : out std_logic;

    -- C64_VIDEOFORMAT (0x10180001, T40): the app's mode_bits | RGB; reset PAL. The one machine register the host keeps: it is the
    -- input of the System Mode (mode_ctl.v)
    video_fmt       : out std_logic_vector(7 downto 0);

    -- the app's I2C master 0x10100700-0F (app_i2c.v in top.v); read data the
    -- clock after i2c_re
    i2c_we          : out std_logic;
    i2c_re          : out std_logic;
    i2c_addr        : out std_logic_vector(3 downto 0);
    i2c_wdata       : out std_logic_vector(7 downto 0);
    i2c_rdata       : in  std_logic_vector(7 downto 0);

    -- ESP32 boot control 0x10060910-1F (esp_ctl.v in top.v, T152 S8); read data the clock after esp_re.
    -- wifi_boot / wifi_enable are uart_dma's flow control bits 4 / 5 (the app's ModuleCtrl)
    wifi_boot       : out std_logic;
    wifi_enable     : out std_logic;
    esp_we          : out std_logic;
    -- T195: the board's buttons UI_BUTTON[2:0], debounced (ui_buttons.v in top.v), high = pressed: left, middle = Menu, right = Reset
    ui_btn          : in  std_logic_vector(2 downto 0) := "000";
    esp_re          : out std_logic;
    esp_addr        : out std_logic_vector(3 downto 0);
    esp_wdata       : out std_logic_vector(7 downto 0);
    esp_rdata       : in  std_logic_vector(7 downto 0) := X"00";
    -- T239.4.2 P3: the true random generator 0x10060920-2F (trng.v in top.v), read only; read data the clock after trng_re.
    -- A design without it leaves trng_rdata at 0: the ID byte reads 0 there.
    trng_re         : out std_logic;
    trng_addr       : out std_logic_vector(3 downto 0);
    trng_rdata      : in  std_logic_vector(7 downto 0) := X"00";

    -- overlay 0x10140000-0x10147FFF (overlay.v): registers, screen and colour
    -- RAM, HDMI palette; read data one clock after the address
    ovl_we          : out std_logic;
    ovl_addr        : out std_logic_vector(14 downto 0);
    ovl_wdata       : out std_logic_vector(7 downto 0);
    ovl_rdata       : in  std_logic_vector(7 downto 0);

    -- 0x10100600-0x101009FF (bling_io.v): read data one clock after the
    -- address; bl_irq is ITU high interrupt 4
    bl_we           : out std_logic;
    bl_addr         : out std_logic_vector(11 downto 0);
    bl_wdata        : out std_logic_vector(7 downto 0);
    bl_rdata        : in  std_logic_vector(7 downto 0);
    bl_irq          : in  std_logic;
    -- our IO block 0x101A0000-0x101AFFFF and the EEPROM window
    -- 0x1004C000-0x1004CFFF (cw_addr b16 = 1), host_menu.v: read data with
    -- cw_ack (one clock after the address); cw_irq is ITU high interrupt 2
    cw_we           : out std_logic;
    cw_re           : out std_logic;
    cw_addr         : out std_logic_vector(16 downto 0);
    cw_wdata        : out std_logic_vector(7 downto 0);
    cw_rdata        : in  std_logic_vector(7 downto 0);
    cw_ack          : in  std_logic;
    cw_irq          : in  std_logic;
    -- case LEDs: U64_CASELED_SELECT once the app has written it, ITU busy
    caseled_sel     : out std_logic_vector(7 downto 0);
    caseled_set     : out std_logic;
    caseled_host    : out std_logic_vector(23 downto 0);  -- T385 D3: LED 1..3 as the host's settings choose (0x10100410..12)
    busy_any        : out std_logic;            -- USB, SD or printer busy
    busy_usb        : out std_logic;
    -- built-in speaker as the app sets it (U2PIO_SPEAKER_EN: b0 on, b4:1 volume)
    speaker_en      : out std_logic;
    -- the speaker mixer (U64_SPEAKER_MIXER 0x10100540, write only: per source a right and a left gain, 0x80 = 0 dB), the loudest of the four
    mix_spk         : out std_logic_vector(7 downto 0);
    speaker_vol     : out std_logic_vector(3 downto 0);
    -- T160 master volume (0x10100550, byte, write only): the gain on the audio in top.v (trx_gain.v), 0x80 = unity (reset value), 0 silent,
    -- 0xFF +6 dB.
    master_vol      : out std_logic_vector(7 downto 0);
    -- T189 tone preset (0x10100551, byte, write only): 0 Flat (reset value), 1 Bass boost, 2 Treble boost,
    -- anything else Flat; the filter in front of the gain (trx_tone.v).
    tone_sel        : out std_logic_vector(7 downto 0);

    -- USB: ULPI in the PHY's clock (pins in usb_phy.v), PHY and hub resets
    ulpi_clock      : in  std_logic;
    ulpi_nxt        : in  std_logic;
    ulpi_dir        : in  std_logic;
    ulpi_stp        : out std_logic;
    ulpi_data_i     : in  std_logic_vector(7 downto 0);
    ulpi_data_o     : out std_logic_vector(7 downto 0);
    ulpi_data_t     : out std_logic;            -- 1 = drive the data lines
    ulpi_reset_req  : out std_logic;            -- U2PIO_ULPI_RESET b0, or reset
    hub_reset_n     : out std_logic;           -- U2PIO_HUB_RESET

    -- the RISC-V's own state for rv_dbg.v: PC of the execute stage's last
    -- instruction, the CPU's bus state (see the packing at the assignment)
    rv_tap          : out std_logic_vector(127 downto 0);
    -- the 1 ms tick (ui_buttons.v)
    tick_1kHz_o     : out std_logic;
    -- the ICAP port (0x10060610..), cpu_clk: icap_data is valid with the one-clock pulse icap_we
    -- (a 32-bit word of the command stream, first byte in bits 31:24, bits not swapped; top.v swaps). The host uses it for IPROG.
    icap_we         : out std_logic;
    icap_data       : out std_logic_vector(31 downto 0);
    -- T133: toggles for every DDR2 write into the CPU's cacheable window that is not on the CPU's bus (top.v, mig_arb)
    dc_ext_tgl      : in  std_logic := '0';
    dc_ctl          : in  std_logic_vector(15 downto 0) := X"0007";   -- T133 debug control (top.v, JTAG 0x100060)
    dc_data         : out std_logic_vector(31 downto 0);
    -- T133: the 128-bit word of the CPU's last DDR2 read and its line address (top.v, cpu_mem_bridge): the caches fill whole lines from it
    dc_line         : in  std_logic_vector(127 downto 0) := (others => '0');
    dc_line_adr     : in  std_logic_vector(21 downto 0) := (others => '0') );
end entity;

architecture rtl of ultimate_sys is
    signal mem_req      : t_mem_req_32;     -- to cpu_mem_bridge (after the arbiter)
    signal mem_resp     : t_mem_resp_32;
    signal cpu_mem_req  : t_mem_req_32;
    signal cpu_mem_resp : t_mem_resp_32;
    signal eth_mem_req  : t_mem_req_32;
    signal eth_mem_resp : t_mem_resp_32;
    signal eth_req      : t_io_req;
    signal eth_resp     : t_io_resp;
    signal eth_irq_rx   : std_logic;
    signal eth_irq_tx   : std_logic;
    signal wifi_mem_req : t_mem_req_32;
    signal wifi_mem_resp: t_mem_resp_32;
    signal wifi_req     : t_io_req;
    signal wifi_resp    : t_io_resp;
    signal wifi_irq     : std_logic;
    signal sd_mem_req   : t_mem_req_32;
    signal sd_mem_resp  : t_mem_resp_32;
    signal usb_mem_req  : t_mem_req_32;
    signal usb_mem_resp : t_mem_resp_32;
    signal usb_req      : t_io_req;
    signal usb_resp     : t_io_resp;
    signal usb_irq      : std_logic;
    signal uci_req      : t_io_req;
    signal uci_resp     : t_io_resp;
    signal ulpi_rst_req : std_logic;
    signal ulpi_reset   : std_logic;            -- ulpi_rst_req in ulpi_clock
    signal sd_req       : t_io_req;
    signal sd_resp      : t_io_resp;
    signal flash_req    : t_io_req;
    signal flash_resp   : t_io_resp;
    signal gate_req     : t_io_req;             -- flash_gate -> i_flash
    signal gate_resp    : t_io_resp;
    signal flash_busy   : std_logic;
    signal flash_ssn    : std_logic;
    type t_gains is array (0 to 3) of unsigned(7 downto 0);
    signal spk_gain     : t_gains := (others => X"00");
    signal master_vol_i : std_logic_vector(7 downto 0) := X"80";   -- T160, unity until the app writes it
    signal tone_sel_i   : std_logic_vector(7 downto 0) := X"00";   -- T189, Flat until the app writes it
    signal keyb_col     : std_logic_vector(7 downto 0) := X"FF";  -- KEYB_COL, low = column selected
    signal keyb_joy_sel : std_logic := '0';                       -- KEYB_JOY b0: the port the line reads (0 port 2, 1 port 1)
    signal wifi_event   : std_logic_vector(7 downto 0);
    signal wifi_event_valid : std_logic;
    signal btn_menu     : unsigned(7 downto 0) := (others => '0');   -- ms left to hold
    signal btn_freeze   : unsigned(7 downto 0) := (others => '0');
    signal buttons      : std_logic_vector(2 downto 0);
    signal keyb_row     : std_logic_vector(7 downto 0);
    signal irq_high     : std_logic_vector(7 downto 0);
    signal irq_in       : std_logic_vector(7 downto 2);
    signal io_req       : t_io_req;
    signal io_resp      : t_io_resp;
    signal irq          : std_logic;

    signal tick_16MHz   : std_logic;
    signal tick_4MHz    : std_logic;
    signal tick_1MHz    : std_logic;
    signal tick_1kHz    : std_logic;

    signal itu_req      : t_io_req;
    signal itu_resp     : t_io_resp;
    signal u2p_req      : t_io_req;
    signal u2p_resp     : t_io_resp;

    type t_region is (r_none, r_itu, r_page, r_u2p, r_mig, r_ovl, r_eth, r_wifi,
                      r_sd, r_flash, r_bl, r_i2c, r_esp, r_usb, r_cw, r_uci, r_icap,
                      r_trng);
    signal region       : t_region;
    signal region_r     : t_region := r_none;
    -- ICAP loader (IPROG): byte assembler, enable, word counter
    signal icap_sh      : std_logic_vector(31 downto 0) := (others => '0');
    signal icap_n       : unsigned(1 downto 0) := (others => '0');
    signal icap_en      : std_logic := '0';
    signal icap_cnt     : unsigned(31 downto 0) := (others => '0');
    signal cw_win       : std_logic;
    signal page         : unsigned(2 downto 0);  -- which 256-byte register page
    signal page_r       : unsigned(2 downto 0) := "000";
    signal offset_r     : unsigned(13 downto 0) := (others => '0');
    signal ack_r        : std_logic := '0';
    signal dbg_reg_i    : std_logic_vector(7 downto 0) := X"00";

    -- register pages (read back what was written, but for the constants below): 0 0x10040000, 1 MATRIX_KEYB 0x10100300,
    -- 2 board IO 0x10100400, 3 core config 0x10180000, 4 PLD 0x10181000, 5 debug 0x10181800
    type t_bytes is array(natural range <>) of std_logic_vector(7 downto 0);
    signal pages        : t_bytes(0 to 2047) := (others => X"00");
    signal page_rdata   : std_logic_vector(7 downto 0);

    signal page_data    : std_logic_vector(7 downto 0);
    signal fixed_data   : std_logic_vector(7 downto 0);

    signal video_fmt_i  : std_logic_vector(7 downto 0) := X"00";
    signal stream_ena_i : std_logic_vector(7 downto 0) := X"00";
    signal hpd_s        : std_logic_vector(1 downto 0) := "00";
    signal hpd_waslow   : std_logic := '1';
    signal ddc_en_i     : std_logic := '0';
    signal caseled_sel_i: std_logic_vector(7 downto 0) := X"00";
    signal caseled_set_i: std_logic := '0';
    signal caseled_host_i: std_logic_vector(23 downto 0) := (others => '0');
    signal busy_usb_i   : std_logic := '0';
    signal rv_pc        : std_logic_vector(31 downto 0);
    signal dc_snoop_valid : std_logic;
    signal dc_snoop_addr  : std_logic_vector(25 downto 0);
    signal dc_stat      : std_logic_vector(23 downto 0);
    signal rv_io_busy   : std_logic;
begin
    -- [31:0] PC, [32] CPU waits on an I/O access, [33] memory request pending,
    -- [34] it reads, [35] IRQ line, [43:36] tag, [69:44] memory address,
    -- [93:70] I/O address, [94] it writes, [127:104] data cache counters (T133)
    rv_tap(31 downto 0)   <= rv_pc;
    rv_tap(32)            <= rv_io_busy;
    rv_tap(33)            <= cpu_mem_req.request;
    rv_tap(34)            <= cpu_mem_req.read_writen;
    rv_tap(35)            <= irq;
    rv_tap(43 downto 36)  <= cpu_mem_req.tag;
    rv_tap(69 downto 44)  <= std_logic_vector(cpu_mem_req.address);
    rv_tap(93 downto 70)  <= std_logic_vector(io_req.address);
    rv_tap(94)            <= io_req.write;
    rv_tap(95)            <= '0';
    rv_tap(103 downto 96) <= (others => '0');
    rv_tap(127 downto 104) <= dc_stat;      -- T133: data cache hits [11:0] (upper bits of 20), misses [23:12]
    -- T133: a write by the MAC, WiFi or USB DMA reaches the data cache's snoop; the CPU's own tags do not
    dc_snoop_valid <= mem_req.request when mem_req.read_writen = '0' and mem_req.tag /= X"20" and mem_req.tag /= X"21" else '0';
    dc_snoop_addr  <= std_logic_vector(mem_req.address);
    i_cpu: entity work.rvlite_wrapper
    port map (
        clock    => clock,
        reset    => reset,
        irq_i    => irq,
        io_req   => io_req,
        io_resp  => io_resp,
        io_busy  => rv_io_busy,
        mem_req  => cpu_mem_req,
        mem_resp => cpu_mem_resp,
        dbg_pc   => rv_pc,
        dc_snoop_valid => dc_snoop_valid,
        dc_snoop_addr  => dc_snoop_addr,
        dc_ext_tgl     => dc_ext_tgl,
        dc_stat        => dc_stat,
        dc_ctl         => dc_ctl,
        dc_data        => dc_data,
        dc_line        => dc_line,
        dc_line_adr    => dc_line_adr );

    -- the MAC's DMA first, then the WiFi UART's, USB, the SD card port's stream engine (block sd-fast: one 32-bit access at a time, at most a
    -- word per 1.3 us at 25 MHz, so it cannot starve the CPU below it; with sd-slow the port is idle and synthesis removes it), the CPU; all see
    -- every response and pick theirs by tag. The engine's tag 0x18 (USB takes 0x14-0x17: it matches bits 7:2 only; Ethernet 0x12 0x13, WiFi 0x1E 0x1F)
    -- is not the CPU's (0x20, 0x21): the data cache snoops its writes
    i_mem_arb: entity work.mem_bus_arbiter_pri_32
    generic map (
        g_registered => false,
        g_ports      => 5 )
    port map (
        clock    => clock,
        reset    => reset,
        reqs(0)  => eth_mem_req,
        reqs(1)  => wifi_mem_req,
        reqs(2)  => usb_mem_req,
        reqs(3)  => sd_mem_req,
        reqs(4)  => cpu_mem_req,
        resps(0) => eth_mem_resp,
        resps(1) => wifi_mem_resp,
        resps(2) => usb_mem_resp,
        resps(3) => sd_mem_resp,
        resps(4) => cpu_mem_resp,
        req      => mem_req,
        resp     => mem_resp );

    -- tags and reset divisor as in ultimate_logic_32; the app sets 5 Mbit/s
    i_wifi: entity work.uart_dma
    generic map (
        g_rx_tag    => X"1F",
        g_tx_tag    => X"1E",
        g_events    => true,               -- the ESP32's button packets (below)
        g_divisor   => g_clock_mhz * 1_000_000 / 115_200 )
    port map (
        clock       => clock,
        reset       => reset,
        io_req      => wifi_req,
        io_resp     => wifi_resp,
        irq         => wifi_irq,
        event       => wifi_event,
        event_valid => wifi_event_valid,
        mem_req     => wifi_mem_req,
        mem_resp    => wifi_mem_resp,
        boot        => wifi_boot,
        enable      => wifi_enable,
        route       => open,
        txd         => wifi_txd,
        rxd         => wifi_rxd,
        rts         => wifi_rts,
        cts         => wifi_cts );

    -- ITU high interrupts as in ultimate_logic_32: 3 WiFi; 4 Bling RX; ours:
    -- 2 (drive B there) our IO block (level, cause register in host_menu.v)
    irq_high <= (2 => cw_irq, 3 => wifi_irq, 4 => bl_irq, others => '0');

    g_eth: if g_net /= 0 generate
        i_eth: entity work.ethernet_interface
        generic map (
            g_mem_tag    => X"12" )
        port map (
            sys_clock    => clock,
            sys_reset    => reset,
            io_req       => eth_req,
            io_resp      => eth_resp,
            io_irq_tx    => eth_irq_tx,
            io_irq_rx    => eth_irq_rx,
            mem_req      => eth_mem_req,
            mem_resp     => eth_mem_resp,
            eth_clock    => eth_clock,
            eth_reset    => eth_reset,
            eth_tx_data  => eth_tx_data,
            eth_tx_sof   => open,
            eth_tx_eof   => eth_tx_eof,
            eth_tx_valid => eth_tx_valid,
            eth_tx_ready => eth_tx_ready,
            eth_rx_data  => eth_rx_data,
            eth_rx_sof   => eth_rx_sof,
            eth_rx_eof   => eth_rx_eof,
            eth_rx_valid => eth_rx_valid );
    end generate;
    g_noeth: if g_net = 0 generate
        eth_mem_req    <= c_mem_req_32_init;
        eth_irq_tx     <= '0';
        eth_irq_rx     <= '0';
        eth_tx_data    <= (others => '0');
        eth_tx_eof     <= '0';
        eth_tx_valid   <= '0';
        process(clock)
        begin
            if rising_edge(clock) then
                eth_resp     <= c_io_resp_init;
                eth_resp.ack <= eth_req.read or eth_req.write;
            end if;
        end process;
    end generate;

    -- ITU interrupt inputs as in ultimate_logic_32: 2 USB, 5 RMII RX, 6 RMII TX
    irq_in <= (2 => usb_irq, 5 => eth_irq_rx, 6 => eth_irq_tx, others => '0');

    -- The UCI is not in the host. Its old I/O window
    -- 0x044000-0x045FFF acks with 0, so a read of it never hangs the RISC-V.
    process(clock)
    begin
        if rising_edge(clock) then
            uci_resp      <= c_io_resp_init;
            uci_resp.ack  <= uci_req.read or uci_req.write;
        end if;
    end process;

    -- USB as in ultimate_logic_32 (tags 0x14-0x17); the link sits in reset
    -- until the PHY clock runs and the app releases U2PIO_ULPI_RESET
    i_ulpi_reset: entity work.level_synchronizer
    generic map (
        g_reset_val => '1' )
    port map (
        clock       => ulpi_clock,
        input       => ulpi_rst_req,
        input_c     => ulpi_reset );

    i_usb: entity work.usb_host_nano
    generic map (
        g_big_endian => false,
        g_tag        => X"14",
        g_simulation => false )
    port map (
        clock        => ulpi_clock,
        reset        => ulpi_reset,
        ulpi_nxt     => ulpi_nxt,
        ulpi_dir     => ulpi_dir,
        ulpi_stp     => ulpi_stp,
        ulpi_data_i  => ulpi_data_i,
        ulpi_data_o  => ulpi_data_o,
        ulpi_data_t  => ulpi_data_t,
        debug_data   => open,
        debug_valid  => open,
        error_pulse  => open,
        sys_clock    => clock,
        sys_reset    => reset,
        sys_mem_req  => usb_mem_req,
        sys_mem_resp => usb_mem_resp,
        sys_io_req   => usb_req,
        sys_io_resp  => usb_resp,
        sys_irq      => usb_irq );
    ulpi_reset_req <= ulpi_rst_req;

    mem_request     <= mem_req.request;
    mem_tag         <= mem_req.tag;
    mem_read_writen <= mem_req.read_writen;
    mem_address     <= std_logic_vector(mem_req.address);
    mem_byte_en     <= mem_req.byte_en;
    mem_wdata       <= mem_req.data;
    mem_resp.data     <= mem_rdata;
    mem_resp.rack     <= mem_rack;
    mem_resp.rack_tag <= mem_rack_tag;
    mem_resp.dack_tag <= mem_dack_tag;

    -- clock * 4 / (MHz / 4) = 16 MHz; /4, /16, /16000 for the ITU
    i_ticks: entity work.fractional_div
    generic map (
        g_numerator   => 4,
        g_denominator => g_clock_mhz / 4 )
    port map (
        clock         => clock,
        tick          => tick_16MHz,
        tick_by_4     => tick_4MHz,
        tick_by_16    => tick_1MHz,
        one_16000     => tick_1kHz );

    -- generics as in ultimate_logic_32 (spec 4.1)
    i_itu: entity work.itu
    generic map (
        g_version       => X"25",
        g_capabilities  => g_capabilities,
        g_edge_init     => "10000101",
        g_edge_write    => false,
        g_board_type    => g_board_type,
        g_baudrate      => 115_200 )
    port map (
        clock       => clock,
        reset       => reset,
        io_req      => itu_req,
        io_resp     => itu_resp,
        irq_out     => irq,
        irq_in      => irq_in,
        irq_high    => irq_high,
        tick_4MHz   => tick_4MHz,
        tick_1us    => tick_1MHz,
        tick_1ms    => tick_1kHz,
        buttons     => buttons,
        busy_led    => busy_any,
        misc_io     => open,
        irq_flags   => open,
        uart_txd    => uart_txd,
        uart_rxd    => uart_rxd,
        uart_rts    => open,
        uart_cts    => '1' );

    -- BOARDREV 0x17 (reads 0xB8: an Elite board, not the 0x15 prototype that
    -- swaps the PLL I2C channels); MDC/MDIO go to the Ethernet PHY.
    i_u2p: entity work.u2p_io
    port map (
        clock       => clock,
        reset       => reset,
        io_req      => u2p_req,
        io_resp     => u2p_resp,
        mdc         => mdc,
        mdio_i      => mdio_i,
        mdio_o      => mdio_o,
        i2c_scl_i   => '1',
        i2c_sda_i   => '1',
        i2c_scl_o   => open,
        i2c_sda_o   => open,
        iec_o       => open,
        board_rev   => "10111",
        eth_irq_i   => '1',
        hub_reset_n => hub_reset_n,
        speaker_en  => speaker_en,
        ulpi_reset  => ulpi_rst_req,
        speaker_vol => speaker_vol,
        buffer_en   => open );

    -- ---- SD card and flash: the flash is Gideon's SPI block, as in his ultimate_logic_32; the SD card is sd_port, which is one of two blocks
    -- (sd-fast: the registers at 0x00-0x0F as Gideon's and a stream engine on the memory bus; sd-slow: Gideon's block alone). A core takes one of them.
    i_sd: entity work.sd_port
    port map (
        clock       => clock,
        reset       => reset,
        tick_ms     => tick_1kHz,
        io_req      => sd_req,
        io_resp     => sd_resp,
        mem_req     => sd_mem_req,
        mem_resp    => sd_mem_resp,
        SD_DETECTn  => sd_detectn,
        SD_WRPROTn  => '1',
        SPI_SSn     => sd_ssn,
        SPI_CLK     => sd_clk,
        SPI_MOSI    => sd_mosi,
        SPI_MISO    => sd_miso );

    i_flash: entity work.spi_peripheral_io
    generic map (
        g_fixed_rate => true,
        g_init_rate  => 1,                  -- 25 MHz SCK at 100 MHz
        g_crc        => false )
    port map (
        clock       => clock,
        reset       => reset,
        io_req      => gate_req,
        io_resp     => gate_resp,
        busy        => flash_busy,
        SPI_SSn     => flash_ssn,
        SPI_CLK     => flash_sck,
        SPI_MOSI    => flash_mosi,
        SPI_MISO    => flash_miso );

    -- T44: the write gate, the only master of i_flash, owns the CS pin.
    -- Out of M1 (Alex, 2026-10-04): g_low_limit 0 lets program/erase through
    -- at every address, as on Gideon's core (app updates, any flash layout incl.
    -- the 100T's). 4-byte opcodes stay blocked, and so do status-register writes except the
    -- one lock the host app sets before a large core (g_lock, T152 D9 / T164 S15).
    -- g_wren_pass true: WREN reaches the chip. docs/specs/T44-flash-write-gate.md
    i_flash_gate: entity work.flash_gate
    generic map (
        g_wren_pass => true,
        g_low_limit => 0,
        g_4byte     => false,
        g_lock      => true,
        g_cs_gap    => 10 )
    port map (
        clock       => clock,
        reset       => reset,
        cpu_req     => flash_req,
        cpu_resp    => flash_resp,
        spi_req     => gate_req,
        spi_resp    => gate_resp,
        spi_busy    => flash_busy,
        spi_ssn     => flash_ssn,
        flash_csn   => flash_csn );

    -- KEYB_ROW: a row line is low while a key on it sits in a selected column,
    -- as port B of CIA 1 reads with port A driving the columns
    process(keys, keyb_col)
        variable r : std_logic_vector(7 downto 0);
    begin
        r := X"FF";
        for c in 0 to 7 loop
            if keyb_col(c) = '0' then
                r := r and not keys(c*8 + 7 downto c*8);
            end if;
        end loop;
        keyb_row <= r;
    end process;

    -- The rocker reaches us from the ESP32 as one-byte packets on its UART
    -- (software/u64ctrl: EVENT_FREEZE 0x81, EVENT_MENU 0x82, EVENT_RESET 0x83);
    -- uart_dma hands them out here instead of to the app. Menu is held as
    -- ITU button 1 for 200 ms (the app looks for its rising edge), freeze as
    -- button 0 (bit 5; bit 7 is the right board button, the boot Lock); the reset event has
    -- no user without a machine. T195: the board buttons (ui_btn) join the same
    -- paths: left and middle = Menu (button 1, as long as held), right = button 2.
    process(clock)
    begin
        if rising_edge(clock) then
            if tick_1kHz = '1' then
                if btn_menu /= 0 then btn_menu <= btn_menu - 1; end if;
                if btn_freeze /= 0 then btn_freeze <= btn_freeze - 1; end if;
            end if;
            if wifi_event_valid = '1' then
                case wifi_event is
                when X"81" => btn_freeze <= to_unsigned(200, 8);
                when X"82" => btn_menu   <= to_unsigned(200, 8);
                when others => null;
                end case;
            end if;
        end if;
    end process;
    buttons(0) <= '1' when btn_freeze /= 0 else '0';
    buttons(1) <= '1' when btn_menu /= 0 or ui_btn(0) = '1' or ui_btn(1) = '1' else '0';
    buttons(2) <= ui_btn(2);

    -- ---- decode (io_req.address = CPU address - 0x10000000) ----------------
    process(io_req)
        variable a : unsigned(23 downto 0);
    begin
        a := io_req.address;
        region <= r_none;
        page   <= "000";
        if a(23 downto 16) = X"00" then
            region <= r_itu;
        elsif a(23 downto 8) = X"0400" then
            region <= r_page; page <= "000";
        elsif a(23 downto 12) = X"04C" or a(23 downto 16) = X"1A" or a(23 downto 8) = X"0480" then
            region <= r_cw;                                 -- GMod2 EEPROM, the identity block, the pixel layer's page (host_menu.v)
        elsif a(23 downto 13) = "00000100010" then         -- 0x044000-0x045FFF
            region <= r_uci;
        elsif a(23 downto 9) = "000001100000000" then       -- 0x060000-0x0601FF
            region <= r_sd;
        elsif a(23 downto 8) = X"0602" then                 -- 0x060200-0x0602FF
            region <= r_flash;
        elsif a(23 downto 8) = X"0606" then                 -- 0x060600-0x0606FF: ICAP (T79 loader)
            region <= r_icap;
        elsif a(23 downto 6) = "000001100000100000" then    -- 0x060800-0x06083F
            region <= r_eth;
        elsif a(23 downto 4) = X"06090" then                -- 0x060900-0x06090F
            region <= r_wifi;
        elsif a(23 downto 4) = X"06091" then                -- 0x060910-0x06091F: ESP32 boot control (esp_ctl.v)
            region <= r_esp;
        elsif a(23 downto 4) = X"06092" then                -- 0x060920-0x06092F: true random generator (trng.v)
            region <= r_trng;
        elsif a(23 downto 12) = X"080" then                 -- 0x080000-0x080FFF
            region <= r_usb;
        elsif a(23 downto 8) = X"1000" then
            region <= r_u2p;
        elsif a(23 downto 8) = X"1001" then
            region <= r_mig;
        elsif a(23 downto 8) = X"1006" or a(23 downto 9) = "000100000000100" then   -- 0x100800-0x1009FF
            region <= r_bl;
        elsif a(23 downto 4) = X"10070" then
            region <= r_i2c;
        elsif a(23 downto 8) = X"1003" then
            region <= r_page; page <= "001";
        elsif a(23 downto 8) = X"1004" then
            region <= r_page; page <= "010";
        elsif a(23 downto 15) = "000101000" then    -- 0x140000-0x147FFF
            region <= r_ovl;
        elsif a(23 downto 8) = X"1800" then
            region <= r_page; page <= "011";
        elsif a(23 downto 8) = X"1810" then
            region <= r_page; page <= "100";
        elsif a(23 downto 8) = X"1818" then
            region <= r_page; page <= "101";
        end if;
    end process;

    process(io_req, region)
    begin
        itu_req <= io_req;
        u2p_req <= io_req;
        eth_req <= io_req;
        if region /= r_eth then
            eth_req.read <= '0'; eth_req.write <= '0';
        end if;
        sd_req <= io_req;
        if region /= r_sd then
            sd_req.read <= '0'; sd_req.write <= '0';
        end if;
        flash_req <= io_req;
        if region /= r_flash then
            flash_req.read <= '0'; flash_req.write <= '0';
        end if;
        wifi_req <= io_req;
        if region /= r_wifi then
            wifi_req.read <= '0'; wifi_req.write <= '0';
        end if;
        usb_req <= io_req;
        if region /= r_usb then
            usb_req.read <= '0'; usb_req.write <= '0';
        end if;
        uci_req <= io_req;
        if region /= r_uci then
            uci_req.read <= '0'; uci_req.write <= '0';
        end if;
        if region /= r_itu then
            itu_req.read <= '0'; itu_req.write <= '0';
        end if;
        if region /= r_u2p then
            u2p_req.read <= '0'; u2p_req.write <= '0';
        end if;
    end process;

    ovl_we    <= io_req.write when region = r_ovl else '0';
    i2c_we    <= io_req.write when region = r_i2c else '0';
    i2c_re    <= io_req.read when region = r_i2c else '0';
    i2c_addr  <= std_logic_vector(io_req.address(3 downto 0));
    i2c_wdata <= io_req.data;
    esp_we    <= io_req.write when region = r_esp else '0';
    esp_re    <= io_req.read when region = r_esp else '0';
    esp_addr  <= std_logic_vector(io_req.address(3 downto 0));
    esp_wdata <= io_req.data;
    trng_re   <= io_req.read when region = r_trng else '0';
    trng_addr <= std_logic_vector(io_req.address(3 downto 0));
    ovl_addr  <= std_logic_vector(io_req.address(14 downto 0));
    ovl_wdata <= io_req.data;
    cw_we     <= io_req.write when region = r_cw else '0';
    cw_re     <= io_req.read when region = r_cw else '0';
    cw_win    <= '1' when io_req.address(23 downto 12) = X"04C" else '0';
    cw_addr   <= cw_win & std_logic_vector(io_req.address(15 downto 0));
    cw_wdata  <= io_req.data;

    bl_we     <= io_req.write when region = r_bl else '0';
    bl_addr   <= std_logic_vector(io_req.address(11 downto 0));
    bl_wdata  <= io_req.data;

    process(clock)
    begin
        if rising_edge(clock) then
            ack_r   <= '0';
            if io_req.read = '1' or io_req.write = '1' then
                region_r <= region;
                page_r   <= page;
                offset_r <= io_req.address(13 downto 0);
                if region /= r_cw and region /= r_uci then
                    ack_r <= '1';               -- host_menu.v (cw) and the UCI window ack themselves
                end if;
            end if;

            -- C64_VIDEOFORMAT: the System Mode's input. The other registers of the machine are only the page RAM's read-back.
            if io_req.write = '1' and region = r_page and page = "011" and
               io_req.address(7 downto 0) = X"01" then
                video_fmt_i <= io_req.data;
            end if;
            -- U64_HDMI_REG: 0x20 DDC on, 0x10 DDC off, 0x08 clears "HPD was low"
            hpd_s <= hpd_s(0) & hdmi_hpd;
            if hpd_s(1) = '0' then
                hpd_waslow <= '1';
            end if;
            if io_req.write = '1' and region = r_page and page = "010" and
               io_req.address(7 downto 0) = X"00" then
                if io_req.data(5) = '1' then
                    ddc_en_i <= '1';
                elsif io_req.data(4) = '1' then
                    ddc_en_i <= '0';
                end if;
                if io_req.data(3) = '1' and hpd_s(1) = '1' then
                    hpd_waslow <= '0';
                end if;
            end if;
            if io_req.write = '1' and region = r_page and page = "010" and
               io_req.address(7 downto 0) = X"0A" then
                keyb_col <= io_req.data;
            end if;
            if io_req.write = '1' and region = r_page and page = "010" and
               io_req.address(7 downto 0) = X"06" then
                keyb_joy_sel <= io_req.data(0);
            end if;
            if io_req.write = '1' and region = r_page and page = "010" and
               io_req.address(7 downto 0) = X"0E" then
                caseled_sel_i <= io_req.data;
                caseled_set_i <= '1';
            end if;
            if io_req.write = '1' and region = r_page and page = "010" and io_req.address(7 downto 0) = X"10" then
                caseled_host_i(7 downto 0) <= io_req.data;
            end if;
            if io_req.write = '1' and region = r_page and page = "010" and io_req.address(7 downto 0) = X"11" then
                caseled_host_i(15 downto 8) <= io_req.data;
            end if;
            if io_req.write = '1' and region = r_page and page = "010" and io_req.address(7 downto 0) = X"12" then
                caseled_host_i(23 downto 16) <= io_req.data;
            end if;
            -- ITU_USB_BUSY (ITU 0x24, the third block of its splitter)
            if io_req.write = '1' and region = r_itu and io_req.address(5 downto 0) = "100100" then
                busy_usb_i <= io_req.data(0);
            end if;
            -- register pages: write, and read every clock (the read data is
            -- used one clock after the request, with the ack)
            if io_req.write = '1' and region = r_page then
                pages(to_integer(page & io_req.address(7 downto 0))) <= io_req.data;
            end if;
            -- U64_DEBUG_REGISTER (page 101 offset 0) is its own byte, not in the page RAM
            if io_req.write = '1' and region = r_page and page = "101" and io_req.address(7 downto 0) = X"00" then
                dbg_reg_i <= io_req.data;
            end if;
            page_rdata <= pages(to_integer(page & io_req.address(7 downto 0)));

            if io_req.write = '1' and io_req.address(23 downto 8) = X"1005" then
                case io_req.address(7 downto 0) is
                when X"40" => spk_gain(0)  <= unsigned(io_req.data);
                when X"41" => spk_gain(1)  <= unsigned(io_req.data);
                when X"44" => spk_gain(2)  <= unsigned(io_req.data);
                when X"45" => spk_gain(3)  <= unsigned(io_req.data);
                when X"50" => master_vol_i <= io_req.data;
                when X"51" => tone_sel_i <= io_req.data;
                when others => null;
                end case;
            end if;

            con_valid <= '0';
            if io_req.write = '1' and region = r_itu and
               io_req.address(5 downto 4) = "01" and io_req.address(1 downto 0) = "00" then
                con_valid <= '1';
                con_data  <= io_req.data;
            end if;

            if reset = '1' then
                ack_r <= '0';
                stream_ena_i <= X"00";
                caseled_set_i <= '0';
                caseled_host_i <= (others => '0');
                busy_usb_i <= '0';
            end if;
        end if;
    end process;

    -- constants the boot polls on (spec 4.7, 6.1, ue2emu c64.rs / u64io.rs)
    process(page_r, offset_r, page_rdata, stream_ena_i, keyb_row, dbg_reg_i, restore_pin, hpd_waslow, hpd_s, keyb_joy_sel, joys)
        variable o : unsigned(7 downto 0);
    begin
        o := offset_r(7 downto 0);
        page_data <= page_rdata;
        case page_r is
        when "010" =>                       -- U64 board IO 0x10100400
            case o is
            when X"00" =>                   -- HDMI: HPD was low, HPD now
                page_data <= "0000" & hpd_waslow & hpd_s(1) & "00";
            when X"02" => page_data <= "0000000" & restore_pin;   -- RESTORE: 1 = safe mode (T62 G04)
            when X"06" =>                   -- KEYB_JOY: the selected port's line, low = pressed
                if keyb_joy_sel = '1' then
                    page_data <= "111" & not joys(4 downto 0);
                else
                    page_data <= "111" & not joys(9 downto 5);
                end if;
            when X"07" => page_data <= X"01";   -- BLACKBOARD
            when X"0B" => page_data <= keyb_row;    -- KEYB_ROW for the columns in KEYB_COL
            when X"0F" => page_data <= stream_ena_i;
            when others => null;
            end case;
        when "101" =>                       -- debug 0x10181800: U64_DEBUG_REGISTER
            if o = X"00" then
                page_data <= dbg_reg_i;
            end if;
        when "011" =>                       -- core config 0x10180000
            if o = X"10" then
                page_data <= X"01";         -- CORE_VERSION
            end if;
        when others => null;
        end case;
    end process;

    -- ICAP loader (IPROG). Gideon's Spartan offsets (+00 FPGA type, +04 pulse, +08 write: W25Q_Flash::reboot)
    -- stay inert; the loader lives at +10..+1B. Bytes are ignored while the enable (+14 bit 0) is 0.
    process(clock)
    begin
        if rising_edge(clock) then
            icap_we <= '0';
            if reset = '1' then
                icap_en  <= '0';
                icap_n   <= (others => '0');
            elsif io_req.write = '1' and region = r_icap then
                if io_req.address(7 downto 0) = X"10" and icap_en = '1' then
                    icap_sh <= icap_sh(23 downto 0) & io_req.data;
                    icap_n  <= icap_n + 1;
                    if icap_n = "11" then
                        icap_we  <= '1';
                        icap_cnt <= icap_cnt + 1;
                    end if;
                elsif io_req.address(7 downto 0) = X"14" then
                    icap_en <= io_req.data(0);
                    icap_n  <= (others => '0');
                    if io_req.data(0) = '1' and icap_en = '0' then
                        icap_cnt <= (others => '0');
                    end if;
                end if;
            end if;
        end if;
    end process;
    icap_data <= icap_sh;

    process(region_r, offset_r, page_data, ovl_rdata, ddr_ready, bl_rdata, i2c_rdata, esp_rdata, trng_rdata, cw_rdata,
            icap_en, icap_cnt)
    begin
        fixed_data <= X"00";
        case region_r is
        when r_icap =>                      -- +00 ID 0x7A, +14 status, +18..+1B word count (little endian)
            case to_integer(offset_r(7 downto 0)) is
            when 16#00# => fixed_data <= X"7A";
            when 16#14# => fixed_data <= "0000000" & icap_en;
            when 16#18# => fixed_data <= std_logic_vector(icap_cnt(7 downto 0));
            when 16#19# => fixed_data <= std_logic_vector(icap_cnt(15 downto 8));
            when 16#1A# => fixed_data <= std_logic_vector(icap_cnt(23 downto 16));
            when 16#1B# => fixed_data <= std_logic_vector(icap_cnt(31 downto 24));
            when others => null;
            end case;
        when r_page =>
            fixed_data <= page_data;
        when r_mig =>                       -- read by our boot ROM in place of the DDR2 PHY regs
            fixed_data <= "0000000" & ddr_ready;
        when r_ovl =>
            fixed_data <= ovl_rdata;
        when r_bl =>
            fixed_data <= bl_rdata;
        when r_cw =>
            fixed_data <= cw_rdata;
        when r_i2c =>
            fixed_data <= i2c_rdata;
        when r_esp =>
            fixed_data <= esp_rdata;
        when r_trng =>
            fixed_data <= trng_rdata;
        when others => null;
        end case;
    end process;

    process(region_r, itu_resp, u2p_resp, eth_resp, wifi_resp, sd_resp, flash_resp, usb_resp, ack_r,
            uci_resp,
            cw_ack,
            fixed_data)
    begin
        io_resp <= c_io_resp_init;
        case region_r is
        when r_itu => io_resp <= itu_resp;
        when r_u2p => io_resp <= u2p_resp;
        when r_eth => io_resp <= eth_resp;
        when r_wifi => io_resp <= wifi_resp;
        when r_sd => io_resp <= sd_resp;
        when r_flash => io_resp <= flash_resp;
        when r_usb => io_resp <= usb_resp;
        when r_uci => io_resp <= uci_resp;
        when r_cw =>
            io_resp.ack  <= cw_ack;
            io_resp.data <= fixed_data;
        when others =>
            io_resp.ack  <= ack_r;
            io_resp.data <= fixed_data;
        end case;
    end process;

    hdmi_ddc_en   <= ddc_en_i;
    tick_1kHz_o   <= tick_1kHz;
    caseled_sel   <= caseled_sel_i;
    caseled_set   <= caseled_set_i;
    caseled_host  <= caseled_host_i;
    busy_usb      <= busy_usb_i;
    video_fmt     <= video_fmt_i;
    master_vol <= master_vol_i;
    tone_sel <= tone_sel_i;
    mix_spk <= std_logic_vector(spk_gain(0)) when spk_gain(0) >= spk_gain(1) and spk_gain(0) >= spk_gain(2) and spk_gain(0) >= spk_gain(3) else
               std_logic_vector(spk_gain(1)) when spk_gain(1) >= spk_gain(2) and spk_gain(1) >= spk_gain(3) else
               std_logic_vector(spk_gain(2)) when spk_gain(2) >= spk_gain(3) else
               std_logic_vector(spk_gain(3));
end architecture;
