#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail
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
