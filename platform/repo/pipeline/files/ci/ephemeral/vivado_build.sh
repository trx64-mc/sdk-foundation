#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# The Vivado build of job hz_vivado (.github/workflows/matrix.yml) on the fork's rented server (made from the fork's snapshot,
# ci/ephemeral/snapshot.sh; its runner from ci/ephemeral/user-data-runner.sh): ci/lane.sh <id> vivado for every bitstream named (<id>, <id>_100t), in the snapshot's
# image (its ID checked against the snapshot's record), with the server's Vivado cache; Vivado's progress lines go to the job log as Vivado
# writes them (ci/ephemeral/vivado_follow.py).
#
#   ci/ephemeral/vivado_build.sh OUT_DIR <id>...      env ENTRIES: the dispatcher's {"<id>": "<id>-<key>"}; OUT_DIR/<entry>/ per bitstream.
# A build that fails does not stop the others: what is good goes out (the job uploads it), the script ends red and names what failed.
set -euo pipefail
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd "$HERE/../.." && pwd)"
die() { echo "vivado_build.sh: $*" >&2; exit 1; }
[ $# -ge 2 ] || die "usage: vivado_build.sh OUT_DIR <id>..."
out="$1"; shift
rec=/etc/gh-ephemeral-image
[ -r "$rec" ] || die "no $rec: this server was not made from the Vivado snapshot (ci/ephemeral/snapshot.sh)"
image=$(awk '$1 == "image_ref" { print $2 }' "$rec")
want=$(awk '$1 == "image_id" { print $2 }' "$rec")
got=$(docker image inspect --format '{{.Id}}' "$image")
[ "$got" = "$want" ] || die "image $image is $got, the snapshot's record says $want"
cache=${EPH_VIVADO_CACHE:-/var/lib/gh-vivado/cache}
[ -d "$cache" ] && [ -w "$cache" ] || die "no writable Vivado cache $cache"
mkdir -p "$out"
failed=""
for id in "$@"; do
  entry=$(python3 -I -c 'import json, os, sys; print(json.loads(os.environ["ENTRIES"])[sys.argv[1]])' "$id") || die "ENTRIES names no $id"
  log="$ROOT/build/$id/stage/host/build_$id/vivado.log"
  rm -f "$log"
  t0=$SECONDS
  ENTRY="$entry" VIVADO_IMAGE="$image" VIVADO_CACHE="$cache" CI_VIVADO_OUT="$out" "$ROOT/ci/lane.sh" "$id" vivado &
  pid=$!
  python3 -I "$HERE/vivado_follow.py" --pid "$pid" "$log" &
  follow=$!
  rc=0; wait "$pid" || rc=$?
  wait "$follow" || true
  [ "$rc" = 0 ] || { echo "vivado_build.sh: RED: $id: ci/lane.sh vivado exited $rc" >&2; failed="$failed $id"; continue; }
  s=$((SECONDS - t0))
  echo "$entry: built in $((s / 60)) min $((s % 60)) s on $(nproc) cores: $(cat "$out/$entry/wns.txt" 2>/dev/null || echo 'no wns.txt')" \
    | tee -a "${GITHUB_STEP_SUMMARY:-/dev/null}"
done
[ -z "$failed" ] || die "no bitstream:$failed"
