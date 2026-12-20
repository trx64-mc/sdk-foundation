#!/usr/bin/env bash
# T299 S10, S11: regenerate tests/coreapp/tour_layouts.inc: every coach screen of shoot_host.sh (with EXTRA=1), shoot_s25.sh and shoot_core.sh, recorded
# afresh, identical screens once. Run it after a change to a tour file, to the host's or the core app's screens, or to tour_place's inputs; then test_tour.
# Usage: layouts.sh [OUT]   (OUT: the folder for the pictures and the layout lines, default $TMPDIR/t299)
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/../../.." && pwd)"
OUT="${1:-${TMPDIR:-/tmp}/t299}"
mkdir -p "$OUT"
rm -f "$OUT/layouts_host.txt" "$OUT/layouts_core.txt"
EXTRA=1 bash "$HERE/shoot_host.sh" "$OUT"
bash "$HERE/shoot_s25.sh" "$OUT"
bash "$HERE/shoot_core.sh" "$OUT" > /dev/null
python3 -I "$HERE/mk_layouts.py" "$ROOT/tests/coreapp/tour_layouts.inc" "host=$OUT/layouts_host.txt" "core=$OUT/layouts_core.txt"
