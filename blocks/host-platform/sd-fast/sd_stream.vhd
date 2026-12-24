-- T322 D3: the streaming SD block. Stands in the place of Gideon's spi_peripheral_io (i_sd) and keeps its register interface
-- and behaviour (byte exchange, speed, force_ss, CRC7, card detect; bit 7 of the control register reads 0 as in Gideon's block until the
-- driver has written the MISO sample point (SMP), then 1 as in T149's block: IOB flops and a constrained, movable sample, 25 MHz allowed). Added: a stream engine that moves whole blocks between the card and the
-- DDR2 by itself (fifth master of the memory bus), the CRC16 of every block in hardware, a precise fault report.
-- Commands (CMD18, CMD25, CMD12, the stop token, CMD13) stay in software. The registers are in docs/specs/T322-sd-usb-throughput.md 5.9.
--
-- Register bytes (offsets in the window 0x060000-0x0601FF; the old block decodes address bits 3:2 only, so every offset
-- from 0x10 on reads there as the old register it aliases - the capability byte at 0x1C is the one that tells the blocks apart:
-- the old block returns its CRC7 register there, an odd value; this one returns 0xA6):
--   0x00 DATA  0x04 SPEED  0x08 CTRL  0x0C CRC7           as Gideon's block
--   0x10 W CMD: bit0 start, bit1 direction (0 card -> memory, 1 memory -> card), bit2 abort      R STATUS: [0] active, [1] done,
--        [2] fault, [3] DATA register touched while active, [7:4] fault code
--   0x11 R ERRVAL (the byte that caused the fault)   0x14 R/W SMP (MISO sample delay 0..3 clocks)   0x18/0x19 R/W BLOCKS (16 bit)
--   0x1A/0x1B R GOOD (blocks completed, 16 bit)   0x1C CAP 0xA6, 0x1D version, 0x1E features, 0x1F log2 FIFO depth
--   0x20..0x23 R/W ADDR (byte address in the DDR2, 4-aligned)   0x24/0x25 TOKEN_MS   0x26/0x27 BUSY_MS
library ieee;
use ieee.std_logic_1164.all;
use ieee.numeric_std.all;

library work;
use work.io_bus_pkg.all;
use work.mem_bus_pkg.all;

entity sd_stream is
generic (
    g_tag       : std_logic_vector(7 downto 0) := X"18";
    g_fifo_log  : natural := 4 );                       -- FIFO depth = 2**g_fifo_log words (distributed RAM)
port (
    clock       : in  std_logic;
    reset       : in  std_logic;
    tick_ms     : in  std_logic;                        -- one pulse per millisecond

    io_req      : in  t_io_req;
    io_resp     : out t_io_resp;

    mem_req     : out t_mem_req_32;
    mem_resp    : in  t_mem_resp_32;

    SD_DETECTn  : in  std_logic := '1';
    SD_WRPROTn  : in  std_logic := '1';
    SPI_SSn     : out std_logic;
    SPI_CLK     : out std_logic;
    SPI_MOSI    : out std_logic;
    SPI_MISO    : in  std_logic );
end sd_stream;

architecture rtl of sd_stream is
    constant c_depth : natural := 2 ** g_fifo_log;
    constant c_deb_ms : natural := 4;

    -- fault codes
    constant F_NONE     : unsigned(3 downto 0) := X"0";
    constant F_TOKEN_TO : unsigned(3 downto 0) := X"1";
    constant F_ERR_TOK  : unsigned(3 downto 0) := X"2";
    constant F_CRC      : unsigned(3 downto 0) := X"3";
    constant F_DATA_RSP : unsigned(3 downto 0) := X"4";
    constant F_BUSY_TO  : unsigned(3 downto 0) := X"5";
    constant F_GONE     : unsigned(3 downto 0) := X"6";
    constant F_ABORT    : unsigned(3 downto 0) := X"7";
    constant F_BAD      : unsigned(3 downto 0) := X"8";
    constant F_MEM      : unsigned(3 downto 0) := X"9";

    -- registers (clock domain: clock)
    signal force_ss    : std_logic := '0';
    signal level_ss    : std_logic := '1';
    signal rate        : std_logic_vector(8 downto 0) := std_logic_vector(to_unsigned(500, 9));
    signal smp         : std_logic_vector(1 downto 0) := "01";
    signal smp_set     : std_logic := '0';
    signal r_addr      : std_logic_vector(31 downto 0) := (others => '0');
    signal r_blocks    : unsigned(15 downto 0) := (others => '0');
    signal r_tok_ms    : unsigned(15 downto 0) := to_unsigned(300, 16);
    signal r_bsy_ms    : unsigned(15 downto 0) := to_unsigned(1000, 16);
    signal start_p     : std_logic := '0';
    signal start_w     : std_logic := '0';
    signal abort_p     : std_logic := '0';
    signal do_send     : std_logic := '0';
    signal clear_crc   : std_logic := '0';
    signal wdata       : std_logic_vector(7 downto 0) := X"FF";
    signal collide     : std_logic := '0';
    signal fault_any   : std_logic;

    type t_rstate is (idle, writing, reading, receive);
    signal rstate      : t_rstate := idle;

    -- phy
    signal phy_busy    : std_logic;
    signal phy_rdata   : std_logic_vector(7 downto 0);
    signal phy_crc     : std_logic_vector(7 downto 0);
    signal eng_valid   : std_logic;
    signal eng_data    : std_logic_vector(7 downto 0);
    signal phy_take    : std_logic;
    signal rx_valid    : std_logic;
    signal rx_data     : std_logic_vector(7 downto 0);

    -- engine status
    signal eng_act     : std_logic := '0';
    signal done_f      : std_logic := '0';
    signal fault       : unsigned(3 downto 0) := (others => '0');
    signal errval      : std_logic_vector(7 downto 0) := (others => '0');
    signal good        : unsigned(15 downto 0) := (others => '0');
    signal stopping    : std_logic := '0';
    signal dir_w       : std_logic := '0';
    signal tot_blocks  : unsigned(15 downto 0) := (others => '0');
    signal tot_words   : unsigned(22 downto 0) := (others => '0');

    -- rx / tx sequencers
    type t_rx is (rx_tok, rx_data_st, rx_crc, rx_wskip, rx_resp, rx_busy, rx_done);
    signal rx_st       : t_rx := rx_tok;
    type t_tx is (tx_gap, tx_tok, tx_data, tx_crc1, tx_crc2, tx_ff);
    signal tx_st       : t_tx := tx_gap;
    signal rx_i        : unsigned(9 downto 0) := (others => '0');
    signal rx_ign      : unsigned(1 downto 0) := (others => '0');
    signal tx_left     : unsigned(9 downto 0) := (others => '0');
    signal tok_wait    : std_logic := '0';
    signal infl        : unsigned(1 downto 0) := (others => '0');
    signal crc16       : std_logic_vector(15 downto 0) := (others => '0');
    signal asm         : std_logic_vector(23 downto 0) := (others => '0');
    signal lane        : unsigned(1 downto 0) := (others => '0');   -- tx byte lane in the head word
    signal tmo         : unsigned(16 downto 0) := (others => '0');
    signal mem_wd      : unsigned(7 downto 0) := (others => '0');
    signal dbg_st      : integer := 0;
    signal det_db      : std_logic := '1';                            -- SD_DETECTn as the engine sees it: a change counts after c_deb_ms steady milliseconds
    signal det_cnt     : unsigned(2 downto 0) := (others => '0');
    signal mem_dead    : std_logic := '0';                            -- the memory did not answer for 128 ms: no more requests, the FIFO is dropped

    -- FIFO and memory side
    type t_ram is array (0 to c_depth - 1) of std_logic_vector(31 downto 0);
    signal ram         : t_ram := (others => (others => '0'));
    signal wp, rp      : unsigned(g_fifo_log - 1 downto 0) := (others => '0');
    signal cnt         : unsigned(g_fifo_log downto 0) := (others => '0');
    signal head        : std_logic_vector(31 downto 0);
    type t_mst is (m_idle, m_req, m_wait);
    signal m_st        : t_mst := m_idle;
    signal m_addr      : unsigned(25 downto 2) := (others => '0');
    signal m_words     : unsigned(22 downto 0) := (others => '0');   -- words moved (read: written to memory, write: read from it)
    signal mreq        : t_mem_req_32 := c_mem_req_32_init;

    function crc16_byte(c : std_logic_vector(15 downto 0); d : std_logic_vector(7 downto 0)) return std_logic_vector is
        variable r  : std_logic_vector(15 downto 0) := c;
        variable fb : std_logic;
    begin
        for i in 7 downto 0 loop
            fb := r(15) xor d(i);
            r  := r(14 downto 0) & '0';
            if fb = '1' then
                r := r xor X"1021";
            end if;
        end loop;
        return r;
    end function;
begin
    i_phy: entity work.sd_phy
    port map (
        clock => clock, reset => reset, rate => rate, smp => smp,
        do_send => do_send, wdata => wdata, clear_crc => clear_crc, force_ss => force_ss, level_ss => level_ss,
        busy => phy_busy, rdata => phy_rdata, crc_out => phy_crc,
        eng_en => eng_act, eng_valid => eng_valid, eng_data => eng_data, take => phy_take,
        rx_valid => rx_valid, rx_data => rx_data,
        SPI_SSn => SPI_SSn, SPI_CLK => SPI_CLK, SPI_MOSI => SPI_MOSI, SPI_MISO => SPI_MISO );

    mem_req <= mreq;
    head    <= ram(to_integer(rp));

    ---------------------------------------------------------------------------------------------------
    -- the byte the engine offers next, and whether it may go out
    ---------------------------------------------------------------------------------------------------
    process(eng_act, stopping, dir_w, tok_wait, tx_left, cnt, tx_st, crc16, head, lane)
        variable ok : std_logic;
    begin
        eng_valid <= '0';
        eng_data  <= X"FF";
        ok := eng_act and not stopping;
        if dir_w = '0' then
            if ok = '1' and (tok_wait = '1' or tx_left /= 0) and cnt <= to_unsigned(c_depth - 2, cnt'length) then
                eng_valid <= '1';
            end if;
        else
            case tx_st is
            when tx_gap  => eng_valid <= ok;
            when tx_tok  => eng_valid <= ok; eng_data <= X"FC";
            when tx_data =>
                if cnt /= 0 then eng_valid <= ok; end if;
                case lane is
                when "00"   => eng_data <= head(7 downto 0);
                when "01"   => eng_data <= head(15 downto 8);
                when "10"   => eng_data <= head(23 downto 16);
                when others => eng_data <= head(31 downto 24);
                end case;
            when tx_crc1 => eng_valid <= ok; eng_data <= crc16(15 downto 8);
            when tx_crc2 => eng_valid <= ok; eng_data <= crc16(7 downto 0);
            when tx_ff   => eng_valid <= ok;
            end case;
        end if;
    end process;

    ---------------------------------------------------------------------------------------------------
    -- the register interface: Gideon's sequence for 0x00-0x0F, the new registers above
    ---------------------------------------------------------------------------------------------------
    process(clock)
        variable a    : std_logic_vector(7 downto 0);
        variable old  : boolean;
        variable ready: boolean;
    begin
        if rising_edge(clock) then
            do_send     <= '0';
            clear_crc   <= '0';
            start_p     <= '0';
            abort_p     <= '0';
            io_resp     <= c_io_resp_init;
            a   := std_logic_vector(io_req.address(7 downto 0));
            old := io_req.address(8 downto 4) = "00000";
            ready := (phy_busy = '0') or (eng_act = '1');

            case rstate is
            when idle =>
                if io_req.write = '1' then
                    rstate <= writing;
                elsif io_req.read = '1' then
                    rstate <= reading;
                end if;

            when writing =>
                if old and ready then
                    io_resp.ack <= '1';
                    rstate <= idle;
                    case a(3 downto 2) is
                    when "00" =>
                        if eng_act = '1' then
                            collide <= '1';
                        else
                            do_send <= '1';
                            wdata   <= io_req.data;
                        end if;
                    when "01" =>
                        if eng_act = '1' then
                            collide <= '1';                  -- SPEED, CTRL and SMP are locked while the engine runs
                        else
                            rate(7 downto 0) <= io_req.data;
                            rate(8)          <= io_req.data(7);
                        end if;
                    when "10" =>
                        if eng_act = '1' then
                            collide <= '1';
                        else
                            force_ss <= io_req.data(0);
                            level_ss <= io_req.data(1);
                        end if;
                    when others =>
                        clear_crc <= '1';
                    end case;
                elsif not old and (a /= X"10" or phy_busy = '0' or eng_act = '1') then      -- a start waits until the register byte on the wire is through
                    io_resp.ack <= '1';
                    rstate <= idle;
                    case a is
                    when X"10" =>
                        if io_req.data(2) = '1' then
                            abort_p <= '1';
                        elsif io_req.data(0) = '1' and eng_act = '0' then      -- a start while the engine runs is ignored
                            start_p <= '1';
                            collide <= '0';
                            start_w <= io_req.data(1);
                        end if;
                    when X"14" =>
                        if eng_act = '1' then
                            collide <= '1';
                        else
                            smp <= io_req.data(1 downto 0); smp_set <= '1';
                        end if;
                    when X"18" => r_blocks(7 downto 0)  <= unsigned(io_req.data);
                    when X"19" => r_blocks(15 downto 8) <= unsigned(io_req.data);
                    when X"20" => if eng_act = '0' then r_addr(7 downto 0)   <= io_req.data; end if;
                    when X"21" => if eng_act = '0' then r_addr(15 downto 8)  <= io_req.data; end if;
                    when X"22" => if eng_act = '0' then r_addr(23 downto 16) <= io_req.data; end if;
                    when X"23" => if eng_act = '0' then r_addr(31 downto 24) <= io_req.data; end if;
                    when X"24" => r_tok_ms(7 downto 0)  <= unsigned(io_req.data);
                    when X"25" => r_tok_ms(15 downto 8) <= unsigned(io_req.data);
                    when X"26" => r_bsy_ms(7 downto 0)  <= unsigned(io_req.data);
                    when X"27" => r_bsy_ms(15 downto 8) <= unsigned(io_req.data);
                    when others => null;
                    end case;
                end if;

            when reading =>
                if old and ready then
                    case a(3 downto 2) is
                    when "00" =>
                        if eng_act = '1' then
                            collide <= '1';
                            io_resp.data <= X"FF";
                            io_resp.ack  <= '1';
                            rstate <= idle;
                        else
                            do_send <= '1';
                            wdata   <= X"FF";
                            rstate  <= receive;
                        end if;
                    when "01" =>
                        io_resp.data <= rate(7 downto 0);
                        io_resp.ack  <= '1';
                        rstate <= idle;
                    when "10" =>
                        io_resp.data <= smp_set & "000" & not SD_WRPROTn & not SD_DETECTn & level_ss & force_ss;
                        io_resp.ack  <= '1';
                        rstate <= idle;
                    when others =>
                        io_resp.data <= phy_crc;
                        io_resp.ack  <= '1';
                        rstate <= idle;
                    end case;
                elsif not old then
                    io_resp.ack <= '1';
                    rstate <= idle;
                    case a is
                    when X"10" => io_resp.data <= std_logic_vector(fault) & collide & fault_any & done_f & eng_act;
                    when X"11" => io_resp.data <= errval;
                    when X"14" => io_resp.data <= "000000" & smp;
                    when X"18" => io_resp.data <= std_logic_vector(r_blocks(7 downto 0));
                    when X"19" => io_resp.data <= std_logic_vector(r_blocks(15 downto 8));
                    when X"1A" => io_resp.data <= std_logic_vector(good(7 downto 0));
                    when X"1B" => io_resp.data <= std_logic_vector(good(15 downto 8));
                    when X"1C" => io_resp.data <= X"A6";
                    when X"1D" => io_resp.data <= X"01";
                    when X"1E" => io_resp.data <= X"07";
                    when X"1F" => io_resp.data <= std_logic_vector(to_unsigned(g_fifo_log, 8));
                    when X"20" => io_resp.data <= r_addr(7 downto 0);
                    when X"21" => io_resp.data <= r_addr(15 downto 8);
                    when X"22" => io_resp.data <= r_addr(23 downto 16);
                    when X"23" => io_resp.data <= r_addr(31 downto 24);
                    when X"24" => io_resp.data <= std_logic_vector(r_tok_ms(7 downto 0));
                    when X"25" => io_resp.data <= std_logic_vector(r_tok_ms(15 downto 8));
                    when X"26" => io_resp.data <= std_logic_vector(r_bsy_ms(7 downto 0));
                    when X"27" => io_resp.data <= std_logic_vector(r_bsy_ms(15 downto 8));
                    when others => null;
                    end case;
                end if;

            when receive =>
                if do_send = '0' and phy_busy = '0' then
                    io_resp.data <= phy_rdata;
                    io_resp.ack  <= '1';
                    rstate <= idle;
                end if;
            end case;

            if reset = '1' then
                rate     <= std_logic_vector(to_unsigned(500, 9));
                force_ss <= '0';
                level_ss <= '1';
                wdata    <= X"FF";
                smp      <= "01";
                smp_set  <= '0';
                collide  <= '0';
                r_tok_ms <= to_unsigned(300, 16);
                r_bsy_ms <= to_unsigned(1000, 16);
                rstate   <= idle;
            end if;
        end if;
    end process;

    ---------------------------------------------------------------------------------------------------
    -- the stream engine
    ---------------------------------------------------------------------------------------------------
    process(clock)
        variable rx_ev, tk_ev   : std_logic;
        variable v_infl         : unsigned(2 downto 0);
        variable v_ok           : std_logic;
        variable f_set          : std_logic;
        variable f_code         : unsigned(3 downto 0);
        variable f_val          : std_logic_vector(7 downto 0);
        variable push, pop      : std_logic;
        variable pdata          : std_logic_vector(31 downto 0);
        variable b              : std_logic_vector(7 downto 0);
        variable c_new          : std_logic_vector(15 downto 0);
        variable stop_v         : std_logic;
        variable fin            : std_logic;
        variable good_v         : unsigned(15 downto 0);
        variable txb            : std_logic_vector(7 downto 0);
        variable room           : boolean;
        variable end_w          : unsigned(24 downto 0);
    begin
        if rising_edge(clock) then
            rx_ev  := rx_valid;
            tk_ev  := phy_take;
            push   := '0';
            pop    := '0';
            pdata  := (others => '0');
            f_set  := '0';
            f_code := F_NONE;
            f_val  := X"00";
            stop_v := '0';
            good_v := good;
            b      := rx_data;

            if tick_ms = '1' then
                if SD_DETECTn = det_db then
                    det_cnt <= (others => '0');
                elsif det_cnt = c_deb_ms - 1 then
                    det_db  <= SD_DETECTn;
                    det_cnt <= (others => '0');
                else
                    det_cnt <= det_cnt + 1;
                end if;
                if tmo(16) = '0' then tmo <= tmo + 1; end if;
                if mem_wd(7) = '0' then mem_wd <= mem_wd + 1; end if;
            end if;

            v_infl := ('0' & infl);
            if tk_ev = '1' then v_infl := v_infl + 1; end if;
            if rx_ev = '1' and v_infl /= 0 then v_infl := v_infl - 1; end if;
            infl <= v_infl(1 downto 0);

            if eng_act = '0' then
                ---------------------------------------------------------------- idle: wait for a start
                infl <= (others => '0');
                end_w := ('0' & unsigned(r_addr(25 downto 2))) + resize(r_blocks & "0000000", 25);
                if start_p = '1' then
                    dir_w      <= start_w;
                    tot_blocks <= r_blocks;
                    tot_words  <= r_blocks & "0000000";
                    m_addr     <= unsigned(r_addr(25 downto 2));
                    m_words    <= (others => '0');
                    good       <= (others => '0');
                    fault      <= F_NONE;
                    errval     <= X"00";
                    done_f     <= '0';
                    stopping   <= '0';
                    wp <= (others => '0'); rp <= (others => '0'); cnt <= (others => '0');
                    m_st       <= m_idle;
                    mreq       <= c_mem_req_32_init;
                    lane       <= "00";
                    tmo        <= (others => '0');
                    mem_wd     <= (others => '0');
                    mem_dead   <= '0';
                    rx_i       <= (others => '0');
                    if r_blocks = 0 or r_addr(1 downto 0) /= "00" or unsigned(rate) = 0
                       or force_ss = '0' or level_ss = '1' or unsigned(r_addr(31 downto 26)) /= 0
                       or (end_w(24) = '1' and end_w(23 downto 0) /= 0) then       -- the range must end inside the 64 MiB
                        fault  <= F_BAD;
                        done_f <= '1';
                    elsif det_db = '1' then
                        fault  <= F_GONE;
                        done_f <= '1';
                    else
                        eng_act  <= '1';
                        tok_wait <= not start_w;
                        tx_left  <= (others => '0');
                        tx_st    <= tx_gap;
                        if start_w = '1' then
                            rx_st  <= rx_wskip;
                            rx_ign <= "01";               -- the gap byte
                        else
                            rx_st  <= rx_tok;
                            rx_ign <= "00";
                        end if;
                    end if;
                end if;
            else
                ---------------------------------------------------------------- running
                -- faults seen from outside
                if det_db = '1' then
                    f_set := '1'; f_code := F_GONE;
                end if;
                if abort_p = '1' then
                    f_set := '1'; f_code := F_ABORT;
                end if;
                if mem_wd(7) = '1' and m_st /= m_idle then
                    f_set := '1'; f_code := F_MEM;
                end if;

                -- a byte arrived
                if rx_ev = '1' then
                    if rx_ign /= 0 then
                        rx_ign <= rx_ign - 1;
                    else
                        case rx_st is
                        when rx_tok =>
                            if b = X"FE" then
                                rx_st    <= rx_data_st;
                                rx_i     <= (others => '0');
                                crc16    <= (others => '0');
                                tok_wait <= '0';
                                tx_left  <= to_unsigned(514, 10) - resize(v_infl, 10);
                            elsif b /= X"FF" then
                                f_set := '1'; f_code := F_ERR_TOK; f_val := b;
                            end if;
                        when rx_data_st =>
                            crc16 <= crc16_byte(crc16, b);
                            rx_i  <= rx_i + 1;
                            case rx_i(1 downto 0) is
                            when "00"   => asm(7 downto 0)   <= b;
                            when "01"   => asm(15 downto 8)  <= b;
                            when "10"   => asm(23 downto 16) <= b;
                            when others =>
                                push := '1'; pdata := b & asm;
                            end case;
                            if rx_i = 511 then
                                rx_st <= rx_crc;
                                rx_i  <= (others => '0');
                            end if;
                        when rx_crc =>
                            c_new := crc16_byte(crc16, b);
                            crc16 <= c_new;
                            rx_i  <= rx_i + 1;
                            if rx_i = 1 then
                                if c_new = X"0000" then
                                    good_v := good + 1;
                                    if good_v = tot_blocks then
                                        stop_v := '1';
                                        rx_st  <= rx_done;
                                    else
                                        rx_st    <= rx_tok;
                                        tok_wait <= '1';
                                        tmo      <= (others => '0');
                                    end if;
                                else
                                    f_set := '1'; f_code := F_CRC; f_val := b;
                                    rx_st <= rx_done;
                                end if;
                            end if;
                        when rx_wskip =>
                            rx_i <= rx_i + 1;
                            if rx_i = 514 then
                                rx_st <= rx_resp;
                            end if;
                        when rx_resp =>
                            if (b and X"1F") = X"05" then
                                rx_st <= rx_busy;
                                tmo   <= (others => '0');
                            else
                                f_set := '1'; f_code := F_DATA_RSP; f_val := b and X"1F";
                            end if;
                        when rx_done => null;
                        when rx_busy =>
                            if b = X"FF" then
                                good_v := good + 1;
                                if good_v = tot_blocks then
                                    stop_v := '1';
                                    rx_st  <= rx_done;
                                else
                                    rx_st  <= rx_wskip;
                                    rx_i   <= (others => '0');
                                    rx_ign <= v_infl(1 downto 0);
                                    tx_st  <= tx_tok;
                                end if;
                            end if;
                        end case;
                    end if;
                end if;

                -- real-time limits
                if rx_st = rx_tok and dir_w = '0' and tmo > ('0' & r_tok_ms) then
                    f_set := '1'; f_code := F_TOKEN_TO;
                end if;
                if rx_st = rx_busy and tmo > ('0' & r_bsy_ms) and not (rx_ev = '1' and rx_ign = 0 and b = X"FF") then
                    f_set := '1'; f_code := F_BUSY_TO;
                end if;

                -- a byte went out
                if tk_ev = '1' then
                    if dir_w = '0' then
                        if tok_wait = '0' and tx_left /= 0 then tx_left <= tx_left - 1; end if;
                    else
                        case tx_st is
                        when tx_gap  => tx_st <= tx_tok;
                        when tx_tok  =>
                            tx_st   <= tx_data;
                            tx_left <= to_unsigned(512, 10);
                            crc16   <= (others => '0');
                            lane    <= "00";
                        when tx_data =>
                            crc16   <= crc16_byte(crc16, eng_data);
                            lane    <= lane + 1;
                            tx_left <= tx_left - 1;
                            if lane = "11" then pop := '1'; end if;
                            if tx_left = 1 then tx_st <= tx_crc1; end if;
                        when tx_crc1 => tx_st <= tx_crc2;
                        when tx_crc2 => tx_st <= tx_ff;
                        when tx_ff   => null;
                        end case;
                    end if;
                end if;

                -- first fault wins
                if stopping = '0' then
                    if f_set = '1' then
                        fault    <= f_code;
                        errval   <= f_val;
                        stopping <= '1';
                    elsif stop_v = '1' then
                        stopping <= '1';
                    end if;
                end if;
                good <= good_v;

                ---------------------------------------------------------------- the memory side
                case m_st is
                when m_idle =>
                    mem_wd <= (others => '0');
                    if dir_w = '0' then
                        if cnt /= 0 and mem_dead = '0' then
                            mreq.request     <= '1';
                            mreq.read_writen <= '0';
                            mreq.tag         <= g_tag;
                            mreq.address     <= m_addr & "00";
                            mreq.byte_en     <= "1111";
                            mreq.data        <= head;
                            m_st <= m_req;
                        end if;
                    else
                        if stopping = '0' and mem_dead = '0' and m_words < tot_words and cnt < to_unsigned(c_depth, cnt'length) then
                            mreq.request     <= '1';
                            mreq.read_writen <= '1';
                            mreq.tag         <= g_tag;
                            mreq.address     <= m_addr & "00";
                            mreq.byte_en     <= "0000";
                            m_st <= m_req;
                        end if;
                    end if;
                when m_req =>
                    if mem_resp.rack = '1' and mem_resp.rack_tag = g_tag then
                        mreq.request <= '0';
                        m_addr       <= m_addr + 1;
                        if dir_w = '0' then
                            pop     := '1';
                            m_words <= m_words + 1;
                            m_st    <= m_idle;
                        else
                            m_st <= m_wait;
                        end if;
                    end if;
                when m_wait =>
                    if mem_resp.dack_tag = g_tag then
                        push    := '1';
                        pdata   := mem_resp.data;
                        m_words <= m_words + 1;
                        m_st    <= m_idle;
                    end if;
                end case;
                if mem_wd(7) = '1' and m_st /= m_idle then      -- the memory never answered: give up (a late answer is ignored)
                    m_st         <= m_idle;
                    mreq.request <= '0';
                    mem_dead     <= '1';
                    if stopping = '1' and fault = F_NONE then            -- the end was clean, but words of its last block never reached the memory
                        fault  <= F_MEM;
                        errval <= X"00";
                    end if;
                end if;
                if dir_w = '0' and (mem_dead = '1' or (mem_wd(7) = '1' and m_st /= m_idle)) then
                    -- a block counts only when all its words went to the memory (the FIFO is dropped when the memory is dead)
                    if good_v > m_words(22 downto 7) then
                        good <= resize(m_words(22 downto 7), 16);
                    end if;
                end if;

                ---------------------------------------------------------------- the end
                if stopping = '1' and v_infl = 0 and m_st = m_idle and (dir_w = '1' or cnt = 0 or mem_dead = '1') then
                    eng_act <= '0';
                    done_f  <= '1';
                    wp <= (others => '0'); rp <= (others => '0'); cnt <= (others => '0');
                    push := '0'; pop := '0';
                end if;
            end if;

            -- FIFO
            if push = '1' then
                ram(to_integer(wp)) <= pdata;
                wp <= wp + 1;
            end if;
            if pop = '1' then
                rp <= rp + 1;
            end if;
            if push = '1' and pop = '0' then
                cnt <= cnt + 1;
            elsif push = '0' and pop = '1' then
                cnt <= cnt - 1;
            end if;

            if reset = '1' then
                det_db   <= SD_DETECTn;
                det_cnt  <= (others => '0');
                eng_act  <= '0';
                done_f   <= '0';
                fault    <= F_NONE;
                stopping <= '0';
                m_st     <= m_idle;
                mreq     <= c_mem_req_32_init;
                wp <= (others => '0'); rp <= (others => '0'); cnt <= (others => '0');
                infl     <= (others => '0');
            end if;
        end if;
    end process;

    fault_any <= '1' when fault /= 0 else '0';

    -- for the benches only (an external name reads it; no load, so synthesis drops it): the states of the engine as one number
    dbg_st <= t_rx'pos(rx_st) + 8 * t_tx'pos(tx_st) + 64 * t_mst'pos(m_st);
end rtl;
