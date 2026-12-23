#!/bin/sh
# T322 D5: every ultimate_sys.vhd of large-core-host (primary, c128, neogeo, vc20, host), once with sd-fast and once with sd-slow: the VHDL list of the
# build (gideon_vhdl.tcl, evaluated by tclsh), analysed and ultimate_sys elaborated with GHDL. The tree is the stage of a Standard project made from this
# checkout's kit (trx64mc-cli init, tools/stage_core.py --stage-only: <project>/build/<id>/stage).
# usage: lint_variants.sh prepare <stage dir> <work dir>     needs tclsh; makes <work dir>/<block>-<variant>/{host,vendor,cores,...} and files.lst
#        lint_variants.sh elab <work dir>                    needs ghdl (for example docker run --rm -v <dir>:/w <an image with GHDL 6 or newer> sh /w/lint_variants.sh elab /w/work)
set -e
here=$(cd "$(dirname "$0")" && pwd)
B=$here/../../../blocks/host-platform
case "$1" in
prepare)
  stage=$2; work=$3
  for blk in sd-fast sd-slow; do
    for v in primary c128 neogeo vc20 host; do
      d=$work/$blk-$v; rm -rf "$d"; mkdir -p "$d"; cp -R "$stage"/. "$d"/
      h=$d/host
      rm -f $h/sd_phy.vhd $h/sd_stream.vhd $h/sd_pins.xdc $h/sd_port.vhd
      for f in $(ls $B/$blk | grep -E '\.vhd$|\.xdc$'); do cp $B/$blk/$f $h/$f; done
      L=$B/large-core-host
      if [ $v = primary ]; then cp $L/ultimate_sys.vhd $h/ultimate_sys.vhd; else cp $L/variants/$v/ultimate_sys.vhd $h/ultimate_sys.vhd; fi
      [ $v = host ] && cp $L/variants/host/gideon_vhdl.tcl $h/gideon_vhdl.tcl
      (cd $h && echo 'source gideon_vhdl.tcl; foreach f $gvhdl { puts $f }' | tclsh > ../files.lst)
      echo "$blk-$v: $(wc -l < $d/files.lst) files, sd: $(grep -c '^sd_' $d/files.lst)"
    done
  done ;;
elab)
  work=$2; rc=0     # unisim_sim.vhd: a behavioural SRL16E (srl_fifo-xilinx needs the library unisim); tl_string_util_pkg.vhd: the package the RISC-V sources use, not in the stage
  o="--std=08 -fsynopsys -frelaxed -Wno-hide -Wno-shared -Wno-library"
  for d in "$work"/sd-*; do
    # one chain: `set -e` does not act inside the condition of an if, so every step is joined with && and the last one decides
    if (cd $d/host && rm -f *-obj08.cf *.o && \
        ghdl -a $o --work=unisim $here/unisim_sim.vhd > ../ghdl.log 2>&1 && \
        ghdl -i $o $here/tl_string_util_pkg.vhd $(cat ../files.lst) >> ../ghdl.log 2>&1 && \
        ghdl -m $o ultimate_sys >> ../ghdl.log 2>&1 && \
        test -f ./ultimate_sys && \
        mkdir -p ../g93 && cd ../g93 && rm -f *-obj93.cf *.o && \
        ghdl -a --std=93c -fsynopsys -fexplicit -frelaxed-rules \
          ../vendor/gideon/fpga/ip/busses/vhdl_source/io_bus_pkg.vhd ../vendor/gideon/fpga/ip/busses/vhdl_source/mem_bus_pkg.vhd \
          ../vendor/gideon/fpga/io/spi/vhdl_source/spi.vhd ../vendor/gideon/fpga/io/spi/vhdl_source/spi_peripheral_io.vhd \
          $(ls ../host/sd_phy.vhd ../host/sd_stream.vhd 2>/dev/null) ../host/sd_port.vhd >> ../ghdl.log 2>&1 ); then echo "ELAB OK   $(basename $d)"
    else echo "ELAB FAIL $(basename $d): $(tail -3 $d/ghdl.log | tr '\n' ' ')"; rc=1; fi
  done
  exit $rc ;;
*) echo "usage: see the header"; exit 2 ;;
esac
