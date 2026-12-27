<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
# The pipeline

The scripts, the workflows and these pages come from `trx64mc-cli` (`repo/stage`, `repo/tools`, `repo/pipeline`, recorded in `trx64.sources.toml`). They are yours: change what you need, `trx64mc-cli update` merges.

The pipeline has the form of the Kawari core's (decision D4): a thin `pipeline.yml` and one reusable `matrix.yml`. The lanes come from
data: `ci/dispatch.py` reads `trx64.toml` and `cores/*/core.toml` and prints every list a job takes. No core name and no per-fork value is
in a workflow.

## Triggers

| Event | What runs |
|---|---|
| push to any branch | the matrix |
| push to a branch of `[releases] publish_refs` (default `main`) | the matrix, then the pre-release of each core and the registry's `.cor` check of the build (dry run) |
| push of a tag `v<x.y.z>` | the matrix, the full release `<core>-v<x.y.z>` (not a pre-release: `ci/release.py`), the call of the registry's publish workflow when it is on |
| pull request from a foreign fork | the matrix on GitHub's runners, Vivado host `none`, no secrets |
| pull request from a branch of this repository | nothing (the push's run covers it) |
| a push of only `*.md`, `docs/`, `.claude/` | nothing |

One run per ref at a time; a newer push waits for the older run.

## The jobs of `matrix.yml`

| Job | Runs on | What it does |
|---|---|---|
| dispatch | GitHub, build image | the plan: lint groups, cores, the key of each core, which keys no release holds, the Vivado host; with host `builder` the artifact `work-order` |
| approve | GitHub, environment `vivado` | waits for a reviewer when Vivado must run and the actor is not in `[vivado] approvers` |
| lint | GitHub, build image | `ci/lint.sh tree`, `ci/lint.sh core:<id>` |
| vivado_local | your runner (label `[vivado] runner_label`) | Vivado for each missing key, one at a time; the artifact `logs-vivado-<id>` |
| hz_start, hz_vivado | GitHub; your rented server | a server from your snapshot, then Vivado for the missing keys; the artifact `logs-vivado-ephemeral` |
| bitstreams | GitHub, environment `bitstreams` | host `builder`: waits until the maintainer's builder has published the missing entries (no code runs) |
| bits_publish | GitHub, build image | the new entries as releases `<prefix>bit-<id>-<key>` |
| core | GitHub, build image | per core: the app links first (needs no bitstream), then the entry by key (red with its message when no release holds it), the `.cor`, the artifact `deliver-<id>` |
| emu | GitHub, emulator image | per core: the `.cor`'s app in ue2emu (identified, started, menu opened and closed) |
| summary | GitHub | the table of results |

`pipeline.yml` adds the keeper of the rented server, the pre-release ([releases.md](releases.md)), the registry's `.cor` check of a
branch build and the registry call of a tag ([registry.md](registry.md))
and the result.

## Bitstream keys

`ci/keys.py <id>` hashes the normalised content (`ci/code_hash.py`: comments and documentation drop out) of:

- `cores/<id>/` without `app/`, `sim/`, `logo/`, `core.toml` and the install folder or script (`core.toml` `install_dir`, `install_stage`: record 8 of the `.cor`), `stage.toml` included;
- every file `cores/<id>/stage.toml` names outside that folder (the host, common and vendor files the core builds from);
- `tools/build_core.sh`, `tools/build_core.tcl`, `tools/stage_core.py`;
- the part, `[vivado] image`, `core.toml`'s `features`, `defs`, `rtl`, `layer2_extra`, `vhdl2008`, `include_dirs`, `data_files`.

A core with `parts = ["t50", "t100"]` in its `core.toml` has a second bitstream, `<id>_100t`, with a key, an entry and a log of its own: the same files and
`tools/build_part.py`, the part XC7A100T. The 50T's key does not hold that script, so a change for the 100T builds no 50T bitstream. In `missing`, in the work
order (`bits:<id>_100t`) and in `logs-vivado-<id>_100t` it stands by its own name. The core's lane needs both entries. How to get there: [both-parts.md](both-parts.md).

Every file of the stage is in this repository; staging and Vivado need no network. Only the app tests (`tools/harness.py`) fetch the
foundation commit of `sdk.pin`, once, into `build/foundation/`.

The entry `<id>-<key>` is the release `<prefix>bit-<id>-<key>`. `ci/bits.py` looks for it in `[releases] repository` (empty: this
repository). Vivado runs only for a key no release holds. A key no release holds with Vivado host `none` is red, and
the message says how to build and publish it.

## Vivado hosts (D8)

| `[vivado] host` | Where Vivado runs | Guide |
|---|---|---|
| `none` (default) | never in CI; you publish entries from your machine | [build-local.md](build-local.md) |
| `local` | your self-hosted runner, your `vivado-env` image | [runner-local.md](runner-local.md) |
| `ephemeral` | a rented server per run, from your snapshot | [runner-ephemeral.md](runner-ephemeral.md) |
| `builder` | the maintainer's builder (TRX64U MultiCore's), for a repository it has a row for (D17) | below |

Rules for both machines of yours (and for the builder):

- Only a push or a dispatch reaches them. A pull request is always host `none`.
- The approval of the environment `vivado` comes first, unless the actor is one of `[vivado] approvers` and started the run himself
  (host `builder`: a push only; a dispatch always needs the approval).
- The runner has one label and no default label. Its job-started hook refuses every job but a push or dispatch run of `pipeline.yml`.
- `ci/check_workflows.py` (lint) is red for any other `runs-on` and for such a job without the guard.
- `[vivado] timeout_minutes` limits each build. The rented server's one job builds all missing bitstreams: with a 100T among them its limit is twice that, at
  most 340 minutes. A build that fails does not stop the others, and the good ones are published, also when the job runs into its timeout while the 100T builds (the 50T one is built first). When every build failed, `bits_publish` says so and
  ends green, so that the cores that need no new bitstream go on; the lane that lacks one is red at its fetch.
- Every Vivado job of your machines uploads its logs and reports, also when the build failed, was cancelled or ran into the job's
  timeout (`if: always()`): `logs-vivado-<id>` (host `local`) or `logs-vivado-ephemeral`, kept 7 days, with `vivado.log`,
  `utilization*.rpt`, `timing.rpt`, `route_status.rpt` and `wns.txt` of `build/<id>/out/` and the log and reports Vivado left in
  `build/<id>/stage/host/build_<id>/` (a build stopped by the container's `timeout` has them only there).

## Vivado host `builder`

The maintainer's builder (the machine that builds TRX64U MultiCore's gateware) builds the bitstreams of a repository it has a row for. A row
is the maintainer's to add (T279.1 D17; the first is `Jondalar/TRX64U-MC-GameBoy`). Nothing of the builder is reachable from GitHub: it
asks. Every 5 minutes it reads the open runs of `pipeline.yml`, and for a run it trusts it builds what the run's work order names.

What the repository sets:

- `trx64.toml`: `[vivado] host = "builder"`, `[vivado] approvers` = the builder's maintainer account only. The builder trusts a push of
  that account (or a commit `main` contains); everything else waits for the approval of `vivado`. An approver the builder does not trust
  would skip that approval, and the run would wait at `bitstreams` for good.
- `[releases] repository = ""` and `tag_prefix = ""`: the builder publishes `bit-<id>-<key>` into this repository (its row says where).
- The environments: `vivado` (the maintainer as required reviewer) and `bitstreams` (the builder's GitHub App `trx64-builder` as the
  custom deployment protection rule; the App installed on this repository). Make both before the first run with host `builder`: GitHub
  makes a missing environment without protection, and the core lanes would run before the build.

What a run does:

1. `dispatch` writes the work order (`ci/dispatch.py`, `WORK_ORDER_OUT`) and uploads it as the artifact `work-order`:
   `{"version": 1, "sha": "<commit>", "lanes": ["bits:<id>", ...], "entries": ["<id>-<key>", ...]}`, one entry per core whose key no release holds.
2. The builder computes the names itself with `ci/keys.sh --data <the commit>` of this repository's `main` (the key code: `ci/keys.sh`,
   `ci/keys.py`, `ci/code_hash.py`, `ci/codehash-requirements.txt`, `tools/trx64cfg.py`). An entry it does not compute is refused (key drift).
3. Per entry it runs `ci/builder_bits.sh <id>` (`<id>_100t` for the XC7A100T; the file in the entry is then `<id>_100t.bit`) of the commit in its Vivado image: `tools/build_core.sh <id>` (negative WNS fails), then
   `ci/bits.py stage`. The release `bit-<id>-<key>` holds `<id>.bit`, `key`, `wns.txt`, `reports.tar.gz` (the reports and `vivado.log.gz`)
   and `SHA256SUMS`; `ci/bits.py fetch` reads it like one of its own.
4. The builder posts the statuses `builder/bits-<id>` and `builder/order` on the commit, and its App lets the job `bitstreams` through,
   or rejects it with the reason (a failed build, a bad work order, key drift). The core lanes run after it.
5. When a build fails, is cancelled or times out, the builder publishes what it left as the pre-release `bitlog-<entry>-<n>` in this
   repository's Releases: `build.log.gz` (the build job's output), `vivado.log.gz` (the Vivado log) and the reports Vivado wrote
   (`utilization*.rpt`, `timing.rpt`, `route_status.rpt`), with the builder's own hosts, addresses, paths and variables taken out. The
   status `builder/bits-<id>` links it under Details and the rejection of `bitstreams` starts with its URL; the next failed build of the
   same entry replaces it, and it is deleted once the entry is published, or at the builder's first poll 14 days after the build started
   (T321 S9; a `bitlog-*` release is never a bitstream: `ci/bits.py fetch` reads `bit-<entry>` only).

A pull request never reaches the builder (host `none`). A change to the key code reaches the builder from `main` only: until it is there,
a commit that changes it gets key drift.

## Images and actions

The build, simulation and emulator images of TRX64U MultiCore are public (`ghcr.io/jondalar/trx64u-build`, `-sim`, `-emu`) and pinned
by digest in `ci/images.env`. The workflows repeat the digests because GitHub reads no file; lint compares them. Every action is
pinned by its commit.

## Secrets and variables

| Name | Kind | Needed for |
|---|---|---|
| `BUILDS_TOKEN` | secret | `[releases] repository` names another repository |
| `HCLOUD_TOKEN`, `EPH_APP_KEY`, `EPH_APP_ID` (variable) | secret, variable | Vivado host `ephemeral` |
| `REGISTRY_TOKEN` (a classic token, scopes `public_repo` and `workflow`), `REGISTRY_SSH_KEY` | secret | the registry call; set by `trx64mc-cli setup-publish` |

The job token (`contents: write`) makes the releases of this repository.

## Run a step by hand

`ci/lane.sh <id> app|fetch|package|deliver|emu` runs one step of a lane on your machine (`CI_BIT_CACHE`, `CI_HANDOFF` name the folders).
