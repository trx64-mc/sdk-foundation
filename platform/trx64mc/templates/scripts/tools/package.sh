#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail
cd "$(dirname "$0")/.."
id='@CORE_ID@'
bash tools/pack_core.sh "$id" --bit "${1:-build/$id/out/$id.bit}"
exec bash tools/check_cor.sh "build/$id/$id.cor"
