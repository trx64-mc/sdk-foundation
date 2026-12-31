# TRX64U MultiCore SDK foundation

The one source of the SDK, the gateware building blocks and the developer tool for cores of TRX64U MultiCore.

| What | Where | Released as |
|---|---|---|
| the SDK: the app framework of a core | `coreapp/`, `uicore/`, `app/`, `tools/`, `tests/` | `sdk-X.Y.Z` |
| the kit: the gateware building blocks | `blocks/` ([blocks/INDEX.md](blocks/INDEX.md)) | `kit-X.Y.Z` |
| `trx64mc-cli`: the developer's command line tool | `platform/` | `cli-X.Y.Z` |

A core lives in a repository of its own and holds every file its bitstream is built from. It takes copies from here once and decides itself when it
takes a newer version; it builds without this repository.

## Start a core with `trx64mc-cli`

You need Python 3.11 or newer, git, a C++ compiler for the app tests and, for the build, Linux on x86-64 with docker and your own `vivado-env:2024.1` image.

```
pipx install https://github.com/trx64-mc/sdk-foundation/releases/download/cli-0.3.0/trx64mc_cli-0.3.0-py3-none-any.whl

mkdir store                                                                                   # your folder of downloaded releases
gh release download kit-0.2.0 -R trx64-mc/sdk-foundation -D store -p '*.json' -p '*.tar.gz'
gh release download sdk-0.11.0 -R trx64-mc/sdk-foundation -D store -p '*.sdk.pin'

trx64mc-cli init --store store mycore                                                         # asks, shows the plan, then writes mycore/
cd mycore
git add -A && git commit -m "Initial project"
trx64mc-cli lint && trx64mc-cli test                                                          # fetches the pinned SDK once
trx64mc-cli build                                                                             # Vivado, the app, the .cor, for both boards
```

The new project has the build scripts and the release pipeline below, for both boards; its README says how to set up releases from GitHub, on your own runner or on a rented server. Only the downloads need the network. `trx64mc-cli doctor` says what is missing on your machine.

| Command | What it does |
|---|---|
| `init`, `doctor` | make a new core project; check a project and the machine |
| `list`, `show`, `add`, `detach`, `remove` | the building blocks of a kit |
| `restore` | the SDK that `sdk.pin` names |
| `outdated`, `diff`, `update` | newer blocks and SDKs: look, then merge them into your files. Nothing is updated without you, and your own changes stay |
| `adopt` | take the build scripts and the release pipeline of an existing core repository under source history, so that `update` can renew them |
| `adopt --core ID` | turn a core of an older core-example repository (`blocks.pin`, `blocks.lock`) into one that holds its files |
| `lint`, `test`, `build`, `package` | run the project's own scripts in `tools/` and `ci/` |
| `setup vivado` | show how to set up Vivado locally, on your own runner or on a rented server |
| `register`, `setup-publish`, `publish`, `advisories` | the [registry](https://github.com/trx64-mc/registry): register your account, set up a repository to publish by tag, submit a release by hand, read the advisories |

`trx64mc-cli <command> --help` explains each one. What changed from version to version: [platform/CHANGELOG.md](platform/CHANGELOG.md).

## Take your repository to both boards

For the owner of an existing core repository: two commands and one line. What to do, what a run costs and what happens when you do nothing is on one page: **[both-parts.md](platform/repo/pipeline/files/docs/upstream/both-parts.md)**.
The update brings that page into your repository too (`docs/upstream/both-parts.md`).

## Build scripts and release pipeline, for both FPGA parts

A core repository of the core-example pattern takes its scripts and its pipeline from the CLI, not by copying. They are three components, each with its own version:

| Component | What it holds | An update |
|---|---|---|
| `repo/tools` | `tools/` and `vivado/`: local build, the XC7A100T's build, app and `.cor`, SDK pin, configuration | together with `repo/pipeline` |
| `repo/pipeline` | `.github/workflows/`, `ci/` (dispatcher, keys, bitstream entries, rented servers, lint), `runners/`, the tests of both, their pages in `docs/upstream/` | together with `repo/tools` |
| `repo/stage` | `tools/build_core.sh`, `build_core.tcl`, `stage_core.py`, `vivado_lib.tcl` | is in the bitstream key: a change of code in it builds the core again. So it is never part of another update |

In a clean checkout:

```
trx64mc-cli adopt                               # once; writes trx64.sources.toml only. Commit it
trx64mc-cli update repo/tools repo/pipeline     # shows the plan, asks, writes. Review with git diff, commit
```

`adopt` finds for each file the version it came from: every version core-example ever had is in the CLI. A file with changes of your own gets the nearest version and the number of
your lines. `update` merges three ways against that version: your lines stay, new lines come, and when both changed the same line it stops before it writes anything and shows the place. No store and no
network are needed for these three. `--dry-run` works for both. `trx64mc-cli outdated` says when there is something newer, and when taking it costs a Vivado build.

When it stops at a file, take over what you want by hand, commit, and go on with the command it prints:

```
trx64mc-cli update repo/tools repo/pipeline --keep ci/lint.sh
```

`--keep PATH ...` leaves a file as it is and records the new version as its base, so the next update merges from there. A file we dropped and you changed stays and is yours alone. A file you do not have
is left out for good. Before the first write `update` reads every planned file and the state of git again: what you changed while it asked is never overwritten, it stops.

**Both parts.** The board exists with an XC7A50T and an XC7A100T. A repository builds the first one until its core says otherwise. Add one line to `cores/<id>/core.toml`, in a commit
after the update is on your `main` (a repository on a builder takes the allowed entry names from `main`):

```
parts = ["t50", "t100"]
```

Then every run builds both bitstreams and a release holds `<id>.cor` and `<id>_100T.cor`. `bash tools/keys.sh <id>` prints the same entry before and after the
line, so the 50T bitstream is not built again. `python3 tools/build_part.py <id>_100t --stage-only` shows without Vivado whether the 100T's build finds its two lines
(`set part xc7a50tfgg484-1`, `set fpga_type 2`) in your Tcl files. Whether the core meets its timing on the 100T only Vivado says.

What `adopt` does not take: a core that still builds from `blocks.pin` (first `adopt --core ID`), a core without `cores/<id>/stage.toml`, your `trx64.toml` and your own documents, and a
project that `init` of 0.2 or older made (its small set of scripts goes first). `adopt` prints the command that comes first in each of these cases.

An update deletes a file we dropped, when you never changed it: `tools/register.py` and its workflow and test go, `trx64mc-cli setup-publish` does that job.

## The SD card block: `sd-slow` or `sd-fast`

A large core takes one of two interchangeable SD card blocks (both give the entity `sd_port`; the application is the same, the driver asks the hardware what it has).
**`sd-slow`** is what a core takes when it says nothing: Gideon's byte block as it was (12.5 MHz), no constraint file. **`sd-fast`** is the second choice, for a core that reads large files
from the SD card and has the room and the timing for it: a streaming engine (25 MHz, whole blocks card to DDR2, about 3.1 MB/s in the bench) for about 600 LUT and 270 registers, no block RAM,
and `sd_pins.xdc` with the timing of the pins. The host (menu-host) has sd-fast; the Amiga 1200 and ZX Next have T149's 25 MHz byte block and take sd-fast or keep it, never sd-slow. `init` takes sd-slow.
To step up: `trx64mc-cli add host-platform/sd-fast --bind clock:sys_clk=local --bind pins:SD=local --bind bus:memory-port=local --bind clock:tick_1kHz=local --bind clock:any=local --yes`, then
`remove host-platform/sd-slow --confirm-unreferenced`, and in the stage list replace the file `host/sd_port.vhd` by the four sd-fast files (`sd_port`, `sd_stream`, `sd_phy`, `sd_pins.xdc`). If the timing fails
with sd-fast, go back to sd-slow the same way. A core that is already on its own copy of `ultimate_sys.vhd` is not touched by a new kit; it moves when it takes the new `large-core-host` together with
one of the two blocks ([sd-fast](blocks/host-platform/sd-fast/README.md), [sd-slow](blocks/host-platform/sd-slow/README.md)).

## Publish your core by tag

You register your account once at the [registry](https://github.com/trx64-mc/registry), with one signing key for all your repositories.
`setup-publish` does that when it has not been done, and sets up the repository you are in so that every tag `v<x.y.z>` publishes the core by itself.
Run it in the folder of each core repository (the folder holds the `trx64.toml`; the repository is read from its GitHub remote, `--repo OWNER/NAME` names it):

```
cd mycore
trx64mc-cli setup-publish              # shows what it will write, asks once; --dry-run shows it and stops
git add trx64.toml && git commit -m 'Publish by tag' && git push
```

It needs `gh` (logged in, with admin rights on the repository) and `ssh-keygen`. In order, it:

1. registers your account, as `register` does, when that is not done. The key is `~/.config/trx64mc/registry_ed25519` (`TRX64MC_REGISTRY_KEY`, `XDG_CONFIG_HOME`, `--key`); an existing key is
   taken and never overwritten. A registration that still waits for the registry's team does not stop the setup: the releases wait for review until it is approved;
2. stops when the key here is not the registered one, and says what to do: put the registered key here (`--key FILE`), or `--replace-key`. It refuses a key with a passphrase: a workflow signs
   without you, so make a copy without one (`ssh-keygen -p -N ""` on the copy) and give it with `--key`;
3. puts the private key into the repository's secret `REGISTRY_SSH_KEY` (through `gh secret set`, on its standard input: never in an argument, never printed);
4. lets `gh secret set REGISTRY_TOKEN` ask you for the token in the terminal. The CLI never reads or stores a token. It shows the page for a **classic** token with the scopes `public_repo` and `workflow`
   filled in. Without a terminal it prints the exact command and stops there. An existing token is kept unless you answer yes to the question or give `--new-token`;
5. last, sets `publish = true` and `maintainer = "<your login>"` in the `[registry]` table of `trx64.toml` (comments and all other lines stay). You commit and push the file.

Run it again and it says what is set already; after a stop it continues where it stopped. A new token: `trx64mc-cli setup-publish --new-token`. A lost key: `trx64mc-cli setup-publish --replace-key` in one repository
makes a new key and opens the pull request that replaces the old one; then `trx64mc-cli setup-publish --resend-key` in each of your other repositories. Releases wait for the team until it has approved the key.
A leaked key: move the old key file away first, then the same.
The tests of the setup are `tests/platform/test_publishsetup.py`.

The tests of the CLI are `tests/platform/` (`python3 -m unittest discover -s tests/platform -p 'test_*.py'`), run by `.github/workflows/platform.yml`.

## Release a kit or the CLI

By hand, from a clean checkout of `main`. A release is never changed afterwards.

- Kit: `PYTHONPATH=platform python3 -m trx64mc.kit_release kit-X.Y.Z OUT` makes `<release>.kit-index.json` and `trx64-<release>.tar.gz` from the committed
  `blocks/`; publish both, with `kit-X.Y.Z.SHA256SUMS`, as `kit-X.Y.Z`. The starter of `init` names blocks, so a CLI whose starter takes a new block goes out
  together with a kit that has it, the kit first; the check is the quickstart above, run with the published files. Kits stay: projects merge against them.
- Build scripts and pipeline: change `platform/repo/<stage|tools|pipeline>/files/`, commit, then `PYTHONPATH=platform python3 -m trx64mc.repo_release tools-X.Y.Z` writes the release into
  `platform/trx64mc/releases/`; commit that too. It goes out with the next CLI. A test is red while a component's newest release is not its files. Keep the old releases: they are the base
  of the merges. Leave the lines alone that repositories change (`BUILD_FILES`, `CORE_KEYS` in `ci/keys.py`): then their updates merge without a stop. A component's `licence_files` names its licence text; code gets an SPDX line, but not the files of `repo/stage`,
  whose bytes projects compare (the text beside them covers them).
- CLI: raise the version in `platform/pyproject.toml` and `platform/trx64mc/__init__.py`, build the wheel (`python3 -m pip wheel --no-deps ./platform`), publish it as
  `cli-X.Y.Z`.
- With an SDK release: add its `sdk.pin` (as core-example's pin push writes it) as `sdk-X.Y.Z.sdk.pin`, so that `init` and `update` find it.

## How the SDK is built and released here

The SDK sources keep the paths they have in TRX64U-MultiCore (`coreapp/`, `uicore/`, `app/`, `host-app/`, `tools/`, `ci/`, `tests/`, and the
part of `vendor/gideon/software` the base links), so the scripts run unchanged. The version is in `app/sdkpkg/SDK_VERSION`.

`.github/workflows/sdk.yml` runs on every push and pull request, in the build container of TRX64U-MultiCore (pinned by digest). Four steps:

1. `ci/lane.sh sdk unit`: the native unit tests of the base and the shared libraries (`ci/apptests.sh --tier fast coreapp`).
2. `ci/lane.sh sdk build`: the base, lwIP, LVGL, the sub-apps and the package `trx64-sdk-<version>.tar.gz` (`ci/trxapps.sh`, `tools/sdk_pack.sh`).
3. `ci/lane.sh sdk test`: the package checks itself (`tools/sdk_check.sh`) and builds the overlay test app (`tests/ui/ovtest/build.sh`).
4. `ci/lane.sh sdk package`: the files of the release, with `SHA256SUMS` and `archives.sha256`. They are the artifact `sdk`.

To release: raise `app/sdkpkg/SDK_VERSION`, merge to `main`, and tag the commit `sdk-<version>`. The tag starts the same run; its last job
publishes the release `sdk-<version>` in this repository with `trx64-sdk-<version>.tar.gz`, `unzip.u2a` and `SHA256SUMS`. The job refuses a tag
that does not match `SDK_VERSION`, and leaves an existing release alone. It needs no secret beyond the run's own token.

Then the job `pin-push` moves the pin of [trx64-mc/core-example](https://github.com/trx64-mc/core-example) to the new release: one commit on
the example's `main` (`tools/sdk_pin.py sdk-<version> --repository trx64-mc/sdk-foundation` there), pushed by the organization's GitHub App
(variable `REGISTRY_APP_ID`, organization secret `REGISTRY_APP_KEY`; `ci/sdk_pin_push.py`). Forks of the example take the pin with their next
merge of upstream. Without the App's credential the job warns, and the pin is moved by hand with the same command.

This repository has no cores, no host gateware and no bitstream build. `cores/` is empty on purpose: the tools that list cores read it.

Licence: GPL-3.0 (`LICENSE`), as TRX64U-MultiCore; third-party parts keep their own licence texts.

## Issues

Report problems and wishes in the [issues of TRX64U MultiCore](https://github.com/Jondalar/TRX64U-MultiCore/issues), not in this repository.
