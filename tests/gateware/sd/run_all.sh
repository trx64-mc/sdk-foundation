#!/bin/sh
# T322 D5: the SD blocks' benches in one go (nvc; one process at a time, about 5 minutes on a laptop).
#  1. Gideon's block against sd_port of sd-fast and of sd-slow: the same register accesses, SSn/SCK/MOSI and every read compared (run_compare.sh)
#  2. the stream engine of sd-fast against the card model: random transfers, then the directed and swept run (run.sh)
# Not here, on purpose: run_mutants.sh (12 deliberately broken engines, each must turn the bench red; about 20 minutes) and lint_variants.sh (GHDL on every ultimate_sys).
set -e
here=$(cd "$(dirname "$0")" && pwd)
for b in sd-fast sd-slow; do echo "== compare $b"; SDC_BLOCK=$b sh $here/run_compare.sh 1 3000 2>&1 | grep -E "RESULT"; done
echo "== sd-fast random"; sh $here/run.sh 11 250 0 1 0 2>&1 | grep -E "RESULT|FAIL"
echo "== sd-fast directed"; sh $here/run.sh 21 100 2 1 0 2>&1 | grep -E "RESULT|FAIL"
