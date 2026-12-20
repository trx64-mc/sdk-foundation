#!/usr/bin/env bash
# T300 D2: the compiler of the application tests. ci/apptests.sh copies this file as `c++` and `cc` into a directory outside the tree and puts it
# first in PATH (a copy: the read recorder of a unit, tests/readlog.c, never sees a file of the tree here).
#
# A command that compiles AND links two or more sources (`c++ FLAGS -o BIN a.cc b.cc ... x.o`) is split: each source is compiled to an object
# through ccache with the same flags, CCW_JOBS at a time, then the same command links, each source replaced by its object (same order, same flags).
# The compiler output of the sources is printed in their order. -c goes through ccache. Everything else goes to the real compiler unchanged: one
# source, -E, -M/-MM, -S, --version and the other queries, -x, -MD, -save-temps, -flto, @file, any input that is neither a source nor an object.
# Under the read recorder (RL_LOG set) ccache runs in preprocessor mode: the real preprocessor opens every file, also the paths it probes and
# does not find, so a hit records what a real compile records (a direct-mode hit opens only the headers ccache listed; tests/ccwrap_selftest.sh).
#
#   env  CCW_CXX, CCW_CC   the real compilers (absolute paths)        CCW_CCACHE  ccache (absolute); empty: no ccache
#        CCW_JOBS          compiles at a time (default 4)             CCW_DIRECT=1  direct mode under the recorder too (the selftest only)
set -u
case "${0##*/}" in
  cc) real="${CCW_CC:-}" ;;
  *)  real="${CCW_CXX:-}" ;;
esac
[ -n "$real" ] || { echo "ccwrap: CCW_CXX / CCW_CC is not set (ci/apptests.sh sets them)" >&2; exit 127; }
cache="${CCW_CCACHE:-}"
if [ -n "${RL_LOG:-}" ] && [ -z "${CCW_DIRECT:-}" ]; then export CCACHE_NODIRECT=1; fi

args=("$@") n=$# compile="" out="" srcs=0 cfl=() kind=()
i=0
while [ "$i" -lt "$n" ]; do
  a="${args[$i]}"; k=f
  case "$a" in
    --version|--help|-v|-'###'|-dump*|-print-*|-E|-M|-MM|-S|-x|-x*|-MD|-MMD|-save-temps*|-flto*|@*|-) exec "$real" "$@" ;;
    -c) compile=1 ;;
    -o) out="${args[$((i + 1))]:-}"; kind+=(o o); i=$((i + 2)); continue ;;
    -L|-l|-Xlinker|-T|-u|-z) kind+=(l l); i=$((i + 2)); continue ;;   # link only, with a value
    -I|-D|-U|-include|-imacros|-isystem|-iquote|-idirafter|-isysroot|-MF|-MT|-MQ|-Xpreprocessor|-Xassembler|--param)
      cfl+=("$a" "${args[$((i + 1))]:-}"); kind+=(f f); i=$((i + 2)); continue ;;
    -l*|-L*|-Wl,*|-static|-static-*|-shared|-rdynamic|-s|-nostdlib|-nodefaultlibs|-nostartfiles|-pie|-no-pie) k=l ;;
    -*) cfl+=("$a") ;;
    *.c|*.cc|*.cpp|*.cxx|*.c++|*.C|*.cp|*.CPP) k=s; srcs=$((srcs + 1)) ;;
    *.o|*.a|*.so|*.so.*) k=l ;;
    *) exec "$real" "$@" ;;   # an input this script does not know: the real compiler decides
  esac
  kind+=("$k"); i=$((i + 1))
done

if [ -n "$compile" ]; then
  if [ -n "$cache" ]; then exec "$cache" "$real" "$@"; fi
  exec "$real" "$@"
fi
[ "$srcs" -ge 2 ] && [ -n "$out" ] || exec "$real" "$@"

cmd=("$real"); [ -z "$cache" ] || cmd=("$cache" "$real")
d="$(mktemp -d "${TMPDIR:-/tmp}/ccw.XXXXXX")" || exec "$real" "$@"
trap 'rm -rf "$d"' EXIT
jobs="${CCW_JOBS:-4}"; case "$jobs" in ''|*[!0-9]*|0) jobs=4 ;; esac
link=() objs=() running=0
for ((i = 0; i < n; i++)); do
  if [ "${kind[$i]}" != s ]; then link+=("${args[$i]}"); continue; fi
  o="$d/${#objs[@]}.o"; objs+=("$o"); link+=("$o")
  if [ "$running" -ge "$jobs" ]; then wait -n; running=$((running - 1)); fi
  { "${cmd[@]}" ${cfl[@]+"${cfl[@]}"} -c "${args[$i]}" -o "$o" 2> "$o.err"; echo $? > "$o.rc"; } &
  running=$((running + 1))
done
wait
rc=0
for o in "${objs[@]}"; do
  cat "$o.err" >&2
  r="$(cat "$o.rc" 2>/dev/null || echo 1)"
  [ "$rc" -ne 0 ] || [ "$r" = 0 ] || rc="$r"
done
[ "$rc" -eq 0 ] || exit "$rc"
"$real" "${link[@]}"
