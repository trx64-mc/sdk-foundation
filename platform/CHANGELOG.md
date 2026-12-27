# trx64mc-cli: what changed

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

## 0.2.1

- `setup-publish`.
