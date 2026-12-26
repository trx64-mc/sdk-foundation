#!/bin/sh
# T352: the hosted tests of the network drives, in the foundation's normal run (ci/apptests.sh suite netshare): no container, no server. The runs against real servers (Samba,
# Ganesha) are tests/netshare/run_smb.sh and run_nfs.sh, which need the container image of Dockerfile.env.
set -e
HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/../.." && pwd)"
N="$ROOT/host-app/software/netshare"
T="$(mktemp -d)"; trap 'rm -rf "$T"' EXIT
echo "== netdrive files"; "$HERE/run_netdrive_cfg.sh"
echo "== FileManager with a remote drive (T352 D2, D3)"; "$HERE/run_filemanager_remote.sh" > "$T/fm" 2>&1 || { cat "$T/fm"; exit 1; }; grep -v '^Invalidat\|^FileManager' "$T/fm"
echo "== a file of a network drive (T367)"; "$HERE/run_netdrive.sh" > "$T/nd" 2>&1 || { cat "$T/nd"; exit 1; }; grep '^test_netdrive' "$T/nd"
echo "== the Share against a fake server"
${CXX:-c++} -std=c++14 -O1 -Wall -Wno-unused -I"$N" -pthread -o "$T/t" "$HERE/test_netshare.cc" "$N/netshare.cc" "$N/netshare_posix.cc"
"$T/t"
