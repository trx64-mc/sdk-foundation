#!/usr/bin/env bash
# T299: the core app's coach (a core's own tour, the demo tours/c128.toml) in the menu simulator, every step at 480p, 720p, 1080p.
# Usage: shoot_core.sh [OUT]   (OUT: the folder for the pictures, default $TMPDIR/t299). Each placement is appended to $LAY (default OUT/layouts_core.txt).
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../../.." && pwd)"
OUT="${1:-${TMPDIR:-/tmp}/t299}"
mkdir -p "$OUT"
LAY="${LAY:-$OUT/layouts_core.txt}"
run() { nice -n 15 "$ROOT/tools/menusim/run.sh" c128 --tour "$ROOT/tools/menusim/tours/c128.toml" --first-start --tour-layouts "$LAY" "$@" 2>&1 | grep -E "^\[core\]|refused|unknown|no row" || true; }
for M in 480p 720p 1080p; do
  run --mode $M --shot "$OUT/core-01-home-$M.png"
  run --mode $M --keys RETURN --shot "$OUT/core-02-navF5-$M.png"
  run --mode $M --keys RETURN,X --shot "$OUT/core-03-hint-$M.png"
  run --mode $M --keys RETURN,F5 --shot "$OUT/core-04-tab-$M.png"
  run --mode $M --keys RETURN,F5,2 --shot "$OUT/core-05-item-$M.png"
  run --mode $M --keys RETURN,F5,2,RETURN,DOWN,DOWN,DOWN --shot "$OUT/core-06-rowsel-$M.png"
  run --mode $M --keys RETURN,F5,2,RETURN,DOWN,DOWN,DOWN,RIGHT --shot "$OUT/core-07-status-$M.png"
  run --mode $M --keys RETURN,F5,2,RETURN,DOWN,DOWN,DOWN,RIGHT,RETURN --shot "$OUT/core-08-F8item-$M.png"
  run --mode $M --keys RETURN,F5,2,RETURN,DOWN,DOWN,DOWN,RIGHT,RETURN,RETURN --shot "$OUT/core-09-noanchor-$M.png"
  run --mode $M --keys RETURN,F5,2,RETURN,DOWN,DOWN,DOWN,RIGHT,RETURN,RETURN,RETURN --shot "$OUT/core-10-ended-$M.png"
done
