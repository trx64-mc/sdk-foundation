#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail
cd "$(dirname "$0")/.."
checker=${COR_PACK:-tools/cor_pack.py}
if [[ ! -f "$checker" ]]; then
    echo 'Set COR_PACK to the restored SDK tools/cor_pack.py or supply your own checker.' >&2
    exit 1
fi
exec "${PYTHON:-python3}" -I "$checker" check "${1:?expected a .cor file}"
