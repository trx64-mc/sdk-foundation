#!/bin/bash
# T352: the emulator runs of the network drives, on the builder (docs/specs/T352-network-drives.md 5.9): servers in container t352-srv (srv_start.sh, image of tests/netshare/Dockerfile.env), this script runs one ue2emu container in its network, gen.py makes the key script. The password of netdrives.pw is the test server's.
# on the builder: emu_run.sh NAME CTLFILE [CFGFILE [PWFILE]] [-- extra ue2emu args]; the emulator joins t352-srv's network (servers on 127.0.0.1 = 10.0.2.2 for the guest)
set -u
R=$HOME/agent-scratch/t352-run; T=$HOME/agent-scratch/t352/tree
name=$1; ctl=$2; cfg=${3:-}; pw=${4:-}; shift; shift; [ -n "$cfg" ] && shift; [ -n "$pw" ] && shift
[ "${1:-}" = -- ] && shift
O=$R/out/$name; rm -rf $O; mkdir -p $O/stick $O/cors $O/profiles
cp ${IMG:-$R/img}/hostapp_emu.elf $O/hostapp_emu.elf          # IMG: another folder of images (the stack measuring build)
for fld in "TRXVSTAMP hostapp" "TRXHSTAMP host" "TRXBSTAMP bundle"; do
  python3 -I $T/tools/stamp_version.py stamp $O/hostapp_emu.elf --marker "${fld% *}" --version "$($T/ci/version.sh "${fld#* }")" >/dev/null || exit 3
done
F=$O/flash.bin
if [ -n "${FLASHIN:-}" ]; then cp $FLASHIN $F; else   # FLASHIN: the flash image of an earlier run (a restart of the same board: its list, its library)
cp $R/kit/flash.bin $F
fw="python3 -I $T/tests/updater/fatwrite.py"
$fw section $F trx/host.cfg Setup Wizard=none "Version=$($T/ci/version.sh hostapp)" >/dev/null || exit 4
$fw put $F trx/registry.u2a $R/img/registry.u2a >/dev/null || exit 4
[ -z "${NOLIB:-}" ] && { $fw put $F trx/netdrives.u2a ${LIB:-$R/img/netdrives.u2a} >/dev/null || exit 4; }
if [ -n "${PTR:-}" ]; then   # T383: the pointer to /MultiCore on the stick, by the volume serial number (8 hex digits) of the image the emulator makes of the folder
  python3 -I -c 'import sys,zlib; t="multicore=usb\nsettings=flash\nserial=%s\nfolder=/MultiCore\n" % sys.argv[1]; open(sys.argv[2],"w").write(t+"check=%08X\n" % zlib.crc32(t.encode()))' $PTR $O/settings.ptr
  $fw put $F trx/settings.ptr $O/settings.ptr >/dev/null || exit 4
fi
[ -n "$cfg" ] && { $fw put $F trx/netdrives.cfg $cfg >/dev/null || exit 4; }
[ -n "$pw" ] && { $fw put $F trx/netdrives.pw $pw >/dev/null || exit 4; }
fi
if [ -n "${CORE:-}" ]; then   # a core under test (CORE=diag: the pipeline's diag.cor, no ROMs; $R/img/diag.app and diag.elf are its app built from this tree's SDK package by tools/sdk_core_app.sh): its .cor with that app, its profile, and the .cor on the share
  python3 -I $T/tools/cor_pack.py replace-app $R/kit/cors/$CORE.cor --app ${IMG:-$R/img}/$CORE.app -o $O/cors/$CORE.cor >/dev/null || exit 5
  python3 -I $T/tools/ue2emu_core.py profile $CORE $R/kit/cors/$CORE.cor $O/profiles >/dev/null || exit 5
  cp ${IMG:-$R/img}/$CORE.elf $O/profiles/coreapp.elf
  docker exec t352-srv mkdir -p /srv/share/cores; docker cp $O/cors/$CORE.cor t352-srv:/srv/share/cores/$CORE.cor
fi
[ -n "${STICKSRC:-}" ] && cp -r $STICKSRC/. $O/stick/
cp $ctl $O/run.ctl
stick=(--usb-dir $O/stick --usb-dir-work $O/usbwork)       # USBIMG: a raw stick image instead of the folder: its volume serial number stays, PTR names it (--usb-dir makes a new one at every start)
[ -n "${USBIMG:-}" ] && { cp $USBIMG $O/stick.img; stick=(--usb $O/stick.img); }
docker rm -f t352-emu >/dev/null 2>&1
nice -n 15 docker run --rm --init --name t352-emu --network container:t352-srv -u $(id -u):$(id -g) -v $R:$R -w $O ghcr.io/jondalar/trx64u-emu:v0.8.2 ue2emu \
  run --board c64u --caps 24E40226 --trx-io=on --icap --cor-dir $O/cors --core-dir $O/profiles --firmware $O/hostapp_emu.elf --roms $R/kit/roms --flash $F \
  "${stick[@]}" --headless --speed ${SPEED:-max} --net user ${EXTRA:-} --script $O/run.ctl --max-seconds ${MAXS:-300} > $O/emu.log 2>&1
echo "rc=$?"; ls $O/*.png 2>/dev/null | wc -l
