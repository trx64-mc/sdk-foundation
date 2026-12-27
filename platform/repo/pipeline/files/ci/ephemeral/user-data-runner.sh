#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# PROVENANCE: TRX64-Ultimate ci/ephemeral/user-data-runner.sh (branch u27-hetzner, 45ee98e; Alex Damhuis' code in both repositories), K2.
# Changed here: the comments (the snapshot's maker, this repository's workflows); the script is the same.
#
# The cloud-init user data of this repository's Vivado server (K2), made from the Vivado snapshot that TRX64-Ultimate's
# ci/ephemeral/snapshot.sh made and both repositories share (Ubuntu 24.04, Docker, the image vivado-env:2024.1, TRX64-Ultimate's Vivado cache
# entries in /opt/trx-cache). ci/ephemeral/ghrunner.sh runner-data fills in the @...@ fields; cloud-init runs the result once, as root, at the
# first boot.
#
#  1. Cap: CAP_MINUTES after this script starts, the machine powers off, whatever runs then. Hetzner bills a server that is off until it is
#     deleted, so the cap ends the runner, not the bill; deleting is the keeper's job (pipeline.yml), the sweep's (vivado-sweep.yml) or a later
#     run's keeper's. No Hetzner token is on this machine.
#  2. No inbound shell: the create request named no SSH key, its root password was dropped; sshd is switched off as well.
#  3. User runner, in the group docker (the Vivado build runs in the image). That group is as good as root, so the machine trusts every job it
#     runs; which jobs those are decide the workflow's guards (matrix.yml: a push of Alex's account or the approval at `vivado`, never a pull
#     request), the runner's one random label and the job-started hook below. No sudo.
#  4. The Vivado cache /var/lib/gh-vivado/cache (TRX_CACHE of ci/ephemeral/vivado_build.sh): the snapshot's entries, then every entry a build
#     on this server adds; it lives as long as the server.
#  5. The official actions/runner release, pinned by version and SHA-256 (checked before it is unpacked), registered ONCE as a normal runner of
#     the repository (not ephemeral: it takes jobs until the keeper removes the registration and deletes the server), with the registration
#     token of the start job (valid one hour, it can only register runners), the one label RUNNER_LABEL and no default label
#     (--no-default-labels: no self-hosted, no OS, no architecture). It runs as a systemd service (svc.sh), so it survives its own updates.
#  6. The job-started hook (ACTIONS_RUNNER_HOOK_JOB_STARTED) fails every job that is not a push or a dispatch run of the repository's
#     pipeline.yml before its first step: a fork's pull request that learnt the label from a public log still gets no step run here.
#  Times go to /var/lib/gh-ephemeral/stamps ("name epoch-seconds"). The registration token is never printed (this script's output lands in
#  /var/log/cloud-init-output.log); the copies cloud-init keeps of this script are removed once the runner is registered (Hetzner's metadata
#  service keeps answering with it until it expires, one hour after the start job made it).
set -euo pipefail
umask 022

RUNNER_VERSION=2.338.2
RUNNER_SHA256=baebf204307bac6193480852732f0aba2ae97b6c5597c244f4d5558390147c40
CAP_MINUTES=@CAP_MINUTES@
REPO=@REPO@
RUNNER_NAME=@RUNNER_NAME@
RUNNER_LABEL=@RUNNER_LABEL@

D=/var/lib/gh-ephemeral
mkdir -p "$D"
chmod 755 "$D"
stamp() { echo "$1 $(date -u +%s)" >> "$D/stamps"; }
stamp userdata
trap 'stamp "failed_at_line_$LINENO"' ERR
{ echo "label $RUNNER_LABEL"; echo "name $RUNNER_NAME"; echo "repo $REPO"; echo "cap_minutes $CAP_MINUTES"; } > "$D/info"

systemd-run --unit=gh-ephemeral-cap --on-active="${CAP_MINUTES}min" --timer-property=AccuracySec=1s \
  /usr/bin/systemctl poweroff --force
systemctl disable --now ssh.service ssh.socket > /dev/null 2>&1 || true

# unattended-upgrades may hold the dpkg lock at the first boot: apt waits for it instead of failing
echo 'DPkg::Lock::Timeout "600";' > /etc/apt/apt.conf.d/90-gh-ephemeral
# no package upgrades while this short-lived machine runs builds (the snapshot is renewed by TRX64-Ultimate's ci/ephemeral/snapshot.sh), and
# no service restarts by needrestart: TRX64-Ultimate's run 46699901713 lost its runner service to a shutdown signal 8.5 min after boot, in the
# middle of place_design (unattended-upgrades, then needrestart; its run 46702376841 showed both in the server's state)
systemctl disable --now apt-daily.timer apt-daily-upgrade.timer > /dev/null 2>&1 || true
systemctl stop apt-daily.service apt-daily-upgrade.service unattended-upgrades.service > /dev/null 2>&1 || true
dpkg --configure -a > /dev/null 2>&1 || true
mkdir -p /etc/needrestart/conf.d
echo "\$nrconf{restart} = 'l';" > /etc/needrestart/conf.d/90-gh-vivado.conf

useradd --create-home --shell /bin/bash runner
if getent group docker > /dev/null; then usermod -aG docker runner; fi

C=/var/lib/gh-vivado
mkdir -p "$C/cache"
if [ -d /opt/trx-cache ]; then cp -a /opt/trx-cache/. "$C/cache/"; fi
chown -R runner:runner "$C"
stamp cache

# the job-started hook: root's file, run by the runner (bash -e) with the job's GITHUB_* variables before the job's first step
mkdir -p /opt/gh-vivado
{
  printf '#!/bin/bash\n# U27: written by ci/ephemeral/user-data-runner.sh\nwant=%q\n' "$REPO"
  cat <<'HOOK'
ev=${GITHUB_EVENT_NAME:-}
wf=${GITHUB_WORKFLOW_REF:-}
ok=1
case "$ev" in push | workflow_dispatch) ;; *) ok=0 ;; esac
[ "${GITHUB_REPOSITORY:-}" = "$want" ] || ok=0
case "$wf" in "$want/.github/workflows/pipeline.yml@refs/heads/"* | "$want/.github/workflows/pipeline.yml@refs/tags/"*) ;; *) ok=0 ;; esac
if [ "$ok" = 1 ]; then
  echo "this Vivado runner takes the job: $ev of $wf"
  exit 0
fi
echo "::error::this Vivado runner takes only push and dispatch runs of $want's pipeline.yml, not event '$ev' of '$wf'"
exit 1
HOOK
} > /opt/gh-vivado/job-started.sh
chmod 755 /opt/gh-vivado/job-started.sh

R=/home/runner/actions-runner
T=$(mktemp -d)
curl -fsSL --retry 5 --retry-all-errors -o "$T/runner.tar.gz" \
  "https://github.com/actions/runner/releases/download/v${RUNNER_VERSION}/actions-runner-linux-x64-${RUNNER_VERSION}.tar.gz"
echo "${RUNNER_SHA256}  $T/runner.tar.gz" | sha256sum --check --strict -
mkdir -p "$R"
tar -xzf "$T/runner.tar.gz" -C "$R"
rm -rf "$T"
stamp downloaded
"$R/bin/installdependencies.sh" > "$D/deps.log" 2>&1
stamp deps
chown -R runner:runner "$R"

REG='@REGTOKEN@'
cd "$R"
runuser -u runner -- env -i HOME=/home/runner USER=runner LOGNAME=runner LANG=C.UTF-8 \
  PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin \
  ./config.sh --unattended --url "https://github.com/$REPO" --token "$REG" --name "$RUNNER_NAME" \
  --labels "$RUNNER_LABEL" --no-default-labels --work _work --replace > "$D/config.log" 2>&1
unset REG
stamp registered
echo "ACTIONS_RUNNER_HOOK_JOB_STARTED=/opt/gh-vivado/job-started.sh" >> "$R/.env"
./svc.sh install runner > "$D/svc.log" 2>&1
./svc.sh start >> "$D/svc.log" 2>&1
stamp runner_start

# the token has registered the runner; cloud-init's copies of this script go
rm -f /var/lib/cloud/instance/user-data.txt /var/lib/cloud/instance/user-data.txt.i
rm -f /var/lib/cloud/instances/*/user-data.txt /var/lib/cloud/instances/*/user-data.txt.i /var/lib/cloud/instances/*/scripts/part-* || true
stamp finished
