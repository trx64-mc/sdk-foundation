-- T322 D3: the SPI shifter of the SD card, our own (not a copy of Gideon's spi.vhd).
--
-- Pins: SPI_CLK, SPI_MOSI and SPI_SSn come straight out of flops that only drive the pin (IOB output flops), MISO goes through
-- one IOB input flop. The received bits are taken from that flop `smp` clocks (0..3) after the clock edge that raised SCK was
-- launched; the driver picks the middle of the working range (docs/specs/T322-sd-usb-throughput.md 5.9).
-- Two kinds of bytes:
--  * register bytes (chain = 0): exactly Gideon's spi.vhd sequence at the pins (mode 0, SSn low for the byte unless forced, one
--    rate+1 clocks long `done` and `gap` state after it, CRC7 of what is sent);
--  * engine bytes (eng_en = 1): back to back, no done/gap: when the last bit's falling edge comes and eng_valid is 1 the next
--    byte is loaded in the same clock (MOSI = its first bit, SCK rises one half period later); otherwise SCK stays low (state
--    hold) until a byte is offered, then one half period passes before the first rising edge. SCK only ever stops between bytes.
-- Needs rate >= 1 for engine bytes (the capture of the last bit comes after the last falling edge for rate 0).
library ieee;
use ieee.std_logic_1164.all;
use ieee.numeric_std.all;

entity sd_phy is
port (
    clock       : in  std_logic;
    reset       : in  std_logic;
    rate        : in  std_logic_vector(8 downto 0);     -- half period = rate + 1 clocks
    smp         : in  std_logic_vector(1 downto 0);     -- MISO sample delay, clocks after the SCK rise was launched

    do_send     : in  std_logic;                        -- register byte (accepted when busy = 0)
    wdata       : in  std_logic_vector(7 downto 0);
    clear_crc   : in  std_logic;
    force_ss    : in  std_logic;
    level_ss    : in  std_logic;
    busy        : out std_logic;
    rdata       : out std_logic_vector(7 downto 0);     -- last register byte received
    crc_out     : out std_logic_vector(7 downto 0);

    eng_en      : in  std_logic;                        -- the stream engine owns the shifter
    eng_valid   : in  std_logic;                        -- it offers eng_data as the next byte
    eng_data    : in  std_logic_vector(7 downto 0);
    take        : out std_logic;                        -- pulse: eng_data was loaded
    rx_valid    : out std_logic;                        -- pulse: rx_data is a complete received byte (register and engine bytes)
    rx_data     : out std_logic_vector(7 downto 0);

    SPI_SSn     : out std_logic;
    SPI_CLK     : out std_logic;
    SPI_MOSI    : out std_logic;
    SPI_MISO    : in  std_logic );
end sd_phy;

architecture rtl of sd_phy is
    type t_state is (idle, run, done, gap, hold);
    signal state    : t_state := idle;
    signal bit_cnt  : unsigned(3 downto 0) := (others => '0');
    signal delay    : unsigned(8 downto 0) := (others => '0');
    signal shift    : std_logic_vector(7 downto 0) := X"FF";
    signal rx       : std_logic_vector(7 downto 0) := (others => '0');
    signal rx_cnt   : unsigned(2 downto 0) := (others => '0');
    signal rx_seen  : std_logic := '0';
    signal rx_pend  : std_logic := '0';
    signal capd     : std_logic_vector(3 downto 0) := (others => '0');
    signal crc      : std_logic_vector(6 downto 0) := (others => '0');
    signal chain    : std_logic := '0';
    signal busy_i   : std_logic := '0';
    signal sck_o    : std_logic := '0';
    signal mosi_o   : std_logic := '1';
    signal ssn_o    : std_logic := '1';
    signal miso_i   : std_logic := '1';
    signal dbg_state: integer := 0;                 -- for the benches only (an external name reads it; no load)
    attribute IOB : string;
    attribute IOB of sck_o  : signal is "TRUE";
    attribute IOB of mosi_o : signal is "TRUE";
    attribute IOB of ssn_o  : signal is "TRUE";
    attribute IOB of miso_i : signal is "TRUE";
begin
    dbg_state <= t_state'pos(state);
    SPI_CLK  <= sck_o;
    SPI_MOSI <= mosi_o;
    SPI_SSn  <= ssn_o;
    busy     <= busy_i when state /= hold else '1';

    process(clock)
        variable cap_in : std_logic;
        variable v_rx   : std_logic_vector(7 downto 0);
        variable c      : std_logic_vector(6 downto 0);
        variable load   : std_logic;
        variable ld     : std_logic_vector(7 downto 0);
        variable regb   : std_logic;
    begin
        if rising_edge(clock) then
            miso_i   <= SPI_MISO;
            take     <= '0';
            rx_valid <= rx_pend;                -- see the capture below
            rx_pend  <= '0';
            cap_in   := '0';
            load     := '0';
            regb     := '0';
            ld       := X"FF";

            case state is
            when idle =>
                ssn_o   <= '1';
                sck_o   <= '0';
                delay   <= unsigned(rate);
                bit_cnt <= "0000";
                if do_send = '1' and eng_en = '0' then
                    load := '1'; regb := '1'; ld := wdata;
                elsif eng_en = '1' and eng_valid = '1' then
                    load := '1'; ld := eng_data;
                end if;

            when hold =>
                sck_o   <= '0';
                delay   <= unsigned(rate);
                bit_cnt <= "0000";
                if eng_en = '1' then
                    if eng_valid = '1' then
                        load := '1'; ld := eng_data;
                    end if;
                else
                    state <= idle;
                end if;

            when run =>
                if delay = 0 then
                    delay   <= unsigned(rate);
                    bit_cnt <= bit_cnt + 1;
                    sck_o   <= not bit_cnt(0);
                    if bit_cnt(0) = '0' then
                        cap_in := '1';                      -- the rising edge: take a bit in (smp clocks later)
                    elsif bit_cnt = "1111" then             -- the last falling edge of the byte
                        if chain = '1' then
                            if eng_en = '1' and eng_valid = '1' then
                                load := '1'; ld := eng_data;
                            else
                                state <= hold;
                            end if;
                        else
                            state <= done;
                        end if;
                    else                                    -- a falling edge inside the byte: next bit out
                        mosi_o <= shift(7);
                        shift  <= shift(6 downto 0) & '0';
                        if chain = '0' then
                            c := crc;
                            c(6 downto 1) := crc(5 downto 0);
                            c(0) := shift(7) xor crc(6);
                            c(3) := crc(2) xor shift(7) xor crc(6);
                            crc <= c;
                        end if;
                    end if;
                else
                    delay <= delay - 1;
                end if;

            when done =>                                    -- register bytes only
                if delay = 0 then
                    delay   <= unsigned(rate);
                    ssn_o   <= '1';
                    state   <= gap;
                else
                    delay <= delay - 1;
                end if;

            when gap =>
                if delay = 0 then
                    if rx_seen = '1' then
                        state  <= idle;
                        busy_i <= '0';
                    end if;
                else
                    delay <= delay - 1;
                end if;
            end case;

            if load = '1' then
                state   <= run;
                delay   <= unsigned(rate);
                bit_cnt <= "0000";
                mosi_o  <= ld(7);
                shift   <= ld(6 downto 0) & '0';
                if regb = '1' then
                    chain   <= '0';
                    busy_i  <= '1';
                    ssn_o   <= '0';
                    rx_seen <= '0';
                    c := crc;
                    c(6 downto 1) := crc(5 downto 0);
                    c(0) := ld(7) xor crc(6);
                    c(3) := crc(2) xor ld(7) xor crc(6);
                    crc <= c;
                else
                    chain <= '1';
                    take  <= '1';
                end if;
            end if;

            -- capture: smp clocks after the clock edge that raised SCK was launched
            capd <= capd(2 downto 0) & cap_in;
            if capd(to_integer(unsigned(smp))) = '1' then
                v_rx := rx(6 downto 0) & miso_i;
                rx   <= v_rx;
                rx_cnt <= rx_cnt + 1;
                if rx_cnt = "111" then
                    -- A byte is told to the engine one clock later when it would otherwise be told in the very clock in which the next engine byte is
                    -- loaded (smp + 1 = rate): the engine's sequencer then still decides that byte by the state before this byte's answer, and the
                    -- byte count (take) would book it against the new state. One clock later it is told together with the take of that byte.
                    if unsigned(rate) = resize(unsigned(smp), 9) + 1 then
                        rx_pend <= '1';
                    else
                        rx_valid <= '1';
                    end if;
                    rx_data  <= v_rx;
                    if chain = '0' then
                        rdata   <= v_rx;
                        rx_seen <= '1';
                    end if;
                end if;
            end if;

            if clear_crc = '1' then
                crc <= (others => '0');
            end if;
            if reset = '1' then
                state    <= idle;
                rdata    <= X"00";
                busy_i   <= '0';
                mosi_o   <= '1';
                crc      <= (others => '0');
                capd     <= (others => '0');
                rx_cnt   <= (others => '0');
                rx_seen  <= '0';
                rx_pend  <= '0';
                sck_o    <= '0';
            end if;
            if force_ss = '1' then
                ssn_o <= level_ss;
            end if;
        end if;
    end process;

    crc_out <= crc & '1';
end rtl;
