#!/usr/bin/env bash
# T300 D2: the compiler wrapper (tests/ccwrap.sh) must not change what a unit records. A small project is built and run under the read recorder
# (tests/readlog.c) the way a cc_block unit of tests/ctlcache.sh is - one compile-and-link line of three sources and an object of the scratch directory,
# headers from two -I directories (one of them probed and not found), a data file read at run time - and its manifest (tests/ctlcache.py record) is
# taken three times: real compiler, wrapper with an empty ccache (miss), wrapper again (hit, counted by ccache). The three must be equal but for the
# precompiled-header probes (below). For the record it also takes a direct-mode hit and prints what it would lose (why the wrapper uses preprocessor mode there).
#
#   tests/ccwrap_selftest.sh     needs Linux, python3, ccache, and CCW_BIN, CCW_CXX, CCW_CC, CCW_CCACHE from ci/apptests.sh
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
if [ "$(uname -s)" != Linux ] || [ -z "${CCW_BIN:-}" ] || [ -z "${CCW_CCACHE:-}" ] || [ ! -x "$CCW_BIN/c++" ]; then
  echo "ccwrap selftest SKIPPED: not Linux, or no wrapper or no ccache"; exit 0
fi
W="$(mktemp -d)"; trap 'rm -rf "$W"' EXIT
P="$W/p" T="$W/t"; mkdir -p "$P/a" "$P/b/sub" "$P/data" "$T"
"$CCW_CC" -shared -fPIC -O1 -o "$W/readlog.so" "$ROOT/tests/readlog.c" -ldl 2>/dev/null || { echo "ccwrap selftest SKIPPED: the read recorder does not build here"; exit 0; }
printf '#pragma once\nstatic inline int fa(void) { return 1; }\n' > "$P/a/a.h"
printf '#pragma once\n#include "sub/c.h"\nstatic inline int fb(void) { return fc() + 1; }\n' > "$P/b/b.h"
printf '#pragma once\nstatic inline int fc(void) { return 2; }\n' > "$P/b/sub/c.h"
printf '#include "a.h"\n#include "b.h"\nint one(void) { return fa() + fb(); }\n' > "$P/one.cc"
printf '#include <string.h>\n#include "b.h"\nint two(void) { return fb() * (int)strlen("ab"); }\n' > "$P/two.cc"
cat > "$P/main.cc" <<'EOF'
#include <stdio.h>
int one(void); int two(void); int three(void);
int main(void) {
  FILE *f = fopen("data/in.txt", "r"); int c = f ? fgetc(f) : 0; if (f) fclose(f);
  return (one() == 4 && two() == 6 && three() == 3 && c == 'x') ? 0 : 1;
}
EOF
printf 'int three(void) { return 3; }\n' > "$P/three.cc"
printf 'x\n' > "$P/data/in.txt"
"$CCW_CXX" -c -o "$T/three.o" "$P/three.cc"
touch -d "1 minute ago" "$T/three.o"   # older than every run's start stamp: made in the same clock tick as the first one it counted as that run's own product, and the three manifests differed
PATH0="$(printf '%s' "$PATH" | tr ':' '\n' | grep -vxF "$CCW_BIN" | paste -sd: -)"
unit() { c++ -std=gnu++11 -Wall -I"$P/a" -I"$P/b" -o "$T/prog" "$P/main.cc" "$P/one.cc" "$P/two.cc" "$T/three.o" && "$T/prog"; }
export -f unit; export P T
hits() { "$CCW_CCACHE" --print-stats 2>/dev/null | awk -v k="$1" '$1 == k { print $2 }'; }
take() {   # take NAME PATH [ENV=VALUE...] : build and run the unit under the recorder, its manifest to $W/NAME.man
  local name="$1" path="$2"; shift 2
  rm -f "$T/prog"; : > "$W/$name.log"; : > "$W/$name.log.start"
  ( cd "$P" && env "$@" PATH="$path" RL_LOG="$W/$name.log" LD_PRELOAD="$W/readlog.so" bash -c unit ) || { echo "ccwrap selftest: the unit failed ($name)" >&2; exit 1; }
  python3 -I "$ROOT/tests/ctlcache.py" record --root "$P" --tmp "$T" --log "$W/$name.log" > "$W/$name.man"
}
export CCACHE_DIR="$W/ccache"
take real "$PATH0"
take miss "$CCW_BIN:$PATH0"
h0="$(hits preprocessed_cache_hit)"
take hit "$CCW_BIN:$PATH0"
h1="$(hits preprocessed_cache_hit)"
# direct mode: the first run stores ccache's manifest, the second is the hit (the files are seconds old: the mtime/ctime checks are relaxed for it)
take direct0 "$CCW_BIN:$PATH0" CCW_DIRECT=1 CCACHE_SLOPPINESS=include_file_mtime,include_file_ctime
d0="$(hits direct_cache_hit)"
take direct "$CCW_BIN:$PATH0" CCW_DIRECT=1 CCACHE_SLOPPINESS=include_file_mtime,include_file_ctime
d1="$(hits direct_cache_hit)"
# gcc probes <file>.gch beside every header and source when it compiles, not when it only preprocesses: a hit leaves those missing paths out. They guard
# against a precompiled header appearing in the tree, which no build here makes; every other item must be the same.
nogch() { grep -v '^M .*\.gch$' "$1" || true; }
items="$(nogch "$W/real.man" | wc -l | tr -d ' ')"
bad=""
for v in miss hit; do
  if ! cmp -s <(nogch "$W/real.man") <(nogch "$W/$v.man"); then
    bad=1; echo "ccwrap selftest: the $v manifest differs from the real compile's:" >&2; diff <(nogch "$W/real.man") <(nogch "$W/$v.man") | grep '^[<>]' | head -20 >&2
  fi
done
if [ -z "$h0" ] || [ -z "$h1" ] || [ "$((h1 - h0))" -lt 3 ]; then bad=1; echo "ccwrap selftest: the second build through the wrapper was not 3 ccache hits (preprocessed hits ${h0:-?} -> ${h1:-?})" >&2; fi
[ -z "$bad" ] || { echo "ccwrap selftest FAILED: the wrapper changes what a unit records" >&2; exit 1; }
gch="$(comm -23 <(sort "$W/real.man") <(sort "$W/hit.man") | wc -l | tr -d ' ')"
lost="$(comm -23 <(nogch "$W/real.man" | sort) <(nogch "$W/direct.man" | sort))"
echo "ccwrap selftest: real compile, wrapper miss and wrapper hit ($((h1 - h0)) ccache hits) record the same $items items (the hit leaves out $gch *.gch probes);" \
  "a direct-mode hit ($(( ${d1:-0} - ${d0:-0} )) hits) would lose $(printf '%s' "$lost" | grep -c . || true) more, e.g. $(printf '%s' "$lost" | grep '^M ' | head -4 | cut -c1-60 | tr '\n' ' ')"
