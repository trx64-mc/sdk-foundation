# SPDX-License-Identifier: GPL-3.0-or-later
# shellcheck shell=bash
# Sourced by ci/*.sh and tests/coreapp/emu/core_round.sh. No per-fork value lives here: they are in trx64.toml (tools/trx64cfg.py).
CI_CODE="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
ROOT="$CI_CODE"
RUN_ID="${CI_RUN_ID:-${GITHUB_RUN_ID:-local}}"
export HANDOFF="${CI_HANDOFF:-$ROOT/.ci/runs/$RUN_ID}"

# the public images (T279.1 D11): ci/images.env is the one place that names them
# shellcheck source=images.env
source "$CI_CODE/ci/images.env"
UE2EMU_IMAGE="${UE2EMU_IMAGE:-$EMU_IMAGE}"

cfg() { python3 -I "$CI_CODE/tools/trx64cfg.py" get "$1"; }

# the ref of the run: pr-<n> on a pull request (GITHUB_REF_NAME is <n>/merge there), else the branch or tag, '/' as '_'
branch_slug() { printf '%s' "${CI_BRANCH:-${GITHUB_REF_NAME:-$(git -C "$ROOT" rev-parse --abbrev-ref HEAD)}}" | tr '/' '_'; }

# the version a .cor of this run carries: x.y.z of a tag v<x.y.z>, else core.toml's version as x.y.z-dev+<sha8> (the hand-over contract §2)
cor_version() {
  local id="$1" ref base
  ref="${CI_BRANCH:-${GITHUB_REF_NAME:-}}"
  if [ "${CI_REF_TYPE:-${GITHUB_REF_TYPE:-}}" = tag ] && [[ "$ref" =~ ^v([0-9]+\.[0-9]+\.[0-9]+)$ ]]; then echo "${BASH_REMATCH[1]}"; return; fi
  base="$(python3 -I - "$CI_CODE" "$id" <<'PY'
import sys
sys.path.insert(0, sys.argv[1] + "/tools")
import trx64cfg
print(trx64cfg.core(sys.argv[2])["version"])
PY
)"
  echo "$base-dev+$(git -C "$ROOT" rev-parse --short=8 HEAD)"
}

# the pinned SDK, unpacked (tools/sdk_pin.py --fetch); exports SDK (its folder) and SDK_TOOLS (descrec.py, cor_pack.py, app_build.py)
sdk_ready() {
  local s
  s="$(python3 -I "$CI_CODE/tools/sdk_pin.py" --path 2>/dev/null || true)"
  if [ -z "$s" ] || [ ! -f "$s/VERSION" ]; then
    python3 -I "$CI_CODE/tools/sdk_pin.py" --fetch >&2 || return 1
    s="$(python3 -I "$CI_CODE/tools/sdk_pin.py" --path)" || return 1
  fi
  export SDK="$s" SDK_TOOLS="$s/tools"
}

# The emulator's kit (ROMs and the like, never in git): only the folder UE2EMU_KIT names; ci/emu_kit.sh KIT makes one.
ue2emu_kit() {
  [ -n "${UE2EMU_KIT:-}" ] && [ -d "$UE2EMU_KIT/roms" ] || return 1
  printf '%s\n' "$UE2EMU_KIT"
}
