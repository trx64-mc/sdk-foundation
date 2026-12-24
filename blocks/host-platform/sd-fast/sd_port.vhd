-- The SD card port of a large core, streaming variant (block sd-fast). The same entity with the same ports is in block sd-slow:
-- a core takes one of the two blocks and changes nothing else. ultimate_sys.vhd instantiates `sd_port` as i_sd.
--
-- This variant is sd_stream (registers, stream engine, memory master) on sd_phy (the SPI shifter); the registers 0x00-0x0F are
-- Gideon's, the engine's start at 0x10. The engine is the fifth master of the memory bus (tag 0x18, below USB, above the CPU).
-- The driver asks the hardware what it has: byte 0x1C of the window reads 0xA6 here, an odd value in sd-slow.
library ieee;
use ieee.std_logic_1164.all;

library work;
use work.io_bus_pkg.all;
use work.mem_bus_pkg.all;

entity sd_port is
port (
    clock       : in  std_logic;
    reset       : in  std_logic;
    tick_ms     : in  std_logic;                        -- one pulse per millisecond (timeouts, card detect debounce)

    io_req      : in  t_io_req;                         -- the register window (SDCARD_BASE)
    io_resp     : out t_io_resp;

    mem_req     : out t_mem_req_32;                     -- the engine's master on the memory bus (idle in sd-slow)
    mem_resp    : in  t_mem_resp_32;

    SD_DETECTn  : in  std_logic := '1';
    SD_WRPROTn  : in  std_logic := '1';
    SPI_SSn     : out std_logic;
    SPI_CLK     : out std_logic;
    SPI_MOSI    : out std_logic;
    SPI_MISO    : in  std_logic );
end sd_port;

architecture fast of sd_port is
begin
    i_stream: entity work.sd_stream
    generic map (
        g_tag       => X"18",
        g_fifo_log  => 4 )
    port map (
        clock       => clock,
        reset       => reset,
        tick_ms     => tick_ms,
        io_req      => io_req,
        io_resp     => io_resp,
        mem_req     => mem_req,
        mem_resp    => mem_resp,
        SD_DETECTn  => SD_DETECTn,
        SD_WRPROTn  => SD_WRPROTn,
        SPI_SSn     => SPI_SSn,
        SPI_CLK     => SPI_CLK,
        SPI_MOSI    => SPI_MOSI,
        SPI_MISO    => SPI_MISO );
end fast;
