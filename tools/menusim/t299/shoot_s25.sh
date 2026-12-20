#!/usr/bin/env bash
# T299 S25: the ROM tour by itself (F8 > Setup > ROMs) over the menu simulator's default tree, whose cores miss no ROM file: four steps at 720p and 480p.
# Usage: shoot_s25.sh [OUT]   (OUT: the folder for the pictures, default $TMPDIR/t299). Each step's placement is appended to $LAY (default
# OUT/layouts_host.txt), as shoot_host.sh does.
ROOT="$(cd "$(dirname "$0")/../../.." && pwd)"
OUT="${1:-${TMPDIR:-/tmp}/t299}"
mkdir -p "$OUT"
cd "$ROOT"
LAY="${LAY:-$OUT/layouts_host.txt}"
P="F8,DOWN,DOWN,DOWN,DOWN,DOWN,DOWN,DOWN,DOWN,DOWN,DOWN,RETURN,DOWN,DOWN,RETURN"
for mode in 720p 480p; do
  k="$P"
  for n in 1 2 3 4; do
    nice -n 15 tools/menusim/run.sh --host --mode $mode --tour-layouts "$LAY" --keys "$k" --shot "$OUT/t299-60-s25-rtour${n}_${mode}.png" \
      > "$OUT/t299-60-s25-rtour${n}_${mode}.log" 2>&1 || echo "FAIL $n $mode"
    k="$k,RETURN"
  done
done
