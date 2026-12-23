# templates/project — the starter of `trx64mc-cli init` (T342.01)

One-time starter content: `init` renders it into a new project, and from then on it is the developer's. It is not a template group of
`delivery.TEMPLATES`, has no release and no source history, and `update` never touches it. This README and `standard.toml` are not
copied into a project.

| Path | Goes into |
|---|---|
| `standard.toml` | read by init: the Standard components, the needs the skeleton wires (`[bindings]`), the stage map (`[stage]`) |
| `tree/common/` | every project: `README.md`, `.gitignore` (`dot-gitignore`), `tests/test_project.py` |
| `tree/standard/` | profile standard: `cores/<id>/` (core.toml, layer2, rtl/, logo/) |
| `tree/custom/` | profile custom: `cores/<id>/core.toml` with the RTL list of the supplied HDL |
| `tree/app/` | app standard: `cores/<id>/app/` |

Tokens: `@CORE_ID@`, `@CORE_NAME@`, `@TARGET@` (coordination §3), and for this group `@PART@`, `@FOUR_CC@` (the identity, four characters
from the id as core-example's `tools/new_core.py` derives it), `@FOUR_CC_HEX@` (its 32-bit value, byte 0 first), `@SHORT_TITLE@`,
`@PROFILE@`, `@KIT@`, `@SDK@`, `@RTL@` (custom). A path part `dot-x` becomes `.x`.

## Where it came from

`tree/standard/` and `tree/app/` are trx64-mc/core-example `cores/example` at `ab7db4010b689ce1bec81083f4cb375e7b77f3ba`, made with that
commit's `tools/new_core.py zzcoreid --name Zzcorename --four-cc ZQXJ` in a disposable clone and tokenised (`zzcoreid` -> `@CORE_ID@`,
`Zzcorename` -> `@CORE_NAME@`, `ZQXJ` -> `@FOUR_CC@`, `4A58515A` -> `@FOUR_CC_HEX@`, `ZZCOREID` -> `@SHORT_TITLE@`). Then:

- left out: `blocks.lock` (a generated project has `stage.toml`), `rtl/FROM` (this section replaces it), `sim/l2/` (needs Verilator and
  the host's top, which the project does not provide as a bench);
- `core.toml` rewritten: no `template` hash (core-example's lint), the comments name `stage.toml` and `tools/build.sh` instead of
  core-example's `stage.txt` and `build.tcl`;
- comments that named core-example tools a generated project lacks now say whose they are (`layer2_@CORE_ID@.v`: the large-core build
  renames the module; `rtl/@CORE_ID@_pixw.v`, `app/tests/test_@CORE_ID@.cc`).

The Standard starter has a build flow: `tools/build_local.sh` stages the project from `cores/<id>/stage.toml` with `tools/stage_core.py`
(`bash tools/build.sh --stage-only` previews it), so `init` offers `bash tools/build.sh` as a next step and `doctor`'s `build` check is OK
(the image is its own check). `bash tools/test.sh` runs the starter's C++ app test after `trx64mc-cli restore`; `--require-sdk` fails
without the SDK.

`standard.toml [stage]` is core-example's `cores/example/blocks.lock` at the same commit: the same 201 stage paths, each from the same
bytes, and four more for the SD card block (`host/sd_port.vhd`, `sd_stream.vhd`, `sd_phy.vhd`, `sd_pins.xdc`: `host-platform/sd-fast`, T322 D5); two rows take a file of the Standard set instead of a component outside it (`host/hdmi_enc/hdmi.v`: the vc20 variant of
large-core-host instead of reference-machines/ddt-mandelbrot; `vendor/icepi/ORIGIN.md`: the notice of hdmi-hdl-util instead of
chipsets/chipset-c64). `[bindings]` are the needs of the 20 Standard components in kit-0.1.0 (foundation `157b13a`) that no component
provides. Nothing here is fetched from core-example at run time.

## The SD card block (T322 D5)

The Standard set takes `host-platform/sd-fast`, the streaming SD card port, as the default. The other block, `host-platform/sd-slow` (Gideon's byte block behind the
same entity `sd_port`), is for a core that has no room for the engine (+600 LUT) or misses its timing with it. To move a project to sd-slow:
`trx64mc-cli add host-platform/sd-slow --bind clock:sys_clk=local --bind pins:SD=local --bind clock:any=local --yes`, then `remove host-platform/sd-fast --confirm-unreferenced`, and in `cores/<id>/stage.toml`
replace the four `host/sd_*` rows by `host/sd_port.vhd` of sd-slow. Nothing else changes: `ultimate_sys.vhd`, `gideon_vhdl.tcl` (it takes the files it finds) and `tools/large_core.tcl`
(it reads `sd_pins.xdc` only if there is one) are the same for both.
