<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
# Take your repository to both boards

The Commodore 64 Ultimate and the Ultimate 64 Elite II exist with two FPGAs: the XC7A50T and the larger XC7A100T. A `.cor` file is for one of them, and the host refuses the other one's file.
Your repository can build both from the same commit, and one release then serves both boards.

**If you do nothing**, nothing changes: your repository builds the XC7A50T as before, and a board with the XC7A100T cannot start your core.

## Two commands and one line

You need `trx64mc-cli` 0.3.0 or newer and a clean checkout (everything committed).

```
trx64mc-cli adopt                               # writes trx64.sources.toml: which version of our scripts each of your files came from
git add trx64.sources.toml && git commit -m "scripts and pipeline under trx64mc-cli"
trx64mc-cli update repo/tools repo/pipeline     # brings the scripts and the pipeline of today; look at `git diff`
git add -A && git commit -m "scripts and pipeline of trx64mc-cli"
```

Push that. Then add one line to `cores/<id>/core.toml`, in a commit of its own:

```
parts = ["t50", "t100"]
```

- **Your own changes stay.** The update merges line by line. When you and we changed the same line, it writes nothing and shows you the place. Take over what you want by hand, commit it, and run
  `trx64mc-cli update repo/tools repo/pipeline --keep PATH`: your file stays as it is and the new version is recorded as its base. The same settles a file you rewrote and a file we dropped but you changed;
  the message prints the command with your paths.
- **A file you deleted on purpose** comes back with the first update, and the plan says "you do not have this file". `--keep PATH` in that update leaves it out for good.
- **A file we dropped** goes when you never changed it. When a workflow or script of yours still names it, the plan says so.
- **The bitstream of the XC7A50T is not built again.** To see it yourself, before and after the update (the first run downloads two libraries into `build/`):

  ```
  bash tools/keys.sh <id>                                                      # after the update

  bash ci/install_codehash.sh "$PWD/build/codehash"                            # before it: the same by hand
  CODE_HASH_LIBS="$PWD/build/codehash" TREE_SITTER_LANGUAGE_PACK_CACHE_DIR="$PWD/build/codehash/grammars" python3 ci/keys.py <id>
  ```

  Both print the same entry. The scripts that decide it are a component of their own, `repo/stage`, which no other update touches. `outdated` and the plan say "changes the bitstream key: costs a Vivado
  build" where that is so; take `repo/stage` by its name when you want what it brings.
- A repository that builds on TRX64U MultiCore's builder needs the update on `main` before the `parts` line: the builder takes the names it allows from there.
- An older repository needs a step before `adopt` (a core with `blocks.lock`, a core without `stage.toml`, two source files for the same files). `adopt` then writes nothing and prints the command.
  Where the build scripts change with it, take `repo/stage` too: the bitstream key is a new one, and Vivado builds your cores once.

## What a run costs

Vivado runs a second time for each change of the gateware, about as long as for the XC7A50T. A change of the app or of a comment runs no Vivado for either part. On your own machine that is time;
on a rented server (`[vivado] host = "ephemeral"`) it is about twice the server's minutes, in the same job. GitHub asks you before such a build only when the environment
`vivado` has a required reviewer: [what to click](runner-ephemeral.md#what-you-set-up-once). A release holds both files or none: when the build for the XC7A100T fails, the core's lane is red.
Without the `parts` line your costs stay as they are.

## What your gateware needs

`python3 tools/build_part.py <id>_100t --stage-only` tells you without Vivado. It exchanges the part in the staged Tcl files and stops when

- the lines `set part xc7a50tfgg484-1` (once in each file that has it) and `set fpga_type 2` (in one file) are not in the build's Tcl files as they are written here;
- a staged `.tcl`, `.xdc`, `.prj` or `.xci` file still names the XC7A50T: a memory controller project (MIG), for example, needs a version for the XC7A100T.

Look yourself for `LOC`, `BEL` and `pblock` lines with slice, block RAM, DSP or clock sites (`.xdc`, `.tcl`, `(* LOC *)` in Verilog, `attribute` in VHDL). The sites differ: `SLICE_X26Y120` is on the XC7A50T and
not on the XC7A100T. Vivado only warns and places such a cell anywhere, so the build is red for that warning. The pins are the same on both parts. Timing is a new result: each part must meet it on its own.

`trx64mc-cli detach repo/tools` (and `repo/pipeline`, `repo/stage`) ends the updates; your files stay as they are.
