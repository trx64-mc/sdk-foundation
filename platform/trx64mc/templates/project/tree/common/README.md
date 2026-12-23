# @CORE_NAME@

A TRX64 MultiCore core for @TARGET@ (@PART@), made with `trx64mc-cli init` (profile @PROFILE@). Everything in this repository is
yours: change the HDL, the app, the scripts and the workflow as you need. Nothing here reads core-example or any other checkout.

| Path | What it is |
|---|---|
| `cores/@CORE_ID@/` | the core: `core.toml` (build and package settings), `layer2_@CORE_ID@.v`, `rtl/`, `app/` |
| `cores/@CORE_ID@/stage.toml` | where the large-core build stages each input file (`[files]`: stage path = file of this repository) |
| `blocks/<group>/<name>/` | the kit components you imported (kit `@KIT@`), with their notices; only the files `stage.toml` lists are built |
| `tools/` | the build, lint, test and package scripts (`bash tools/<stage>.sh`); CI runs the same scripts |
| `sdk.pin` | the exact App SDK release (`@SDK@`) |
| `trx64.toml` | repository settings (`[vivado]` host and image, `[registry]`) |
| `trx64.sources.toml` | where imported files came from (pristine sha256); only `trx64mc-cli update` reads it, the build never does |
| `trx64.answers.toml` | the answers this project was made from; `trx64mc-cli init --answers trx64.answers.toml --non-interactive --store STORE DIR` makes it again |
| `tests/` | the project's own checks (`bash tools/test.sh`) |

## Local commands

```sh
git add -A && git commit -m "Initial project"   # your first commit; managed updates need a clean checkout with it
trx64mc-cli doctor                               # tools, caches, the pinned SDK's requirements, wiring, paths; changes nothing
trx64mc-cli restore                              # the pinned SDK into .sdk/ (once; then offline)
bash tools/lint.sh && bash tools/test.sh         # or: trx64mc-cli lint / trx64mc-cli test
bash tools/build.sh                              # Vivado in your vivado-env image (trx64.toml [vivado] image), then the .cor
bash tools/package.sh build/@CORE_ID@/out/@CORE_ID@.bit   # the .cor from an existing bitstream
trx64mc-cli outdated                             # newer kit, SDK, the tools version; the pinned SDK's requirements
```

`bash tools/build.sh` stages the project from `cores/@CORE_ID@/stage.toml` with `tools/stage_core.py` (or runs your own `tools/build_core.sh`
or `cores/@CORE_ID@/build.tcl`). `bash tools/build.sh --stage-only` previews the stage without Vivado. `bash tools/test.sh` runs the C++ app
tests of `cores/@CORE_ID@/app/tests` against the SDK restored by `trx64mc-cli restore`; `bash tools/test.sh --require-sdk` fails without it.

Only the files `stage.toml` lists (and the core's own files `core.toml` names) are built. The other files of an imported component, its
variants for example, are there for reference: editing one has no effect until a row of `stage.toml` maps it.

Building works before the first commit. `update` needs a git checkout with a committed HEAD and no uncommitted change.

## Troubleshooting

- `Missing SDK ... Run trx64mc-cli restore`: the SDK of `sdk.pin` is not in `.sdk/` yet. Restore once with the network, or
  `trx64mc-cli restore --archive trx64-sdk-<version>.tar.gz` from a copy.
- `Unable to find image` / `--pull=never`: build your Vivado image first (`trx64mc-cli setup vivado --dry-run` lists the steps).
- `Missing or failing WNS`: timing failed; see `build/@CORE_ID@/out/timing.rpt` and `vivado.log`.
- Timing fails on the SD card pins or the core does not fit with the SD block `sd-fast` (+600 LUT, `host/sd_pins.xdc`): take `sd-slow`, Gideon's byte block behind the same
  `sd_port`. `trx64mc-cli add host-platform/sd-slow --bind clock:sys_clk=local --bind pins:SD=local --bind clock:any=local --yes`, then `remove host-platform/sd-fast --confirm-unreferenced`,
  and in `stage.toml` delete the rows of `host/sd_phy.vhd`, `host/sd_pins.xdc`, `host/sd_stream.vhd` and point `host/sd_port.vhd` at `blocks/host-platform/sd-slow/sd_port.vhd`. Nothing else changes.
- A file `tests/test_project.py` (test_source_history, `bash tools/test.sh`) reports missing from `trx64.sources.toml`: restore it from
  git, or stop tracking it with `trx64mc-cli detach ID`.

## Registry (optional)

Publishing is off (`trx64.toml [registry] publish = false`). To list releases of this core in the TRX64 MultiCore registry, register
as a maintainer with `trx64mc-cli register --dry-run` first, then `trx64mc-cli publish` after a release.

## For coding agents

Work in this repository only. Run `trx64mc-cli doctor --json` first and follow its `next_steps`; a FAILED `build` check means
`bash tools/build.sh` has no flow. Build inputs are `cores/@CORE_ID@/core.toml`,
`cores/@CORE_ID@/stage.toml` and the files they name. Never edit `trx64.sources.toml` or `sdk.pin` by hand (`trx64mc-cli update` owns
them). Do not commit, push or create remote repositories unless the developer asks. Commands print JSON with `--json`
(`status`, `checks`, `next_steps`; exit 0 ok or notice, 1 failed, 2 invalid input).
