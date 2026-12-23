-- T322 D5: what the fifth port of the memory arbiter costs when it is idle for good (sd-slow): the arbiter of ultimate_sys with four live
-- ports (arb4, as before) and with five, the SD port's request a constant (arb5_idle). Out-of-context synthesis, same registers, compare the LUTs.
library ieee;
use ieee.std_logic_1164.all;
library work;
use work.mem_bus_pkg.all;

entity arb4 is
port ( clock, reset : in std_logic;
       r0, r1, r2, r3 : in t_mem_req_32;
       q0, q1, q2, q3 : out t_mem_resp_32;
       req : out t_mem_req_32; resp : in t_mem_resp_32 );
end entity;
architecture a of arb4 is
    signal reqs : t_mem_req_32_array(0 to 3);
    signal resps : t_mem_resp_32_array(0 to 3);
begin
    reqs <= (r0, r1, r2, r3);
    q0 <= resps(0); q1 <= resps(1); q2 <= resps(2); q3 <= resps(3);
    i: entity work.mem_bus_arbiter_pri_32 generic map (g_registered => false, g_ports => 4)
       port map (clock => clock, reset => reset, reqs => reqs, resps => resps, req => req, resp => resp);
end architecture;

library ieee;
use ieee.std_logic_1164.all;
library work;
use work.mem_bus_pkg.all;

entity arb5_idle is
port ( clock, reset : in std_logic;
       r0, r1, r2, r4 : in t_mem_req_32;
       q0, q1, q2, q4 : out t_mem_resp_32;
       req : out t_mem_req_32; resp : in t_mem_resp_32 );
end entity;
architecture a of arb5_idle is
    signal reqs : t_mem_req_32_array(0 to 4);
    signal resps : t_mem_resp_32_array(0 to 4);
begin
    reqs <= (r0, r1, r2, c_mem_req_32_init, r4);
    q0 <= resps(0); q1 <= resps(1); q2 <= resps(2); q4 <= resps(4);
    i: entity work.mem_bus_arbiter_pri_32 generic map (g_registered => false, g_ports => 5)
       port map (clock => clock, reset => reset, reqs => reqs, resps => resps, req => req, resp => resp);
end architecture;
