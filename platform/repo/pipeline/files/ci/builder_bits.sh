#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# The build command of the maintainer's builder (Vivado host builder, T279.1 D17; docs/upstream/pipeline.md): one core's bitstream entry. The builder's
# build job runs it in the commit's checkout, inside the Vivado image itself (no docker; ci/lane.sh <id> vivado is the docker form for the local runner and
# the rented server), under the builder's heavy lock:
#
#   ci/builder_bits.sh <bitstream>    -> $CI_BIT_CACHE/<entry>/: <id>.bit, the reports, vivado.log.gz, wns.txt, key (ci/bits.py stage); DONE last
# <bitstream> is the name of the work order's lane bits:<bitstream>: a core id, or <core id>_100t for its XC7A100T bitstream (MultiCore T53).
#
# env: CI_BIT_CACHE (required); CI_ENTRY (the entry the builder computed; without it ci/keys.py computes it, which needs the code-hash libraries);
# TRX_CACHE (the Vivado cache, tools/build_core.sh). A negative WNS fails it (tools/build_core.sh) and leaves no DONE: the builder publishes nothing.
set -euo pipefail
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd "$here/.." && pwd)"
id="${1:?usage: ci/builder_bits.sh <core id>|<core id>_100t}"
core="${id%_100t}"
die() { echo "builder_bits: $id: $*" >&2; exit 1; }
[[ "$core" =~ ^[a-z][a-z0-9_]{1,23}$ ]] && [ -f "$ROOT/cores/$core/core.toml" ] || die "no core cores/$core"
cache="${CI_BIT_CACHE:?CI_BIT_CACHE}"
entry="${CI_ENTRY:-}"
[ -n "$entry" ] || entry="$(python3 -I "$here/keys.py" "$id")" || die "no key (ci/keys.py needs the code-hash libraries)"
[[ "$entry" =~ ^$id-[0-9a-f]{16}$ ]] || die "the entry '$entry' is not one of $id"
[ ! -f "$cache/$entry/DONE" ] || { echo "builder_bits: $entry is in $cache already"; exit 0; }
echo "=== $id: $entry"
if [ "$id" = "$core" ]; then "$ROOT/tools/build_core.sh" "$id"; else python3 -I "$ROOT/tools/build_part.py" "$id"; fi || die "the build failed (build/$id/out/vivado.log)"
mkdir -p "$cache"
tmp="$(mktemp -d "$cache/.stage-$id.XXXXXX")"
trap 'rm -rf "$tmp"' EXIT
python3 -I "$here/bits.py" stage "$id" --build "$ROOT/build/$id/out" --to "$tmp" --entry "$entry" || die "ci/bits.py stage failed"
rm -rf "${cache:?}/$entry"
mv "$tmp/$entry" "$cache/$entry"
: > "$cache/$entry/DONE"
echo "=== $id: $entry in $cache ($(cat "$cache/$entry/wns.txt" 2>/dev/null || echo 'no wns.txt'))"
