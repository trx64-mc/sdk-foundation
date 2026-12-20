#!/usr/bin/env bash
# T299 §5 (review of step 6/7): does a change of coreapp/src/tour.cc place every panel as before? Builds placecmp.cc against OLD (a tour.cc file or a git
# revision) and against the tree's tour.cc, runs both over tests/coreapp/tour_layouts.inc and N random layouts (default 20000), compares every field of every
# placement and prints the labels visited per call (max and mean) for the recorded screens and the random ones.
# Usage: placecmp.sh OLD [N] [OUT]   (OUT: the build folder, default $TMPDIR/t299/placecmp)
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../../.." && pwd)"
OLD="${1:?usage: placecmp.sh OLD [N] [OUT]}"
N="${2:-20000}"
T="${3:-${TMPDIR:-/tmp}/t299/placecmp}"
mkdir -p "$T"
if [ -f "$OLD" ]; then cp "$OLD" "$T/tour_old.cc"; else git -C "$ROOT" show "$OLD:coreapp/src/tour.cc" > "$T/tour_old.cc"; fi
CXX=(c++ -std=gnu++11 -O2 -Wall -I"$ROOT/coreapp/src" -I"$ROOT/tests/coreapp")
"${CXX[@]}" -o "$T/old" "$ROOT/tools/menusim/t299/placecmp.cc" "$T/tour_old.cc"
"${CXX[@]}" -o "$T/new" "$ROOT/tools/menusim/t299/placecmp.cc" "$ROOT/coreapp/src/tour.cc"
"$T/old" "$T/old.txt" "$T/old_visits.txt" "$N"
"$T/new" "$T/new.txt" "$T/new_visits.txt" "$N"
NREC="$(grep -c '^static const int TL_' "$ROOT/tests/coreapp/tour_layouts.inc")"
for w in old new; do
  awk -v w="$w" -v n="$NREC" '{ v = $NF; k = NR <= n ? 1 : 2; s[k] += v; c[k]++; if (v > m[k]) { m[k] = v; at[k] = NF > 2 ? $1 " " $2 : $1 } }
    END { printf "%s: recorded screens: max %d (%s) mean %d over %d; random: max %d (%s) mean %d over %d\n", w, m[1], at[1], s[1] / c[1], c[1], m[2], at[2], c[2] ? s[2] / c[2] : 0, c[2] }' "$T/${w}_visits.txt"
done
if cmp -s "$T/old.txt" "$T/new.txt"; then
  echo "placecmp: $(wc -l < "$T/new.txt" | tr -d ' ') placements identical (mark, panel, connector, side, cover, page lines, size)"
else
  echo "placecmp: placements differ:"; diff "$T/old.txt" "$T/new.txt" | head -20; exit 1
fi
