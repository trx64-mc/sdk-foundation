#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Adapted from trx64-mc/core-example tools/pack_core.sh at ab7db40.
# Restore sdk.pin before building. Use local RISC-V tools or an already cached build image.
set -euo pipefail
if [[ $# == 1 && $1 == --version ]]; then
    exec "${PYTHON:-python3}" -I "$(dirname "$0")/tools_version.py"
fi
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
id="${1:?usage: tools/pack_core.sh <core id> --bit <id.bit> [--version <v>] [--bit-commit <sha8>] [--out <file.cor>] [--app-only]}"; shift
[[ $id =~ ^[a-z][a-z0-9_]{1,23}$ ]] || { echo "Invalid core ID" >&2; exit 2; }
py="${PYTHON:-python3}"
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
cfg() { "$py" -I - "$ROOT/cores/$id/core.toml" "$1" <<'PYCFG'
import sys
import tomllib
with open(sys.argv[1], "rb") as f:
    print(tomllib.load(f).get(sys.argv[2], ""))
PYCFG
}
cd "$ROOT"
digest=$(sed -n 's/^sdk_tarball_sha256=//p' sdk.pin)
version=$(sed -n 's/^sdk_version=//p' sdk.pin)
[[ $digest =~ ^[0-9a-f]{64}$ && $version =~ ^[0-9]+[.][0-9]+[.][0-9]+$ ]] || {
    echo 'Invalid sdk.pin' >&2; exit 1;
}
S="$ROOT/.sdk/$digest/trx64-sdk-$version"
[[ -f "$S/VERSION" ]] || { echo "Missing SDK $version. Run trx64mc-cli restore." >&2; exit 1; }
B="$ROOT/build/$id"
sdkid="$digest"
if [ "$(cat "$B/sdk.stamp" 2>/dev/null || true)" != "$sdkid" ]; then
  [ ! -e "$B/app" ] || echo "pack_core: the SDK is not the one build/$id/app was compiled against: the app is built from scratch"
  rm -rf "$B/app" "$B/desc.bin" "$B/$id.elf"
  mkdir -p "$B"; printf '%s\n' "$sdkid" > "$B/sdk.stamp"
fi
mkdir -p "$B/app"
maps=(--maps "$S/maps"); [ -z "$(ls "$A"/*.map.toml 2>/dev/null)" ] || maps+=(--maps "$A")
"$py" -I "$S/tools/descrec.py" compile "$A/desc.toml" "$B/desc.bin" "${maps[@]}" --sizes "$A/sdk.toml" > /dev/null
amaps=(); [ -z "$(ls "$A"/*.map.toml 2>/dev/null)" ] || amaps=(--maps "$A")
runner=("$py")
if ! command -v riscv32-unknown-elf-g++ >/dev/null 2>&1; then
    image="${BUILD_IMAGE:-ghcr.io/jondalar/trx64u-build@sha256:706a976b56de400970d5af3bac9358d063c1d87defe6a3630d3ed26c5bae0c08}"
    runner=(docker run --pull=never --rm -u "$(id -u):$(id -g)" -e HOME=/tmp -v "$ROOT:$ROOT" -w "$ROOT" "$image" python3)
fi
"${runner[@]}" -I "$S/tools/app_build.py" build --sdk "$S" --toml-b "$A/sdk.toml" --out "$B/app" --src "$A/lib" --record "$B/desc.bin" ${amaps[@]+"${amaps[@]}"}
[ -s "$B/app/app.bin" ] && [ -s "$B/app/app.elf" ] || { echo "pack_core: the link made no app.bin and app.elf" >&2; exit 1; }
cp "$B/app/app.elf" "$B/$id.elf"
echo "pack_core: app $(wc -c < "$B/app/app.bin" | tr -d ' ') bytes (SDK $(sed -n 's/^sdk //p' "$S/VERSION"), commit $(sed -n 's/^commit //p' "$S/VERSION"))"
[ "$apponly" = 0 ] || exit 0
[ -s "$bit" ] || { echo "pack_core: no bitstream (--bit)" >&2; exit 1; }
out="${out:-$B/$id.cor}"; mkdir -p "$(dirname "$out")"
ver="${ver:-$(cfg version)}"
revision=$(git -C "$ROOT" rev-parse --short=8 HEAD 2>/dev/null || true)
commits=()
if [[ -n "$revision" ]]; then commits+=(--app-commit "$revision"); fi
if [[ -n "$bitc" ]]; then commits+=(--bit-commit "$bitc"); fi
icon=(); [ -z "$(cfg icon)" ] || icon=(--icon "$ROOT/cores/$id/$(cfg icon)")
short=(); [ -z "$(cfg short)" ] || short=(--short "$(cfg short)")
files=(); idir="$(cfg install_dir)"; istage="$(cfg install_stage)"
if [ -n "$idir" ]; then
  files=(--files "$ROOT/cores/$id/$idir")
elif [ -n "$istage" ]; then
  rm -rf "$B/files"; mkdir -p "$B/files"
  (cd "$ROOT" && "$py" -I "cores/$id/$istage" "$id" "build/$id/files") || { echo "pack_core: install_stage cores/$id/$istage failed" >&2; exit 1; }
  [ -n "$(find "$B/files" -type f | head -1)" ] || { echo "pack_core: install_stage cores/$id/$istage wrote no file into build/$id/files" >&2; exit 1; }
  files=(--files "$B/files")
fi
"$py" -I "$S/tools/cor_pack.py" pack-large -o "$out" --id "$id" --name "$(cfg name)" --version "$ver" --bit "$bit" --app "$B/app/app.bin" \
  --heap 0 --sizes "$A/sdk.toml" --desc "$A/desc.toml" ${icon[@]+"${icon[@]}"} ${short[@]+"${short[@]}"} ${files[@]+"${files[@]}"} ${commits[@]+"${commits[@]}"}
bash tools/check_cor.sh "$out"
sum="$(sha256sum "$out" 2>/dev/null || shasum -a 256 "$out")"
echo "$id.cor: $out, $(wc -c < "$out" | tr -d ' ') bytes, sha256 ${sum%% *}, checked"
