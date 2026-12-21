#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail
if [[ $# == 1 && $1 == --version ]]; then
    exec "${PYTHON:-python3}" -I "$(dirname "$0")/tools_version.py"
fi
cd "$(dirname "$0")/.."
checker=${COR_PACK:-tools/cor_pack.py}
if [[ -z "${COR_PACK:-}" && ! -f "$checker" && -f sdk.pin ]]; then
    digest=$(sed -n 's/^sdk_tarball_sha256=//p' sdk.pin)
    version=$(sed -n 's/^sdk_version=//p' sdk.pin)
    if [[ $digest =~ ^[0-9a-f]{64}$ && $version =~ ^[0-9]+[.][0-9]+[.][0-9]+$ ]]; then
        checker=".sdk/$digest/trx64-sdk-$version/tools/cor_pack.py"
    fi
fi
if [[ ! -f "$checker" ]]; then
    echo 'Set COR_PACK to the restored SDK tools/cor_pack.py or supply your own checker.' >&2
    exit 1
fi
exec "${PYTHON:-python3}" -I "$checker" check "${1:?expected a .cor file}"
