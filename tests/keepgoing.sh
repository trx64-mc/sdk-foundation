# shellcheck shell=bash
# Sourced after tests/ctlcache.sh by the suites that can go on after a red unit (tests/hostapp/run.sh, tests/hostapp/render/run.sh, tests/coreapp/run.sh).
# Default: nothing changes, the first red unit ends its suite. With TEST_KEEP_GOING=1 (ci/apptests.sh --keep-going, DEV_KEEP_GOING=1 tools/dev.sh test) every
# unit runs in a subshell of its own, a red one is noted ("RED NAME (rc=N), the suite goes on") and the suite ends red with the list of all of them.
#   kg_wrap FN...        the functions that run one unit (its name is their first argument) go on after a failure
#   kg_check CMD...      a check that is no unit: the command as it is, or noted and passed over
#   kg_end               the last line of the suite: prints the list, exits 1 when it is not empty
KG_RED="$T/kg.red"; : > "$KG_RED"
kg_do() {   # kg_do NAME CMD...
  local name="$1" rc=0; shift
  set +e; ( set -e; "$@" ); rc=$?; set -e
  [ "$rc" -eq 0 ] || { echo "$name" >> "$KG_RED"; echo "RED $name (rc=$rc), the suite goes on"; }
  return 0
}
kg_wrap() {
  [ -n "${TEST_KEEP_GOING:-}" ] || return 0
  local f
  for f in "$@"; do eval "kg_once_$(declare -f "$f")"; eval "$f() { kg_do \"\$1\" kg_once_$f \"\$@\"; }"; done
}
kg_check() { if [ -n "${TEST_KEEP_GOING:-}" ]; then kg_do "$(basename "${2:-$1}")" "$@"; else "$@"; fi; }
kg_end() {
  [ -s "$KG_RED" ] || return 0
  echo "RED units of ${CC_SUITE:-this suite}: $(tr '\n' ' ' < "$KG_RED")" >&2; exit 1
}
