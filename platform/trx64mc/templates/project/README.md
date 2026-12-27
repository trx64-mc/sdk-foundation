# templates/project — the starter of `trx64mc-cli init` (T342.01)

One-time starter content: `init` renders it into a new project, and from then on it is the developer's. It has no release and no
source history, and `update` never touches it. The scripts and the pipeline are not here: `init` takes them from the releases of `platform/repo/`. This README and `standard.toml` are not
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
- `core.toml` rewritten: no `template` hash (core-example's lint), the comments name `stage.toml` and `tools/build_core.sh` instead of
  core-example's `stage.txt` and `build.tcl`;
- comments that named core-example tools a generated project lacks now say whose they are (`layer2_@CORE_ID@.v`: the large-core build
  renames the module; `rtl/@CORE_ID@_pixw.v`, `app/tests/test_@CORE_ID@.cc`).

The Standard starter has a build flow: `tools/build_local.sh` stages the project from `cores/<id>/stage.toml` with `tools/stage_core.py`
(`bash tools/build_core.sh <id> --stage-only` previews it), so `init` offers `trx64mc-cli build` as a next step and `doctor`'s `build` check is OK
(the image is its own check). `trx64mc-cli test` runs the starter's C++ app test against the pinned SDK.

`standard.toml [stage]` is core-example's `cores/example/blocks.lock` at the same commit: the same 201 stage paths, each from the same
bytes, and one more for the SD card block (`host/sd_port.vhd` of `host-platform/sd-slow`, T322 D5); two rows take a file of the Standard set instead of a component outside it (`host/hdmi_enc/hdmi.v`: the vc20 variant of
large-core-host instead of reference-machines/ddt-mandelbrot; `vendor/icepi/ORIGIN.md`: the notice of hdmi-hdl-util instead of
chipsets/chipset-c64). `[bindings]` are the needs of the 20 Standard components in kit-0.1.0 (foundation `157b13a`) that no component
provides. Nothing here is fetched from core-example at run time.

## The SD card block (T322 D5)

The Standard set takes `host-platform/sd-slow` (Gideon's byte block behind the entity `sd_port`) and stages its one file, `host/sd_port.vhd`; no `sd_pins.xdc`. A core that reads large files from the SD card
and has the room and the timing for it takes `host-platform/sd-fast` (streaming engine, about +600 LUT, `sd_pins.xdc`). To move a project to sd-fast:
`trx64mc-cli add host-platform/sd-fast --bind clock:sys_clk=local --bind pins:SD=local --bind bus:memory-port=local --bind clock:tick_1kHz=local --bind clock:any=local --yes`, then
`remove host-platform/sd-slow --confirm-unreferenced`, and in `cores/<id>/stage.toml` point `host/sd_port.vhd` at sd-fast and add the rows `host/sd_stream.vhd`, `host/sd_phy.vhd`, `host/sd_pins.xdc`.
Nothing else changes: `ultimate_sys.vhd`, `gideon_vhdl.tcl` (it takes the files it finds) and `tools/build_core.tcl` (it reads `sd_pins.xdc` only if there is one) are the same for both.
If the timing fails with sd-fast, go back the same way.
