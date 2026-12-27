#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# The key run of the maintainer's builder (Vivado host builder, T279.1 D17; docs/upstream/pipeline.md). The builder copies this file and what it runs
# (ci/keys.py, ci/code_hash.py, ci/codehash-requirements.txt, tools/trx64cfg.py) from the trusted branch of this repository into a folder of their own,
# checks the commit out as data beside it, and runs:
#
#   ci/keys.sh --data DIR     print the entry <id>-<key> of every core of DIR's trx64.toml [fork] cores, one per line (ci/keys.py --data DIR names)
#   ci/keys.sh                the same for this tree
#
# Only this tree's code runs; DIR is only read (its trx64.toml, core.toml files and git index). The names must equal those of
# ci/dispatch.py for the same commit (ci/keys.py entry): the builder refuses every entry of a work order it does not compute itself.
set -euo pipefail
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
if [ "${1:-}" = --data ]; then
  [ -n "${2:-}" ] || { echo "usage: ci/keys.sh [--data DIR]" >&2; exit 2; }
  exec python3 -I "$here/keys.py" --data "$2" names
fi
[ $# -eq 0 ] || { echo "usage: ci/keys.sh [--data DIR]" >&2; exit 2; }
exec python3 -I "$here/keys.py" names
