-- T322: helpers of the SD stream benches: the card's storage and the DDR2 as protected types, CRCs, a random number generator.
library ieee;
use ieee.std_logic_1164.all;
use ieee.numeric_std.all;

package sd_tb_pkg is
    constant NSEC : natural := 2048;              -- sectors of the card model
    constant NWORDS : natural := 262144;          -- words (1 MiB) of the memory model

    type t_rng is protected
        procedure seed(s : integer);
        impure function rnd(n : natural) return natural;   -- 0 .. n-1
    end protected;

    type t_store is protected
        procedure init;
        impure function get(sec : natural; off : natural) return integer;
        procedure put(sec : natural; off : natural; v : integer);
        impure function pattern(sec : natural; off : natural) return integer;
    end protected;

    type t_mem is protected
        procedure init(v : natural);
        impure function get(w_i : natural) return std_logic_vector;
        procedure put(w_i : natural; d : std_logic_vector; be : std_logic_vector(3 downto 0));
        procedure fill(w_i : natural; n : natural; v : natural);
    end protected;

    function crc16_b(c : std_logic_vector(15 downto 0); d : std_logic_vector(7 downto 0)) return std_logic_vector;
    function crc7_b(c : std_logic_vector(6 downto 0); d : std_logic_vector(7 downto 0)) return std_logic_vector;
end package;

package body sd_tb_pkg is
    type t_rng is protected body
        variable s1 : integer := 12345;
        variable s2 : integer := 54321;
        procedure seed(s : integer) is begin s1 := (s mod 2147483000) + 1; s2 := ((s * 7 + 99) mod 2147483000) + 1; end procedure;
        impure function rnd(n : natural) return natural is
            variable k, z : integer;
        begin
            -- L'Ecuyer's combined generator
            k := s1 / 53668; s1 := 40014 * (s1 - k * 53668) - k * 12211; if s1 < 0 then s1 := s1 + 2147483563; end if;
            k := s2 / 52774; s2 := 40692 * (s2 - k * 52774) - k * 3791;  if s2 < 0 then s2 := s2 + 2147483399; end if;
            z := s1 - s2; if z < 1 then z := z + 2147483562; end if;
            return z mod n;
        end function;
    end protected body;

    type t_bytes is array (0 to NSEC * 512 - 1) of integer range 0 to 255;
    type t_words is array (0 to NWORDS - 1) of std_logic_vector(31 downto 0);

    type t_store is protected body
        variable a : t_bytes;
        impure function pattern(sec : natural; off : natural) return integer is
        begin
            return (sec * 131 + off * 7 + (sec / 8) * 13 + (off / 64) * 29) mod 256;
        end function;
        procedure init is begin
            for s in 0 to NSEC - 1 loop for o in 0 to 511 loop a(s * 512 + o) := pattern(s, o); end loop; end loop;
        end procedure;
        impure function get(sec : natural; off : natural) return integer is begin return a(sec * 512 + off); end function;
        procedure put(sec : natural; off : natural; v : integer) is begin a(sec * 512 + off) := v; end procedure;
    end protected body;

    type t_mem is protected body
        variable ww : t_words;
        procedure init(v : natural) is begin for i in ww'range loop ww(i) := std_logic_vector(resize(to_unsigned(i, 32) * unsigned'(X"9E3779B1"), 32) + to_unsigned(v mod 65536, 32)); end loop; end procedure;
        impure function get(w_i : natural) return std_logic_vector is begin return ww(w_i mod NWORDS); end function;
        procedure put(w_i : natural; d : std_logic_vector; be : std_logic_vector(3 downto 0)) is
        begin
            for l in 0 to 3 loop
                if be(l) = '1' then ww(w_i mod NWORDS)(8 * l + 7 downto 8 * l) := d(8 * l + 7 downto 8 * l); end if;
            end loop;
        end procedure;
        procedure fill(w_i : natural; n : natural; v : natural) is begin for i in 0 to n - 1 loop ww((w_i + i) mod NWORDS) := std_logic_vector(to_unsigned(v, 32)); end loop; end procedure;
    end protected body;

    function crc16_b(c : std_logic_vector(15 downto 0); d : std_logic_vector(7 downto 0)) return std_logic_vector is
        variable r : std_logic_vector(15 downto 0) := c;
        variable x : std_logic_vector(15 downto 0);
    begin
        for i in 0 to 7 loop
            x := (others => '0');
            if (r(15) xor d(7 - i)) = '1' then x := X"1021"; end if;
            r := (r(14 downto 0) & '0') xor x;
        end loop;
        return r;
    end function;

    function crc7_b(c : std_logic_vector(6 downto 0); d : std_logic_vector(7 downto 0)) return std_logic_vector is
        variable r : std_logic_vector(6 downto 0) := c;
        variable fb : std_logic;
    begin
        for i in 7 downto 0 loop
            fb := r(6) xor d(i);
            r := r(5 downto 0) & '0';
            if fb = '1' then r := r xor "0001001"; end if;
        end loop;
        return r;
    end function;
end package body;

library work;
use work.sd_tb_pkg.all;
package sd_tb_inst is
    shared variable card_store : t_store;
    shared variable ddr        : t_mem;
    shared variable rng        : t_rng;
end package;
