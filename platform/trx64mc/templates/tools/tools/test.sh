#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail
cd "$(dirname "$0")/.."
"${PYTHON:-python3}" -m unittest discover -s tests -p 'test_*.py'
if [[ -f cores/@CORE_ID@/app/tests/units.sh ]]; then
    "${PYTHON:-python3}" -I tools/harness.py run '@CORE_ID@'
fi
