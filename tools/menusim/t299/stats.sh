#!/usr/bin/env bash
# T299 S30: the core app's coach under menusim --stats (720p, the demo tour): one KEY line per key inside the coach steps; then the same app without the tour
# (objs_all: every object of the screen, so the difference is what the coach adds).
# Usage: stats.sh [OUT]   (OUT: the folder for the stats files, default $TMPDIR/t299)
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../../.." && pwd)"
OUT="${1:-${TMPDIR:-/tmp}/t299}"
mkdir -p "$OUT"
K="RETURN,X,X,F5,2,RETURN,DOWN,DOWN,RIGHT"
nice -n 15 "$ROOT/tools/menusim/run.sh" c128 --mode 720p --tour "$ROOT/tools/menusim/tours/c128.toml" --first-start --keys "$K" --stats "$OUT/stats_tour.txt" > "$OUT/stats_tour.log" 2>&1
nice -n 15 "$ROOT/tools/menusim/run.sh" c128 --mode 720p --keys "F1,F1" --stats "$OUT/stats_none.txt" > "$OUT/stats_none.log" 2>&1
grep '^KEY' "$OUT/stats_tour.txt" | awk '{ print $2, $3, $4, $5, $6, $7, $NF }'
echo "-- without the tour:"
grep '^KEY' "$OUT/stats_none.txt" | awk '{ print $2, $3, $4, $5, $NF }'
