<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
# Vivado host `ephemeral`: a rented server per run

With `[vivado] host = "ephemeral"` a run with a missing bitstream key starts a Hetzner Cloud server from your own snapshot, builds there
and deletes the server again (decision D8, C). The scripts in `ci/ephemeral/` come from the Kawari core (`ci/ephemeral/FROM`).

## What it costs

Hetzner bills a server by the started hour until it is deleted. The keeper (job `vivado_server` of `pipeline.yml`) keeps the server to
minute 55 of its paid hour, so a second build in that hour costs nothing more, then deletes it. The hourly sweep (`vivado-sweep.yml`)
deletes a server whose keeper died. The server also powers itself off after `[ephemeral] cap_minutes`. The snapshot costs a few cents a
month.

## What you set up once

1. **Hetzner project.** Make a project. Make an API token with read and write rights. Store it as the repository secret `HCLOUD_TOKEN`.
2. **GitHub App.** Make an App in your account with the repository permission Administration read and write (the runner registrations).
   Install it on your fork only. Store its id as the repository variable `EPH_APP_ID` and its private key as the secret
   `EPH_APP_KEY`. `ci/ephemeral/apptoken.sh` mints a token per job (one hour).
3. **The image archive.** Build `vivado-env` ([runner-local.md](runner-local.md#the-vivado-env-image)) and save it:
   `vivado/build_image.sh <install dir> --save vivado-env.tar.zst`. The script prints the image ID.
4. **The snapshot.**
   `HCLOUD_TOKEN=... ci/ephemeral/snapshot.sh --repo owner/mycore-repo --archive vivado-env.tar.zst --image-id sha256:<id>`.
   It starts a server with a one-time SSH key, installs docker, streams the archive into `docker load`, checks the image ID and that
   Vivado starts, cleans the machine, powers it off, takes the snapshot (labels `purpose=gh-ephemeral`, `role=vivado`) and deletes the
   server and the key. `--source host` reads the archive over ssh from another machine; `--cache DIR` adds a Vivado cache; `--replace`
   deletes older snapshots; `--dry-run` shows every step and sends nothing.
5. **The fork.** `trx64.toml`: `[vivado] host = "ephemeral"`; `[ephemeral]` names the server types, the locations, the power-off cap and
   the snapshot's selector. 
6. **The question before a paid build.** GitHub makes a missing environment by itself, **without protection: then nobody is asked and the server is paid for**. So make it before the first push: on GitHub open your repository's
   Settings, Environments, New environment, type `vivado`, Configure environment. Tick **Required reviewers**, enter your own GitHub name, click **Save protection rules**. Leave "Prevent self-review" off, or you
   cannot approve your own run. A private repository needs GitHub Enterprise for required reviewers: without that box stay with `host = "none"`. Check: the first run waits at "Approve Vivado" until you click
   Review deployments. A push of a person in `[vivado] approvers` is not asked.

## What a run does

1. `hz_start` (GitHub's runner): takes the repository's server when its paid hour has room (`vivado_server.py lease`), else creates one
   from the newest snapshot of the selector, with one runner that has one random label (`ci/ephemeral/user-data-runner.sh`). No SSH key,
   sshd off, no Hetzner token on the server.
2. `hz_vivado` (the server's runner): `ci/ephemeral/vivado_build.sh` checks the snapshot's image ID and runs `ci/lane.sh <id> vivado`
   for every missing key; Vivado's progress goes to the job log as it is written.
3. `bits_publish` (GitHub's runner) publishes the entries. The keeper deletes the server later.

Every server carries `repo=<owner>.<name>`; every lease, delete and sweep names it. A Hetzner project shared by several repositories is
safe that way.

## Check it

- `ci/ephemeral/hcloud.sh list` shows the servers and snapshots of the project.
- After the run's keeper and the sweep, no server with your repository's label is left (scenario S4).
- `python3 -I ci/ephemeral/vivado_server.py status --repo owner/mycore-repo` shows the servers with their next minute 55.
