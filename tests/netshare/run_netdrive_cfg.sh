#!/bin/sh
# T352 D3, D4: the text of the two files of the network drives, hosted.
set -e
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
N="$ROOT/host-app/software/netshare"
T="$(mktemp -d)"; trap 'rm -rf "$T"' EXIT
${CXX:-c++} -std=c++14 -O1 -Wall -Wno-unused -I"$N" -o "$T/t" "$ROOT/tests/netshare/test_netdrive_cfg.cc" "$N/netdrive_cfg.cc"
"$T/t"
