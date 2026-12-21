#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# The checkout checks need only Python. --require-sdk also requires the app tests
# on cold machines. A restored SDK always enables the Standard host tests.
set -euo pipefail
if [[ $# == 1 && $1 == --version ]]; then
    exec "${PYTHON:-python3}" -I "$(dirname "$0")/tools_version.py"
fi
cd "$(dirname "$0")/.."
py="${PYTHON:-python3}"
"$py" -m unittest discover -s tests -p 'test_*.py'
id='@CORE_ID@'
app="cores/$id/app"
if [[ -f "$app/tests/units.sh" ]]; then
    [[ -f tools/harness.py ]] || { echo "Missing T341 harness for $id. Restore the matching SDK test assets first." >&2; exit 1; }
    exec "$py" -I tools/harness.py run "$id"
fi
shopt -s nullglob
tests=("$app"/tests/test_*.cc)
(( ${#tests[@]} )) || exit 0
digest=$(sed -n 's/^sdk_tarball_sha256=//p' sdk.pin)
version=$(sed -n 's/^sdk_version=//p' sdk.pin)
[[ $digest =~ ^[0-9a-f]{64}$ && $version =~ ^[0-9]+[.][0-9]+[.][0-9]+$ ]] || {
    echo 'Invalid sdk.pin' >&2; exit 1;
}
sdk=".sdk/$digest/trx64-sdk-$version"
if [[ ! -f "$sdk/VERSION" ]]; then
    echo "App tests not run: missing SDK $version. Run trx64mc-cli restore and bash tools/test.sh --require-sdk." >&2
    [[ ${1:-} != --require-sdk ]] || exit 1
    exit 0
fi
cxx="${CXX_HOST:-c++}"
command -v "$cxx" >/dev/null 2>&1 || { echo "The app tests need a C++ compiler on this machine: $cxx is not there (install g++ or clang, or name one in CXX_HOST)." >&2; exit 1; }
# CoreExample ab7db40 ci/lint.sh: generate the driver table from this app's TOML A.
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
mkdir "$work/drv"
maps=(--maps "$sdk/maps")
extra=("$app"/*.map.toml)
if (( ${#extra[@]} )); then maps+=(--maps "$app"); fi
"$py" -I "$sdk/tools/descrec.py" drivers "$app/gateware.toml" "$work/drv" "${maps[@]}"
for test in "${tests[@]}"; do
    echo "Host test: $test (SDK $version)"
    "$cxx" -std=gnu++11 -Wall -I"$sdk/include" -I"$work/drv" -I"$app/lib" "$test" "$app"/lib/*.cc -o "$work/unit"
    "$work/unit"
done
