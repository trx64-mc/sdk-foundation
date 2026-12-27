<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
# Build on your machine

One command builds the bitstream, the app and the `.cor` of a core. It uses no GitHub access (scenario S2).

## What you need

- Linux on x86-64, docker (BuildKit), about 60 GB of free disk, 16 GB of RAM or more.
- Your own `vivado-env:2024.1` image. Vivado is not redistributable: build the image from your own install
  ([runner-local.md](runner-local.md#the-vivado-env-image)).
- Python 3.8 or newer, git, curl.

The app and the `.cor` are built in the public build image of TRX64U MultiCore (`ci/images.env`, by digest). The pinned SDK is downloaded
once into `.sdk/` (`python3 tools/sdk_pin.py --fetch`).


## What runs on which machine

| Step | Linux x86-64 | macOS (arm64) or other |
|---|---|---|
| `layer2_ports.py`, `trx64cfg.py`, `sdk_pin.py --fetch` | yes | yes: Python 3.8+, git, curl |
| `ci/lint.sh tree`, `ci/lint.sh core:<id>` (stage, menu record, TOML A and B against the SDK, `app_build.py --dry-run`) | yes | yes, no docker: the same Python and git (`shellcheck`, `actionlint` are used when installed) |
| `ci/bits.py fetch <id>` (a published entry) | yes | yes (a public repository needs no token; `GITHUB_TOKEN` or `GH_TOKEN` lifts the anonymous rate limit) |
| the app link: `tools/pack_core.sh <id> --app-only`, `--bit` | yes, in the build image (docker) or with a RISC-V compiler on the PATH | only with `riscv32-unknown-elf-g++` on the PATH: a 32-bit RISC-V GCC **with newlib** (the SDK's README, "Requirements"; Homebrew's `riscv64-elf-gcc` has no newlib headers and stops at `stdlib.h`), or docker with the x86-64 build image (not tried on arm64) |
| Vivado (`tools/build_core.sh`, `tools/build_local.sh`) | yes: docker and your `vivado-env` image | no: Vivado is Linux x86-64 only; use a Linux machine, or a runner ([runner-local.md](runner-local.md), [runner-ephemeral.md](runner-ephemeral.md)) |
| the emulator round (`ci/lane.sh <id> emu`) | yes, in the emulator image (docker) | docker only |

So on a Mac you can write the core, check it with the lint, fetch a published bitstream entry and (with a RISC-V compiler) pack the
`.cor`; the bitstream is built elsewhere.

## The command

```
tools/build_local.sh mycore
```

1. `tools/build_core.sh mycore` runs in your `vivado-env` image. It stages this repository's files
   (`cores/mycore/stage.toml`, the core's own files) in `build/mycore/stage` and runs Vivado there. Output: `build/mycore/out/` (`mycore.bit`, `timing.rpt`, `utilization.rpt`,
   `route_status.rpt`, `vivado.log`, `wns.txt`). Negative WNS stops the build.
2. `ci/bits.py stage` puts the bitstream under its key: `build/mycore/entry/mycore-<key>/`.
3. `tools/pack_core.sh mycore` links the app from the pinned SDK and packs `build/mycore/mycore.cor`, with the files of `core.toml`
   `install_dir` or `install_stage` when it names one ([layout.md](https://github.com/trx64-mc/core-example/blob/main/docs/upstream/layout.md#coretoml)). `cor_pack.py check` checks it.

The last lines are the WNS, the `.cor`'s path, its size and its SHA-256.

A core with `parts = ["t50", "t100"]` runs the steps for each part, the XC7A50T first. The 100T's bitstream is `build/mycore_100t/out/mycore_100t.bit`
(`tools/build_part.py mycore_100t`), its `.cor` is `build/mycore/mycore_100T.cor`. `--part t50` or `--part t100` builds one of them.

Options: `--part t50|t100`, `--image TAG` (another Vivado image), `--bit FILE` (skip Vivado, pack this bitstream), `--publish` (below).

Single steps:

| Step | Command |
|---|---|
| the stage only, no Vivado | `tools/build_core.sh mycore --stage-only` |
| Vivado until synthesis | `tools/build_core.sh mycore --stop synth` (inside the image) |
| the stage or Vivado for the XC7A100T | `python3 tools/build_part.py mycore_100t --stage-only`, without the option inside the image |
| the app only | `tools/pack_core.sh mycore --app-only` |
| a published entry by hand, no Vivado | `python3 ci/bits.py fetch mycore --out build/entries` (the release `<prefix>bit-<id>-<key>` of `[releases] repository`), then `tools/pack_core.sh mycore --bit build/entries/<entry>/mycore.bit` |
| the lint of the pipeline | `ci/lint.sh tree`, `ci/lint.sh core:mycore` |
| the bitstream key | `bash tools/keys.sh mycore` (`ci/keys.py`; the first run installs the code-hash libraries it needs into `build/`) |
| the keys as the maintainer's builder computes them (Vivado host `builder`) | `ci/keys.sh --data DIR`: every core of the checkout DIR, one entry per line; equal to `ci/keys.py <id>` there |
| the entry as the maintainer's builder makes it | `CI_BIT_CACHE=DIR ci/builder_bits.sh mycore` inside your `vivado-env` image: `DIR/mycore-<key>/` with `DONE` ([pipeline.md](pipeline.md#vivado-host-builder)) |

## Give the pipeline your bitstream

With Vivado host `none` the pipeline does not run Vivado. It fetches the bitstream by its key from your releases. Publish the entry
that you built:

```
GITHUB_TOKEN=$(gh auth token) tools/build_local.sh mycore --publish
```

The key is computed from the committed files, the build reads the working tree. `--publish` therefore refuses while a file under the
key's paths (`python3 ci/keys.py specs mycore`) is changed or untracked, and names the files; a plain build runs dirty but prints that its
key does not describe the bitstream.

`ci/bits.py publish` checks that the entry is the key of the commit you have checked out and that timing is met. Then it makes the
release `<prefix>bit-mycore-<key>` with the bitstream, the reports, the log, `key` and `SHA256SUMS`. Push the commit first, then publish: the
release points at that commit, and GitHub has to know it. The next run finds the entry by its key and packs the `.cor`.

The key is the normalised content of the files the gateware reads (`ci/keys.py`): comments and documentation do not move it. A push
that changes only comments, the app or `core.toml`'s version needs no new bitstream.

## Load the `.cor`

Copy `mycore.cor` to the `cores/` folder of the USB stick or the SD card of the C64 Ultimate or the Ultimate 64 Elite II and start it
from the MultiCore host menu. See [core-guide.md](https://github.com/trx64-mc/core-example/blob/main/docs/upstream/core-guide.md) for the way back to the host menu.
