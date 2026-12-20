#!/usr/bin/env bash
# The host-side unit blocks of T299 by hand, with the command lines of tests/hostapp/run.sh (test_wizard) and tests/coreapp/run.sh (test_tour): for a quick
# run after a change to the wizard, the tours or tour.cc without the whole runner.
# Usage: hostunit.sh [-o OUT] wizard|tour ...   (OUT: the build folder, default $TMPDIR/t299/hu)
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../../.." && pwd)"
T="${TMPDIR:-/tmp}/t299/hu"
if [ "${1:-}" = "-o" ]; then T="$2/hu"; shift 2; fi
cd "$ROOT"
source "$ROOT/tests/hostgen.sh"                      # hostio.h, basetab.h from the host's TOML A, on CPATH (descrec.cc needs them)
H="$ROOT/host/app/lib"; HB="$ROOT/coreapp/src"
mkdir -p "$T/cmrec"
cc -c -O1 -o "$T/sha256.o" "$HB/sha256.c"
CMX=("$HB/fileops.cc" "$HB/bootcfg.cc" "$HB/descrec.cc" "$HB/overlay.cc" "$T/sha256.o")
python3 -I - "$ROOT" "$T/cmrec" <<'PY'
import sys
root, out = sys.argv[1:3]
sys.path.insert(0, root + "/tools")
import descrec
for core in ("c128", "pet"):
    p = root + "/cores/%s/app/desc.toml" % core
    open(out + "/%s.bin" % core, "wb").write(descrec.compile_text(open(p).read(), p))
PY
for u in "$@"; do
case "$u" in
wizard)
  python3 "$ROOT/tools/gen_wizflow.py" --check
  c++ -std=gnu++11 -Wall -I"$H" -I"$HB" -I"$ROOT/uicore" -I"$ROOT/app/video" -o "$T/test_wizard" "$ROOT/tests/hostapp/test_wizard.cc" "$H/wizard.cc" "$H/coremaint.cc" \
    "$HB/corefolder.cc" "$HB/cfgfile.cc" "$HB/tour.cc" "$H/hostdecl.cc" "${CMX[@]}" 2>&1
  "$T/test_wizard" "$T/cmrec/c128.bin" "$T/cmrec/pet.bin" ;;
tour)
  c++ -std=gnu++11 -Wall -I"$HB" -o "$T/test_tour" "$ROOT/tests/coreapp/test_tour.cc" "$HB/tour.cc" 2>&1
  "$T/test_tour" ;;
*) echo "hostunit.sh: unknown unit $u (wizard, tour)" >&2; exit 2 ;;
esac
done
