-- The SD card port of a large core, byte variant (block sd-slow). The same entity with the same ports is in block sd-fast:
-- a core takes one of the two blocks and changes nothing else. ultimate_sys.vhd instantiates `sd_port` as i_sd.
--
-- This variant is Gideon's spi_peripheral_io with the generics ultimate_sys.vhd gave it before (rate 500 at reset, CRC7): the
-- registers 0x00-0x0F, one byte at a time, 12.5 MHz at the most. It has no memory master: mem_req is idle for good (the arbiter's
-- fifth port is then constant and synthesis removes it), tick_ms is not used. Byte 0x1C of the window reads the CRC7 register's
-- alias, an odd value: the driver takes that for "no stream engine".
library ieee;
use ieee.std_logic_1164.all;

library work;
use work.io_bus_pkg.all;
use work.mem_bus_pkg.all;

entity sd_port is
port (
    clock       : in  std_logic;
    reset       : in  std_logic;
    tick_ms     : in  std_logic;                        -- not used here

    io_req      : in  t_io_req;                         -- the register window (SDCARD_BASE)
    io_resp     : out t_io_resp;

    mem_req     : out t_mem_req_32;                     -- idle
    mem_resp    : in  t_mem_resp_32;                    -- not used here

    SD_DETECTn  : in  std_logic := '1';
    SD_WRPROTn  : in  std_logic := '1';
    SPI_SSn     : out std_logic;
    SPI_CLK     : out std_logic;
    SPI_MOSI    : out std_logic;
    SPI_MISO    : in  std_logic );
end sd_port;

architecture slow of sd_port is
begin
    mem_req <= c_mem_req_32_init;

    i_spi: entity work.spi_peripheral_io
    generic map (
        g_fixed_rate => false,
        g_init_rate  => 500,
        g_crc        => true )
    port map (
        clock       => clock,
        reset       => reset,
        io_req      => io_req,
        io_resp     => io_resp,
        busy        => open,
        SD_DETECTn  => SD_DETECTn,
        SD_WRPROTn  => SD_WRPROTn,
        SPI_SSn     => SPI_SSn,
        SPI_CLK     => SPI_CLK,
        SPI_MOSI    => SPI_MOSI,
        SPI_MISO    => SPI_MISO );
end slow;
