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
pipx install https://github.com/trx64-mc/sdk-foundation/releases/download/cli-0.2.1/trx64mc_cli-0.2.1-py3-none-any.whl

mkdir store                                                                                   # your folder of downloaded releases
gh release download kit-0.1.0 -R trx64-mc/sdk-foundation -D store -p '*.json' -p '*.tar.gz'
gh release download sdk-0.8.3 -R trx64-mc/sdk-foundation -D store -p '*.sdk.pin'

trx64mc-cli init --store store mycore                                                         # asks, shows the plan, then writes mycore/
cd mycore
trx64mc-cli restore                                                                           # the pinned SDK into .sdk/ (downloads it once)
bash tools/lint.sh && bash tools/test.sh
bash tools/build.sh                                                                           # Vivado, the app, the .cor
```

Only the downloads and `restore` need the network. `trx64mc-cli doctor` says what is missing on your machine.

| Command | What it does |
|---|---|
| `init`, `doctor` | make a new core project; check a project and the machine |
| `list`, `show`, `add`, `detach`, `remove` | the building blocks of a kit |
| `restore` | the SDK that `sdk.pin` names |
| `outdated`, `diff`, `update` | newer blocks and SDKs: look, then merge them into your files. Nothing is updated without you, and your own changes stay |
| `adopt` | turn an older core-example repository (`blocks.pin`, `blocks.lock`) into one that holds its files |
| `lint`, `test`, `build`, `package` | run the project's own scripts in `tools/` |
| `setup vivado` | show how to set up Vivado locally, on your own runner or on a rented server |
| `register`, `setup-publish`, `publish`, `advisories` | the [registry](https://github.com/trx64-mc/registry): register your account, set up a repository to publish by tag, submit a release by hand, read the advisories |

`trx64mc-cli <command> --help` explains each one. The scripts and the workflow that `init` writes into your project are yours from then on; newer
versions are in `platform/trx64mc/templates/` here, and `outdated` says when there is one.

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
  `blocks/`; publish both as `kit-X.Y.Z`.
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
