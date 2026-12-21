#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail
if [[ $# == 1 && $1 == --version ]]; then
    exec "${PYTHON:-python3}" -I "$(dirname "$0")/tools_version.py"
fi
cd "$(dirname "$0")/.."
while IFS= read -r -d '' script; do
    bash -n "$script"
done < <(find tools -type f -name '*.sh' -print0)
"${PYTHON:-python3}" - <<'PY'
from pathlib import Path
import tomllib

for path in [Path('trx64.toml'), *Path('cores').glob('*/core.toml')]:
    with path.open('rb') as f:
        tomllib.load(f)
PY
