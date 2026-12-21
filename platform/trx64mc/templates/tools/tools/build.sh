#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail
if [[ $# == 1 && $1 == --version ]]; then
    exec "${PYTHON:-python3}" -I "$(dirname "$0")/tools_version.py"
fi
cd "$(dirname "$0")/.."
exec bash tools/build_local.sh '@CORE_ID@' "$@"
