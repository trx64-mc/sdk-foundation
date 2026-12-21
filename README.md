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
pipx install https://github.com/trx64-mc/sdk-foundation/releases/download/cli-0.1.0/trx64mc_cli-0.1.0-py3-none-any.whl

mkdir store                                                                                   # your folder of downloaded releases
gh release download kit-0.1.0 -R trx64-mc/sdk-foundation -D store -p '*.json' -p '*.tar.gz'
gh release download sdk-0.7.3 -R trx64-mc/sdk-foundation -D store -p '*.sdk.pin'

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
| `register`, `publish`, `advisories` | the [registry](https://github.com/trx64-mc/registry) |

`trx64mc-cli <command> --help` explains each one. The scripts and the workflow that `init` writes into your project are yours from then on; newer
versions are in `platform/trx64mc/templates/` here, and `outdated` says when there is one.

The tests of the CLI are `tests/platform/` (`python3 -m unittest discover -s tests/platform -p 'test_*.py'`), run by `.github/workflows/platform.yml`.

## Release a kit or the CLI

By hand, from a clean checkout of `main`. A release is never changed afterwards.

- Kit: `PYTHONPATH=platform python3 -m trx64mc.kit_release kit-X.Y.Z OUT` makes `<release>.kit-index.json` and `trx64-<release>.tar.gz` from the committed
  `blocks/`; publish both as `kit-X.Y.Z`.
- CLI: raise the version in `platform/pyproject.toml` and `platform/trx64mc/__init__.py`, build the wheel (`python3 -m pip wheel --no-deps platform`), publish it as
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
