#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# The bitstream keys on your machine: ci/keys.py with the libraries it needs. The first run installs them into build/ (network once, about 60 MB on the disk).
#
#   bash tools/keys.sh mycore          the entry <id>-<key> of one bitstream (mycore_100t: the XC7A100T's)
#   bash tools/keys.sh --all           every bitstream of trx64.toml [fork] cores
#
# The key is made from the committed files (git's index). The same entry before and after a change = Vivado does not run again.
set -euo pipefail
root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
[ $# -gt 0 ] || { echo "usage: bash tools/keys.sh <id> | --all" >&2; exit 2; }
CODE_HASH_LIBS="${CODE_HASH_LIBS:-$root/build/codehash-$(python3 -c 'import sys; print("cp%d%d" % sys.version_info[:2])')}"
export CODE_HASH_LIBS
if ! python3 -I "$root/ci/code_hash.py" check >/dev/null 2>&1; then
  echo "installing the pinned code-hash libraries into $CODE_HASH_LIBS" >&2
  bash "$root/ci/install_codehash.sh" "$CODE_HASH_LIBS" >&2
fi
exec python3 "$root/ci/keys.py" "$@"
