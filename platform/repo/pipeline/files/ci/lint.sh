#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Step 1 of the matrix, one leg per group of ci/dispatch.py (T279.1 D4). Runs on a laptop as well: `ci/lint.sh tree`, `ci/lint.sh core:example`.
#
#   tree        trx64.toml (tools/trx64cfg.py check) and the tests of the repository's own tools (tests/tools/), no @NAME@ left in the documents, the
#               workflow rules (ci/check_workflows.py), every FROM names files that exist, the source history (trx64.sources.toml, stage.toml:
#               tests/tools/test_sources.py), the syntax of every Python and shell file (shellcheck and actionlint too where they are installed)
#   core:<id>   core.toml, the ports of layer2_<id> against the host's port list, the stage of tools/build_core.sh, and the app against the
#               pinned SDK: the menu record (descrec.py compile) and the TOML A and B (app_build.py build --dry-run), the library with the board's
#               C++ flags, the app's host tests (cores/<id>/app/tests/test_*.cc; a core with app/tests/units.sh: its units and render build
#               through the foundation's harness, tools/harness.py), the layer2 bench (cores/<id>/sim/l2/l2.sh) where verilator is installed
set -euo pipefail
# shellcheck source=lib.sh
source "$(dirname "${BASH_SOURCE[0]}")/lib.sh"
group="${1:?usage: ci/lint.sh tree | core:<id>}"
red=0
step() { echo "--- $*"; }
bad() { echo "LINT RED: $*"; red=1; }
# a warning: the run stays green; on GitHub it is an annotation of the run too
warn() { echo "LINT WARNING: $*"; [ -z "${GITHUB_ACTIONS:-}" ] || echo "::warning::$*"; }
cd "$ROOT"

case "$group" in
  tree)
    step "trx64.toml"
    python3 -I tools/trx64cfg.py check || bad "trx64.toml"
    for c in $(cfg fork.cores); do [ -f "cores/$c/core.toml" ] || bad "trx64.toml names the core $c, there is no cores/$c/core.toml"; done
    python3 -I tests/tools/test_trx64cfg.py || bad "tests/tools/test_trx64cfg.py"
    python3 -I tests/tools/test_build_keys.py || bad "tests/tools/test_build_keys.py"
    python3 -I tests/tools/test_install_keys.py || bad "tests/tools/test_install_keys.py"
    step "both FPGA parts (tests/tools/test_parts.py)"
    python3 -I tests/tools/test_parts.py || bad "tests/tools/test_parts.py"
    step "the foundation's test harness in a core's repository (made-up foundation and repository, T341)"
    python3 -I tests/tools/test_harness.py || bad "tests/tools/test_harness.py"
    if [ -f tests/sim/pll_model.sh ]; then      # the repositories that carry unisim.v (core-example and its copies)
      if command -v verilator > /dev/null && command -v iverilog > /dev/null; then
        step "the PLLE2_BASE model of unisim.v"
        bash tests/sim/pll_model.sh || bad "tests/sim/pll_model.sh"
      else echo "(no verilator and iverilog here: the PLLE2_BASE model is not checked)"; fi
    fi
    step "the source history and the stage maps (tests/tools/test_sources.py)"
    python3 -I tests/tools/test_sources.py || bad "tests/tools/test_sources.py"
    step "the documents carry no placeholder"
    for s in README.md BUILD.md CONTRIBUTING.md PROVENANCE.md LICENSING.md; do
      [ -f "$s" ] || continue                  # a repository made with trx64mc-cli init has README.md and what its owner writes
      ! grep -n -E '@[A-Z][A-Z0-9_]*@' "$s" || bad "$s holds a placeholder"
    done
    step "workflows"
    python3 -I ci/check_workflows.py || bad "workflow rules"
    step "every FROM names files that exist"
    while IFS= read -r f; do
      dir="$(dirname "$f")"
      python3 -I - "$f" "$dir" <<'PY' || bad "$f"
import os, re, sys
sys.path.insert(0, "tools")
import trx64cfg
t = trx64cfg.toml_load(sys.argv[1])
miss = [x for x in (re.sub(r" \(from .*\)$", "", f) for f in t.get("files", [])) if not os.path.exists(os.path.join(sys.argv[2], x))]
if miss:
    sys.exit("%s names files that are not there: %s" % (sys.argv[1], ", ".join(miss[:5])))
PY
    done < <(git ls-files '*FROM' | grep -E '^[^c][^/]*/.*FROM$|^ci/FROM$')
    step "deliver.json names the SDK that was built (T279.1 D19)"
    python3 -I tests/tools/test_sdk_built.py || bad "tests/tools/test_sdk_built.py"
    step "ci/release.py finds the deliver folders of one core and of several"
    python3 -I tests/tools/test_release_dirs.py || bad "tests/tools/test_release_dirs.py"
    step "syntax"
    while IFS= read -r f; do python3 -m py_compile "$f" 2>&1 || bad "$f"; done < <(git ls-files '*.py')
    while IFS= read -r f; do bash -n "$f" || bad "$f"; done < <(git ls-files '*.sh')
    if command -v shellcheck > /dev/null; then
      git ls-files 'ci/*.sh' 'tools/*.sh' 'runners/*.sh' 'vivado/*.sh' 'ci/ephemeral/*.sh' | xargs shellcheck -x -S warning || bad "shellcheck"
    else echo "(no shellcheck here)"; fi
    if command -v actionlint > /dev/null; then actionlint || bad "actionlint"; else echo "(no actionlint here)"; fi ;;
  core:*)
    id="${group#core:}"
    step "core.toml of $id"
    python3 -I - "$ROOT" "$id" <<'PY' || bad "cores/$id/core.toml"
import os, sys
sys.path.insert(0, os.path.join(sys.argv[1], "tools"))
import trx64cfg
c = trx64cfg.core(sys.argv[2])
for k in ("rtl", "icon"):
    for f in (c.get(k) or []) if isinstance(c.get(k), list) else [c.get(k)] if c.get(k) else []:
        if not os.path.exists(os.path.join(sys.argv[1], "cores", sys.argv[2], f)):
            sys.exit("core.toml %s names %s, which is not there" % (k, f))
print("core %s: %s %s" % (c["id"], c["name"], c["version"]))
PY
    step "the ports of layer2_$id"
    python3 -I tools/layer2_ports.py check "$id" || bad "layer2_$id ports"
    step "the stage (tools/build_core.sh --stage-only)"
    tools/build_core.sh "$id" --stage-only || bad "stage"
    if python3 -I tools/trx64cfg.py targets "$id" | grep -qx "${id}_100t"; then
      step "the stage for the XC7A100T (tools/build_part.py --stage-only)"
      python3 -I tools/build_part.py "${id}_100t" --stage-only || bad "stage of the 100T"
    fi
    step "the app against the pinned SDK"
    if sdk_ready; then
      A="cores/$id/app" T="$HANDOFF/lint-$id"; rm -rf "$T"; mkdir -p "$T"
      maps=(--maps "$SDK/maps"); [ -z "$(ls "$A"/*.map.toml 2>/dev/null)" ] || maps+=(--maps "$A")
      python3 -I "$SDK_TOOLS/descrec.py" compile "$A/desc.toml" "$T/desc.bin" "${maps[@]}" --sizes "$A/sdk.toml" > /dev/null || bad "desc.toml"
      [ ! -s "$T/desc.bin" ] || python3 -I "$SDK_TOOLS/app_build.py" build --sdk "$SDK" --toml-b "$A/sdk.toml" --out "$T/app" --src "$A/lib" \
        --record "$T/desc.bin" --dry-run || bad "the TOML A and B against the SDK"
      # the app's host tests (app/tests/test_*.cc): the core's library compiled natively against the SDK's include/ and the driver table of its TOML A.
      # A core with app/tests/units.sh runs them through the foundation's harness instead (T341: tools/harness.py, the SDK pin's source commit)
      harness=0; ! python3 -I tools/harness.py has "$id" || harness=1
      tests=(); if [ "$harness" = 0 ]; then for f in "$A"/tests/test_*.cc; do [ ! -f "$f" ] || tests+=("$f"); done; fi
      cxx="${CXX_HOST:-$(command -v c++ || command -v g++ || true)}"
      if [ "${#tests[@]}" -gt 0 ] || [ "$harness" = 1 ]; then
       if [ -z "$cxx" ]; then echo "(no host C++ compiler here: the app's host tests of $id did not run)"
       else
        step "the app's library of $id with the board's flags$([ "$harness" = 1 ] || echo ", its host tests ($A/tests)")"
        mkdir -p "$T/drv"
        # the driver table app_build made above (it has the blocks of the base the TOML B names in base_blocks); without one, from the core's TOML A alone
        if { [ -f "$T/app/drv/drvtab.h" ] && cp "$T/app/drv/"* "$T/drv/"; } || python3 -I "$SDK_TOOLS/descrec.py" drivers "$A/gateware.toml" "$T/drv" "${maps[@]}" > /dev/null; then
          # the board build's C++ flags, read from the pinned SDK (mk/appflags.mk CPPOPT: gnu++11, no exceptions, no RTTI): the library is checked with
          # them, so code the board's compiler refuses (C++14 and later) is red here and not first in app_build (MSX fork, run 50793455013)
          tgt="$(sed -n 's/^CPPOPT *= *\$(OPTIONS) *//p' "$SDK/mk/appflags.mk" 2>/dev/null | tr ' ' '\n' | grep -E '^-(std=|fno-|fpermissive)' | tr '\n' ' ')"
          std="$(printf '%s\n' $tgt | grep '^-std=' || true)"
          if [ -z "$std" ]; then bad "no CPPOPT -std= in $SDK/mk/appflags.mk"; std=-std=gnu++11; fi
          # the headers: the SDK's include/ and, for a library that is part of the base app (its includes name the base's own headers: ctx.h, cores.h, kickstart.h ...),
          # the base's folders of the package, as the board build takes them (mk/appbuild.mk: base/incdirs.txt, and the folders of the app and the core app)
          sdk_inc=(-I"$SDK/include")
          for d in "$SDK"/base/inc/coreapp/src "$SDK"/base/inc/coreapp/cores "$SDK"/base/inc/uicore "$SDK"/base/inc/app/*; do [ ! -d "$d" ] || sdk_inc+=(-I"$d"); done
          [ ! -f "$SDK/base/incdirs.txt" ] || while read -r d; do [ -z "$d" ] || sdk_inc+=(-I"$SDK/base/inc/$d"); done < "$SDK/base/incdirs.txt"
          # shellcheck disable=SC2086
          "$cxx" $tgt -fsyntax-only "${sdk_inc[@]}" -I"$T/drv" -I"$A/lib" "$A"/lib/*.cc > "$T/lib-target.log" 2>&1 \
            || { tail -20 "$T/lib-target.log"; bad "$A/lib does not build with the board's flags ($tgt)"; }
          for f in ${tests[@]+"${tests[@]}"}; do
            n="$(basename "$f" .cc)"
            # a test builds with the board's standard; one that includes <filesystem> (test code only) with gnu++17
            tstd="$std"; ! grep -q '#include <filesystem>' "$f" || tstd=-std=gnu++17
            if "$cxx" "$tstd" -Wall "${sdk_inc[@]}" -I"$T/drv" -I"$A/lib" "$f" "$A"/lib/*.cc -o "$T/$n" > "$T/$n.log" 2>&1; then
              "$T/$n" || bad "$f"
            else tail -20 "$T/$n.log"; bad "$f does not build"; fi
          done
        else bad "the driver table of $A/gateware.toml (descrec.py drivers)"; fi
       fi
      fi
      if [ "$harness" = 1 ]; then
        step "the app's tests of $id through the foundation's harness (cores/$id/app/tests/units.sh, tools/harness.py)"
        python3 -I tools/harness.py run "$id" || bad "the app's tests of $id (tools/harness.py run $id)"
      fi
    else bad "no SDK (tools/sdk_pin.py --fetch)"; fi
    if [ -x "cores/$id/sim/l2/l2.sh" ]; then
      step "the layer2 bench of $id (cores/$id/sim/l2/l2.sh)"
      if command -v verilator > /dev/null; then "cores/$id/sim/l2/l2.sh" || bad "the layer2 bench of $id"
      else echo "(no verilator here: the layer2 bench of $id did not run)"; fi
    fi ;;
  *) echo "usage: ci/lint.sh tree | core:<id>"; exit 2 ;;
esac
[ "$red" = 0 ] || { echo "LINT RED: $group"; exit 1; }
echo "lint $group: green"
