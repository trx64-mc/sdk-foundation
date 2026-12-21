#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail
if [[ $# == 1 && $1 == --version ]]; then
    exec "${PYTHON:-python3}" -I "$(dirname "$0")/tools_version.py"
fi
cd "$(dirname "$0")/.."
id='@CORE_ID@'
exec bash tools/pack_core.sh "$id" --bit "${1:-build/$id/out/$id.bit}"
