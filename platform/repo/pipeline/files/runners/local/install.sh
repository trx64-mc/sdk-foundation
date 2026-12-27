#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# The fork's self-hosted Vivado runner (T279.1 D8, P-5; docs/upstream/runner-local.md): GitHub's actions/runner, pinned by version and
# SHA-256, on a Linux x86-64 machine with docker and your vivado-env image (vivado/build_image.sh). It is registered to this repository with
# ONE label, trx64.toml [vivado] runner_label, and no default label (no self-hosted, OS or architecture label that a foreign workflow could
# name), and its job-started hook fails every job that is not a push or dispatch run of this repository's pipeline.yml before its first step.
# Run it as the user the runner runs as (a member of the group docker, no sudo rights needed but for --service).
#
#   runners/local/install.sh --repo OWNER/NAME [--dir DIR] [--name NAME] [--cache DIR] [--service]
#       DIR      the runner's folder (default ~/trx64-runner); NAME its name (default <host>-vivado)
#       --cache  a lasting Vivado cache (default DIR/vivado-cache): the job's VIVADO_CACHE (IP and out-of-context entries survive a checkout)
#       --service  install and start the systemd service (./svc.sh, sudo); else start it with DIR/run.sh
#       The registration token: env RUNNER_REG_TOKEN (Settings -> Actions -> Runners -> New self-hosted runner; valid one hour), else
#       `gh api` makes one (gh logged in with admin rights on the repository).
#   runners/local/install.sh --remove [--dir DIR]       stop the service, unregister, keep the folder
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
RUNNER_VERSION=2.338.2
RUNNER_SHA256=baebf204307bac6193480852732f0aba2ae97b6c5597c244f4d5558390147c40
die() { echo "install.sh: $*" >&2; exit 1; }
repo="" dir="$HOME/trx64-runner" name="$(hostname -s)-vivado" cache="" service=0 remove=0
while [ $# -gt 0 ]; do
  case "$1" in
    --repo) repo="$2"; shift 2 ;;
    --dir) dir="$2"; shift 2 ;;
    --name) name="$2"; shift 2 ;;
    --cache) cache="$2"; shift 2 ;;
    --service) service=1; shift ;;
    --remove) remove=1; shift ;;
    *) die "unknown option $1" ;;
  esac
done
if [ "$remove" = 1 ]; then
  [ -x "$dir/config.sh" ] || die "no runner in $dir"
  repo="$(sed -n 's/^repo //p' "$dir/trx64-runner.info")"
  [ ! -f "$dir/.service" ] || (cd "$dir" && sudo ./svc.sh stop && sudo ./svc.sh uninstall)
  tok="${RUNNER_REG_TOKEN:-$(gh api -X POST "repos/$repo/actions/runners/remove-token" -q .token)}"
  (cd "$dir" && ./config.sh remove --token "$tok")
  echo "install.sh: the runner of $dir is unregistered from $repo"
  exit 0
fi
[[ "$repo" =~ ^[A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+$ ]] || die "--repo OWNER/NAME is needed"
[ "$(uname -s)-$(uname -m)" = Linux-x86_64 ] || die "Vivado runs on Linux x86-64; this is $(uname -s)-$(uname -m)"
command -v docker > /dev/null && docker info > /dev/null 2>&1 || die "docker is not usable by $(id -un) (group docker?)"
label="$(python3 -I "$ROOT/tools/trx64cfg.py" get vivado.runner_label)"
image="$(python3 -I "$ROOT/tools/trx64cfg.py" get vivado.image)"
case "$label" in self-hosted | linux | Linux | x64 | X64 | ubuntu-* | windows-* | macos-*) die "the label $label is one a foreign job can name: pick another in trx64.toml [vivado] runner_label" ;; esac
docker image inspect "$image" > /dev/null 2>&1 || echo "install.sh: NOTE no image $image here yet (vivado/build_image.sh); the Vivado job needs it"
cache="${cache:-$dir/vivado-cache}"
mkdir -p "$dir" "$cache"
t="$(mktemp -d)"
curl -fsSL --retry 5 -o "$t/runner.tar.gz" \
  "https://github.com/actions/runner/releases/download/v${RUNNER_VERSION}/actions-runner-linux-x64-${RUNNER_VERSION}.tar.gz"
echo "${RUNNER_SHA256}  $t/runner.tar.gz" | sha256sum --check --strict -
tar -xzf "$t/runner.tar.gz" -C "$dir"
rm -rf "$t"
{
  printf '#!/bin/bash\n# written by runners/local/install.sh\nwant=%q\n' "$repo"
  cat <<'HOOK'
ev=${GITHUB_EVENT_NAME:-}
wf=${GITHUB_WORKFLOW_REF:-}
ok=1
case "$ev" in push | workflow_dispatch) ;; *) ok=0 ;; esac
[ "${GITHUB_REPOSITORY:-}" = "$want" ] || ok=0
case "$wf" in "$want/.github/workflows/pipeline.yml@refs/heads/"* | "$want/.github/workflows/pipeline.yml@refs/tags/"*) ;; *) ok=0 ;; esac
if [ "$ok" = 1 ]; then echo "this Vivado runner takes the job: $ev of $wf"; exit 0; fi
echo "::error::this Vivado runner takes only push and dispatch runs of $want's pipeline.yml, not event '$ev' of '$wf'"
exit 1
HOOK
} > "$dir/job-started.sh"
chmod 755 "$dir/job-started.sh"
tok="${RUNNER_REG_TOKEN:-}"
[ -n "$tok" ] || tok="$(gh api -X POST "repos/$repo/actions/runners/registration-token" -q .token)" || die "no registration token (RUNNER_REG_TOKEN or gh)"
(cd "$dir" && ./config.sh --unattended --url "https://github.com/$repo" --token "$tok" --name "$name" --labels "$label" \
   --no-default-labels --work _work --replace)
unset tok
{ echo "ACTIONS_RUNNER_HOOK_JOB_STARTED=$dir/job-started.sh"; echo "VIVADO_CACHE=$cache"; } >> "$dir/.env"
printf 'repo %s\nlabel %s\nimage %s\ncache %s\n' "$repo" "$label" "$image" "$cache" > "$dir/trx64-runner.info"
if [ "$service" = 1 ]; then
  (cd "$dir" && sudo ./svc.sh install "$(id -un)" && sudo ./svc.sh start)
  touch "$dir/.service"
  echo "install.sh: runner $name of $repo runs as a service (label $label)"
else
  echo "install.sh: runner $name of $repo registered (label $label); start it with $dir/run.sh"
fi
echo "install.sh: now set trx64.toml [vivado] host = \"local\" in your fork (docs/upstream/runner-local.md)"
