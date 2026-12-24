#!/bin/sh
# T322: the stream engine (block sd-fast) against a card model at pin level (nvc, VHDL-2008 testbench; the RTL itself is VHDL-93 clean).
# Reads the block files in blocks/host-platform (sd-fast, gideon-ip-library, gideon-rvlite-cpu, large-core-host).
# usage: run.sh [seed [iterations [mode [load [control [sdtag]]]]]]   (sdtag decimal, default 24 = 0x18; 22 = the old 0x16 collides with USB: must go red)   mode 0 random run, 1 throughput; load 0 none, 1 competing masters, 2 heavier
set -e
here=$(cd "$(dirname "$0")" && pwd)
B=$here/../../../blocks/host-platform
F=$B/sd-fast
V=$B/gideon-ip-library
out=${SDS_OUT:-${TMPDIR:-/tmp}/sd_bench}
mkdir -p "$out"; cd "$out"
nvc --std=2008 -a $V/io_bus_pkg.vhd $V/mem_bus_pkg.vhd $V/mem_bus_arbiter_pri_32.vhd $B/gideon-rvlite-cpu/core_pkg.vhd $B/large-core-host/rv_dcache.vhd $B/gideon-rvlite-cpu/bus_converter.vhd ${SDS_PHY:-$F/sd_phy.vhd} ${SDS_RTL:-$F/sd_stream.vhd} \
    $here/sd_tb_pkg.vhd $here/sd_card_model.vhd $here/tb_master.vhd $here/tb_sdstream.vhd
nvc --std=2008 -e -gg_seed=${1:-1} -gg_iters=${2:-200} -gg_mode=${3:-0} -gg_load=${4:-1} -gg_ctl=${5:-0} -gg_sdtag=${6:-24} -gg_dc=${7:-0} -gg_dcctl=${8:-7} tb_sdstream
nvc --std=2008 -r tb_sdstream 2>&1
