#!/usr/bin/env bash
# T299: the host's coach in the menu simulator over the tree _wiz: the first-start run key by key, the update flow, one PNG per key step and mode.
# Usage: shoot_host.sh [OUT]   (OUT: the folder for the pictures, default $TMPDIR/t299)
# MODES="720p 480p" picks the modes; EXTRA=1 adds S12 (the same coach steps at 1080p) and the pick list of F8 > Setup (S27, D8). A coach step (a name with
# "tour") appends its placement to $LAY (default OUT/layouts_host.txt; tour_log.h), which mk_layouts.py turns into tests/coreapp/tour_layouts.inc.
ROOT="$(cd "$(dirname "$0")/../../.." && pwd)"
OUT="${1:-${TMPDIR:-/tmp}/t299}"
mkdir -p "$OUT"
cd "$ROOT"
LAY="${LAY:-$OUT/layouts_host.txt}"
shot() {   # mode name keys [extra args...]
  local mode="$1" name="$2" keys="$3"; shift 3
  local lay=(); case "$name" in *tour*) lay=(--tour-layouts "$LAY") ;; esac
  MENUSIM_HOST_TREE=wiz nice -n 15 tools/menusim/run.sh --host --mode "$mode" "$@" ${lay[@]+"${lay[@]}"} --keys "$keys" --shot "$OUT/${name}_${mode}.png" > "$OUT/${name}_${mode}.log" 2>&1 || echo "FAIL $name $mode"
}
for mode in ${MODES:-720p 480p}; do
  k="UP";                       shot $mode t299-01-welcome "$k" --first-start
  k="RETURN";                   shot $mode t299-02-folders "$k" --first-start
  k="$k,DOWN,RETURN";           shot $mode t299-03-ftour1 "$k" --first-start
  k="$k,RETURN";                shot $mode t299-04-ftour2 "$k" --first-start
  k="$k,RETURN";                shot $mode t299-05-ftour3 "$k" --first-start
  k="$k,RETURN";                shot $mode t299-06-ftour4 "$k" --first-start
  k="$k,RETURN";                shot $mode t299-08-rtour1 "$k" --first-start
  k="$k,RETURN";                shot $mode t299-09-rtour2 "$k" --first-start
  k="$k,RETURN";                shot $mode t299-10-rtour3 "$k" --first-start
  k="$k,RETURN";                shot $mode t299-11-rtour4 "$k" --first-start
  k="$k,RETURN";                shot $mode t299-12-mtour1-row "$k" --first-start
  k="$k,RETURN";                shot $mode t299-13-mtour2-config "$k" --first-start
  k="$k,RETURN";                shot $mode t299-14-mtour3-f3 "$k" --first-start
  shot $mode t299-15-mtour3-hint "$k,X" --first-start
  k="$k,F3";                    shot $mode t299-16-mtour4-add "$k" --first-start
  k="$k,DOWN";                  shot $mode t299-17-mtour4-down "$k" --first-start
  k="$k,A";                     shot $mode t299-18-mtour5-f5 "$k" --first-start
  k="$k,F5";                    shot $mode t299-19-mtour6-auto "$k" --first-start
  k="$k,DOWN,A";                shot $mode t299-20-mtour7-autotag "$k" --first-start
  k="$k,RETURN";                shot $mode t299-21-mtour8-boot "$k" --first-start
  k="$k,RIGHT";                 shot $mode t299-22-mtour9-cbm "$k" --first-start
  k="$k,RETURN";                shot $mode t299-23-mtour10-search "$k" --first-start
  k="$k,RETURN";                shot $mode t299-24-done "$k" --first-start
  shot $mode t299-30-update1 "UP" --first-start update
  shot $mode t299-31-update2 "RETURN" --first-start update
  shot $mode t299-32-update3 "RETURN,RETURN" --first-start update
done
if [ -n "${EXTRA:-}" ]; then
  for mode in 1080p 720p 480p; do
    shot $mode t299-40-s12-ftour2 "RETURN,DOWN,RETURN,RETURN" --first-start
    shot $mode t299-41-s12-mtour6-auto "RETURN,DOWN,RETURN,RETURN,RETURN,RETURN,RETURN,RETURN,RETURN,RETURN,RETURN,RETURN,RETURN,RETURN,F3,DOWN,A,F5" --first-start
  done
  for mode in 720p 480p; do
    shot $mode t299-50-pick "F8,UP"
    for n in 9 10 11; do d=$(printf 'DOWN,%.0s' $(seq 1 $n)); shot $mode t299-51-pick-d$n "F8,${d}RETURN"; done
  done
fi
