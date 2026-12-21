#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail
cd "$(dirname "$0")/.."
exec bash tools/build_local.sh '@CORE_ID@' "$@"
