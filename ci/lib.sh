# shellcheck shell=bash
# Sourced by the stage scripts (T31). Where a run keeps what one stage hands to
# the next: /cache/multicore/runs/<run id>/<stage>/ on a runner (the volume the Vivado cache
# already uses), .ci/runs/local/<stage>/ in a checkout. The multicore/ part matters: this
# repository and TREX/TRX64-Ultimate share the builder and its /cache, their run ids are
# numbered independently, and the two product lines share the machine, not the cache (T94 D7,
# agreed with the TRX64-Ultimate session 2026-10-13). Only /cache/heavy.lock stays shared (slot 0 of
# heavy_lock below, which gives this repository CI_HEAVY_SLOTS Vivado runs at a time). A stage
# that finished writes its directory completely and a file DONE last.
# Two trees: CI_CODE is the one this file sits in, and every script and Python file below runs from it; ROOT is the one whose files are read (the git
# index, host/layers.txt, the cores' descriptors, ci/vivado.env, ci/bitstream.sh). They are the same tree unless CI_DATA_ROOT names another checkout:
# ci/keys.sh --data sets it, so the builder can run the key code of its trusted ref from a folder of its own over an outside commit's tree, which is
# only read (T239.1 D14). Python runs with -I: nothing of ROOT is on a module path.
CI_CODE="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
ROOT="${CI_DATA_ROOT:-$CI_CODE}"
# shellcheck source=pkg.env
source "$CI_CODE/ci/pkg.env"
RUN_ID="${CI_RUN_ID:-${GITHUB_RUN_ID:-local}}"
if [ -n "${CI_HANDOFF:-}" ]; then
  HANDOFF="$CI_HANDOFF"
elif [ -d /cache ] && [ -w /cache ]; then
  HANDOFF="/cache/multicore/runs/$RUN_ID"
else
  HANDOFF="$ROOT/.ci/runs/$RUN_ID"
fi

# stage_dir <stage>: the stage's hand-over directory, emptied.
stage_dir() {
  rm -rf "${HANDOFF:?}/$1"
  mkdir -p "$HANDOFF/$1"
  printf '%s\n' "$HANDOFF/$1"
}

# need_stage <stage>: the directory of a finished earlier stage, or stop.
need_stage() {
  if [ ! -f "$HANDOFF/$1/DONE" ]; then
    echo "stage $1 left nothing in $HANDOFF/$1" >&2
    return 1
  fi
  printf '%s\n' "$HANDOFF/$1"
}

# --- build by change (T100 D9, ci/plan.py) -----------------------------------------------------------------------
# plan_has <target>: 0 when the plan of this run names the target (host, aux, large:<core>, app:<kind>). Without a
# plan (a stage run alone, the release, a local run) everything is named: the stage builds as it did before D9.
plan_has() { CI_DATA_ROOT="$ROOT" python3 -I "$CI_CODE/ci/plan.py" has "$HANDOFF/plan.json" "$1"; }
# plan_limit <host|aux|large>: the minutes one Vivado run of that kind may take (CI_LIMIT_SECONDS replaces it, for the benches).
plan_limit() { CI_DATA_ROOT="$ROOT" python3 -I "$CI_CODE/ci/plan.py" limit "$1" "$HANDOFF/plan.json"; }

# vivado_limited <kind> <rc file> <command...>: the command with the time limit of its kind; its exit code goes to the rc file
# (the caller pipes the output into a filter, which would lose it). 124 = stopped at the limit (D9.4: that target is red, the
# stage goes on with the next).
vivado_limited() {
  local kind="$1" rcf="$2" secs rc; shift 2
  secs="${CI_LIMIT_SECONDS:-$(( $(plan_limit "$kind") * 60 ))}"
  echo "time limit for this $kind run: $((secs / 60)) min ($secs s)" >&2      # stderr: stdout goes through the log filter
  rc=0; timeout -k 30 "$secs" "$@" || rc=$?
  echo "$rc" > "$rcf"
  [ "$rc" -ne 124 ] || echo "TIMEOUT: the $kind run was stopped after $((secs / 60)) min" >&2
  return 0
}

# Red targets (D9.6, Alex 2026-10-25: "A"): a target that fails is red, every other target of the stage is still built, and the stage ends red
# (T174 D4: at once - the child is red with its reason, nothing waits for a last job). ci/child.sh gives each child its own red directory.
RED_DIR="${CI_RED_DIR:-$(dirname "$HANDOFF")/$(basename "$HANDOFF").red}"
red_reset() { mkdir -p "$RED_DIR"; rm -f "${RED_DIR:?}/$1."*; }
mark_red() { mkdir -p "$RED_DIR"; printf '%s\n' "$3" > "$RED_DIR/$1.$2"; echo "RED target $2 ($1): $3" >&2; report_red "$1" "$2" "$3"; }
# report_red <stage> <target> <text>: a line in the job summary; the commit status is the child's (ci/child.sh).
report_red() { [ -z "${GITHUB_STEP_SUMMARY:-}" ] || printf 'RED %s.%s: %s\n' "$1" "$2" "$3" >> "$GITHUB_STEP_SUMMARY" 2>/dev/null || true; }
reds_of() { local f; for f in "$RED_DIR/$1."*; do [ -e "$f" ] && echo "${f##*/$1.}: $(cat "$f")"; done; return 0; }
# stage_verdict <stage>: 0 when the stage has no red target; 1 (and the list) otherwise.
stage_verdict() {
  local r; r="$(reds_of "$1")"
  [ -n "$r" ] || return 0
  echo "=== red targets of stage $1:"; printf '%s\n' "$r"
  return 1
}
# plan_note <stage dir> <target> <text>: one line of what the stage did with a target, kept for the summary.
plan_note() { echo "plan: $2 - $3"; printf '%s: %s\n' "$2" "$3" >> "$1/plan_result.txt"; }

# lap: seconds since the previous lap (or the start of the script).
_lap_t=$SECONDS
lap() { local d=$((SECONDS - _lap_t)); _lap_t=$SECONDS; printf '%dm%02ds' $((d / 60)) $((d % 60)); }

# ci_branch / ci_ref_type: the ref the run is for. CI_BRANCH and CI_REF_TYPE come first: on a runner of the builder repository GITHUB_REF_NAME names
# that repository's ref, not the ref of the commit that is built (T239.1 D9).
ci_branch() { printf '%s' "${CI_BRANCH:-${GITHUB_REF_NAME:-$(git -C "$ROOT" rev-parse --abbrev-ref HEAD)}}"; }
ci_ref_type() { printf '%s' "${CI_REF_TYPE:-${GITHUB_REF_TYPE:-}}"; }
branch_slug() { ci_branch | tr '/' '_'; }

# T215: every content key hashes the NORMALISED content of a file (ci/code_hash.py: comments cut out, tree-sitter), the same function ci/plan.py
# decides "changed" with; a comment never moves a key, and neither does a documentation file (is_doc: FROM, *.md, README*, PROVENANCE*, LICENSE*, COPYING*; 2026-11-15).
# CODE_HASH=raw turns the normalising off, CODE_HASH_DOCS=keep puts the documentation files back (ci/key_alias.sh pairs the two key sets).
# tree_key <pathspec...>: 16 hex digits over the content of the tracked files
# under the pathspecs, plus (when the checkout has it) the content of vendor/gideon
# and the free text in $KEY_EXTRA. Only the content counts, not commits: a push
# that leaves these files alone gets the same key.
tree_key() {
  python3 -I "$CI_CODE/ci/code_hash.py" check >&2 || return 1
  # the body goes to a file first, in a subshell with pipefail: a failing index / sha256 stage fails the key, it never yields a key from fewer lines
  local body; body="$(mktemp)"
  (
    set -eo pipefail
    # a core's logo (cores/<id>/logo/, T114) is a picture for the boot menu, not gateware: it never moves a key; nor does a core's app part
    # (cores/<id>/app/, T239.3 D10/D11, D27: data the application reads, which no Vivado step reads)
    # set -e / pipefail are off on the left of `|| {...}` (bash ignores them there): every stage ends in an explicit `|| exit 1`
    local idx; idx="$(mktemp)" || exit 1
    git -C "$ROOT" ls-files -s -- "$@" ':(exclude,glob)cores/*/logo/**' ':(exclude,glob)cores/*/app/**' > "$idx" || { rm -f "$idx"; exit 1; }
    (cd "$ROOT" && python3 -I "$CI_CODE/ci/code_hash.py" index < "$idx") || { rm -f "$idx"; exit 1; }
    rm -f "$idx"
    if [ -d "$ROOT/vendor/gideon" ]; then
      # Only what the gateware reads: the VHDL and the files beside it (vendor_gideon.sh `files`). The software of the two
      # applications in the same tree (software/, tools/, target/, roms/) is not gateware: a change to it moves no bitstream key.
      # VENDOR.md only records the commit the copy was made from; it is not listed here and the doc filter (is_doc, *.md) covers it as well
      # (run 898 rebuilt the host for a change without one VHDL line); the copied files themselves count
      local gl; gl="$(mktemp)" || exit 1
      (cd "$ROOT" && { find vendor/gideon/fpga vendor/gideon/target/simulation -type f || exit 1
                        ls vendor/gideon/LICENSE.txt vendor/gideon/software/io/usb/nano_minimal.nan vendor/gideon/software/portable/riscv/bootloader_u64ii.c vendor/gideon/tools/parse_nano.py || exit 1; }) > "$gl" || { rm -f "$gl"; exit 1; }
      LC_ALL=C sort "$gl" > "$gl.s" || { rm -f "$gl" "$gl.s"; exit 1; }
      (cd "$ROOT" && xargs python3 -I "$CI_CODE/ci/code_hash.py" sha256 < "$gl.s") || { rm -f "$gl" "$gl.s"; exit 1; }
      rm -f "$gl" "$gl.s"
    fi
    printf '%s\n' "${KEY_EXTRA:-}"
  ) > "$body" || { rm -f "$body"; echo "tree_key: a stage failed, no key" >&2; return 1; }
  sha256sum < "$body" | cut -c1-16
  rm -f "$body"
}

# files_key <pathspec...>: 16 hex digits over the CONTENT (working tree, so an
# edited checkout counts as well as a clean clone) of the tracked files under the
# pathspecs, plus the commit of every submodule among them. Returns 1, printing
# nothing, when a plain pathspec matches no tracked file: a typo in a dependency
# list must never turn into "depends on nothing". A pathspec that starts with
# ':(exclude)' only narrows the others.
files_key() {
  local spec list names
  python3 -I "$CI_CODE/ci/code_hash.py" check >&2 || return 1
  for spec in "$@"; do
    case "$spec" in ':(exclude)'*) continue ;; esac
    if [ -z "$(git -C "$ROOT" ls-files -- "$spec" | head -1)" ]; then
      echo "files_key: '$spec' matches no tracked file" >&2
      return 1
    fi
  done
  list="$(mktemp)"; names="$(mktemp)"
  git -C "$ROOT" ls-files -s -- "$@" > "$list" || { rm -f "$list" "$names"; echo "files_key: git ls-files failed, no key" >&2; return 1; }
  # documentation (ci/code_hash.py is_doc) never enters a key: `keep` drops it from the list
  awk -F'\t' '{ split($1, a, " "); if (a[1] != "160000") print $2 }' "$list" | (cd "$ROOT" && python3 -I "$CI_CODE/ci/code_hash.py" keep) > "$names" || { rm -f "$list" "$names"; return 1; }
  local body; body="$(mktemp)"
  (
    set -eo pipefail
    awk -F'\t' '{ split($1, a, " "); if (a[1] == "160000") print "submodule", a[2], $2 }' "$list" || exit 1
    local hp; hp="$(mktemp)" || exit 1
    (cd "$ROOT" && python3 -I "$CI_CODE/ci/code_hash.py" hash-paths < "$names") > "$hp" || { rm -f "$hp"; exit 1; }
    paste -d' ' "$hp" "$names" || { rm -f "$hp"; exit 1; }
    rm -f "$hp"
  ) > "$body" || { rm -f "$list" "$names" "$body"; echo "files_key: a stage failed, no key" >&2; return 1; }
  sha256sum < "$body" | cut -c1-16
  rm -f "$list" "$names" "$body"
}

# tool_versions: the first version line of each simulator on PATH, on one line.
tool_versions() {
  { iverilog -V 2>/dev/null | head -1; ghdl --version 2>/dev/null | head -1; verilator --version 2>/dev/null | head -1; } | tr '\n' ' '
}

# mono_key <part> <core>: what decides the flat bitstream of a core with delivery = "cfw" (T113 Q12, ci/bitstream_mono.sh). The core's own sources and its
# build variant (mono_env), plus the shared: files the build reads in place (vendor/icepi/hdmi, cores/common, the cores/common trx_* files, tools/vivado_lib.tcl, Gideon's
# vendoring). NOT host/: a large core builds from its own copy of the host files (cores/<id>/mono/host, part of its sources;
# T164 3a Q1, Alex 2026-11-01: "If that now needs a new core every time, then no include!" / "Copies instead."), so a change in host/ moves no large core's key
# (run 1126 had rebuilt all of them for a host-only change). The shared files the host alone reads (host/gideon_vhdl.tcl) are left out of the key with host/.
# The core's benches (sim/) and its measurement reports (mono/reports/) are in the core's sources for the layer check (ci/layers_check.sh) but are no input of the build.
# mono_specs <core> [layers file]: the pathspecs of a large core's flat build, one per line (mono_key hashes them; ci/lane.sh step 3 diffs them, T213.3 P5)
mono_specs() {
  local lf="${2:-$ROOT/host/layers.txt}" l
  while IFS= read -r l; do
    case "$l" in host/*|:\(exclude\)host/*) ;; *) printf '%s\n' "$l";; esac
  done < <(layer_specs "$lf" shared)
  layer_specs "$lf" "core:$1"
  printf '%s\n' ":(exclude)cores/$1/sim" ":(exclude)cores/$1/mono/reports"
}
# T302 D2: a large core's bitstream key (mono_key) takes of the core's descriptor only what its build reads: the files of `sources` (hashed as files), mono_env and
# delivery (in the key's text). The descriptor files themselves are not hashed (DESC_EXCLUDE: a core's own and one a core's sources reach in another core's folder), so
# a new version, name, order, experimental or roms line builds nothing. A field the build starts to read goes into the key's text in the same change.
DESC_EXCLUDE=(':(exclude,glob)cores/*/core.toml' ':(exclude,glob)cores/*/mono/core.toml')
# desc_build <tree> <core>: the descriptor fields of the build that go into the key's text (T302 D2), on one line
desc_build() {
  local env dl
  env="$(core_toml_of "$1" env "$2" | tr '\n' ' ')" || return 1
  dl="$(core_toml_of "$1" get "$2" delivery)" || return 1
  printf 'env=%sdelivery=%s' "$env" "$dl"
}
mono_key() {
  local lf="${3:-$ROOT/host/layers.txt}" specs l desc
  specs=()
  while IFS= read -r l; do specs+=("$l"); done < <(mono_specs "$2" "$lf")
  desc="$(desc_build "$(layer_root "$lf")" "$2")" || { echo "mono_key: cores/$2: the descriptor cannot be read" >&2; return 1; }
  KEY_EXTRA="mono $2 $1 vivado-env:2024.1 $desc" tree_key "${specs[@]}" "${DESC_EXCLUDE[@]}"
}

# aux_key <part>: ddr2_test and hdmi_test (T87 D7), on their own files, not on the chip's.
aux_key() {
  KEY_EXTRA="aux $1 vivado-env:2024.1" tree_key designs/ddr2_test designs/hdmi_test \
    host/cal_seq.v host/ddr2_lean.v host/jtag_dbg.v host/ddr2_pins.xdc \
    constraints tools/vivado_lib.tcl tools/vendor_gideon.sh tools/patches/gideon \
    ':(exclude)designs/*/sim' ':(exclude)designs/*/build'
}

# cache_put <dir> <key-dir>: copy a finished stage directory into the cache atomically.
# Nothing is deleted here: what stays is decided by ci/cache_gc.sh (pins, history, size cap;
# T87 D14), not by a count of the newest entries of one kind.
cache_put() {
  local src="$1" dst="$2"
  mkdir -p "$(dirname "$dst")"
  local tmp; tmp="$(mktemp -d "$dst.tmp.XXXXXX")"
  chmod 755 "$tmp"
  cp -R "$src/." "$tmp/"
  rm -rf "$dst"
  mv "$tmp" "$dst"
}

# pin_entry <entry dir> [group]: this branch uses the entry (T87 D14). Writes pins/branch.<slug>
# (the HEAD commit in it) and removes that pin from the other entries of the same group (the
# entry's directory name without its key; the group is given when the name differs), so a
# branch pins exactly one entry per group. main and integ-m1 pins are never removed by a
# branch move (cache_gc.sh treats them as permanent), a v* tag pins with pins/tag.<name>.
pin_entry() {
  local entry="$1" base group slug other
  base="$(basename "$entry")"
  group="${2:-${base%-*}}"
  if [ "$(ci_ref_type)" = tag ]; then
    mkdir -p "$entry/pins"
    git -C "$ROOT" rev-parse HEAD > "$entry/pins/tag.$(ci_branch)"
    return 0
  fi
  slug="$(branch_slug)"
  for other in "$(dirname "$entry")/$group"-*; do
    [ -d "$other" ] && [ "$other" != "$entry" ] && rm -f "$other/pins/branch.$slug"
  done
  mkdir -p "$entry/pins"
  git -C "$ROOT" rev-parse HEAD > "$entry/pins/branch.$slug"
}

# --- layers (T87, host/layers.txt) -----------------------------------------------

# layer_root <layers file>: the repository the file belongs to (host/layers.txt -> the root), so
# the helpers also work on a scratch clone whose path is not $ROOT.
layer_root() { local d="${1%/layers.txt}"; printf '%s' "${d%/host}"; }
# core_toml_of <tree> <args...>: tools/core_toml.py of CI_CODE over the core descriptors of <tree> (the code never comes from the tree it reads).
core_toml_of() { local t="$1"; shift; CI_DATA_ROOT="$t" python3 -I "$CI_CODE/tools/core_toml.py" "$@"; }
# layer_sections <layers file>: the names of the sections ("host", "shared", "ignore") plus one
# "core:<name>" per core descriptor (T94 D1: cores/<name>/core.toml replaced the core: sections).
layer_sections() {
  sed -n -E 's/^(host|shared|ignore):[[:space:]]*$/\1/p' "$1"
  core_toml_of "$(layer_root "$1")" list | sed -e '/^$/d' -e 's/^/core:/'
}
# layer_specs <layers file> <section>: the pathspecs of one section, one per line. A core's are
# the sources of its descriptor.
layer_specs() {
  case "$2" in core:*) core_toml_of "$(layer_root "$1")" sources "${2#core:}"; return ;; esac
  awk -v want="$2" '
    /^[[:space:]]*(#|$)/ { next }
    /^(host|shared|ignore):[[:space:]]*$/ { sec = $0; sub(/:.*/, "", sec); next }
    /^core:[A-Za-z0-9_-]+[[:space:]]*$/ { sec = $0; sub(/[[:space:]]+$/, "", sec); next }
    sec == want { sub(/[[:space:]]+$/, ""); print }' "$1"
}
# layer_cores <layers file>: the core names in build order (core.toml order field).
layer_cores() { core_toml_of "$(layer_root "$1")" list; }

# feat_on <name>: 0 when the optional block is on in TRX_FEATURES (unset or empty = all on).
feat_on() {
  [ -n "${TRX_FEATURES:-}" ] || return 0
  case ",$(printf '%s' "$TRX_FEATURES" | tr ' ' ',')," in *",$1,"*) return 0 ;; *) return 1 ;; esac
}
# feat_state <names...>: "name=on|off ..." for the given blocks.
feat_state() { local n; for n in "$@"; do if feat_on "$n"; then printf '%s=on ' "$n"; else printf '%s=off ' "$n"; fi; done; }

# layer_shared_key <layers file>: the content of the shared: files (its own call: an ':(exclude)' of
# the host section must not take them out again).
layer_shared_key() {
  local specs l
  specs=(); while IFS= read -r l; do specs+=("$l"); done < <(layer_specs "$1" shared)
  KEY_EXTRA="shared" tree_key "${specs[@]}"
}

# host_key <part> [layers file]: the host's content key (T284: one flat full build, no reference core, no partition). The files of the host: section, the shared: files
# (the host and the large cores both read them), the host build options (the blocks that live in the host), part and Vivado. Nothing of a core section.
host_key() {
  local lf="${2:-$ROOT/host/layers.txt}" specs l
  specs=(); while IFS= read -r l; do specs+=("$l"); done < <(layer_specs "$lf" host)
  KEY_EXTRA="host shared=$(layer_shared_key "$lf") $1 vivado-env:2024.1 $(feat_state jtag)" tree_key "${specs[@]}"
}

# --- helpers of the Vivado stages ---------------------------------------------------

# vivado_filtered: the lines of Vivado's stdout that matter in the CI log.
vivado_filtered() {
  grep --line-buffered -E "^(ERROR|CRITICAL WARNING|===|Starting [A-Za-z ]+ Task|Phase [0-9]+ [A-Z])|^INFO: \[Route 35-|Number of Nodes with overlaps|Congested Area|^\|.*(Direction|NORTH|SOUTH|EAST|WEST)" || true
}

# wns_of <timing.rpt>: the worst setup slack of the summary, or "none".
wns_of() { local w; w="$({ grep -A2 'WNS(ns)' "$1" || true; } | sed -n 3p | awk '{print $1}')"; printf '%s' "${w:-none}"; }

# wns_fails <wns>: true when the slack is a number below zero.
wns_fails() { [ "$1" != none ] && awk -v w="$1" 'BEGIN { exit !(w < 0) }'; }

# worst_paths <timing.rpt>: the violated paths, short.
worst_paths() {
  grep -A14 "Slack (VIOLATED)" "$1" \
    | grep -E "Slack \(VIOLATED\)|Source:|Destination:|Path Group:|Requirement:|Data Path Delay:|Logic Levels:" | head -48 || true
}

# steps_of <vivado.log>: Vivado's own timer per command, elapsed.
steps_of() {
  grep -E '^(create_project|link_design|generate_target|synth_ip|synth_design|opt_design|place_design|phys_opt_design|route_design|write_checkpoint|write_bitstream|report_[a-z_]+): Time \(s\)' "$1" \
    | sed -E 's/^([a-z_]+): Time \(s\): cpu = ([0-9:.]+) ; elapsed = ([0-9:.]+).*/\1 \3 (cpu \2)/' || true
}

# entry_manifest <dir> key=value ...: manifest.json of a cache entry (strings, plus "files": sha256 of every file).
entry_manifest() {
  local dir="$1"; shift
  python3 - "$dir" "$@" <<'PY'
import hashlib, json, os, sys
d = sys.argv[1]
m = dict(a.split("=", 1) for a in sys.argv[2:])
files = {}
for f in sorted(os.listdir(d)):
    p = os.path.join(d, f)
    if os.path.isfile(p) and f not in ("manifest.json", "DONE"):
        files[f] = hashlib.sha256(open(p, "rb").read()).hexdigest()
m["files"] = files
json.dump(m, open(os.path.join(d, "manifest.json"), "w"), indent=2)
PY
}

# --- the host build (T284: one flat full build, no layers) -----------------------------

# build_host <entry dir> <H> <part>
# Builds host/build.tcl into host/build_host and moves the result into place atomically (cache_put). The entry holds c64_basic.bit (the host's full bitstream, the
# one the flash image, the update files and the .txu carry), its reports and manifest.json (host_key, host_sha = SHA-256 of c64_basic.bit). The caller says why it
# failed in $BUILD_WHY.
# T84 D5b: the host's AXSS register carries the first 8 hex of the host key (host/pins.xdc, tools/vivado_lib.tcl trx_axss), so the boot ROM can tell the running
# host from the one in the flash.
build_host() {
  local entry="$1" H="$2" part="$3" d b tmp wns r
  d="$ROOT/host"; b="$d/build_host"; tmp="$(mktemp -d)"
  heavy_lock required
  export HOME=/tmp/vivado-home TRX_CACHE="${TRX_CACHE:-/cache/multicore}"
  mkdir -p "$HOME" "$b"
  rm -f "${b:?}/routed.dcp" "${b:?}/c64_basic.bit" "${b:?}/timing.rpt" "${b:?}/vivado.rc"
  (cd "$d" && vivado_limited host "$b/vivado.rc" env TRX_BUILD=build_host TRX_HOST_KEY8="$(printf '%s' "$H" | cut -c1-8)" \
     vivado -mode batch -nojournal -log build_host/vivado.log -source build.tcl) | vivado_filtered
  if [ "$(cat "$b/vivado.rc" 2>/dev/null)" = 124 ]; then
    echo "host $H: stopped at the time limit"; BUILD_WHY="timeout (stopped at the limit of the host run)"
    rm -rf "${tmp:?}"; return 1
  fi
  if [ ! -f "$b/c64_basic.bit" ] || [ ! -f "$b/timing.rpt" ]; then
    BUILD_WHY="no bitstream"
    echo "host $H: no bitstream; post-synthesis utilization:"
    grep -E "^\| (Slice LUTs|LUT as Memory|Slice Registers|Block RAM Tile|DSPs|Bonded IOB) " "$b/utilization_synth.rpt" 2>/dev/null || true
    tail -40 "$b/vivado.log" 2>/dev/null || true
    rm -rf "${tmp:?}"; return 1
  fi
  wns="$(wns_of "$b/timing.rpt")"
  echo "WNS host $H: $wns ns"
  grep -E "^\| (Slice LUTs|Slice Registers|Block RAM Tile|DSPs) " "$b/utilization.rpt" 2>/dev/null || true
  grep -E "^=== (impl pass|kept:)" "$b/vivado.log" 2>/dev/null || true
  if wns_fails "$wns"; then
    BUILD_WHY="timing failed (WNS $wns ns)"
    echo "timing failed for the host (WNS $wns ns); worst paths:"
    worst_paths "$b/timing.rpt"
    cp "$b/timing.rpt" "$HANDOFF_OUT/host.timing.rpt"
    rm -rf "${tmp:?}"; return 1
  fi
  cp "$b/c64_basic.bit" "$tmp/c64_basic.bit"
  cp "$b/timing.rpt" "$tmp/host.timing.rpt"
  cp "$b/utilization.rpt" "$tmp/host.utilization.rpt"
  for r in utilization_hier utilization_synth utilization_hier_synth cdc qor_suggestions design_analysis; do
    cp "$b/$r.rpt" "$tmp/host.$r.rpt" 2>/dev/null || true
  done
  gzip -c "$b/vivado.log" > "$tmp/host.vivado.log.gz" 2>/dev/null || true
  steps_of "$b/vivado.log" > "$tmp/host.steps.txt"
  echo "--- Vivado steps, host (elapsed)"; cat "$tmp/host.steps.txt"
  git -C "$ROOT" rev-parse --short=8 HEAD > "$tmp/from"
  entry_manifest "$tmp" host_key="$H" host_id="$H" host_sha="$(sha256sum "$tmp/c64_basic.bit" | cut -d' ' -f1)" \
    from="$(cat "$tmp/from")" part="$part" wns_ns="$wns" vivado="$(vivado -version 2>/dev/null | head -1)"
  cache_put "$tmp" "$entry"
  : > "$entry/DONE"
  rm -rf "${tmp:?}"
}

# T276 P2: a run computes the entry names once, in the dispatcher (ci/order.py writes entry-names.txt, the jobs download it and set CI_ENTRY_NAMES to it). A job
# that has the file reads its keys from it and runs no ci/keys.sh; without CI_ENTRY_NAMES (dev.sh, the builder, a Mac) the callers compute the keys as before.
# named_keys_on: 0 when CI_ENTRY_NAMES is set.
named_keys_on() { [ -n "${CI_ENTRY_NAMES:-}" ]; }
# named_key host|aux|core <id>|mono <id>: the 16 digit key of that entry in the names file. The file is set but the entry is not in it (or twice): red, never a silent compute.
named_key() {
  local kind="${1:?named_key host|aux|core <id>|mono <id>}" id="${2:-}" pre hits
  named_keys_on || { echo "named_key: CI_ENTRY_NAMES is not set" >&2; return 2; }
  [ -s "$CI_ENTRY_NAMES" ] || { echo "named_key: $CI_ENTRY_NAMES is missing or empty" >&2; return 1; }
  case "$kind" in
    host|aux) pre="$kind-" ;;
    core|mono) [ -n "$id" ] || { echo "named_key: $kind needs an id" >&2; return 2; }; pre="$kind-$id-" ;;
    *) echo "named_key: unknown kind $kind" >&2; return 2 ;;
  esac
  hits="$(grep -E "^${pre}[0-9a-f]{16}$" "$CI_ENTRY_NAMES" || true)"
  [ -n "$hits" ] && [ "$(printf '%s\n' "$hits" | wc -l | tr -d ' ')" = 1 ] || { echo "named_key: $CI_ENTRY_NAMES has no single entry ${pre}<key>" >&2; return 1; }
  printf '%s\n' "${hits#"$pre"}"
}

# manifest_get <manifest.json> <field>: one top-level string field.
manifest_get() { python3 -c 'import json,sys; print(json.load(open(sys.argv[1])).get(sys.argv[2], ""))' "$1" "$2"; }

# publish_files <dir>: the pre-release <branch>-<8 digit commit> of the builds repository ($MC_BUILDS_REPO, ci/pkg.env) from the files of <dir>, which must hold the
# SHA256SUMS of the others. Draft, one file at a time with a retry, digests compared with SHA256SUMS, then published; on main, t239.1 and a v* tag it fails without
# BUILDS_TOKEN. ci/publish_release.py has the rest.
publish_files() {
  python3 -I "$CI_CODE/ci/publish_release.py" --dir "$1" --tag "$(branch_slug)-$(git -C "$ROOT" rev-parse --short=8 HEAD)" --sha "$(git -C "$ROOT" rev-parse HEAD)"
}

# image_id <build|sim>: what the keys of the caches that hold the image's tools' output add (ci/image_id.sh).
image_id() { "$CI_CODE/ci/image_id.sh" "$1"; }

# T239.6 D8: the host app is linked from the SDK package (host/app/sdk.toml), no build of its own. link_host_app <package.tgz> <dir with recovery_slot.app> <out dir> <repo root> [archives reference]
# writes <out dir>/hostapp.app (the boot ROM's record), hostapp.elf, hostapp.map, host.archives, and hostapp_emu.elf (the same link with -DHOSTAPP_EMU_FLASH, which the emulator runs: its flash chip is
# accepted there, never packed, never flashed). The archives reference is the list of the base archives' sha256 of the package (S2; tools/sdk_pin.py --stage writes it, and the SDK lane's step package).
link_host_app() {
  local t="$1" blobs="$2" o="$3" r="$4" ref="${5:-}" e hex="$4/host-app/tools/hex2bin"
  mkdir -p "$o"
  # T239.4.2 D9: mbedTLS is the registry app's (apps/registry), the host compiles none of it
  # the record writer of the boot ROM's format (Gideon's tools/hex2bin.c, one C file): ci/trxapps.sh links it into host-app/tools of its build tree, a lane's checkout has none (the file is gitignored)
  [ -x "$hex" ] || { hex="$(mktemp -d)/hex2bin"; cc -std=c99 -o "$hex" "$r/vendor/gideon/tools/hex2bin.c" || return 1; }
  env ${ref:+SDK_ARCHIVES_REF="$ref"} HEX2BIN="$hex" SDK_APP_SRC="$blobs" RV_PREFIX=riscv32-unknown-elf- bash "$r/tools/sdk_core_app.sh" "$t" host "$o" || return 1
  mv "$o/host.app" "$o/hostapp.app" && mv "$o/host.elf" "$o/hostapp.elf" && mv "$o/host.map" "$o/hostapp.map" || return 1
  python3 -I "$r/tools/check_app_size.py" "$o/hostapp.app" || return 1
  python3 -I "$r/tools/check_host_marker.py" "$o/hostapp.app" || return 1     # T358 D13: the updater takes the package for a MultiCore host by this field
  e="$(mktemp -d)"
  env APP_EXTRA="-DHOSTAPP_EMU_FLASH" ${ref:+SDK_ARCHIVES_REF="$ref"} HEX2BIN="$hex" SDK_APP_SRC="$blobs" RV_PREFIX=riscv32-unknown-elf- bash "$r/tools/sdk_core_app.sh" "$t" host "$e" || { rm -rf "$e"; return 1; }
  mv "$e/host.elf" "$o/hostapp_emu.elf"; rm -rf "$e"
}

# heavy_lock: the Vivado runs of one machine are limited by SLOTS (T100 D11). Slot 0 is /cache/heavy.lock, the lock the
# TRX64-Ultimate repository takes as well (its semantics are unchanged: one holder); the further slots are this repository's own,
# /cache/multicore/heavy.slot<n>. CI_HEAVY_SLOTS (default 2) is how many Vivado runs of this repository may run at a time, so with
# slot 0 busy by the other repository the run still gets slot 1. Every slot is tried without waiting, in turn; when all are taken the
# caller polls (CI_HEAVY_POLL seconds, default 5) until one is free. The slot held is printed. flock works across the job containers
# of one host because they share its kernel; the builder reaches /cache over NFS, where flock becomes a POSIX lock on the NAS - the
# slot files are on the same volume, so all builder jobs see each other, while a NAS-local process does not see a builder lock
# (NAS and builder each run their own heavy stages). Idempotent: a script that calls it again keeps its slot; held until it exits.
# heavy_lock required: the Vivado callers (bitstream*.sh) refuse to run under CI without the lock. Tests: CI_HEAVY_LOCK (slot 0 file) and CI_HEAVY_SLOT_DIR (directory of the other slots) replace the /cache paths.
heavy_lock() {
  [ -z "${HEAVY_SLOT:-}" ] || return 0
  local lock0="${CI_HEAVY_LOCK:-/cache/heavy.lock}" dir="${CI_HEAVY_SLOT_DIR:-/cache/multicore}" n i f waited=""
  if ! { [ -d "$(dirname "$lock0")" ] && [ -w "$(dirname "$lock0")" ] && command -v flock >/dev/null; }; then
    # a Vivado caller passes "required": under CI a Vivado run without the lock would break the two-slot limit (D27), so it fails
    # instead of running unlocked; every other caller keeps running without the lock when there is none
    [ "${1:-}" != required ] || [ -z "${CI:-}" ] || { echo "heavy_lock: no $lock0 or no flock under CI: not running without the lock" >&2; return 1; }
    return 0
  fi
  n="${CI_HEAVY_SLOTS:-2}"
  mkdir -p "$dir" 2>/dev/null || n=1
  while :; do
    i=0
    while [ "$i" -lt "$n" ]; do
      if [ "$i" -eq 0 ]; then f="$lock0"; else f="$dir/heavy.slot$i"; fi
      exec 9>"$f"
      if flock -n 9; then
        HEAVY_SLOT="$i"
        echo "heavy lock held: slot $i of $n ($f)"
        return 0
      fi
      exec 9>&-
      i=$((i + 1))
    done
    [ -n "$waited" ] || echo "waiting for a free heavy slot (all $n are taken: $lock0, $dir/heavy.slot*)"
    waited=1
    sleep "${CI_HEAVY_POLL:-5}"
  done
}

# heavy_trylock: a slot only if one is free now (or already held); else 1. For the cache janitor at the end of a stage that built
# nothing: a run of cache hits must not wait an hour behind someone else's Vivado just to clean up (run 260, 2026-10-30).
heavy_trylock() {
  [ -z "${HEAVY_SLOT:-}" ] || return 0
  local lock0="${CI_HEAVY_LOCK:-/cache/heavy.lock}" dir="${CI_HEAVY_SLOT_DIR:-/cache/multicore}" n i f
  [ -d "$(dirname "$lock0")" ] && [ -w "$(dirname "$lock0")" ] && command -v flock >/dev/null || return 0
  n="${CI_HEAVY_SLOTS:-2}"
  mkdir -p "$dir" 2>/dev/null || n=1
  i=0
  while [ "$i" -lt "$n" ]; do
    if [ "$i" -eq 0 ]; then f="$lock0"; else f="$dir/heavy.slot$i"; fi
    exec 9>"$f"
    if flock -n 9; then HEAVY_SLOT="$i"; echo "heavy lock held: slot $i of $n ($f)"; return 0; fi
    exec 9>&-
    i=$((i + 1))
  done
  return 1
}

# cache_gc_if_free: the janitor under a heavy slot when one is free; skipped, not waited for, when every slot is busy.
cache_gc_if_free() {
  if [ -e "${CI_BIT_CACHE:-/cache/multicore/bit}/.fetched" ]; then
    echo "cache_gc skipped: $CI_BIT_CACHE holds entries restored from the builds repository (ci/fetch_bits.sh), not a cache to keep"
    return 0
  fi
  if heavy_trylock; then
    "$CI_CODE/ci/cache_gc.sh" || echo "cache_gc failed (the build is fine)"
  else
    echo "cache_gc skipped: every heavy slot is busy (a Vivado run elsewhere); a later run cleans up"
  fi
}

# file_id: what the update files of this build are named after (Alex, 2026-11-18, translated: "with a tag it becomes the tag name, EVERYWHERE"): on a tag
# (a release, T221) the bundle version x.y.z every display shows (ci/version.sh), on any other build the commit (8 digits). The names:
# trx64host_update_<file_id>.txu (stage package) and .cfw/.ue2 (stage update; a build that is no release adds the date). tools/check_bundle.py checks them.
file_id() {
  if [ "$(ci_ref_type)" = tag ]; then "$CI_CODE/ci/version.sh" bundle; else git -C "$ROOT" rev-parse --short=8 HEAD; fi
}

# build_update_host <manifest.json> <c64_basic.bit> <hostapp.app> <outdir> <recovery_slot.app>: the MultiCore host update
# file (trx64host_update_*.cfw/.ue2) from the same package; its bitstream is the host's one full bitstream (T284). The application it installs
# is our own boot app from stage trxapps, so the commit it records is the manifest's trxapps_commit.
# Before this existed the file was built on a Mac in the u64-build-env image and a release could not be
# made without it (Alex, 2026-10-15: build it with the pipeline).
build_update_host() {
  local manifest="$1" bit="$2" app="$3" out="$4" rec="$5"
  if [ -f /opt/esp/esp-idf/export.sh ]; then
    set +u; . /opt/esp/esp-idf/export.sh >/dev/null; set -u
  fi
  local id bitc appc
  # the id the installer shows in its title: a release's version (file_id), any other build's branch and commit
  if [ "$(ci_ref_type)" = tag ]; then id="$(file_id)"; else id="$(branch_slug)-$(git -C "$ROOT" rev-parse --short=8 HEAD)"; fi
  # Eight digits, not the whole sha: the manifest record keeps 16 bytes NUL-terminated for each
  # (tools/trx_pkg.py:40-41), and a 40-character sha is refused there - which is what run 51 showed.
  bitc="$(python3 -c 'import json,sys; print(json.load(open(sys.argv[1]))["trx64_commit"][:8])' "$manifest")"
  appc="$(python3 -c 'import json,sys; m=json.load(open(sys.argv[1])); print((m.get("trxapps_commit") or m["trx64_commit"])[:8])' "$manifest")"
  "$CI_CODE/tools/make_update.sh" --native --id "$id" --bit-commit "$bitc" --app-commit "$appc" \
      --recovery "$rec" --out "$out" "$bit" "$app"
}

# T174 D2.8: the emulator the app suites run in (tests/hostapp/emu_host.sh). A Linux image whose entrypoint is `ue2emu`; the
# tag is the pinned emulator release (u64-emulator v0.8.2 = d52a42caf81f; v0.8.1 S49: the host's TRNG and ESP32 boot control, T239.4.2; v0.8.2: --net user keeps the bytes before a server's RST). ci/emu/Dockerfile (UE2EMU_TAG, UE2EMU_COMMIT) and .gitea/workflows/emu.yml name it too and move with it; the GitHub jobs take the image by digest
# (.github/workflows/matrix.yml), moved after ci-images.yml pushed the new image (UE2EMU_IMAGE in the environment overrides); ci/ue2emu.sh runs it. The CI jobs have no docker: on GitHub they run in the image ghcr.io/<owner>/trx64u-emu (ci/emu/Dockerfile, built by ci-images.yml), in the Gitea
# workflows (by hand, T239.1 D45) in u64-build-env:emu-$UE2EMU_TAG (ci/emu/build.sh); both have ue2emu on PATH.
UE2EMU_TAG="v0.8.2"
UE2EMU_IMAGE="${UE2EMU_IMAGE:-ue2emu:$UE2EMU_TAG}"
# The kit the emulator needs and the repository must not hold (ROMs, the flash image, the VIC-20 profile, a DFX .cor): a directory, never in git.
# tools/ue2emu_kit.sh makes one. The builder's is in the CI cache.
ue2emu_kit() {
  local k
  for k in "${UE2EMU_KIT:-}" /cache/ue2emu-kit /srv/trx64-build/cache/ue2emu-kit "$HOME/scratch/ue2emu-kit"; do
    [ -n "$k" ] && [ -f "$k/flash.bin" ] && [ -d "$k/roms" ] && { printf '%s\n' "$k"; return 0; }
  done
  return 1
}
