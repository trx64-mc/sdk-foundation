--------------------------------------------------------------------------------
-- c128_drive_l2: the C128's drive A (T170 D8). Copy of the entity c64u_drive_l2 of cores/c64u/gideon/c64u_l2.vhd (T103) with the fourth
-- serial line: iec_srq_i / iec_srq_o are Gideon's fast_clk_i / fast_clk_o of mm_drive (the 1571's burst clock, the drive CIA's CNT); the fast
-- serial data is on iec_data_o / iec_data_i as in the real drive. The c64u core keeps c64u_drive_l2 and its 1541/1581-only drive files;
-- this entity sits on the drive files of cores/c128/drive/ (the 1571 bundle back, 1541, 1571 or 1581 as the app's drive type register says).
--------------------------------------------------------------------------------
library ieee;
use ieee.std_logic_1164.all;
use ieee.numeric_std.all;

library work;
use work.io_bus_pkg.all;
use work.mem_bus_pkg.all;

entity c128_drive_l2 is
generic (
    g_cpu_tag       : std_logic_vector(7 downto 0);
    g_floppy_tag    : std_logic_vector(7 downto 0);
    g_disk_tag      : std_logic_vector(7 downto 0);
    g_audio_tag     : std_logic_vector(7 downto 0);
    g_audio_base    : std_logic_vector(27 downto 0);   -- (a Verilog layer 2 maps vectors, not unsigned)
    g_ram_base      : std_logic_vector(27 downto 0) );
port (
    clock           : in  std_logic;
    reset           : in  std_logic;
    tick_16MHz      : in  std_logic;
    tick_4MHz       : in  std_logic;
    tick_1kHz       : in  std_logic;

    -- the drive's 8 KB register window (address bits 12:0)
    io_read         : in  std_logic;
    io_write        : in  std_logic;
    io_addr         : in  std_logic_vector(23 downto 0);
    io_wdata        : in  std_logic_vector(7 downto 0);
    io_rdata        : out std_logic_vector(7 downto 0);
    io_ack          : out std_logic;
    io_nc           : out std_logic;
    io_irq          : out std_logic;                -- WD177x (1581), level

    -- DDR2 port (c64u_drive_mem), toggle handshake
    dp_req_tgl      : out std_logic;
    dp_addr         : out std_logic_vector(25 downto 0);
    dp_we           : out std_logic;
    dp_wdata        : out std_logic_vector(31 downto 0);
    dp_be           : out std_logic_vector(3 downto 0);
    dp_done_tgl     : in  std_logic;
    dp_rdata        : in  std_logic_vector(127 downto 0);

    -- the system bus after the arbiter (ultimate_sys mem_req/mem_resp), snooped for writes into the image
    snoop_tag       : in  std_logic_vector(7 downto 0);
    snoop_request   : in  std_logic;
    snoop_rwn       : in  std_logic;
    snoop_addr      : in  std_logic_vector(25 downto 0);
    snoop_be        : in  std_logic_vector(3 downto 0);
    snoop_wdata     : in  std_logic_vector(31 downto 0);
    snoop_rdata     : in  std_logic_vector(31 downto 0);
    snoop_rack      : in  std_logic;
    snoop_rack_tag  : in  std_logic_vector(7 downto 0);
    snoop_dack_tag  : in  std_logic_vector(7 downto 0);

    drive_stop      : in  std_logic;
    halt            : in  std_logic;
    c64_reset_n     : in  std_logic;
    iec_reset_n     : in  std_logic;
    iec_atn_i       : in  std_logic;
    iec_clk_i       : in  std_logic;
    iec_data_i      : in  std_logic;
    iec_srq_i       : in  std_logic;                -- the bus's SRQ, 1 = released
    iec_srq_o       : out std_logic;                -- 0 = the drive pulls SRQ (its CIA's CNT)
    iec_clk_o       : out std_logic;
    iec_data_o      : out std_logic;
    leds_n          : out std_logic_vector(2 downto 0) );   -- activity, motor, dirty
end entity;

architecture rtl of c128_drive_l2 is
    signal io_req      : t_io_req;
    signal io_resp     : t_io_resp;
    signal drv_req     : t_mem_req_32;
    signal drv_resp    : t_mem_resp_32;
    signal snoop_req   : t_mem_req_32;
    signal snoop_resp  : t_mem_resp_32;
    signal tick_16_run : std_logic;
    signal tick_4_run  : std_logic;
    signal tick_1k_run : std_logic;
    signal d_atn_o     : std_logic;
    signal dbg_data    : std_logic_vector(31 downto 0);
    signal dbg_valid   : std_logic;
begin
    io_req.read    <= io_read;
    io_req.write   <= io_write;
    io_req.address <= unsigned(io_addr);
    io_req.data    <= io_wdata;
    io_rdata       <= io_resp.data;
    io_ack         <= io_resp.ack;
    io_nc          <= io_resp.nc;

    snoop_req.tag         <= snoop_tag;
    snoop_req.request     <= snoop_request;
    snoop_req.read_writen <= snoop_rwn;
    snoop_req.address     <= unsigned(snoop_addr);
    snoop_req.byte_en     <= snoop_be;
    snoop_req.data        <= snoop_wdata;
    snoop_resp.data       <= snoop_rdata;
    snoop_resp.rack       <= snoop_rack;
    snoop_resp.rack_tag   <= snoop_rack_tag;
    snoop_resp.dack_tag   <= snoop_dack_tag;

    -- machine pause: no ticks, so the CPU, VIAs, head and GCR stream stand still
    tick_16_run <= tick_16MHz and not halt;
    tick_4_run  <= tick_4MHz and not halt;
    tick_1k_run <= tick_1kHz and not halt;

    i_drive: entity work.mm_drive
    generic map (
        g_big_endian    => false,
        g_audio_tag     => g_audio_tag,
        g_floppy_tag    => g_floppy_tag,
        g_disk_tag      => g_disk_tag,
        g_cpu_tag       => g_cpu_tag,
        g_audio         => false,               -- no drive sound (CAPAB_DRIVE_SOUND is not set)
        g_audio_base    => unsigned(g_audio_base),
        g_ram_base      => unsigned(g_ram_base) )
    port map (
        clock           => clock,
        reset           => reset,
        drive_stop      => drive_stop,
        tick_16MHz      => tick_16_run,
        tick_4MHz       => tick_4_run,
        tick_1kHz       => tick_1k_run,
        io_req          => io_req,
        io_resp         => io_resp,
        io_irq          => io_irq,
        mem_req         => drv_req,
        mem_resp        => drv_resp,
        atn_o           => d_atn_o,
        atn_i           => iec_atn_i,
        clk_o           => iec_clk_o,
        clk_i           => iec_clk_i,
        data_o          => iec_data_o,
        data_i          => iec_data_i,
        fast_clk_o      => iec_srq_o,
        fast_clk_i      => iec_srq_i,
        iec_reset_n     => iec_reset_n,
        c64_reset_n     => c64_reset_n,
        via1_port_a_o   => open,
        via1_port_a_i   => X"FF",
        via1_port_a_t   => open,
        via1_ca2_o      => open,
        via1_ca2_i      => '1',
        via1_ca2_t      => open,
        via1_cb1_o      => open,
        via1_cb1_i      => '1',
        via1_cb1_t      => open,
        debug_data      => dbg_data,
        debug_valid     => dbg_valid,
        act_led_n       => leds_n(0),
        motor_led_n     => leds_n(1),
        dirty_led_n     => leds_n(2),
        audio_sample    => open );

    i_mem: entity work.c64u_drive_mem
    generic map (
        g_cpu_tag       => g_cpu_tag,
        g_ram_base      => unsigned(g_ram_base) )
    port map (
        clock           => clock,
        reset           => reset,
        drv_req         => drv_req,
        drv_resp        => drv_resp,
        dp_req_tgl      => dp_req_tgl,
        dp_addr         => dp_addr,
        dp_we           => dp_we,
        dp_wdata        => dp_wdata,
        dp_be           => dp_be,
        dp_done_tgl     => dp_done_tgl,
        dp_rdata        => dp_rdata,
        snoop_req       => snoop_req,
        snoop_resp      => snoop_resp );
end architecture;
