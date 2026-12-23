# Gateware building blocks

Everything TRX64U MultiCore has built in gateware, sorted by what it does, so that a person or an LLM porting a core can say "my core needs these things and
brings these things" and a tool assembles the blocks (T334). Copies only: no file here was edited; each block says where its files come from.

## How a block is described

A block is a directory `blocks/<group>/<block>/` with a `block.toml` and the files it names. The fields:

| Field | Meaning |
|---|---|
| `name`, `group` | the block and its group; equal to the directory names |
| `summary` | one sentence |
| `licence` | the licence of the block's files in short form; `licence_files` lists the licence and NOTICE texts copied along (`licence/`, or inside the block) |
| `provides` | what the block gives, in short words a tool can match: `cpu:6502`, `video:vic-ii`, `bus:iec`, `hdmi-out` |
| `needs` | what it needs from outside: clocks (`clock:enable`), pins (`pins:ULPI`), buses, ports of the machine, other blocks (`block:<name>`) |
| `used_by` | the cores that build it (MultiCore's, or a fork's by its id: `msx`), from where the files lie and from the core's build scripts (`host` = the menu bitstream, `core-example`); a vendor tree read by glob counts as used |
| `files` | the block's files, relative to the block directory; a file keeps the path it has in the build that reads it (`hdmi_enc/hdmi.v`) |
| `[origin]` | repository (MultiCore, or the fork the files come from), commit and source directories of the files |
| `default_for` | optional: capabilities for which this block is the default when several blocks provide them and the core names none (`sd-slow`: `sd-card:spi-port`) |
| `note`, `omitted` | free text; `omitted` names files left out on purpose and why |
| `[[variant]]` | a file of the same name with different bytes: `file` (under `variants/<tag>/`), `of` (the main file), `used_by`, `differs` (line count against the main file), `origin` (a path in `[origin]`'s repository, or `owner/repo@commit:path` for another) |
| `[sha256]` | the sha256 of every file in `files` |

Two more tables where they apply: `[[part]]` (a block that is one unit but has named functional parts, `large-core-host`) and `[machine]` (a `reference-machines` block: the core and the component blocks it is made of).

Rules: one identical file used by several cores is in the block once and `used_by` names the cores. Copies of "the same" module that differ are kept as variants, named by the first core that has them;
nothing is merged. Generated forms (GHDL output) stay with the machine that builds them. ROM images, disks and cartridges are never in a block; the `needs` of a reference machine names the ROM the user brings.

`python3 tools/blocks.py check` verifies the tables against the files; `python3 tools/blocks.py index` rewrites this file's block list.

## Interchangeable blocks: one capability, several providers

Some blocks give the same entity or interface so that a core takes one of them and changes nothing else. The first case is the SD card port: `sd-slow` (Gideon's byte block, the default of a core)
and `sd-fast` (streaming engine, the second choice for a core that reads large files from the card and has room and timing) both provide `sd-card:spi-port` as the entity `sd_port`, which `ultimate_sys.vhd` instantiates.
A block lists the capability in `provides`, the block that needs it lists it in `needs`; `trx64mc-cli add` resolves it: the block you ask for (or already hold) wins, else the block that says
`default_for`, else it stops and asks you to bind (`--bind sd-card:spi-port=host-platform/sd-slow`). To change the choice later `add` the other, bind the needs it lists, `remove` the first and read the files
the new one lists (the VHDL list `gideon_vhdl.tcl` finds the files by name; the constraint file `sd_pins.xdc` exists for sd-fast only and `tools/large_core.tcl` reads it if it is there).

## Not in the blocks

The per-core application sources (`app/`), testbenches and sim media (`sim/`), Vivado reports, logos, the host's software (`host/app`, `vendor/gideon/software`), and the cores that moved to their own repositories
(apple2, atari800, ddt_novic, coleco, defender, ti99). Left out as ROM-like: see `omitted` in `gideon-char-generator` and `zx-spectrum-next`.
