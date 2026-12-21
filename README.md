# TRX64U MultiCore SDK foundation

The one source of the SDK and of the gateware building blocks for TRX64U MultiCore. The MultiCore host, the
[core example](https://github.com/trx64-mc/core-example) and every core repository take a released version of it; none of them keeps its own
copy of the building blocks (T334 D2).

State: being set up. The SDK sources are here (below) and the gateware building blocks are in `blocks/` (`blocks/INDEX.md`: every group and
block, and how a block is described). Both were copied from [TRX64U-MultiCore](https://github.com/Jondalar/TRX64U-MultiCore) on 2026-12-20; until the
first SDK release here, the SDK releases come from there.

## The developer CLI (`platform/`)

`platform/` is `trx64mc-cli`, the CLI a developer installs to create, update, build and register an independent core repository
(MultiCore T342; `pipx install ./platform`, Python 3.11 or newer, no third-party dependency). Its tests are `tests/platform/`
(`python3 -m unittest discover -s tests/platform -p 'test_*.py'`), run by `.github/workflows/platform.yml` (only on a change of `platform/` or `tests/platform/`; the SDK lane ignores both). Being built:
the commands answer "not implemented" until their work package delivers them.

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
