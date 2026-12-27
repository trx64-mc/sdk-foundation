#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# The app of one core and its .cor (T279.1 P-6): the app linked from the pinned SDK alone with the core's TOML A and B, then the large .cor.
#
#   tools/pack_core.sh <core id> --bit <id.bit> [--version <v>] [--bit-commit <sha8>] [--out <file.cor>] [--app-only]
#
# Steps: the SDK of sdk.pin (tools/sdk_pin.py --fetch when it is not unpacked); the menu record (cores/<id>/app/desc.toml against the [sizes] of
# app/sdk.toml, the SDK's descrec.py); the app (the SDK's app_build.py: base archives, the sources the base compiles for the core, the TOML A's
# driver table, the core's library from app/lib); then the SDK's cor_pack.py pack-large (bitstream, app, record 6, the libraries' menus,
# icon, record 8 when core.toml names install files) and cor_pack.py check. Output in build/<id>/: app/ (app.bin, app.elf, app.map), <id>.elf
# (for the emulator), the .cor (default build/<id>/<id>.cor), files/ (install_stage's output) and sdk.stamp (the SDK the app was compiled
# against: another SDK builds the app from scratch). --app-only stops after the link (no bitstream needed).
# Record 8, the files the core writes into its folder on the stick (tools/trx64cfg.py checks the keys, one of the two): core.toml install_dir,
# a committed folder of cores/<id>/, goes to cor_pack.py --files as it is; install_stage, a script of cores/<id>/, runs from the repository's
# root as `python3 -I cores/<id>/<script> <id> build/<id>/files` into an empty folder, which goes to --files. Neither key: no --files.
# The part comes from the bitstream (its IDCODE): one of the XC7A100T (MultiCore T53) gives a .cor for that part, by default build/<id>/<id>_100T.cor, through
# tools/cor_part.py; the app, the menu record and the files are the same for both parts.
# Needs riscv32-unknown-elf-g++ on the PATH (the build image ghcr.io/jondalar/trx64u-build, ci/images.env); without it the script runs itself
# in that image with docker.
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
id="${1:?usage: tools/pack_core.sh <core id> --bit <id.bit> [--version <v>] [--bit-commit <sha8>] [--out <file.cor>] [--app-only]}"; shift
bit="" ver="" bitc="" out="" apponly=0
while [ $# -gt 0 ]; do
  case "$1" in
    --bit) bit="$2"; shift 2 ;;
    --version) ver="$2"; shift 2 ;;
    --bit-commit) bitc="$2"; shift 2 ;;
    --out) out="$2"; shift 2 ;;
    --app-only) apponly=1; shift ;;
    *) echo "pack_core: unknown option $1" >&2; exit 2 ;;
  esac
done
A="$ROOT/cores/$id/app"
[ -f "$A/sdk.toml" ] && [ -f "$A/desc.toml" ] || { echo "pack_core: cores/$id/app has no sdk.toml and desc.toml" >&2; exit 1; }
if ! command -v riscv32-unknown-elf-g++ >/dev/null 2>&1; then
  # shellcheck disable=SC1091
  source "$ROOT/ci/images.env"
  command -v docker >/dev/null 2>&1 || { echo "pack_core: no riscv32-unknown-elf-g++ and no docker: run it in $BUILD_IMAGE" >&2; exit 1; }
  bitabs=""; [ -z "$bit" ] || bitabs="$(cd "$(dirname "$bit")" && pwd)/$(basename "$bit")"
  args=("$id"); [ -z "$bitabs" ] || args+=(--bit "$bitabs")
  [ -z "$ver" ] || args+=(--version "$ver"); [ -z "$bitc" ] || args+=(--bit-commit "$bitc"); [ -z "$out" ] || args+=(--out "$out")
  [ "$apponly" = 0 ] || args+=(--app-only)
  [ -z "$bitabs" ] || case "$bitabs" in "$ROOT"/*) ;; *) echo "pack_core: --bit must lie inside $ROOT for the container" >&2; exit 2 ;; esac
  exec docker run --rm -u "$(id -u):$(id -g)" -v "$ROOT:$ROOT" -w "$ROOT" "$BUILD_IMAGE" bash tools/pack_core.sh "${args[@]}"
fi
cfg() { python3 -I - "$ROOT" "$id" "$1" <<'PY'
import sys
sys.path.insert(0, sys.argv[1] + "/tools")
import trx64cfg
print(trx64cfg.core(sys.argv[2]).get(sys.argv[3], ""))
PY
}
S="$(python3 -I "$ROOT/tools/sdk_pin.py" --path 2>/dev/null || true)"
if [ -z "$S" ] || [ ! -f "$S/VERSION" ]; then python3 -I "$ROOT/tools/sdk_pin.py" --fetch; S="$(python3 -I "$ROOT/tools/sdk_pin.py" --path)"; fi
B="$ROOT/build/$id"
# The app's objects are reused only with the SDK they were compiled against (T321 S4, core-example #7): the unpacked SDK keeps its release
# timestamps, so after tools/sdk_pin.py --fetch moved the pin make finds every object newer than the new headers. The SDK's identity is VERSION's
# commit and base_archive_sha256; when it differs from the stamp of the last build (or there is no stamp), the app's outputs go and the link
# starts from scratch. build/<id>/out (the bitstream) and the stage are not the app's and stay.
sdkid="$(sed -n -E '/^(commit|base_archive_sha256) /p' "$S/VERSION")"
[ "$(printf '%s\n' "$sdkid" | wc -l | tr -d ' ')" = 2 ] || { echo "pack_core: $S/VERSION lacks its commit or base_archive_sha256 line" >&2; exit 1; }
if [ "$(cat "$B/sdk.stamp" 2>/dev/null || true)" != "$sdkid" ]; then
  [ ! -e "$B/app" ] || echo "pack_core: the SDK is not the one build/$id/app was compiled against: the app is built from scratch"
  rm -rf "$B/app" "$B/desc.bin" "$B/$id.elf"
  mkdir -p "$B"; printf '%s\n' "$sdkid" > "$B/sdk.stamp"
fi
mkdir -p "$B/app"
maps=(--maps "$S/maps"); [ -z "$(ls "$A"/*.map.toml 2>/dev/null)" ] || maps+=(--maps "$A")
python3 -I "$S/tools/descrec.py" compile "$A/desc.toml" "$B/desc.bin" "${maps[@]}" --sizes "$A/sdk.toml" > /dev/null
amaps=(); [ -z "$(ls "$A"/*.map.toml 2>/dev/null)" ] || amaps=(--maps "$A")
python3 -I "$S/tools/app_build.py" build --sdk "$S" --toml-b "$A/sdk.toml" --out "$B/app" --src "$A/lib" --record "$B/desc.bin" ${amaps[@]+"${amaps[@]}"}
[ -s "$B/app/app.bin" ] && [ -s "$B/app/app.elf" ] || { echo "pack_core: the link made no app.bin and app.elf" >&2; exit 1; }
cp "$B/app/app.elf" "$B/$id.elf"
echo "pack_core: app $(wc -c < "$B/app/app.bin" | tr -d ' ') bytes (SDK $(sed -n 's/^sdk //p' "$S/VERSION"), commit $(sed -n 's/^commit //p' "$S/VERSION"))"
[ "$apponly" = 0 ] || exit 0
[ -s "$bit" ] || { echo "pack_core: no bitstream (--bit)" >&2; exit 1; }
corpack=("$S/tools/cor_pack.py") cor="$id.cor"
[ "$(python3 -I "$ROOT/tools/trx64cfg.py" part-of "$bit")" != t100 ] || { corpack=("$ROOT/tools/cor_part.py" "$S/tools/cor_pack.py"); cor="${id}_100T.cor"; }
out="${out:-$B/$cor}"; mkdir -p "$(dirname "$out")"
ver="${ver:-$(cfg version)}"
bitc="${bitc:-$(git -C "$ROOT" rev-parse --short=8 HEAD)}"
icon=(); [ -z "$(cfg icon)" ] || icon=(--icon "$ROOT/cores/$id/$(cfg icon)")
short=(); [ -z "$(cfg short)" ] || short=(--short "$(cfg short)")
files=(); idir="$(cfg install_dir)"; istage="$(cfg install_stage)"
if [ -n "$idir" ]; then
  files=(--files "$ROOT/cores/$id/$idir")
elif [ -n "$istage" ]; then
  rm -rf "$B/files"; mkdir -p "$B/files"
  (cd "$ROOT" && python3 -I "cores/$id/$istage" "$id" "build/$id/files") || { echo "pack_core: install_stage cores/$id/$istage failed" >&2; exit 1; }
  [ -n "$(find "$B/files" -type f | head -1)" ] || { echo "pack_core: install_stage cores/$id/$istage wrote no file into build/$id/files" >&2; exit 1; }
  files=(--files "$B/files")
fi
python3 -I "${corpack[@]}" pack-large -o "$out" --id "$id" --name "$(cfg name)" --version "$ver" --bit "$bit" --app "$B/app/app.bin" \
  --heap 0 --sizes "$A/sdk.toml" --desc "$A/desc.toml" "${icon[@]}" "${short[@]}" ${files[@]+"${files[@]}"} --bit-commit "$bitc" \
  --app-commit "$(git -C "$ROOT" rev-parse --short=8 HEAD)"
python3 -I "${corpack[@]}" check "$out" > /dev/null
sum="$(sha256sum "$out" 2>/dev/null || shasum -a 256 "$out")"
echo "$cor: $out, $(wc -c < "$out" | tr -d ' ') bytes, sha256 ${sum%% *}, checked"
