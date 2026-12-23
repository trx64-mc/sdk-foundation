-- T322: the stream engine (sd_stream + sd_phy) against a card model at pin level, behind the real memory arbiter with competing
-- masters and a memory model with random latency. The bench plays the driver: byte mode for the commands, the engine for the blocks.
--   g_mode 0: calibration of the MISO sample point, then g_iters random transfers (reads and writes of 1 to 128 blocks, faults, aborts,
--             card removal), every byte of memory and card compared
--   g_mode 1: throughput of 64 blocks, instant card, with and without competing masters
-- g_break: a deliberately broken engine (the bench must fail): 1 = a CRC error is counted as good (not here: see run.sh), the bench's
-- own control: 1 = the check of a damaged block is skipped by the bench itself (proves the check can fail)
library ieee;
use ieee.std_logic_1164.all;
use ieee.numeric_std.all;
use std.env.all;
use work.io_bus_pkg.all;
use work.mem_bus_pkg.all;
use work.sd_tb_pkg.all;
use work.sd_tb_inst.all;
use work.core_pkg.all;

entity tb_sdstream is
generic ( g_seed : integer := 1; g_iters : natural := 200; g_mode : natural := 0; g_load : natural := 1; g_ctl : natural := 0; g_sdtag : natural := 16#18#; g_dc : natural := 0; g_dcctl : natural := 7 );
end entity;

architecture sim of tb_sdstream is
    signal clk, rst, tick : std_logic := '0';
    signal io_req : t_io_req := c_io_req_init;
    signal io_resp : t_io_resp;
    signal sd_req, cpu_req, eth_req, wifi_req, usb_req, bus_req : t_mem_req_32 := c_mem_req_32_init;
    signal resps : t_mem_resp_32_array(0 to 4);
    signal bus_resp : t_mem_resp_32 := c_mem_resp_32_init;
    signal pin_ssn, pin_clk, pin_mosi, pin_miso, miso_pad, miso_in : std_logic;
    signal det_n : std_logic := '0';
    signal removed : boolean := false;
    signal ncr, nac, nac_next, busy_len, inj_kind, inj_blk, stuff, wr_ok : natural := 0;
    signal dly : time := 0 ns;
    signal in_xfer : boolean;
    signal cyc : natural := 0;
    type t_nat5 is array (0 to 4) of natural;
    signal mlat, mdone, mbad : t_nat5;
    signal fails : natural := 0;
    signal accept_cnt : natural := 0;
    signal sd_wr_snoop : natural := 0;
    signal usb_confused : natural := 0;
    -- the CPU's data side for the cache bench (g_dc = 1): the real rv_dcache and bus_converter in the CPU's place on the arbiter
    signal c_req  : t_dmem_req := (dat_o => (others => '0'), adr_o => (others => '0'), sel_o => "0000", we_o => '0', ena_o => '0');
    signal c_resp : t_dmem_resp;
    signal b_req  : t_dmem_req;
    signal b_resp : t_dmem_resp;
    signal bram_req : t_bram_req;
    signal bram_resp : t_bram_resp := (data => (others => '0'));
    signal bc_io_req : t_io_req;
    signal bc_io_resp : t_io_resp := c_io_resp_init;
    signal snoop_valid : std_logic;
    signal dc_line : std_logic_vector(127 downto 0) := (others => '0');
    signal dc_line_adr : std_logic_vector(25 downto 4) := (others => '0');
    signal stat_hit, stat_miss : std_logic_vector(11 downto 0);
    signal mem_freeze : boolean := false;             -- the memory answers nothing
    signal sck_bad : natural := 0;                    -- SCK stood still inside a byte while the engine ran
    type t_cov is array (0 to 511) of natural;
    signal cov : t_cov := (others => 0);               -- engine states at the clock an ABORT took effect, [0 .. 255] reads, [256 .. 511] writes
    type t_pcov is array (0 to 9) of natural;
    signal pcov : t_pcov := (others => 0);             -- the shifter's state then (read 0-4, write 5-9)
    signal dirw_now : natural := 0;
begin
    clk <= not clk after 5 ns;
    process (clk) begin if rising_edge(clk) then cyc <= cyc + 1; end if; end process;
    process
    begin
        loop
            for i in 1 to 999 loop wait until rising_edge(clk); end loop;
            tick <= '1'; wait until rising_edge(clk); tick <= '0';
        end loop;
    end process;

    miso_pad <= 'H';
    miso_in  <= to_x01(miso_pad);

    dut: entity work.sd_stream
    generic map ( g_tag => std_logic_vector(to_unsigned(g_sdtag, 8)), g_fifo_log => 4 )
    port map ( clock => clk, reset => rst, tick_ms => tick, io_req => io_req, io_resp => io_resp,
               mem_req => sd_req, mem_resp => bus_resp, SD_DETECTn => det_n, SD_WRPROTn => '1',
               SPI_SSn => pin_ssn, SPI_CLK => pin_clk, SPI_MOSI => pin_mosi, SPI_MISO => miso_in );

    card: entity work.sd_card_model
    port map ( SCK => pin_clk, MOSI => pin_mosi, SSn => pin_ssn, MISO => miso_pad, removed => removed, ncr => ncr, nac => nac,
               nac_next => nac_next, dly => dly, busy_len => busy_len, inj_kind => inj_kind, inj_blk => inj_blk, stuff => stuff,
               wr_ok_blocks => wr_ok, in_xfer => in_xfer );

    -- the memory bus: the real arbiter, the order of ultimate_sys: Ethernet, WiFi, USB, the SD engine, the CPU
    arb: entity work.mem_bus_arbiter_pri_32
    generic map ( g_registered => false, g_ports => 5 )
    port map ( clock => clk, reset => rst, reqs(0) => eth_req, reqs(1) => wifi_req, reqs(2) => usb_req, reqs(3) => sd_req,
               reqs(4) => cpu_req, resps => resps, req => bus_req, resp => bus_resp );

    m0: entity work.tb_master generic map (X"12", 60 / (g_load + 1) * 1, 16#30000#, g_load > 0) port map (clk, eth_req,  bus_resp, mlat(0), mdone(0), mbad(0));
    m1: entity work.tb_master generic map (X"1E", 400 / (g_load + 1), 16#34000#, g_load > 0) port map (clk, wifi_req, bus_resp, mlat(1), mdone(1), mbad(1));
    m2: entity work.tb_master generic map (X"14", 24 / (g_load * g_load + 1), 16#38000#, g_load > 0, true) port map (clk, usb_req,  bus_resp, mlat(2), mdone(2), mbad(2));
    g_cpu_rand: if g_dc = 0 generate
        m4: entity work.tb_master generic map (X"20", 20 / (g_load * g_load + 1), 16#3C000#, true) port map (clk, cpu_req,  bus_resp, mlat(4), mdone(4), mbad(4));
    end generate;
    g_cpu_dc: if g_dc /= 0 generate
        mlat(4) <= 0; mdone(4) <= 0; mbad(4) <= 0;
        -- as ultimate_sys.vhd: a write by another master on the arbiter output (not the CPU's own tags) reaches the snoop
        snoop_valid <= bus_req.request when bus_req.read_writen = '0' and bus_req.tag /= X"20" and bus_req.tag /= X"21" else '0';
        i_dc: entity work.rv_dcache
        port map ( clock => clk, reset => rst, dmem_i => c_req, dmem_o => c_resp, mem_o => b_req, mem_i => b_resp,
                   snoop_valid => snoop_valid, snoop_addr => std_logic_vector(bus_req.address),
                   ext_tgl => '0', dbg_ctl => std_logic_vector(to_unsigned(g_dcctl, 16)),
                   line_i => dc_line, line_adr_i => dc_line_adr, stat_hit => stat_hit, stat_miss => stat_miss );
        i_bc: entity work.bus_converter
        generic map (g_tag => X"21", g_io_bit => 28, g_bootrom => true, g_bootaddr => X"8000", g_support_io => true)
        port map ( clock => clk, reset => rst, dmem_req => b_req, dmem_resp => b_resp, mem_req => cpu_req, mem_resp => bus_resp,
                   bram_req => bram_req, bram_resp => bram_resp, io_busy => open, io_req => bc_io_req, io_resp => bc_io_resp );
    end generate;
    -- what the real USB block (usb_memory_ctrl) would do with the SD engine's answers: it matches bits 7:2 of rack_tag and dack_tag only
    process (clk) begin
        if rising_edge(clk) then
            if bus_resp.rack = '1' and bus_resp.rack_tag(7 downto 2) = "000101" and sd_req.request = '1' and sd_req.tag = bus_resp.rack_tag then
                usb_confused <= usb_confused + 1;
            end if;
            if bus_resp.dack_tag(7 downto 2) = "000101" and bus_resp.dack_tag = std_logic_vector(to_unsigned(g_sdtag, 8)) then
                usb_confused <= usb_confused + 1;
            end if;
        end if;
    end process;
    -- the pins: SCK never stops inside a byte while the engine runs (half period <= 4 clocks for the rates used here)
    process (clk)
        variable edges, quiet : natural := 0;
        variable last : std_logic := '0';
        variable was_act : boolean := false;
        variable act : std_logic;
    begin
        if rising_edge(clk) then
            act := <<signal .tb_sdstream.dut.eng_act : std_logic>>;
            if act = '1' and not was_act then edges := 0; quiet := 0; end if;
            was_act := act = '1';
            if act = '1' then
                if pin_clk = '1' and last = '0' then edges := edges + 1; end if;
                if pin_clk /= last then quiet := 0; else quiet := quiet + 1; end if;
                if quiet = 12 and (edges mod 8) /= 0 then sck_bad <= sck_bad + 1; end if;
            end if;
            last := pin_clk;
        end if;
    end process;
    -- the state the engine was in when it stopped (an abort, a removal, a fault of the card: the clock before `stopping` rose)
    process (clk)
        variable st, ph, st_p, ph_p : integer := 0;
        variable stop_p : std_logic := '0';
        variable o : natural;
    begin
        if rising_edge(clk) then
            st := <<signal .tb_sdstream.dut.dbg_st : integer>>;
            ph := <<signal .tb_sdstream.dut.i_phy.dbg_state : integer>>;
            if <<signal .tb_sdstream.dut.stopping : std_logic>> = '1' and stop_p = '0' and <<signal .tb_sdstream.dut.eng_act : std_logic>> = '1' then
                o := 256 * dirw_now;
                cov(o + st_p) <= cov(o + st_p) + 1;
                pcov(5 * dirw_now + ph_p) <= pcov(5 * dirw_now + ph_p) + 1;
            end if;
            stop_p := <<signal .tb_sdstream.dut.stopping : std_logic>>;
            st_p := st; ph_p := ph;
        end if;
    end process;
    mlat(3) <= 0; mdone(3) <= 0; mbad(3) <= 0;

    -- the bridge to the DDR2 (cpu_mem_bridge's protocol): one access at a time, a write lands at once, a read answers after the latency
    process (clk)
        variable busy_c : natural := 0;
        variable rd_wait : boolean := false;
        variable rd_tag : std_logic_vector(7 downto 0);
        variable rd_data : std_logic_vector(31 downto 0);
        variable rd_line : std_logic_vector(127 downto 0);
        variable rd_ladr : std_logic_vector(25 downto 4);
        variable r : t_mem_resp_32 := c_mem_resp_32_init;
        variable lat : natural;
    begin
        if rising_edge(clk) then
            r.rack := '0'; r.rack_tag := X"00"; r.dack_tag := X"00";
            if mem_freeze then
                null;
            elsif rd_wait and busy_c = 0 then
                r.data := rd_data; r.dack_tag := rd_tag; rd_wait := false; dc_line <= rd_line; dc_line_adr <= rd_ladr;
            elsif busy_c > 0 then
                busy_c := busy_c - 1;
            elsif bus_req.request = '1' and not rd_wait and bus_resp.rack = '0' then
                r.rack := '1'; r.rack_tag := bus_req.tag;
                if rng.rnd(30) = 0 then lat := 60 + rng.rnd(200); else lat := 2 + rng.rnd(14); end if;
                busy_c := lat;
                if bus_req.read_writen = '0' then
                    ddr.put(to_integer(bus_req.address(25 downto 2)), bus_req.data, bus_req.byte_en);
                    if bus_req.tag = std_logic_vector(to_unsigned(g_sdtag, 8)) then sd_wr_snoop <= sd_wr_snoop + 1; end if;
                else
                    rd_data := ddr.get(to_integer(bus_req.address(25 downto 2)));
                    rd_wait := true; rd_tag := bus_req.tag;
                    -- the 128-bit word of the read, taken when it was accepted (the oldest the real DDR2 can give)
                    for q in 0 to 3 loop rd_line(32 * q + 31 downto 32 * q) := ddr.get(to_integer(bus_req.address(25 downto 4)) * 4 + q); end loop;
                    rd_ladr := std_logic_vector(bus_req.address(25 downto 4));
                end if;
            end if;
            bus_resp <= r;
        end if;
    end process;

    main: process
        variable seed_v : integer := g_seed;
        variable v : natural;
        variable st : natural;
        variable nf : natural := 0;
        type t_smp is array (0 to 1, 0 to 20) of integer;
        variable smp_best : t_smp;
        type t_okm is array (0 to 1, 0 to 20) of std_logic_vector(3 downto 0);
        variable smp_ok : t_okm := (others => (others => "0000"));
        variable byte_before_start : boolean := false;
        variable busy_at_start : std_logic;
        type t_acc is array (0 to 1) of natural;
        variable acc_c, acc_b, acc_n : t_acc := (0, 0);
        variable it : natural;
        variable in_calib : boolean := false;
        variable n_bad_flt, n_ok_chk : natural := 0;
        variable force_col : boolean := false;
        type t_snap is array (0 to 256 * 512 - 1) of integer;
        variable snap : t_snap;

        procedure fail(msg : string) is
        begin
            report "FAIL: " & msg severity error;
            nf := nf + 1;
        end procedure;
        procedure w1 is begin wait until rising_edge(clk); end procedure;
        procedure io_wr(a : natural; d : natural) is
        begin
            io_req.address <= to_unsigned(16#060000# + a, 24); io_req.data <= std_logic_vector(to_unsigned(d, 8));
            io_req.write <= '1'; io_req.read <= '0'; w1; io_req.write <= '0';
            loop w1; exit when io_resp.ack = '1'; end loop;
            w1;
        end procedure;
        procedure io_rd(a : natural; d : out natural) is
        begin
            io_req.address <= to_unsigned(16#060000# + a, 24);
            io_req.read <= '1'; io_req.write <= '0'; w1; io_req.read <= '0';
            loop w1; exit when io_resp.ack = '1'; end loop;
            d := to_integer(unsigned(io_resp.data));
            w1;
        end procedure;
        procedure spi_wr(b : natural) is begin io_wr(0, b); end procedure;
        procedure spi_rd(b : out natural) is begin io_rd(0, b); end procedure;
        procedure send_cmd(cmd : natural; arg : natural; r1 : out natural) is
            variable b, c : natural;
            variable r : natural;
        begin
            spi_wr(16#FF#);
            io_wr(16#0C#, 0);
            spi_wr(16#40# + cmd);
            spi_wr((arg / 16777216) mod 256); spi_wr((arg / 65536) mod 256); spi_wr((arg / 256) mod 256); spi_wr(arg mod 256);
            io_rd(16#0C#, c);
            spi_wr(c);
            r := 255;
            for i in 1 to 12 loop
                spi_rd(b);
                if b < 128 then r := b; exit; end if;
            end loop;
            r1 := r;
        end procedure;
        procedure drain(maxb : natural) is
            variable b, ffs : natural := 0;
        begin
            ffs := 0;
            for i in 1 to maxb loop
                spi_rd(b);
                if b = 255 then ffs := ffs + 1; else ffs := 0; end if;
                exit when ffs >= 6;
            end loop;
        end procedure;
        procedure wr32(a : natural; d : natural) is
        begin
            io_wr(a, d mod 256); io_wr(a + 1, (d / 256) mod 256); io_wr(a + 2, (d / 65536) mod 256); io_wr(a + 3, (d / 16777216) mod 256);
        end procedure;

        -- one engine transfer. dirw: 0 read 1 write. returns the fault and the good count. The checks are made by the caller.
        procedure xfer(dirw : natural; n : natural; sec : natural; bufw : natural; rate : natural; smp : natural;
                       abort_at : integer; remove_at : integer; fault : out natural; errv : out natural; good : out natural;
                       cycles : out natural; collided : out boolean; act_kind : natural := 0; act_clk : natural := 0; act_len : natural := 0;
                       act_sel : integer := -1; act_val : natural := 0; act_frz : boolean := false) is
            variable r1, s, lo, hi, polls : natural := 0;
            variable t0 : natural;
            variable col : boolean := false;
            variable dum : natural;
            variable k_w, st_w, ph_w : integer;
            variable hit_w, special : boolean;
        begin
            io_wr(16#04#, rate); io_wr(16#14#, smp); io_wr(16#08#, 1);       -- speed, sample point, SSn held low
            if dirw = 0 then send_cmd(18, sec, r1); else send_cmd(25, sec, r1); end if;
            if r1 /= 0 and not in_calib then fail("R1 of the command " & integer'image(r1)); end if;
            wr32(16#20#, bufw * 4); io_wr(16#18#, n mod 256); io_wr(16#19#, n / 256);
            io_wr(16#24#, 40); io_wr(16#25#, 0); io_wr(16#26#, 90); io_wr(16#27#, 0);
            t0 := cyc;
            dirw_now <= dirw;
            if act_frz then mem_freeze <= true; end if;
            special := act_kind /= 0 and act_sel = 1 and act_val = 0;
            if special then
                -- the gap byte (tx_st 0) lasts three clocks after the start: the start is written by hand and the action lands act_clk clocks after the engine runs
                io_req.address <= to_unsigned(16#060010#, 24); io_req.data <= std_logic_vector(to_unsigned(1 + 2 * dirw, 8));
                io_req.write <= '1'; io_req.read <= '0'; w1; io_req.write <= '0';
                k_w := 0;
                loop w1; exit when <<signal .tb_sdstream.dut.eng_act : std_logic>> = '1' or k_w > 50; k_w := k_w + 1; end loop;
                for i in 1 to act_clk loop w1; end loop;
                case act_kind is
                when 1 => io_req.address <= to_unsigned(16#060010#, 24); io_req.data <= X"04"; io_req.write <= '1'; w1; io_req.write <= '0';
                when 2 => det_n <= '1'; removed <= true;
                when others => rst <= '1'; w1; w1; w1; rst <= '0'; w1;
                end case;
                for i in 1 to 12 loop w1; end loop;
            else
                if byte_before_start then io_wr(16#00#, 16#FF#); end if;      -- a register byte still on the wire when the start comes
                io_wr(16#10#, 1 + 2 * dirw);
                if byte_before_start then
                    busy_at_start := <<signal .tb_sdstream.dut.i_phy.busy_i : std_logic>>;
                    if busy_at_start /= '0' then fail("the start was accepted with a register byte on the wire"); end if;
                end if;
            end if;
            -- an action at an exact clock after the start: 1 abort, 2 card removed, 3 reset of the whole block
            if act_kind /= 0 and not special then
                if act_sel >= 0 then
                    -- wait until the engine is in the wanted state: 0 rx_st, 1 tx_st, 2 m_st, 3 the shifter's state (or give up after 300000 clocks)
                    k_w := 0;
                    loop
                        w1; k_w := k_w + 1;
                        st_w := <<signal .tb_sdstream.dut.dbg_st : integer>>;
                        ph_w := <<signal .tb_sdstream.dut.i_phy.dbg_state : integer>>;
                        case act_sel is
                        when 0 => hit_w := st_w mod 8 = act_val;
                        when 1 => hit_w := (st_w / 8) mod 8 = act_val;
                        when 2 => hit_w := st_w / 64 = act_val;
                        when 4 => hit_w := st_w mod 8 = 1 and to_integer(<<signal .tb_sdstream.dut.rx_i : unsigned(9 downto 0)>>) >= 509 and to_integer(<<signal .tb_sdstream.dut.good : unsigned(15 downto 0)>>) = n - 1;
                        when others => hit_w := ph_w = act_val;
                        end case;
                        exit when (hit_w and <<signal .tb_sdstream.dut.eng_act : std_logic>> = '1') or k_w > 300000;
                    end loop;
                end if;
                for i in 1 to act_clk loop w1; end loop;
                case act_kind is
                when 1 => io_wr(16#10#, 4);
                when 2 => det_n <= '1'; removed <= true;
                when 4 => mem_freeze <= true; for i in 1 to act_len loop w1; end loop; mem_freeze <= false;
                when 5 => det_n <= '1'; for i in 1 to act_len loop w1; end loop; det_n <= '0';       -- the switch bounces
                when others => rst <= '1'; w1; w1; w1; rst <= '0'; w1;
                end case;
                if act_frz then mem_freeze <= false; end if;
            end if;
            polls := 0;
            loop
                io_rd(16#10#, s);
                exit when (s mod 2) = 0;
                polls := polls + 1;
                if polls = 3 and ((g_mode = 0 and it mod 16 = 5) or force_col) and abort_at < 0 and remove_at < 0 and act_kind = 0 and inj_kind = 0 and n >= 4 then            -- the CPU touches DATA while the engine runs
                    io_rd(0, dum); io_wr(0, 16#55#); col := true;
                    io_wr(16#04#, 16#09#); io_wr(16#14#, (smp + 1) mod 4); io_wr(16#08#, 0); io_wr(16#10#, 1 + 2 * (1 - dirw));   -- locked while active; a second start is ignored
                end if;
                if polls = abort_at then io_wr(16#10#, 4); end if;
                if polls = remove_at then det_n <= '1'; removed <= true; end if;
                if cyc - t0 > 60000000 then
                    fail("engine does not finish: tok_wait " & std_logic'image(<<signal .tb_sdstream.dut.tok_wait : std_logic>>) &
                         " tx_left " & integer'image(to_integer(<<signal .tb_sdstream.dut.tx_left : unsigned(9 downto 0)>>)) &
                         " infl " & integer'image(to_integer(<<signal .tb_sdstream.dut.infl : unsigned(1 downto 0)>>)) &
                         " cnt " & integer'image(to_integer(<<signal .tb_sdstream.dut.cnt : unsigned(4 downto 0)>>)) &
                         " rx_i " & integer'image(to_integer(<<signal .tb_sdstream.dut.rx_i : unsigned(9 downto 0)>>)) &
                         " good " & integer'image(to_integer(<<signal .tb_sdstream.dut.good : unsigned(15 downto 0)>>)) &
                         " stopping " & std_logic'image(<<signal .tb_sdstream.dut.stopping : std_logic>>) &
                         " eng_valid " & std_logic'image(<<signal .tb_sdstream.dut.eng_valid : std_logic>>)); exit; end if;
            end loop;
            cycles := cyc - t0;
            io_rd(16#10#, s);
            fault := s / 16;
            io_rd(16#11#, errv);
            io_rd(16#1A#, lo); io_rd(16#1B#, hi); good := lo + 256 * hi;
            if col then
                if (s / 8) mod 2 /= 1 then fail("collision flag not set"); end if;
                -- the writes of the CPU while active were acknowledged and dropped: SPEED, SMP and CTRL still hold what the transfer started with
                io_rd(16#04#, dum); if dum /= rate then fail("SPEED changed while the engine ran: " & integer'image(dum)); end if;
                io_rd(16#14#, dum); if dum /= smp then fail("SMP changed while the engine ran: " & integer'image(dum)); end if;
                io_rd(16#08#, dum); if dum mod 2 /= 1 then fail("CTRL changed while the engine ran: " & integer'image(dum)); end if;
            end if;
            collided := col;
        end procedure;

        procedure finish_card(dirw : natural; fault : natural) is
            variable r1 : natural;
        begin
            if dirw = 1 and fault = 0 then
                spi_wr(16#FD#); drain(4500);
            else
                if dirw = 1 and (fault = 7 or fault = 6 or fault = 9) then
                    -- an aborted write may stand inside a block: the card still wants its bytes; 0xFF fills it up (CRC error response, block dropped)
                    for i in 1 to 520 loop spi_wr(16#FF#); end loop;
                end if;
                send_cmd(12, 0, r1); drain(4500);
            end if;
            io_wr(16#08#, 0);
        end procedure;

        procedure check_read(n : natural; sec : natural; bufw : natural; good : natural; fault : natural; canary : natural) is
            variable w : std_logic_vector(31 downto 0);
            variable bad : boolean;
        begin
            for blk in 0 to n - 1 loop
                for wi in 0 to 127 loop
                    w := ddr.get(bufw + blk * 128 + wi);
                    if blk < good then
                        for l in 0 to 3 loop
                            if to_integer(unsigned(w(8 * l + 7 downto 8 * l))) /= card_store.get(sec + blk, wi * 4 + l) then
                                fail("read data differs in block " & integer'image(blk) & " word " & integer'image(wi)); return;
                            end if;
                        end loop;
                    elsif blk > good then
                        if w /= std_logic_vector(to_unsigned(canary, 32)) then fail("memory written beyond the good block, block " & integer'image(blk)); return; end if;
                    end if;
                end loop;
            end loop;
            for k in 1 to 256 loop
                if ddr.get(bufw - k) /= std_logic_vector(to_unsigned(canary, 32)) or ddr.get(bufw + n * 128 + k - 1) /= std_logic_vector(to_unsigned(canary, 32)) then
                    fail("guard words damaged"); return;
                end if;
            end loop;
        end procedure;

        procedure check_card(n : natural; sec : natural; bufw : natural; ga : natural; canary : natural) is
            variable same : boolean;
            variable w : std_logic_vector(31 downto 0);
        begin
                    for blk in 0 to n - 1 loop
                same := true;
                for o in 0 to 511 loop
                    w := ddr.get(bufw + blk * 128 + o / 4);
                    if card_store.get(sec + blk, o) /= to_integer(unsigned(w(8 * (o mod 4) + 7 downto 8 * (o mod 4)))) then same := false; end if;
                end loop;
                if blk < ga then
                    if not same then fail("block " & integer'image(blk) & " good but not on the card"); end if;
                elsif blk > ga then
                    for o in 0 to 511 loop
                        if card_store.get(sec + blk, o) /= snap(blk * 512 + o) then
                            fail("block " & integer'image(blk) & " beyond the good one changed on the card"); exit;
                        end if;
                    end loop;
                else
                    for o in 0 to 511 loop
                        w := ddr.get(bufw + blk * 128 + o / 4);
                        if card_store.get(sec + blk, o) /= snap(blk * 512 + o) and
                           card_store.get(sec + blk, o) /= to_integer(unsigned(w(8 * (o mod 4) + 7 downto 8 * (o mod 4)))) then
                            fail("the block of the fault holds neither the old nor the new data"); exit;
                        end if;
                    end loop;
                end if;
            end loop;
            for k in 1 to 256 loop
                if ddr.get(bufw - k) /= std_logic_vector(to_unsigned(canary, 32)) then fail("guard before the buffer changed"); exit; end if;
            end loop;

        end procedure;

        -- calibration: the sample points that read a block with a good CRC16
        procedure calibrate is
            variable fa, ea, ga, cy : natural;
            variable col : boolean;
            variable lo, hi : integer;
            variable okv : std_logic_vector(3 downto 0);
        begin
            in_calib := true;
            for ri in 0 to 1 loop
                for d in 0 to 16 loop
                    dly <= d * 1 ns; w1; w1;
                    okv := "0000";
                    for sp in 0 to 3 loop
                        ddr.fill(16#10000# - 256, 256 + 128 + 256, 16#7E57#);
                        xfer(0, 1, 5, 16#10000#, 1 + 2 * ri, sp, -1, -1, fa, ea, ga, cy, col);
                        finish_card(0, fa);
                        if fa = 0 and ga = 1 then okv(sp) := '1'; end if;
                        -- a sample point outside the working range gives a fault, never wrong data counted as good
                        check_read(1, 5, 16#10000#, ga, fa, 16#7E57#);
                        if fa /= 0 then n_bad_flt := n_bad_flt + 1; end if;
                    end loop;
                    -- the middle of the longest run of passing points
                    lo := -1; hi := -1;
                    for sp in 0 to 3 loop
                        if okv(sp) = '1' then
                            if lo < 0 then lo := sp; end if;
                            hi := sp;
                        end if;
                    end loop;
                    smp_ok(ri, d) := okv;
                    if lo < 0 then smp_best(ri, d) := -1; else smp_best(ri, d) := (lo + hi) / 2; end if;
                    report "calibration rate " & integer'image(1 + 2 * ri) & " dly " & integer'image(d) & " ns: pass " &
                           integer'image(to_integer(unsigned'("" & okv(0)) )) & " map " & to_string(okv) & " -> smp " & integer'image(smp_best(ri, d));
                end loop;
            end loop;
            in_calib := false;
        end procedure;


        -- a transfer set up the way the random run does (buffer, canaries, card timing), then run and checked. act_kind/act_clk/act_len as in xfer.
        procedure one_transfer(dirw : natural; n : natural; rate : natural; act_kind : natural; act_clk : natural; act_len : natural;
                               expect_fault : integer; busy_n : natural; tag : string;
                               act_sel : integer := -1; act_val : natural := 0; act_frz : boolean := false;
                               expect_good : integer := -1; force_dly : integer := -1; force_sp : integer := -1) is
            variable sec, bufw, sp, dly_i, canary : natural;
            variable fa, ea, ga, cy : natural;
            variable col : boolean;
            variable wi : natural;
        begin
            it := it + 1;
            sec := 8 + rng.rnd(NSEC - 300);
            bufw := 16#10000# + 256 + rng.rnd(512);
            dly_i := rng.rnd(17);
            while smp_best((rate - 1) / 2, dly_i) < 0 loop dly_i := rng.rnd(17); end loop;
            if force_dly >= 0 then dly_i := force_dly; end if;
            dly <= dly_i * 1 ns; sp := smp_best((rate - 1) / 2, dly_i);
            if force_sp >= 0 then sp := force_sp; end if;
            ncr <= rng.rnd(3); nac <= rng.rnd(30); nac_next <= rng.rnd(3); busy_len <= busy_n; stuff <= rng.rnd(256);
            inj_kind <= 0; inj_blk <= 0; w1; w1;
            canary := 16#2A5E0000# + it;
            ddr.fill(bufw - 256, 256, canary); ddr.fill(bufw + n * 128, 256, canary);
            if dirw = 0 then ddr.fill(bufw, n * 128, canary);
            else
                for k in 0 to n * 128 - 1 loop ddr.put(bufw + k, std_logic_vector(to_unsigned(rng.rnd(32768) * 65536 + rng.rnd(65536), 32)), "1111"); end loop;
                for blk in 0 to n - 1 loop for o in 0 to 511 loop snap(blk * 512 + o) := card_store.get(sec + blk, o); end loop; end loop;
            end if;
            xfer(dirw, n, sec, bufw, rate, sp, -1, -1, fa, ea, ga, cy, col, act_kind, act_clk, act_len, act_sel, act_val, act_frz);
            if act_kind = 3 then
                -- the block was reset: the registers are at their reset values, the card was cut off where it was
                io_rd(16#04#, wi); if wi /= 16#F4# then fail(tag & ": SPEED after reset " & integer'image(wi)); end if;
                io_rd(16#10#, wi); if wi mod 16 /= 0 then fail(tag & ": STATUS after reset " & integer'image(wi)); end if;
                io_wr(16#04#, rate); io_wr(16#08#, 1);
                fa := 7;
            elsif expect_fault >= 0 then
                if fa /= expect_fault then fail(tag & ": fault " & integer'image(fa) & " expected " & integer'image(expect_fault)); end if;
            elsif act_kind = 1 then
                if not (fa = 0 or fa = 7) then fail(tag & ": abort gave fault " & integer'image(fa)); end if;
            elsif act_kind = 2 then
                -- the card detect counts after 4 ms steady (review finding d): until then a card that is gone gives garbage, so any fault of the card's side may come first
                if fa = 0 or fa = 6 or (fa >= 1 and fa <= 5) then null; else fail(tag & ": removal gave fault " & integer'image(fa)); end if;
            else
                if fa /= 0 then fail(tag & ": fault " & integer'image(fa)); end if;
            end if;
            if expect_good >= 0 and ga /= expect_good then fail(tag & ": GOOD " & integer'image(ga) & " expected " & integer'image(expect_good)); end if;
            if fa = 0 and ga /= n then fail(tag & ": finished with a short count " & integer'image(ga) & " of " & integer'image(n)); end if;
            if ga > n then fail(tag & ": good beyond n"); end if;
            io_rd(16#10#, wi);
            if act_kind /= 3 and (wi mod 2 /= 0 or (wi / 2) mod 2 /= 1) then fail(tag & ": STATUS " & integer'image(wi) & " (active or not done)"); end if;
            if dirw = 0 then
                if act_kind = 3 then
                    -- a reset drops the words still in the FIFO: only that nothing was written outside the buffer
                    for k in 1 to 256 loop
                        if ddr.get(bufw - k) /= std_logic_vector(to_unsigned(canary, 32)) or ddr.get(bufw + n * 128 + k - 1) /= std_logic_vector(to_unsigned(canary, 32)) then
                            fail(tag & ": guard words damaged after a reset"); exit;
                        end if;
                    end loop;
                else
                    check_read(n, sec, bufw, ga, fa, canary);
                end if;
            else
                check_card(n, sec, bufw, ga, canary);
            end if;
            if act_kind = 2 and removed then det_n <= '0'; removed <= false; for i in 1 to 8000 loop w1; end loop; end if;
            if fa = 0 and expect_fault < 0 then n_ok_chk := n_ok_chk + 1; end if;
            finish_card(dirw, fa);
            -- the card must be usable again: one block read
            if act_kind /= 0 then
                ddr.fill(16#10000# - 256, 256 + 128 + 256, 16#7E57#);
                xfer(0, 1, 5, 16#10000#, rate, sp, -1, -1, fa, ea, ga, cy, col);
                if fa /= 0 or ga /= 1 then fail(tag & ": card not usable after it, fault " & integer'image(fa)); end if;
                check_read(1, 5, 16#10000#, ga, fa, 16#7E57#);
                finish_card(0, fa);
            end if;
        end procedure;

        -- aborts, removals and resets at random clocks (and many in the first 500 clocks), every state of the engine
        procedure sweep(dirw : natural; kind : natural; nit : natural) is
            variable n, rate, span, t, tg, sel, val : natural;
            variable frz : boolean;
            variable ntg : natural;
        begin
            if dirw = 0 then ntg := 6; else ntg := 13; end if;
            for i in 1 to nit loop
                n := 1 + rng.rnd(3);
                rate := 1; if rng.rnd(4) = 0 then rate := 3; end if;
                span := n * 17000 * ((rate + 1) / 2) + 2000;
                frz := false; sel := 9; val := 0;
                -- every second iteration waits for a state of the engine (all of them in turn), the others take a random clock
                if i mod 2 = 0 then
                    tg := (i / 2) mod ntg;
                    if dirw = 0 then
                        case tg is
                        when 0 => sel := 0; val := 0;
                        when 1 => sel := 0; val := 1;
                        when 2 => sel := 0; val := 2;
                        when 3 => sel := 2; val := 1;
                        when 4 => sel := 3; val := 4; frz := true;
                        when others => sel := 3; val := 1;
                        end case;
                    else
                        case tg is
                        when 0 => sel := 0; val := 3;
                        when 1 => sel := 0; val := 4;
                        when 2 => sel := 0; val := 5;
                        when 3 | 4 | 5 | 6 | 7 | 8 => sel := 1; val := tg - 3;     -- tx_st 0 (the gap byte) lasts three clocks: only a removal or a reset reaches it
                        when 9 => sel := 2; val := 1;
                        when 10 => sel := 2; val := 2;
                        when 11 => sel := 3; val := 4; frz := true;
                        when others => sel := 3; val := 1;
                        end case;
                    end if;
                    t := rng.rnd(4);
                    if sel = 1 and val = 0 then t := 0; end if;
                    one_transfer(dirw, n, rate, kind, t, 0, -1, 5 + rng.rnd(35), "sweep dir " & integer'image(dirw) & " kind " & integer'image(kind) & " state " & integer'image(sel) & ":" & integer'image(val),
                                 sel, val, frz);
                else
                    if rng.rnd(3) = 0 then t := rng.rnd(500); else t := rng.rnd(span); end if;
                    one_transfer(dirw, n, rate, kind, t, 0, -1, rng.rnd(40), "sweep dir " & integer'image(dirw) & " kind " & integer'image(kind) & " t " & integer'image(t));
                end if;
            end loop;
        end procedure;

        -- sample points far outside the working range: faults, never wrong data counted as good
        procedure bad_points is
            variable fa, ea, ga, cy : natural;
            variable col : boolean;
        begin
            in_calib := true;
            for ri in 0 to 1 loop
                for d in 0 to 7 loop
                    dly <= (20 + d * 4) * 1 ns; w1; w1;
                    for sp in 0 to 3 loop
                        ddr.fill(16#10000# - 256, 256 + 128 + 256, 16#7E57#);
                        xfer(0, 1, 5, 16#10000#, 1 + 2 * ri, sp, -1, -1, fa, ea, ga, cy, col);
                        finish_card(0, fa);
                        check_read(1, 5, 16#10000#, ga, fa, 16#7E57#);
                        if fa /= 0 then n_bad_flt := n_bad_flt + 1; else n_ok_chk := n_ok_chk + 1; end if;
                    end loop;
                end loop;
            end loop;
            in_calib := false;
        end procedure;

        -- a start the block must refuse at once (fault 8) or because the card is gone (fault 6): nothing is sent, nothing is written
        procedure refused(addr : natural; n : natural; speed : natural; ctrl : natural; expect : natural; tag : string) is
            variable s0, s1, f : natural;
        begin
            io_wr(16#04#, speed); io_wr(16#08#, ctrl);
            wr32(16#20#, addr); io_wr(16#18#, n mod 256); io_wr(16#19#, n / 256);
            ddr.fill(16#10000#, 256, 16#2BAD0BAD#);
            io_wr(16#10#, 1);
            for i in 1 to 50 loop w1; end loop;
            io_rd(16#10#, s0);
            if s0 mod 2 /= 0 or (s0 / 2) mod 2 /= 1 or s0 / 16 /= expect then fail(tag & ": status " & integer'image(s0) & " expected fault " & integer'image(expect) & " done"); end if;
            for k in 0 to 255 loop
                if ddr.get(16#10000# + k) /= std_logic_vector(to_unsigned(16#2BAD0BAD#, 32)) then fail(tag & ": memory touched"); exit; end if;
            end loop;
            io_wr(16#04#, 1); io_wr(16#08#, 0);
        end procedure;

        procedure directed(rate_pick : natural) is
            variable fa, ea, ga, cy, s0 : natural;
            variable col : boolean;
        begin
            -- 256 blocks, both directions, both rates (the BLOCKS high byte)
            for rr in 0 to 1 loop
                for dd in 0 to 1 loop
                    nac <= 5; nac_next <= 0; ncr <= 1; busy_len <= 3;
                    one_transfer(dd, 256, 1 + 2 * rr, 0, 0, 0, -1, 3, "256 blocks dir " & integer'image(dd) & " rate " & integer'image(1 + 2 * rr));
                end loop;
            end loop;
            -- a memory that does not answer for 100 ms (inside the 128 ms limit): back-pressure only, no fault, all data right
            for dd in 0 to 1 loop
                one_transfer(dd, 2, 1, 4, 300, 100 * 1000, -1, 3, "memory silent 100 ms dir " & integer'image(dd));
            end loop;
            -- a memory that does not answer for 200 ms: fault 9 and the engine ends (a read used to hang with its FIFO full)
            for dd in 0 to 1 loop
                one_transfer(dd, 2, 1, 4, 300, 200 * 1000, 9, 3, "memory silent 200 ms dir " & integer'image(dd));
            end loop;
            -- review finding a: a memory that stops answering in the last block of a read, after its CRC is good (words of it still in the FIFO):
            -- fault 9, and that block is not counted (its words never reached the memory)
            one_transfer(0, 2, 1, 4, 0, 200 * 1000, 9, 3, "memory silent at the end of the last block", 4, 0, false, 1);
            -- review finding b: a start while a register byte is on the wire waits until the shifter is free
            byte_before_start := true;
            for dd in 0 to 1 loop
                one_transfer(dd, 2, 1, 0, 0, 0, -1, 3, "byte on the wire at the start dir " & integer'image(dd));
            end loop;
            byte_before_start := false;
            -- review finding c: every sample point that works, both speeds, a read and a write (the answer to the last byte and the token of the next block are attributed by the byte count)
            for ri in 0 to 1 loop
                for d in 0 to 16 loop
                    if d = 0 or d = 5 or d = 10 or d = 16 then
                        for spx in 0 to 3 loop
                            if smp_ok(ri, d)(spx) = '1' then
                                for dd in 0 to 1 loop
                                    one_transfer(dd, 2, 1 + 2 * ri, 0, 0, 0, -1, 3, "sample point " & integer'image(spx) & " rate " & integer'image(1 + 2 * ri) & " dly " & integer'image(d) & " dir " & integer'image(dd), -1, 0, false, 2, d, spx);
                                end loop;
                            end if;
                        end loop;
                    end if;
                end loop;
            end loop;
            -- review finding d: the switch bounces (1 and 2 ms) inside a transfer: no fault; a removal that stays (10 ms) in a long transfer: fault 6
            for dd in 0 to 1 loop
                one_transfer(dd, 3, 1, 5, 20000, 1000, -1, 3, "card detect bounce 1 ms dir " & integer'image(dd));
                one_transfer(dd, 3, 1, 5, 30000, 2000, -1, 3, "card detect bounce 2 ms dir " & integer'image(dd));
                one_transfer(dd, 8, 1, 2, 3000, 0, 6, 3, "card removed for good dir " & integer'image(dd));
            end loop;
            -- refused starts
            io_wr(16#08#, 1);
            refused(16#10000# * 4, 0, 1, 1, 8, "BLOCKS 0");
            refused(16#10000# * 4 + 2, 1, 1, 1, 8, "ADDR not aligned");
            refused(16#04000000#, 1, 1, 1, 8, "ADDR at 64 MiB");
            refused(16#03FFFE00#, 2, 1, 1, 8, "range ends one block past 64 MiB");
            refused(16#03FFFC00#, 2 + 65533, 1, 1, 8, "BLOCKS 65535 from 64 MiB - 1 KiB");
            refused(16#10000# * 4, 1, 0, 1, 8, "SPEED 0");
            refused(16#10000# * 4, 1, 1, 0, 8, "SSn not held");
            refused(16#10000# * 4, 1, 1, 3, 8, "SSn held high");
            det_n <= '1'; removed <= true; for i in 1 to 8000 loop w1; end loop;
            refused(16#10000# * 4, 1, 1, 1, 6, "card removed");
            det_n <= '0'; removed <= false; for i in 1 to 8000 loop w1; end loop;
            -- the last block that fits: ends exactly at 64 MiB (the model's memory wraps, the data are compared there)
            nac <= 5; nac_next <= 0; ncr <= 1; busy_len <= 3; stuff <= 0; inj_kind <= 0; dly <= 4 ns;
            ddr.fill(16#FFFF80# - 256, 256 + 128 + 256, 16#5EED#);
            xfer(0, 1, 77, 16#FFFF80#, 1, smp_best(0, 4), -1, -1, fa, ea, ga, cy, col);
            if fa /= 0 or ga /= 1 then fail("the last block below 64 MiB: fault " & integer'image(fa)); end if;
            check_read(1, 77, 16#FFFF80#, ga, fa, 16#5EED#);
            finish_card(0, fa);
            -- registers while the engine runs (SPEED, SMP, CTRL, DATA, a second start): the transfer is unharmed, the flag is set
            force_col := true;
            for dd in 0 to 1 loop
                one_transfer(dd, 4, 1, 0, 0, 0, -1, 3, "register writes while active dir " & integer'image(dd));
            end loop;
            force_col := false;
            -- an ABORT with the engine idle changes nothing
            io_rd(16#10#, s0); io_wr(16#10#, 4); for i in 1 to 20 loop w1; end loop; io_rd(16#10#, fa);
            if s0 /= fa then fail("abort while idle changed the status " & integer'image(s0) & " -> " & integer'image(fa)); end if;
        end procedure;

        procedure coverage_report is
            variable miss : natural := 0;
            variable cnt_rx, cnt_tx, cnt_m : natural;
        begin
            -- every state value at least once, per direction
            for dd in 0 to 1 loop
                for r in 0 to 6 loop
                    cnt_rx := 0;
                    for t in 0 to 5 loop for mm in 0 to 2 loop cnt_rx := cnt_rx + cov(256 * dd + 64 * mm + 8 * t + r); end loop; end loop;
                    report "abort coverage dir " & integer'image(dd) & " rx_st " & integer'image(r) & ": " & integer'image(cnt_rx);
                    if cnt_rx = 0 and ((dd = 0 and (r = 0 or r = 1 or r = 2)) or (dd = 1 and (r = 3 or r = 4 or r = 5))) then fail("no abort ever landed in rx_st " & integer'image(r) & " dir " & integer'image(dd)); end if;
                end loop;
                for t in 0 to 5 loop
                    cnt_tx := 0;
                    for r in 0 to 6 loop for mm in 0 to 2 loop cnt_tx := cnt_tx + cov(256 * dd + 64 * mm + 8 * t + r); end loop; end loop;
                    report "abort coverage dir " & integer'image(dd) & " tx_st " & integer'image(t) & ": " & integer'image(cnt_tx);
                    -- tx_st 0 (the three clocks of the gap byte) is reached by a removal only, and a removal is counted after 4 ms since the card detect is debounced: nothing outside a reset lands there any more
                    if cnt_tx = 0 and dd = 1 and t /= 0 then fail("no abort ever landed in tx_st " & integer'image(t) & " (write)"); end if;
                end loop;
                for mm in 0 to 2 loop
                    cnt_m := 0;
                    for r in 0 to 6 loop for t in 0 to 5 loop cnt_m := cnt_m + cov(256 * dd + 64 * mm + 8 * t + r); end loop; end loop;
                    report "abort coverage dir " & integer'image(dd) & " m_st " & integer'image(mm) & ": " & integer'image(cnt_m);
                    if cnt_m = 0 and not (dd = 0 and mm = 2) then fail("no abort ever landed in m_st " & integer'image(mm) & " dir " & integer'image(dd)); end if;
                end loop;
                for ph in 0 to 4 loop
                    report "abort coverage dir " & integer'image(dd) & " phy state " & integer'image(ph) & ": " & integer'image(pcov(5 * dd + ph));
                    if pcov(5 * dd + ph) = 0 and (ph = 1 or ph = 4) then fail("no abort ever landed in phy state " & integer'image(ph) & " dir " & integer'image(dd)); end if;
                end loop;
            end loop;
        end procedure;


        -- the CPU's data port (g_dc = 1): one access as the core makes it (taken in a clock with ena_i, its data in a later one)
        procedure cpu_acc(addr : natural; sel : std_logic_vector(3 downto 0); we : std_logic; wd : std_logic_vector(31 downto 0); rd : out std_logic_vector(31 downto 0)) is
            variable k : natural := 0;
        begin
            c_req <= (dat_o => wd, adr_o => std_logic_vector(to_unsigned(addr, 32)), sel_o => sel, we_o => we, ena_o => '1');
            loop
                w1; exit when c_resp.ena_i = '1';
                k := k + 1; if k > 20000 then fail("CPU access not taken"); exit; end if;
            end loop;
            c_req.ena_o <= '0';
            k := 0;
            loop
                w1;
                if c_resp.ena_i = '1' then rd := c_resp.dat_i; exit; end if;
                k := k + 1; if k > 20000 then fail("CPU access without data"); rd := (others => 'X'); exit; end if;
            end loop;
        end procedure;
        procedure cpu_st(wordi : natural; sel : std_logic_vector(3 downto 0); d : std_logic_vector(31 downto 0)) is
            variable x : std_logic_vector(31 downto 0);
        begin cpu_acc(wordi * 4, sel, '1', d, x); end procedure;
        procedure cpu_ld(wordi : natural; rd : out std_logic_vector(31 downto 0)) is
        begin cpu_acc(wordi * 4, "1111", '0', X"00000000", rd); end procedure;

        -- the data cache against the DMA of the engine: what the CPU has cached is not served stale after a DMA read, a DMA write takes what the CPU stored
        procedure dc_iteration(dirw : natural; n : natural; variant : natural) is
            variable sec, bufw, canary : natural;
            variable fa, ea, ga, cy : natural;
            variable col : boolean;
            variable w, x : std_logic_vector(31 downto 0);
            type t_exp is array (0 to 1023) of std_logic_vector(31 downto 0);
            variable ex : t_exp;
            variable sel : std_logic_vector(3 downto 0);
            variable want : std_logic_vector(31 downto 0);
            variable cardb : integer;
        begin
            it := it + 1;
            sec := 8 + rng.rnd(NSEC - 300);
            bufw := 16#20000# + 64 + rng.rnd(1024);
            canary := 16#3C0DE000# + it;
            nac <= rng.rnd(6); nac_next <= rng.rnd(2); ncr <= rng.rnd(3); busy_len <= rng.rnd(10); stuff <= rng.rnd(256);
            inj_kind <= 0; inj_blk <= 0; dly <= 4 ns; w1; w1;
            -- the buffer and its guards through the CPU (the cache is coherent with these stores), then every word loaded: now cached
            for k in 0 to n * 128 - 1 loop ex(k) := std_logic_vector(to_unsigned(canary + k * 3, 32)); end loop;
            for k in -64 to n * 128 + 63 loop
                if k < 0 or k >= n * 128 then cpu_st(bufw + k, "1111", std_logic_vector(to_unsigned(canary, 32)));
                else cpu_st(bufw + k, "1111", ex(k)); end if;
            end loop;
            for k in -64 to n * 128 + 63 loop cpu_ld(bufw + k, w); end loop;
            if dirw = 0 then
                xfer(0, n, sec, bufw, 1, 1, -1, -1, fa, ea, ga, cy, col);
                if fa /= 0 or ga /= n then fail("dc read: fault " & integer'image(fa)); end if;
                for k in -64 to n * 128 + 63 loop
                    cpu_ld(bufw + k, w);
                    if k < 0 or k >= n * 128 then want := std_logic_vector(to_unsigned(canary, 32));
                    else
                        for l in 0 to 3 loop want(8 * l + 7 downto 8 * l) := std_logic_vector(to_unsigned(card_store.get(sec + k / 128, (k mod 128) * 4 + l), 8)); end loop;
                    end if;
                    if w /= want then fail("dc read it " & integer'image(it) & ": the CPU sees " & to_hstring(w) & " at word " & integer'image(k) & ", the card gave " & to_hstring(want)); exit; end if;
                end loop;
                finish_card(0, fa);
            else
                -- the CPU stores new data (whole words and single lanes) over cached lines, and the engine sends them at once
                for k in 0 to n * 128 - 1 loop
                    case rng.rnd(4) is
                    when 0 => sel := "1111";
                    when 1 => sel := "0011";
                    when 2 => sel := "1000";
                    when others => sel := "1111";
                    end case;
                    w := std_logic_vector(to_unsigned(rng.rnd(32768) * 65536 + rng.rnd(65536), 32));
                    cpu_st(bufw + k, sel, w);
                    for l in 0 to 3 loop if sel(l) = '1' then ex(k)(8 * l + 7 downto 8 * l) := w(8 * l + 7 downto 8 * l); end if; end loop;
                end loop;
                if variant = 1 then cpu_ld(bufw + n * 128 - 1, w); end if;            -- the read-back the driver does
                if variant = 2 then for i in 1 to 300 loop w1; end loop; end if;
                for blk in 0 to n - 1 loop for o in 0 to 511 loop snap(blk * 512 + o) := card_store.get(sec + blk, o); end loop; end loop;
                xfer(1, n, sec, bufw, 1, 1, -1, -1, fa, ea, ga, cy, col);
                if fa /= 0 or ga /= n then fail("dc write: fault " & integer'image(fa)); end if;
                for blk in 0 to n - 1 loop
                    for o in 0 to 511 loop
                        cardb := card_store.get(sec + blk, o);
                        if cardb /= to_integer(unsigned(ex(blk * 128 + o / 4)(8 * (o mod 4) + 7 downto 8 * (o mod 4)))) then
                            fail("dc write it " & integer'image(it) & " variant " & integer'image(variant) & ": the card has " & integer'image(cardb) & " at block " & integer'image(blk) & " byte " & integer'image(o) &
                                 ", the CPU stored " & integer'image(to_integer(unsigned(ex(blk * 128 + o / 4)(8 * (o mod 4) + 7 downto 8 * (o mod 4)))))); exit;
                        end if;
                    end loop;
                end loop;
                finish_card(1, fa);
            end if;
        end procedure;

        variable dirw, n, sec, bufw, rate, sp, kind, ib, canary : natural;
        variable ab, rm : integer;
        variable fa, ea, ga, cy : natural;
        variable col : boolean;
        variable expf, expg : natural;
        variable w : std_logic_vector(31 downto 0);
        variable dly_i : natural;
        variable same : boolean;
        variable okcnt : natural := 0;
    begin
        rng.seed(seed_v);
        ddr.init(g_seed);
        card_store.init;
        rst <= '1'; for i in 1 to 5 loop w1; end loop; rst <= '0'; for i in 1 to 5 loop w1; end loop;
        it := 0;
        -- the capability byte, and that old registers still answer
        io_rd(16#1C#, v);
        if v /= 16#A6# then fail("capability byte"); end if;
        io_rd(16#08#, v);
        if v /= 16#06# then fail("control register at reset reads " & integer'image(v)); end if;

        if g_mode = 1 then
            nac <= 0; nac_next <= 0; ncr <= 0; busy_len <= 0;
            for d in 0 to 1 loop
                for rr in 0 to 1 loop
                    dly <= 6 ns; w1;
                    sp := 1;
                    for dd in 0 to 1 loop
                        ddr.fill(16#10000#, 128 * 64 + 512, 16#C0DE#);
                        xfer(dd, 64, 40, 16#10100#, 1 + 2 * rr, sp, -1, -1, fa, ea, ga, cy, col);
                        finish_card(dd, fa);
                        report "THROUGHPUT dir " & integer'image(dd) & " rate " & integer'image(1 + 2 * rr) & " load " & integer'image(g_load) &
                               ": fault " & integer'image(fa) & " good " & integer'image(ga) & " cycles " & integer'image(cy) &
                               " = " & integer'image((64 * 512 * 10000) / cy) & " x0.01 MB/s";
                    end loop;
                end loop;
            end loop;


        elsif g_mode = 3 then
            -- the data cache in front of the memory bus: the real rv_dcache and bus_converter, g_dc = 1
            for it_i in 1 to g_iters loop
                dc_iteration(rng.rnd(2), 1 + rng.rnd(3), rng.rnd(3));
                if it_i mod 25 = 0 then report "dc iteration " & integer'image(it_i) & " fails " & integer'image(nf); end if;
            end loop;
            report "data cache: hits " & integer'image(to_integer(unsigned(stat_hit))) & " (upper bits) misses " & integer'image(to_integer(unsigned(stat_miss)));
        elsif g_mode = 2 then
            calibrate;
            bad_points;
            report "bad sample points: " & integer'image(n_bad_flt) & " reads with a fault, " & integer'image(n_ok_chk) & " reads that claimed good and were right";
            directed(0);
            for dd in 0 to 1 loop
                for kk in 1 to 3 loop
                    sweep(dd, kk, g_iters);
                end loop;
            end loop;
            coverage_report;
            if sck_bad /= 0 then fail("SCK stood still inside a byte: " & integer'image(sck_bad) & " times"); end if;
        else
            calibrate;
            for it_i in 1 to g_iters loop
                it := it_i;
                dirw := rng.rnd(2);
                if rng.rnd(10) < 8 then n := 1 + rng.rnd(8); elsif rng.rnd(20) = 0 then n := 64 + rng.rnd(64); else n := 1 + rng.rnd(40); end if;
                sec := 8 + rng.rnd(NSEC - 300);
                bufw := 16#10000# + 256 + rng.rnd(512);
                rate := 1; if rng.rnd(10) < 3 then rate := 3; end if;
                -- a delay with a working sample point
                dly_i := rng.rnd(17);
                while smp_best((rate - 1) / 2, dly_i) < 0 loop dly_i := rng.rnd(17); end loop;
                dly <= dly_i * 1 ns; sp := smp_best((rate - 1) / 2, dly_i);
                ncr <= rng.rnd(3); nac <= rng.rnd(30); nac_next <= rng.rnd(3); busy_len <= rng.rnd(30); stuff <= rng.rnd(256);
                kind := 0; ib := 0; ab := -1; rm := -1;
                v := rng.rnd(100);
                if v < 30 then
                    kind := 1 + 3 * dirw + rng.rnd(3); ib := rng.rnd(n + 1);
                elsif v < 38 then ab := 1 + rng.rnd(40);
                elsif v < 42 then rm := 1 + rng.rnd(40);
                end if;
                inj_kind <= kind; inj_blk <= ib; w1; w1;
                report "it " & integer'image(it) & ": dir " & integer'image(dirw) & " n " & integer'image(n) & " sec " & integer'image(sec) & " rate " & integer'image(rate) & " dly " & integer'image(dly_i) &
                       " smp " & integer'image(sp) & " kind " & integer'image(kind) & " blk " & integer'image(ib) & " abort " & integer'image(ab) & " remove " & integer'image(rm) &
                       " ncr " & integer'image(ncr) & " nac " & integer'image(nac) & " busy " & integer'image(busy_len);
                canary := 16#2A5E0000# + it;
                -- the buffer: canary on a read, random source data on a write, guards both
                ddr.fill(bufw - 256, 256, canary); ddr.fill(bufw + n * 128, 256, canary);
                if dirw = 0 then ddr.fill(bufw, n * 128, canary);
                else
                    for wi in 0 to n * 128 - 1 loop ddr.put(bufw + wi, std_logic_vector(to_unsigned(rng.rnd(32768) * 65536 + rng.rnd(65536), 32)), "1111"); end loop;
                end if;
                if dirw = 1 then
                    for blk in 0 to n - 1 loop for o in 0 to 511 loop snap(blk * 512 + o) := card_store.get(sec + blk, o); end loop; end loop;
                end if;
                xfer(dirw, n, sec, bufw, rate, sp, ab, rm, fa, ea, ga, cy, col);
                -- expected
                expf := 0; expg := n;
                if kind /= 0 and ib < n then
                    case kind is
                    when 1 => expf := 3; expg := ib;
                    when 2 => expf := 2; expg := ib;
                    when 3 => expf := 1; expg := ib;
                    when 4 => expf := 4; expg := ib;
                    when 5 => expf := 4; expg := ib;
                    when others => expf := 5; expg := ib;
                    end case;
                    if fa /= expf or ga /= expg then fail("it " & integer'image(it) & " dir " & integer'image(dirw) & " kind " & integer'image(kind) & " blk " & integer'image(ib) & " n " & integer'image(n) &
                        ": fault " & integer'image(fa) & " good " & integer'image(ga) & " expected " & integer'image(expf) & " " & integer'image(expg)); end if;
                    if kind = 2 and ea /= 16#08# then fail("error token value " & integer'image(ea)); end if;
                    if kind = 4 and ea /= 16#0B# then fail("data response value " & integer'image(ea)); end if;
                    if kind = 5 and ea /= 16#0D# then fail("data response value " & integer'image(ea)); end if;
                elsif ab > 0 or rm > 0 then
                    if not (fa = 0 or fa = 7 or fa = 6 or (rm > 0 and fa >= 1 and fa <= 5)) then fail("abort/removal gave fault " & integer'image(fa)); end if;
                    if fa = 0 and ga /= n then fail("finished with a short count"); end if;
                    if ga > n then fail("good beyond n"); end if;
                else
                    if fa /= 0 or ga /= n then fail("it " & integer'image(it) & " clean transfer: fault " & integer'image(fa) & " good " & integer'image(ga) & " n " & integer'image(n) & " dir " & integer'image(dirw)); end if;
                end if;
                if dirw = 0 then
                    if g_ctl = 1 then ga := n; end if;                       -- the control: the bench believes every block
                    check_read(n, sec, bufw, ga, fa, canary);
                end if;
                -- the card is told the transfer is over; a card that was removed is put back
                if rm > 0 and removed then det_n <= '0'; removed <= false; for i in 1 to 8000 loop w1; end loop; end if;
                if dirw = 1 then check_card(n, sec, bufw, ga, canary); end if;
                if fa = 0 and ab < 0 and rm < 0 and kind = 0 and n >= 16 then
                    acc_c(dirw) := acc_c(dirw) + cy; acc_b(dirw) := acc_b(dirw) + n * 512; acc_n(dirw) := acc_n(dirw) + 1;
                end if;
                if rm > 0 and fa /= 0 then null; end if;
                finish_card(dirw, fa);
                -- the sectors the card should now hold are checked above; a damaged card state shows in later reads
                if it mod 50 = 0 then report "iteration " & integer'image(it) & " fails " & integer'image(nf); end if;
            end loop;
            for dd in 0 to 1 loop
                if acc_n(dd) > 0 then
                    report "RANDOM-RUN throughput dir " & integer'image(dd) & ": " & integer'image(acc_n(dd)) & " transfers of >= 16 blocks, " &
                           integer'image(integer(real(acc_b(dd)) * 10000.0 / real(acc_c(dd)))) & " x0.01 MB/s (card gaps and busy included)";
                end if;
            end loop;
        end if;
        for i in 0 to 4 loop
            report "master " & integer'image(i) & ": " & integer'image(mdone(i)) & " accesses, longest wait " & integer'image(mlat(i)) & " clocks";
        end loop;
        if sck_bad /= 0 then fail("SCK stood still inside a byte: " & integer'image(sck_bad) & " times"); end if;
        report "SD stream writes seen at the memory: " & integer'image(sd_wr_snoop);
        if usb_confused /= 0 then fail("the SD engine's tag is taken for USB's by usb_memory_ctrl (bits 7:2): " & integer'image(usb_confused) & " answers"); end if;
        if nf = 0 then report "RESULT: PASS (0 failed)"; else report "RESULT: FAIL (" & integer'image(nf) & " failed)" severity error; end if;
        stop(0);
    end process;
end architecture;
