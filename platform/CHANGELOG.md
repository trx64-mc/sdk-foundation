# trx64mc-cli: what changed

## 0.4.0

- `repo/stage` 1.2.0: the build script reads `spdif_out.v` when the stage has it. The host block of kit-0.3.0 needs it (optical S/PDIF, LED registers, the vertical sync together with a horizontal one).
- `update` of the host block goes with it: `trx64mc-cli update repo/stage host-platform/large-core-host sdk`.

## 0.3.0

- The build scripts and the release pipeline of a core repository come from the CLI, for both FPGA parts (XC7A50T and XC7A100T): `repo/stage`, `repo/tools`, `repo/pipeline`. The CLI carries their
  releases, so no store folder and no download is needed.
- `adopt` without `--core` takes the scripts of an existing repository under source history; `update repo/tools repo/pipeline` merges the newer ones and keeps your own lines. A file we dropped goes
  when you did not change it. See [both-parts.md](repo/pipeline/files/docs/upstream/both-parts.md).
- `adopt` names the command that comes first when a repository is not ready: a core with `blocks.lock`, a missing `stage.toml`, two source files that record the same file, the scripts of an older `init`.
- `adopt --stage-map ID` writes a missing `cores/ID/stage.toml` from the stage the present scripts made.
- `add repo/stage`, `add repo/tools`, `add repo/pipeline` put them into a project that has none.
- `init` gives a new project the same three components and `parts = ["t50", "t100"]`. The question about a CI workflow is gone: the workflows are always there and run once the project is on GitHub.
- `build`, `lint`, `test` and `package` run the scripts of those components. A project made with 0.2 or older keeps its own `tools/build.sh`, `lint.sh`, `test.sh` and `package.sh`, and they run as before;
  `outdated` and `adopt` say how to change over.
- Files with Windows line endings are compared without them and written back with them.
- `update --keep PATH ...` settles a conflict: your file stays, the new version is recorded as its base. For a file we dropped: it stays and is yours alone. For a file you do not have: it is left out for
  good. A stopped update prints this command with your paths.
- `update` reads the planned files and the state of git again before its first write and stops when something changed while it asked. Ctrl-C while it writes prints the recovery steps.
- `outdated` and `update` without a name offer only what changes something for you, and say "changes the bitstream key: costs a Vivado build" where it does.
- The plan says when a file you do not have comes, when a file that goes is still named by a workflow or script of yours, and when a block needs another one it did not need before.
- `tools/keys.sh` prints a core's bitstream key on your machine and installs the libraries that takes.
- The components hold their licence text.
- `init` needs kit-0.2.0 (the SD card blocks `sd-slow` and `sd-fast`).

## 0.2.1

- `setup-publish`.
