-- T322: an SD card in SPI mode at pin level, for the benches. CMD0/8/9/10/12/13/16/17/18/24/25/55/58/59, ACMD22/41; R1 after `ncr` bytes,
-- the data token after `nac` bytes, busy as 0x00 bytes, MISO changes `dly` after the falling edge of SCK (0 to 14 ns card plus board),
-- high impedance when SSn is high; error injection by `inj_kind` at block `inj_blk` of the running command:
--   1 read: a data byte damaged (CRC16 fails)   2 read: error token 0x08 instead of the start token   3 read: no token for ever
--   4 write: data response 0x0B (CRC error), block not stored   5 write: data response 0x0D, not stored   6 write: busy for ever after the block
-- `removed` = '1' makes the card disappear (MISO high impedance, deaf).
library ieee;
use ieee.std_logic_1164.all;
use ieee.numeric_std.all;
use work.sd_tb_pkg.all;
use work.sd_tb_inst.all;

entity sd_card_model is
port (
    SCK, MOSI, SSn : in std_logic;
    MISO           : out std_logic;
    removed        : in boolean;
    ncr            : in natural;
    nac            : in natural;
    nac_next       : in natural;
    dly            : in time;
    busy_len       : in natural;
    inj_kind       : in natural;
    inj_blk        : in natural;
    stuff          : in natural;                -- the byte the card sends before R1 of CMD12
    wr_ok_blocks   : out natural;               -- ACMD22
    in_xfer        : out boolean );             -- in a multi-block transfer
end entity;

architecture beh of sd_card_model is
    type t_q is array (0 to 4095) of std_logic_vector(7 downto 0);
begin
    process
        variable q            : t_q;
        variable qh, qt       : natural := 0;
        variable inb          : std_logic_vector(7 downto 0);
        variable bitc         : natural := 0;
        variable fall_c       : natural := 0;
        variable outb         : std_logic_vector(7 downto 0) := X"FF";
        variable cmd          : std_logic_vector(47 downto 0);
        variable cmd_n        : natural := 0;
        variable acmd         : boolean := false;
        variable crc_on       : boolean := false;
        variable initd        : boolean := false;
        type t_mode is (m_idle, m_stream, m_wtok, m_wdata);
        variable mode         : t_mode := m_idle;
        variable multi        : boolean := false;
        variable sec          : natural := 0;
        variable blk          : natural := 0;
        variable dat          : std_logic_vector(7 downto 0);
        variable dbuf         : natural := 0;
        type t_buf is array (0 to 513) of integer range 0 to 255;
        variable wbuf         : t_buf;
        variable wi           : natural := 0;
        variable crc          : std_logic_vector(15 downto 0);
        variable c7           : std_logic_vector(6 downto 0);
        variable ok7          : boolean;
        variable cn           : natural;
        variable ca           : natural;
        variable wok          : natural := 0;
        variable first        : boolean := true;
        variable nrand        : natural := 0;
        variable stalled      : boolean := false;
        variable consumed     : boolean;

        procedure push(v : std_logic_vector(7 downto 0)) is
        begin q(qt mod 4096) := v; qt := qt + 1; end procedure;
        procedure push_ff(n : natural) is begin for i in 1 to n loop push(X"FF"); end loop; end procedure;
        procedure r1(v : std_logic_vector(7 downto 0)) is begin push_ff(ncr); push(v); end procedure;
        -- one data block at the queue's end; the injection of the running command applies to block number b
        procedure gen_block(s : natural; b : natural; lead : natural) is
            variable c : std_logic_vector(15 downto 0) := (others => '0');
            variable v : std_logic_vector(7 downto 0);
            variable k : natural := 0;
        begin
            push_ff(lead);
            if b = inj_blk then k := inj_kind; end if;
            if k = 3 then stalled := true; return; end if;
            if k = 2 then push(X"08"); stalled := true; return; end if;
            push(X"FE");
            for o in 0 to 511 loop
                v := std_logic_vector(to_unsigned(card_store.get(s, o), 8));
                c := crc16_b(c, v);
                if k = 1 and o = 100 then v := not v; end if;
                push(v);
            end loop;
            push(c(15 downto 8)); push(c(7 downto 0));
        end procedure;
    begin
        MISO <= 'Z';
        in_xfer <= false;
        wr_ok_blocks <= 0;
        card_store.init;
        loop
            wait on SCK, SSn, removed;
            if removed then
                MISO <= 'Z';
                mode := m_idle; qh := qt; bitc := 0; fall_c := 0; cmd_n := 0; stalled := false; acmd := false; in_xfer <= false;   -- a card put back is a new start
            elsif SSn'event and SSn = '1' then
                MISO <= transport 'Z' after dly;
                bitc := 0; fall_c := 0;
            elsif SSn'event and SSn = '0' then
                -- selected: the first byte's MSB is driven now
                bitc := 0;
                if qh /= qt then outb := q(qh mod 4096); qh := qh + 1; else outb := X"FF"; end if;
                fall_c := 1;
                MISO <= transport outb(7) after dly;
            elsif SCK'event and SCK = '1' and SSn = '0' then
                inb := inb(6 downto 0) & MOSI;
                bitc := bitc + 1;
                if bitc = 8 then
                    bitc := 0; fall_c := 0;
                    -- ---- a byte is in
                    consumed := false;
                    case mode is
                    when m_wdata =>
                        consumed := true;
                        wbuf(wi) := to_integer(unsigned(inb)); wi := wi + 1;
                        if wi = 514 then
                            crc := (others => '0');
                            for o in 0 to 511 loop crc := crc16_b(crc, std_logic_vector(to_unsigned(wbuf(o), 8))); end loop;
                            if inj_kind = 4 and blk = inj_blk then
                                push(X"EB"); push_ff(1);
                            elsif inj_kind = 5 and blk = inj_blk then
                                push(X"ED"); push_ff(1);
                            elsif crc /= (std_logic_vector(to_unsigned(wbuf(512), 8)) & std_logic_vector(to_unsigned(wbuf(513), 8))) then
                                push(X"EB");
                            else
                                for o in 0 to 511 loop card_store.put(sec, o, wbuf(o)); end loop;
                                wok := wok + 1; wr_ok_blocks <= wok;
                                push(X"E5");
                                if inj_kind = 6 and blk = inj_blk then
                                    push_ff(0);
                                    for i in 1 to 3000 loop push(X"00"); end loop;
                                else
                                    for i in 1 to busy_len loop push(X"00"); end loop;
                                end if;
                            end if;
                            blk := blk + 1; sec := sec + 1;
                            if multi then mode := m_wtok; else mode := m_idle; end if;
                        end if;
                    when m_wtok =>
                        if inb = X"FC" then
                            mode := m_wdata; wi := 0; consumed := true;
                        elsif inb = X"FD" then
                            for i in 1 to busy_len loop push(X"00"); end loop;
                            mode := m_idle; in_xfer <= false; consumed := true;
                        end if;
                    when others => null;
                    end case;
                    if not consumed then
                        -- command frames (also while a read streams data out)
                        if cmd_n = 0 then
                            if inb(7 downto 6) = "01" then cmd(47 downto 40) := inb; cmd_n := 1; end if;
                        else
                            cmd(47 - 8 * cmd_n downto 40 - 8 * cmd_n) := inb; cmd_n := cmd_n + 1;
                            if cmd_n = 6 then
                                cmd_n := 0;
                                cn := to_integer(unsigned(cmd(45 downto 40)));
                                ca := to_integer(unsigned(cmd(38 downto 8)));
                                c7 := (others => '0');
                                for i in 0 to 4 loop c7 := crc7_b(c7, cmd(47 - 8 * i downto 40 - 8 * i)); end loop;
                                ok7 := (c7 & '1') = cmd(7 downto 0);
                                if not ok7 and (crc_on or cn = 0 or cn = 8) then
                                    r1(X"08");
                                elsif mode = m_stream and cn /= 12 then
                                    null;                                    -- ignores everything but CMD12
                                else
                                    case cn is
                                    when 0  => initd := false; mode := m_idle; r1(X"01");
                                    when 8  => r1(X"01"); push(cmd(31 downto 24)); push(cmd(23 downto 16)); push(cmd(15 downto 8)); push(cmd(15 downto 8));
                                    when 55 => acmd := true; r1(X"01"); 
                                    when 41 => initd := true; acmd := false; r1(X"00");
                                    when 58 => r1(X"00"); push(X"C0"); push(X"FF"); push(X"80"); push(X"00");
                                    when 59 => crc_on := cmd(8) = '1'; r1(X"00");
                                    when 16 => r1(X"00");
                                    when 13 => r1(X"00"); push(X"00");
                                    when 9 | 10 =>
                                        r1(X"00"); push_ff(nac); push(X"FE");
                                        crc := (others => '0');
                                        for i in 0 to 15 loop crc := crc16_b(crc, std_logic_vector(to_unsigned(i * 16 + cn, 8))); push(std_logic_vector(to_unsigned(i * 16 + cn, 8))); end loop;
                                        push(crc(15 downto 8)); push(crc(7 downto 0));
                                    when 17 | 18 =>
                                        r1(X"00"); sec := ca mod NSEC; blk := 0; multi := cn = 18;
                                        stalled := false;
                                        gen_block(sec, 0, nac);
                                        if cn = 18 then mode := m_stream; in_xfer <= true; blk := 1; sec := sec + 1; else mode := m_idle; end if;
                                    when 12 =>
                                        if mode = m_stream then
                                            qh := qt;                           -- what was queued is dropped
                                            push(std_logic_vector(to_unsigned(stuff, 8))); push(X"00");
                                            for i in 1 to busy_len loop push(X"00"); end loop;
                                            mode := m_idle; in_xfer <= false;
                                        elsif mode = m_wtok then
                                            qh := qt; r1(X"00"); mode := m_idle; in_xfer <= false;
                                        else
                                            r1(X"04");
                                        end if;
                                    when 24 | 25 =>
                                        r1(X"00"); sec := ca mod NSEC; blk := 0; multi := cn = 25; mode := m_wtok; wok := 0; wr_ok_blocks <= 0;
                                        in_xfer <= cn = 25;
                                    when 22 =>
                                        if acmd then
                                            acmd := false; r1(X"00"); push_ff(nac); push(X"FE");
                                            push(X"00"); push(X"00"); push(X"00"); push(std_logic_vector(to_unsigned(wok mod 256, 8)));
                                            crc := (others => '0');
                                            crc := crc16_b(crc, X"00"); crc := crc16_b(crc, X"00"); crc := crc16_b(crc, X"00"); crc := crc16_b(crc, std_logic_vector(to_unsigned(wok mod 256, 8)));
                                            push(crc(15 downto 8)); push(crc(7 downto 0));
                                        else
                                            r1(X"04");
                                        end if;
                                    when others => r1(X"04");
                                    end case;
                                end if;
                            end if;
                        end if;
                    end if;
                    -- streaming read: the next block when the queue runs dry
                    if mode = m_stream and (qt - qh) < 2 and not stalled then
                        gen_block(sec, blk, nac_next);
                        blk := blk + 1; sec := sec + 1;
                    end if;
                    if qh /= qt then outb := q(qh mod 4096); qh := qh + 1; else outb := X"FF"; end if;
                end if;
            elsif SCK'event and SCK = '0' and SSn = '0' then
                fall_c := fall_c + 1;
                if fall_c <= 8 then
                    MISO <= transport outb(8 - fall_c) after dly;
                end if;
            end if;
        end loop;
    end process;
end architecture;
