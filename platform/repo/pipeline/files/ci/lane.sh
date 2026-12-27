#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# One cell of the matrix (T279.1 D4, Kawari's ci/lane.sh in form): one step of one core's lane, run by its job in .github/workflows/matrix.yml.
#
#   ci/lane.sh <core id> <step>         a core whose core.toml `parts` names the 100T (MultiCore T53) has two bitstreams, <id> and <id>_100t: the step
#                                       vivado takes one of them, every other step the core (fetch, package and deliver then handle both parts)
#     vivado    the bitstream in the Vivado image (VIVADO_IMAGE, default trx64.toml [vivado] image; VIVADO_CACHE: a lasting Vivado cache) and
#               its entry folder $CI_VIVADO_OUT/<entry> (ENTRY: the dispatcher's entry). The local runner and the rented server run it.
#     fetch     the entry from its release into $CI_BIT_CACHE (ci/bits.py fetch): red with the way out when no release holds it
#     app       the app alone from the pinned SDK (tools/pack_core.sh --app-only): links without a bitstream
#     package   the app from the pinned SDK and the .cor with the fetched bitstream (tools/pack_core.sh)
#     deliver   $HANDOFF/deliver-<id>/: <id>.cor, <id>_100T.cor (parts), <id>.elf, deliver.json (what the pre-release's manifest.json takes), SHA256SUMS
#     emu       the .cor's own app (package has compared: the 100T's .cor holds the same app) in ue2emu (tests/coreapp/emu/core_round.sh) with Gideon's public ROM folder (ci/emu_kit.sh)
# env: CI_HANDOFF, CI_BIT_CACHE, CI_EMU_ROMS_CACHE (a restored copy of the ROM folder), CI_BRANCH, CI_REF_TYPE.
set -euo pipefail
# shellcheck source=lib.sh
source "$(dirname "${BASH_SOURCE[0]}")/lib.sh"
id="${1:?usage: ci/lane.sh <core id> <step>}" step="${2:?usage: ci/lane.sh <core id> <step>}"
die() { echo "LANE RED: $id $step: $*" >&2; exit 1; }
say() { echo "=== $id $step: $*"; }
bs="$id"; [ "$step" != vivado ] || id="${id%_100t}"
[[ "$id" =~ ^[a-z][a-z0-9_]{1,23}$ ]] && [ -f "$ROOT/cores/$id/core.toml" ] || die "no core cores/$id"
targets="$(python3 -I "$CI_CODE/tools/trx64cfg.py" targets "$id")" || die "cores/$id/core.toml"
d="$HANDOFF/deliver-$id"
entry_dir() {   # <bitstream>
  local e; e="$(ls -d "${CI_BIT_CACHE:?CI_BIT_CACHE}/$1"-???????????????? 2>/dev/null | head -1)"
  [ -n "$e" ] && [ -f "$e/DONE" ] && [ -s "$e/$1.bit" ] || die "no fetched entry of $1 in $CI_BIT_CACHE (step fetch)"
  printf '%s\n' "$e"
}

case "$step" in
  vivado)
    grep -qx "$bs" <<< "$targets" || die "cores/$id/core.toml names no part for $bs"
    [[ "${ENTRY:-}" =~ ^$bs-[0-9a-f]{16}$ ]] || die "ENTRY is '${ENTRY:-}', not an entry of $bs (the dispatcher's output)"
    image="${VIVADO_IMAGE:-$(cfg vivado.image)}"
    docker image inspect "$image" > /dev/null 2>&1 || die "no image $image on this machine (vivado/build_image.sh; docs/upstream/runner-local.md)"
    cache="${VIVADO_CACHE:-$ROOT/.cache}"; mkdir -p "$cache"
    say "$ENTRY in $image, cache $cache"
    build=(tools/build_core.sh "$id"); [ "$bs" = "$id" ] || build=(python3 -I tools/build_part.py "$bs")
    rc=0
    docker run --rm --init -u "$(id -u):$(id -g)" -e HOME=/tmp -e TRX_CACHE="$cache" -v "$ROOT:$ROOT" -v "$cache:$cache" -w "$ROOT" "$image" \
      nice -n 15 timeout "$(( $(cfg vivado.timeout_minutes) - 5 ))m" "${build[@]}" || rc=$?
    [ "$rc" != 124 ] || say "timeout killed the build (exit 124); Vivado's log: build/$bs/stage/host/build_$bs/vivado.log"
    [ "$rc" = 0 ] || die "$bs: ${build[*]} exited $rc (build/$bs/out/vivado.log)"
    python3 -I "$CI_CODE/ci/bits.py" stage "$bs" --build "$ROOT/build/$bs/out" --to "${CI_VIVADO_OUT:?CI_VIVADO_OUT}" --entry "$ENTRY" ;;
  fetch)
    for t in $targets; do python3 -I "$CI_CODE/ci/bits.py" fetch "$t" --out "${CI_BIT_CACHE:?CI_BIT_CACHE}"; done ;;
  app)
    "$ROOT/tools/pack_core.sh" "$id" --app-only ;;
  package)
    ver="$(cor_version "$id")"
    rm -rf "$d"; mkdir -p "$d"
    for t in $targets; do
      e="$(entry_dir "$t")"
      bitc="$(sed -n 's/^commit //p' "$e/key" | cut -c1-8)"
      say "$(basename "$e") (built from ${bitc:-?}), version $ver"
      f="$id.cor"; [ "$t" = "$id" ] || f="${id}_100T.cor"
      "$ROOT/tools/pack_core.sh" "$id" --bit "$e/$t.bit" --version "$ver" --bit-commit "${bitc:-unknown}" --out "$d/$f"
    done
    [ ! -f "$d/${id}_100T.cor" ] || python3 -I "$ROOT/tools/trx64cfg.py" same-app "$d/$id.cor" "$d/${id}_100T.cor" || die "the two .cor files do not hold the same core"
    cp "$ROOT/build/$id/$id.elf" "$d/$id.elf" ;;
  deliver)
    e="$(entry_dir "$id")"; e100=""
    [ "$targets" = "$id" ] || { e100="$(entry_dir "${id}_100t")"; [ -s "$d/${id}_100T.cor" ] || die "no ${id}_100T.cor (step package)"; }
    [ -s "$d/$id.cor" ] && [ -s "$d/$id.elf" ] || die "no $id.cor and $id.elf (step package)"
    python3 -I - "$ROOT" "$id" "$d" "$e" "$(git -C "$ROOT" rev-parse HEAD)" "$(cor_version "$id")" "$e100" <<'PY'
import hashlib, json, os, sys
root, cid, d, e, commit, ver, e100 = sys.argv[1:]
sys.path.insert(0, os.path.join(root, "tools"))
import trx64cfg
def sha(p): return hashlib.sha256(open(p, "rb").read()).hexdigest()
# the SDK that was built (tools/sdk_pin.py --fetch writes .sdk/BUILT.json): the pin's, or the trial's of trx64.toml [sdk] release
built = os.path.join(root, ".sdk", "BUILT.json")
if not os.path.exists(built):
    sys.exit("LANE RED: %s deliver: no .sdk/BUILT.json: the SDK of the build is not known (tools/sdk_pin.py --fetch runs before the build)" % cid)
pin = json.load(open(built))
c = trx64cfg.core(cid)
def bitstream(x, name):
    return {"entry": os.path.basename(x), "release": open(os.path.join(x, "DONE")).read().strip(), "sha256": sha(os.path.join(x, name + ".bit"))}
both = {"bitstream": bitstream(e, cid)}
if e100:
    both["bitstream_100t"] = bitstream(e100, cid + "_100t")
json.dump({"core": cid, "name": c["name"], "commit": commit, "version": ver, **both,
           "sdk": {k: pin.get(k, "") for k in ("sdk_version", "sdk_release", "sdk_repository", "source_commit", "sdk_tarball_sha256")}},
          open(os.path.join(d, "deliver.json"), "w"), indent=2, sort_keys=True)
PY
    files=("$id.cor"); [ -z "$e100" ] || files+=("${id}_100T.cor")
    (cd "$d" && sha256sum "${files[@]}" "$id.elf" deliver.json | tee SHA256SUMS) ;;
  emu)
    [ -s "$d/$id.cor" ] && [ -s "$d/$id.elf" ] || die "no $id.cor and $id.elf (the artifact deliver-$id)"
    (cd "$d" && sha256sum -c --quiet SHA256SUMS) || die "the artifact deliver-$id does not match its SHA256SUMS"
    sdk_ready || die "no SDK (tools/sdk_pin.py --fetch)"
    kit="$HANDOFF/emu-kit"; roms=()
    [ -z "${CI_EMU_ROMS_CACHE:-}" ] || [ ! -d "$CI_EMU_ROMS_CACHE" ] || roms=(--roms "$CI_EMU_ROMS_CACHE")
    "$CI_CODE/ci/emu_kit.sh" "$kit" ${roms[@]+"${roms[@]}"}
    [ -z "${CI_EMU_ROMS_CACHE:-}" ] || [ -d "$CI_EMU_ROMS_CACHE" ] || cp -R "$kit/roms" "$CI_EMU_ROMS_CACHE"
    rc=0; UE2EMU_ROMS="$kit/roms" "$ROOT/tests/coreapp/emu/core_round.sh" "$id" "$d/$id.cor" "$d/$id.elf" "$HANDOFF/emu-$id" || rc=$?
    [ "$rc" = 0 ] || die "tests/coreapp/emu/core_round.sh exited $rc (77: nothing ran)" ;;
  *) die "no step $step (vivado, fetch, app, package, deliver, emu)" ;;
esac
say "green"
