# @CORE_NAME@

A TRX64 MultiCore core for @TARGET@, built for both FPGAs of the board (XC7A50T and XC7A100T), made with `trx64mc-cli init` (profile @PROFILE@). Everything in this repository is
yours: change the HDL, the app, the scripts and the workflow as you need. Nothing here reads core-example or any other checkout.

| Path | What it is |
|---|---|
| `cores/@CORE_ID@/` | the core: `core.toml` (build and package settings), `layer2_@CORE_ID@.v`, `rtl/`, `app/` |
| `cores/@CORE_ID@/stage.toml` | where the large-core build stages each input file (`[files]`: stage path = file of this repository) |
| `blocks/<group>/<name>/` | the kit components you imported (kit `@KIT@`), with their notices; only the files `stage.toml` lists are built |
| `tools/`, `vivado/` | the build scripts and the recipe of your Vivado image (`repo/stage`, `repo/tools`) |
| `ci/`, `.github/workflows/`, `runners/`, `docs/upstream/` | the release pipeline and its pages (`repo/pipeline`): [pipeline.md](docs/upstream/pipeline.md) |
| `sdk.pin` | the exact App SDK release (`@SDK@`) |
| `trx64.toml` | repository settings (`[vivado]` host and image, `[registry]`) |
| `trx64.sources.toml` | where imported files came from (pristine sha256); only `trx64mc-cli update` reads it, the build never does |
| `trx64.answers.toml` | the answers this project was made from; `trx64mc-cli init --answers trx64.answers.toml --non-interactive --store STORE DIR` makes it again |
| `tests/` | the project's own checks (`trx64mc-cli test`) |

## Local commands

```sh
git add -A && git commit -m "Initial project"   # your first commit; the lint, the bitstream key and managed updates read git
trx64mc-cli doctor                               # tools, caches, the pinned SDK's requirements, wiring, paths; changes nothing
trx64mc-cli lint && trx64mc-cli test             # ci/lint.sh tree, ci/lint.sh core:@CORE_ID@ and tests/; the first run fetches the SDK of sdk.pin
trx64mc-cli build                                # tools/build_local.sh @CORE_ID@: Vivado in your vivado-env image, then the .cor, once per FPGA
bash tools/build_local.sh @CORE_ID@ --part t50   # one of them; --part t100 the other
trx64mc-cli package                              # the .cor again from the bitstreams in build/
trx64mc-cli outdated                             # newer scripts, kit and SDK; trx64mc-cli update merges them, your changes stay
```

The build needs Linux on x86-64 with docker and your own Vivado image: [build-local.md](docs/upstream/build-local.md). `bash tools/build_core.sh @CORE_ID@ --stage-only` previews
what Vivado gets, without Vivado. The files are `build/@CORE_ID@/@CORE_ID@.cor` for the XC7A50T and `build/@CORE_ID@/@CORE_ID@_100T.cor` for the XC7A100T; on the card both are `@CORE_ID@.cor`.
Not interested in the second board? Take the line `parts` out of `cores/@CORE_ID@/core.toml`.

Only the files `stage.toml` lists (and the core's own files `core.toml` names) are built. The other files of an imported component, its
variants for example, are there for reference: editing one has no effect until a row of `stage.toml` maps it.

Building works before the first commit. `update` needs a git checkout with a committed HEAD and no uncommitted change.

## Troubleshooting

- `no SDK`: the SDK of `sdk.pin` is not in `.sdk/` yet: `python3 tools/sdk_pin.py --fetch` once with the network (or put its tarball into `.sdk/` yourself).
- `build_local: no image`: build your Vivado image first (`trx64mc-cli setup vivado --dry-run` lists the steps).
- `timing failed`: see `build/@CORE_ID@/out/timing.rpt` and `vivado.log`.
- The SD block is `sd-slow` (byte block, no `sd_pins.xdc`). To read large files faster take `sd-fast` (+600 LUT): see the README of `blocks/host-platform/sd-fast`
  (`add host-platform/sd-fast` with the bindings listed there, `remove host-platform/sd-slow --confirm-unreferenced`, the stage rows). If timing then fails on the SD pins or the core does not fit,
  go back to `sd-slow` the same way: nothing else changes.
- A file `tests/test_project.py` (test_source_history, `trx64mc-cli test`) reports missing from `trx64.sources.toml`: restore it from
  git, or stop tracking it with `trx64mc-cli detach ID`.

## Set up the pipeline

Push the project to a repository of your own on GitHub, and the pipeline runs: it checks every push, and it makes a release when a bitstream is there. Until you choose where Vivado runs, no bitstream
is built on GitHub and a run is red with the message what to do. Choose one, in `trx64.toml` `[vivado] host`:

1. **`none`: you build at home.** `GITHUB_TOKEN=$(gh auth token) bash tools/build_local.sh @CORE_ID@ --publish` builds and puts the bitstreams into your releases; the pipeline takes them from there. Costs nothing.
2. **`ephemeral`: a rented server per build.** You need an account at Hetzner Cloud and a GitHub App of your own for this one repository. The steps, the secrets (`HCLOUD_TOKEN`, `EPH_APP_KEY`) and the variable
   (`EPH_APP_ID`) are in [runner-ephemeral.md](docs/upstream/runner-ephemeral.md). You pay the server's minutes; two FPGAs take about twice as long as one.
3. **`local`: your own Linux machine as a runner.** [runner-local.md](docs/upstream/runner-local.md). Costs nothing but the machine's time.

For 2 and 3 first make an environment `vivado` in the repository's settings, with yourself as required reviewer: GitHub asks you before a build starts. **Without that rule nobody is asked.** Your own
pushes go through without the question once your numeric GitHub id is in `[vivado] approvers`.

A tag `v0.1.0` makes a release with both `.cor` files. To list it in the TRX64 MultiCore registry, so that the host menu offers your core: `trx64mc-cli setup-publish`, once per repository
([registry.md](docs/upstream/registry.md)). Publishing is off until then.

## For coding agents

Work in this repository only. Run `trx64mc-cli doctor --json` first and follow its `next_steps`; a FAILED `build` check means
the core cannot be built. Build inputs are `cores/@CORE_ID@/core.toml`,
`cores/@CORE_ID@/stage.toml` and the files they name. Never edit `trx64.sources.toml` or `sdk.pin` by hand (`trx64mc-cli update` owns
them). Do not commit, push or create remote repositories unless the developer asks. Commands print JSON with `--json`
(`status`, `checks`, `next_steps`; exit 0 ok or notice, 1 failed, 2 invalid input).
