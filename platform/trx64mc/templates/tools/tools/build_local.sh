#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Adapted from trx64-mc/core-example tools/build_local.sh at ab7db40.
# The project owns its HDL flow. No remote staging, publication or implicit image pull.
set -euo pipefail
if [[ $# == 1 && $1 == --version ]]; then
    exec "${PYTHON:-python3}" -I "$(dirname "$0")/tools_version.py"
fi
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"
id="${1:?usage: build_local.sh ID [--image IMAGE] [--bit FILE | --stage-only]}"; shift
[[ $id =~ ^[a-z][a-z0-9_]{1,23}$ ]] || { echo "Invalid core ID" >&2; exit 2; }
image="" bit="" stage_only=0
while (( $# )); do
    case "$1" in
        --stage-only) stage_only=1; shift ;;
        --image) image="${2:?expected image}"; shift 2 ;;
        --bit) bit="${2:?expected bitstream}"; shift 2 ;;
        *) echo "Unknown option: $1" >&2; exit 2 ;;
    esac
done
if [[ $stage_only == 1 && -n "$bit" ]]; then
    echo "--bit and --stage-only are mutually exclusive" >&2; exit 2
fi
if [[ -z "$bit" ]]; then
    if [[ -z "$image" ]]; then
        image=$("${PYTHON:-python3}" -I - <<'PY'
import tomllib
with open("trx64.toml", "rb") as f:
    print(tomllib.load(f).get("vivado", {}).get("image", "vivado-env:2024.1"))
PY
)
    fi
    stage=("${PYTHON:-python3}" -I tools/stage_core.py "$id" --image "$image")
    if [[ $stage_only == 1 ]]; then
        exec "${stage[@]}" --stage-only
    fi
    # A stage map replaces the legacy blocks.lock flow, including on adopted projects.
    for dir in build "build/$id" "build/$id/out"; do
        [[ ! -L "$dir" ]] || { echo "Refusing symlink: $dir" >&2; exit 1; }
    done
    if [[ -f "cores/$id/stage.toml" ]]; then
        flow=()
    elif [[ -f tools/build_core.sh ]]; then
        flow=(bash tools/build_core.sh "$id")
    elif [[ -f "cores/$id/build.tcl" ]]; then
        mkdir -p "build/$id/out"
        flow=(vivado -mode batch -nojournal -source "cores/$id/build.tcl")
    else
        echo "Supply tools/build_core.sh ID or cores/$id/build.tcl producing build/$id/out/$id.bit and timing.rpt, or use --bit FILE." >&2
        exit 1
    fi
    bit="build/$id/out/$id.bit"
    timing="build/$id/out/timing.rpt"
    rm -f "$bit" "$timing" "build/$id/$id.cor"
    # A failed run can still leave Vivado output. Keep it out of the default package path.
    trap 'rm -f "$bit"' EXIT
    if (( ${#flow[@]} == 0 )); then
        "${stage[@]}"
    else
        docker run --pull=never --rm --init -u "$(id -u):$(id -g)" -e HOME=/tmp -e TRX_CORE="$id" \
        -e TRX_BUILD="$ROOT/build/$id/out" -v "$ROOT:$ROOT" -w "$ROOT" "$image" \
        nice -n 15 timeout 4h "${flow[@]}"
    fi
    wns=$(awk '/WNS\(ns\)/ {getline; getline; print $1; exit}' "$timing")
    awk -v w="$wns" 'BEGIN {exit !(w ~ /^-?[0-9]+([.][0-9]+)?$/ && w >= 0)}' || {
        echo "Missing or failing WNS: $wns" >&2; exit 1;
    }
    echo "WNS $wns ns"
    trap - EXIT
fi
[[ -s "$bit" ]] || { echo "Missing bitstream: $bit" >&2; exit 1; }
exec bash tools/pack_core.sh "$id" --bit "$bit"
