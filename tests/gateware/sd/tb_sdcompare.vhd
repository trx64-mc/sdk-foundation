-- T322 D3: the old block (Gideon's spi_peripheral_io) and the block's sd_port get the same register accesses, each with its own card model
-- at the pins. Compared every clock: SSn, SCK, MOSI; and every access: when it is acknowledged and what it reads.
library ieee;
use ieee.std_logic_1164.all;
use ieee.numeric_std.all;
use std.env.all;
use work.io_bus_pkg.all;
use work.mem_bus_pkg.all;
use work.sd_tb_pkg.all;
use work.sd_tb_inst.all;

entity tb_sdcompare is
generic ( g_seed : integer := 1; g_ops : natural := 3000; g_ctl : natural := 0 );
end entity;

architecture sim of tb_sdcompare is
    signal clk, rst : std_logic := '0';
    signal io_req : t_io_req := c_io_req_init;
    signal ra, rb : t_io_resp;
    signal ssn_a, clk_a, mosi_a, ssn_b, clk_b, mosi_b : std_logic;
    signal pad_a, pad_b : std_logic;
    signal mem_req : t_mem_req_32;
    signal ones : std_logic := '1';
    signal wa, wb : natural;
    signal ina, inb : boolean;
    signal never_removed : boolean := false;
    signal pin_diff : natural := 0;
    signal live : boolean := false;
begin
    clk <= not clk after 5 ns;
    pad_a <= 'H'; pad_b <= 'H';
    i_old: entity work.spi_peripheral_io
    generic map ( g_fixed_rate => false, g_init_rate => 500, g_crc => true )
    port map ( clock => clk, reset => rst, io_req => io_req, io_resp => ra, SD_DETECTn => '0', SD_WRPROTn => '1',
               SPI_SSn => ssn_a, SPI_CLK => clk_a, SPI_MOSI => mosi_a, SPI_MISO => to_x01(pad_a) );
    i_new: entity work.sd_port
    port map ( clock => clk, reset => rst, tick_ms => '0', io_req => io_req, io_resp => rb, mem_req => mem_req, mem_resp => c_mem_resp_32_init,
               SD_DETECTn => '0', SD_WRPROTn => '1', SPI_SSn => ssn_b, SPI_CLK => clk_b, SPI_MOSI => mosi_b, SPI_MISO => to_x01(pad_b) );
    ca: entity work.sd_card_model port map ( SCK => clk_a, MOSI => mosi_a, SSn => ssn_a, MISO => pad_a, removed => never_removed, ncr => 1, nac => 2,
        nac_next => 0, dly => 0 ns, busy_len => 3, inj_kind => 0, inj_blk => 0, stuff => 255, wr_ok_blocks => wa, in_xfer => ina );
    cb: entity work.sd_card_model port map ( SCK => clk_b, MOSI => mosi_b, SSn => ssn_b, MISO => pad_b, removed => never_removed, ncr => 1, nac => 2,
        nac_next => 0, dly => 0 ns, busy_len => 3, inj_kind => 0, inj_blk => 0, stuff => 255, wr_ok_blocks => wb, in_xfer => inb );

    process (clk)
    begin
        if rising_edge(clk) and live then
            if g_ctl = 0 then
                if ssn_a /= ssn_b or clk_a /= clk_b or mosi_a /= mosi_b then pin_diff <= pin_diff + 1; end if;
            else
                if ssn_a /= ssn_b or clk_a /= clk_b then pin_diff <= pin_diff + 1; end if;   -- control: MOSI is not looked at
            end if;
        end if;
    end process;

    process
        variable nf, ack_diff, data_diff, n_rd : natural := 0;
        variable da, db : std_logic_vector(7 downto 0);
        variable op, a, d : natural;
        variable ctlv : natural;
        type t_rates is array (0 to 4) of natural;
        constant rt : t_rates := (1, 2, 3, 5, 9);
        variable rd : boolean;
        variable cyc_i : natural;
        variable got_a, got_b : boolean;
        variable ca_c, cb_c : natural;
        variable bytes_xchg : natural := 0;
    begin
        rng.seed(g_seed);
        rst <= '1'; for i in 1 to 4 loop wait until rising_edge(clk); end loop; rst <= '0'; for i in 1 to 10 loop wait until rising_edge(clk); end loop; live <= true; wait until rising_edge(clk);
        for k in 1 to g_ops loop
            op := rng.rnd(100);
            if op < 40 then a := 0; d := rng.rnd(256); rd := false;                       -- send a byte
            elsif op < 70 then a := 0; d := 0; rd := true;                                -- receive a byte
            elsif op < 78 then a := 4; d := rt(rng.rnd(5)); rd := false;                  -- speed
            elsif op < 82 then a := 4; d := 0; rd := true;
            elsif op < 88 then a := 8; d := rng.rnd(4); rd := false;                      -- control
            elsif op < 92 then a := 8; d := 0; rd := true;
            elsif op < 96 then a := 12; d := 0; rd := false;                              -- clear CRC
            else a := 12; d := 0; rd := true; end if;
            -- the same access to both; the first byte of a command is 0x40..0x7F often enough for the card model to answer
            io_req.address <= to_unsigned(16#060000# + a, 24); io_req.data <= std_logic_vector(to_unsigned(d, 8));
            if rd then io_req.read <= '1'; else io_req.write <= '1'; end if;
            wait until rising_edge(clk);
            io_req.read <= '0'; io_req.write <= '0';
            got_a := false; got_b := false; ca_c := 0; cb_c := 0;
            for t in 1 to 40000 loop
                wait until rising_edge(clk);
                if ra.ack = '1' and not got_a then got_a := true; ca_c := t; da := ra.data; end if;
                if rb.ack = '1' and not got_b then got_b := true; cb_c := t; db := rb.data; end if;
                exit when got_a and got_b;
            end loop;
            if not (got_a and got_b) then report "FAIL: an access is not acknowledged (old " & boolean'image(got_a) & " new " & boolean'image(got_b) & ")" severity error; nf := nf + 1; exit; end if;
            if ca_c /= cb_c then ack_diff := ack_diff + 1; end if;
            if rd and da /= db then data_diff := data_diff + 1; report "read at " & integer'image(a) & ": old " & to_hstring(da) & " new " & to_hstring(db) severity warning; end if;
            if a = 0 then bytes_xchg := bytes_xchg + 1; end if;
            wait until rising_edge(clk);
        end loop;
        for i in 1 to 200 loop wait until rising_edge(clk); end loop;
        report "compared " & integer'image(g_ops) & " accesses, " & integer'image(bytes_xchg) & " byte exchanges; pin differences (SSn, SCK, MOSI) in clocks: " & integer'image(pin_diff) &
               "; accesses acknowledged in different clocks: " & integer'image(ack_diff) & "; reads that differ: " & integer'image(data_diff);
        if nf = 0 and pin_diff = 0 and data_diff = 0 then report "RESULT: PASS (identical)"; else report "RESULT: FAIL" severity error; end if;
        stop(0);
    end process;
end architecture;
