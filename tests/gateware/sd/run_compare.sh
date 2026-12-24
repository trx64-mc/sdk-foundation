#!/bin/sh
# T322 D3/D5: Gideon's spi_peripheral_io (gideon-io-misc) against the block's `sd_port`, same register accesses, same card model at the pins.
# usage: [SDC_BLOCK=sd-fast|sd-slow] run_compare.sh [seed [accesses [mutation]]]    SDC_BLOCK picks the block (default sd-fast); sd-slow has no mutations
# (it holds no shifter of its own); its one control is `rate` (the power-up rate of the wrapped block changed).
# mutation: gap (the gap state one clock shorter), mosi (MOSI one clock late), ssn (SSn not raised after a byte) - each must turn the bench red
set -e
here=$(cd "$(dirname "$0")" && pwd)
B=$here/../../../blocks/host-platform
blk=${SDC_BLOCK:-sd-fast}
F=$B/$blk
out=${SDS_OUT:-${TMPDIR:-/tmp}/sd_bench_$blk}
mkdir -p "$out"; cd "$out"; rm -rf work
phy=$F/sd_phy.vhd
case "$3" in
  gap)  sed 's/                    if rx_seen = .1. then/                    if rx_seen = '"'1'"' or true then/; s/                    ssn_o   <= .1.;\n                    state   <= gap;/&/' $phy | python3 -c "
import sys; s=sys.stdin.read(); s=s.replace(\"when done =>                                    -- register bytes only\n                if delay = 0 then\",\"when done =>\n                if delay <= 1 then\"); print(s)" > phy_mut.vhd; phy=phy_mut.vhd ;;
  ssn)  python3 -c "
import sys; s=open('$phy').read(); s=s.replace(\"                    ssn_o   <= '1';\n                    state   <= gap;\",\"                    state   <= gap;\"); print(s)" > phy_mut.vhd; phy=phy_mut.vhd ;;
  mosi) python3 -c "
import sys; s=open('$phy').read(); s=s.replace(\"                        mosi_o <= shift(7);\n                        shift  <= shift(6 downto 0) & '0';\n                        if chain\",\"                        if chain = '0' then mosi_o <= mosi_o; end if;\n                        shift  <= shift(6 downto 0) & '0';\n                        if chain\"); print(s)" > phy_mut.vhd; phy=phy_mut.vhd ;;
  rate) sed 's/g_init_rate  => 500/g_init_rate  => 250/' $F/sd_port.vhd > port_mut.vhd; port=port_mut.vhd ;;   # sd-slow only: another power-up rate
esac
port=${port:-$F/sd_port.vhd}
if [ "$blk" = sd-fast ]; then own="$phy $F/sd_stream.vhd $port"; else own="$port"; fi
nvc --std=2008 -a $B/gideon-ip-library/io_bus_pkg.vhd $B/gideon-ip-library/mem_bus_pkg.vhd $B/gideon-io-misc/spi.vhd \
    $B/gideon-io-misc/spi_peripheral_io.vhd $own $here/sd_tb_pkg.vhd $here/sd_card_model.vhd $here/tb_sdcompare.vhd
nvc --std=2008 -e -gg_seed=${1:-1} -gg_ops=${2:-3000} tb_sdcompare
nvc --std=2008 -r tb_sdcompare 2>&1 | grep -vE '^ +(Process|Procedure)'
