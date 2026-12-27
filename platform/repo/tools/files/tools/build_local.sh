#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Bitstream, app and .cor of one core on this machine, without GitHub (T279.1 S2): a Linux x86-64 host with docker and your own vivado-env image
# (vivado/build_image.sh). The last lines say WNS, the .cor's size and its SHA-256.
#
#   tools/build_local.sh <core id> [--image vivado-env:2024.1] [--bit <id.bit>] [--part t50|t100] [--publish]
#
# 1. tools/build_core.sh <id> inside the vivado-env image (nice 15, the repository mounted at the same path)   -> build/<id>/out/<id>.bit
# 2. ci/bits.py stage: the bitstream entry <id>-<key> under its key                                            -> build/<id>/entry/<id>-<key>/
# 3. tools/pack_core.sh <id> inside the build image (ci/images.env)                                            -> build/<id>/<id>.cor
# A core whose core.toml `parts` names both FPGA parts (MultiCore T53) runs 1 to 3 per part, the 50T first; the 100T's names are <id>_100t (tools/build_part.py,
# build/<id>_100t/out, its own entry) and build/<id>/<id>_100T.cor. --part builds one of them.
# --bit: skip 1 and 2 and pack this bitstream. --publish: after 3, publish the entry as the release <prefix>bit-<entry> (ci/bits.py publish;
# GITHUB_TOKEN with contents:write on the releases repository, e.g. GITHUB_TOKEN=$(gh auth token)), so the pipeline with Vivado host none
# fetches it. The key and the publish need the code-hash libraries: they run in the build image unless this machine has them.
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"
id="${1:?usage: tools/build_local.sh <core id> [--image IMAGE] [--bit FILE] [--part t50|t100] [--publish]}"; shift
image="$(python3 -I tools/trx64cfg.py get vivado.image)" bit="" publish=0 only=""
while [ $# -gt 0 ]; do
  case "$1" in
    --image) image="$2"; shift 2 ;;
    --bit) bit="$2"; shift 2 ;;
    --part) only="$2"; shift 2 ;;
    --publish) publish=1; shift ;;
    *) echo "build_local: unknown option $1" >&2; exit 2 ;;
  esac
done
targets=(); while IFS= read -r t; do targets+=("$t"); done < <(python3 -I tools/trx64cfg.py targets "$id")
[ "${#targets[@]}" -gt 0 ] || exit 1
case "$only" in
  "") ;;
  t50) targets=("$id") ;;
  t100) [ "${#targets[@]}" = 2 ] || { echo "build_local: cores/$id/core.toml has no parts = [\"t50\", \"t100\"]" >&2; exit 2; }; targets=("${id}_100t") ;;
  *) echo "build_local: --part $only: t50 or t100" >&2; exit 2 ;;
esac
# shellcheck source=../ci/images.env
source ci/images.env
# The key (ci/keys.py) is computed from the git index, the bitstream is built from the working tree: they describe the same bitstream only when
# no file under the key's paths differs. --publish refuses a dirty tree; a plain build runs and says its key does not describe the tree.
dirty=""
if [ -z "$bit" ]; then
  keyspecs=(); while IFS= read -r l; do keyspecs+=("$l"); done < <(for t in "${targets[@]}"; do python3 -I ci/keys.py specs "$t"; done)
  dirty="$(git status --porcelain --untracked-files=all -- "${keyspecs[@]}")"
  if [ -n "$dirty" ]; then
    if [ "$publish" = 1 ]; then
      printf 'build_local: --publish refused: the key is computed from the committed files, the build reads the working tree, and these files differ:\n%s\ncommit or discard them first\n' "$dirty" >&2
      exit 1
    fi
    printf 'build_local: WARNING: these files under the key differ from the commit, so the entry key below does NOT describe this bitstream (no --publish possible):\n%s\n' "$dirty" >&2
  fi
fi
# In the build image as root: its tree-sitter grammars (/opt/codehash/grammars) are readable by root only, so as this machine's user the key
# fails ("grammar 'bash' is not in the local cache dir"). Root needs git's safe.directory for a repository it does not own; what the step wrote
# under build/ goes back to this user.
inbuild() {
  if python3 -I ci/code_hash.py check > /dev/null 2>&1; then "$@"
  else docker run --rm -e HOME=/tmp -e GITHUB_TOKEN -e GITHUB_REPOSITORY -e OWNER="$(id -u):$(id -g)" -v "$ROOT:$ROOT" -w "$ROOT" "$BUILD_IMAGE" \
    sh -c 'git config --global --add safe.directory "$PWD"; rc=0; "$@" || rc=$?; chown -R "$OWNER" build; exit "$rc"' sh "$@"; fi
}
[ -z "$bit" ] || { tools/pack_core.sh "$id" --bit "$bit"; targets=(); }
[ "${#targets[@]}" = 0 ] || rm -rf "build/$id/entry"
for t in ${targets[@]+"${targets[@]}"}; do
  docker image inspect "$image" > /dev/null 2>&1 || { echo "build_local: no image $image here: build it with vivado/build_image.sh (docs/upstream/build-local.md)" >&2; exit 1; }
  # --init: timeout is PID 1 of the container otherwise, orphaned Vivado helpers stay zombies and Vivado waits for them after synthesis
  build=(tools/build_core.sh "$id"); [ "$t" = "$id" ] || build=(python3 -I tools/build_part.py "$t")
  rc=0
  docker run --rm --init -u "$(id -u):$(id -g)" -e HOME=/tmp -v "$ROOT:$ROOT" -w "$ROOT" "$image" nice -n 15 timeout 4h "${build[@]}" || rc=$?
  [ "$rc" != 124 ] || echo "build_local: timeout killed the build after 4 hours (exit 124); see build/$t/stage/host/build_$t/vivado.log (out/ is copied only after Vivado ends)" >&2
  [ "$rc" = 0 ] || exit "$rc"
  inbuild python3 -I ci/bits.py stage "$t" --build "build/$t/out" --to "build/$id/entry"
  tools/pack_core.sh "$id" --bit "build/$t/out/$t.bit"
done
if [ "$publish" = 1 ]; then
  [ -d "build/$id/entry" ] || { echo "build_local: --publish needs a Vivado build of this run (no --bit)" >&2; exit 1; }
  [ -n "${GITHUB_TOKEN:-}" ] || { echo "build_local: --publish needs GITHUB_TOKEN (e.g. GITHUB_TOKEN=\$(gh auth token))" >&2; exit 1; }
  inbuild python3 -I ci/bits.py publish --dir "build/$id/entry" --sha "$(git rev-parse HEAD)"
fi
