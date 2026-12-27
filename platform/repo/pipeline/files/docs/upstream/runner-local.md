<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
# Vivado host `local`: your self-hosted runner

With `[vivado] host = "local"` the pipeline runs Vivado for a missing bitstream key on your own machine (decision D8, B). The machine
runs GitHub's runner with your `vivado-env` image.

## The vivado-env image

Vivado is not redistributable. Each fork builds the image from its own install; the image never goes to a registry.

1. Download AMD's unified web installer for Vivado 2024.1 (an AMD account is needed). 2024.1 is the release MultiCore builds with.
2. Install Vivado ML Standard, Artix-7 only, with `vivado/install_config_2024.1.txt`:
   `./xsetup --agree XilinxEULA,3rdPartyEULA --batch Install --config vivado/install_config_2024.1.txt --location <install dir>`.
3. Build the image: `vivado/build_image.sh <install dir>`. It prints the Vivado version, the image ID and the size (about 20 GB).

`vivado/Dockerfile`: Ubuntu 22.04, the libraries Vivado needs, Vivado under `/opt/Xilinx`. `vivado/Dockerfile.dockerignore` leaves out
Vitis HLS, the installer and the simulation data. The install folder can go after the build.

## The machine

- Linux on x86-64, docker, 16 GB of RAM or more (32 GB recommended), about 60 GB of free disk for the image, the stage and the cache.
- A user that is a member of the group `docker`. That group is as good as root: the machine trusts every job it runs. The guards below
  decide which jobs those are.

## Install the runner

```
runners/local/install.sh --repo owner/mycore-repo --service
```

The script:

1. downloads GitHub's runner (version and SHA-256 pinned in the script);
2. registers it to your repository with ONE label, `[vivado] runner_label` (default `trx64-vivado`), and `--no-default-labels`: it has
   no `self-hosted`, OS or architecture label that a foreign workflow could name;
3. writes the job-started hook: every job that is not a push or dispatch run of your repository's `pipeline.yml` fails before its first
   step;
4. sets `VIVADO_CACHE` (default `<runner dir>/vivado-cache`): Vivado's IP and out-of-context entries outlive the checkout;
5. with `--service`, installs and starts the systemd service (sudo).

The registration token comes from `RUNNER_REG_TOKEN` (Settings, Actions, Runners, New self-hosted runner) or from `gh api` when `gh` is
logged in with admin rights. Remove the runner with `runners/local/install.sh --remove`.

## Switch the fork to `local`

1. In `trx64.toml`: `[vivado] host = "local"`. Optional: `approvers = [<your GitHub user id>]` (`gh api user -q .id`), so your own
   pushes need no approval.
2. **The question before a build.** GitHub makes a missing environment by itself, **without protection: then nobody is asked and any push starts Vivado on your machine**. So make it before the first push: on GitHub open your repository's
   Settings, Environments, New environment, type `vivado`, Configure environment. Tick **Required reviewers**, enter your own GitHub name, click **Save protection rules**. Leave "Prevent self-review" off, or you
   cannot approve your own run. A private repository needs GitHub Enterprise for required reviewers: without that box stay with `host = "none"`. Check: the first run waits at "Approve Vivado" until you click
   Review deployments. A push of a person in `[vivado] approvers` is not asked.
3. Push. The plan says which keys are missing. The job `vivado_local` runs `ci/lane.sh <id> vivado` on your runner, one core at a time.
   `bits_publish` publishes the entries; the core lane fetches them.

A push that changes no file of the key (only comments, the app, documentation) finds the entry and needs no Vivado; the plan says so
(scenario S3).

## What a pull request does

A pull request from a foreign fork never reaches the runner. The plan sets Vivado host `none` for it; the jobs that reach the runner
run only for a push or a dispatch; the hook refuses anything else; `ci/check_workflows.py` keeps it so.
