-- T322: a competing master on the memory bus (Ethernet, WiFi, USB or the CPU): random requests in a region of its own,
-- latency measured from the request to its rack (write) or its dack (read).
library ieee;
use ieee.std_logic_1164.all;
use ieee.numeric_std.all;
use work.mem_bus_pkg.all;
use work.sd_tb_pkg.all;
use work.sd_tb_inst.all;

entity tb_master is
generic ( g_tag : std_logic_vector(7 downto 0); g_think : natural; g_base : natural; g_enable : boolean := true; g_usb : boolean := false );
port (
    clock    : in  std_logic;
    req      : out t_mem_req_32;
    resp     : in  t_mem_resp_32;
    max_lat  : out natural;
    done_cnt : out natural;
    bad      : out natural );
end entity;

architecture beh of tb_master is
begin
    process
        variable t0, lat, mx, n, nbad : natural := 0;
        variable w   : natural;
        variable rd  : boolean;
        variable dat : std_logic_vector(31 downto 0);
        variable cyc : natural := 0;
        variable rwb : std_logic;
        variable tg  : std_logic_vector(7 downto 0);
        variable lo  : natural;
    begin
        req <= c_mem_req_32_init;
        max_lat <= 0; done_cnt <= 0; bad <= 0;
        loop
            wait until rising_edge(clock);
            if g_enable then
                for i in 1 to rng.rnd(g_think + 1) loop wait until rising_edge(clock); end loop;
                w  := g_base + rng.rnd(4096);
                rd := rng.rnd(2) = 0;
                if rd then rwb := '1'; else rwb := '0'; end if;
                dat := std_logic_vector(to_unsigned(w * 7 + n, 32));
                tg := g_tag;
                -- usb_memory_ctrl: bits 7:2 are the master's, bits 1:0 are first/last of the burst, and it matches the answers on bits 7:2 only
                if g_usb then lo := rng.rnd(4); tg(1 downto 0) := std_logic_vector(to_unsigned(lo, 2)); end if;
                req <= (tag => tg, request => '1', read_writen => rwb, address => to_unsigned(w * 4, 26),
                        byte_en => "1111", data => dat);
                t0 := 0;
                loop
                    wait until rising_edge(clock);
                    t0 := t0 + 1;
                    exit when resp.rack = '1' and (resp.rack_tag = tg or (g_usb and resp.rack_tag(7 downto 2) = g_tag(7 downto 2)));
                end loop;
                req <= c_mem_req_32_init;
                if rd then
                    while not (resp.dack_tag = tg or (g_usb and resp.dack_tag(7 downto 2) = g_tag(7 downto 2))) loop
                        wait until rising_edge(clock);
                        t0 := t0 + 1;
                    end loop;
                    -- data of a word in the master's own region: it wrote it itself earlier or it is the initial pattern
                end if;
                if t0 > mx then mx := t0; max_lat <= mx; end if;
                n := n + 1; done_cnt <= n;
            end if;
        end loop;
    end process;
end architecture;
