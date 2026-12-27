<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
# Releases of a core (D9)

A repository publishes into its own GitHub releases. Nothing goes to a shared repository unless `[releases] repository` names one.

## The pre-release of a core

A push to a branch of `[releases] publish_refs` (default `main`) or of a tag `v<x.y.z>` makes, after a green matrix, one release per
core (`ci/release.py prerelease`): a pre-release for a branch, a full release for a tag `v<x.y.z>` (the registry takes full releases only,
MultiCore T239.4.5 D15):

| Tag | When |
|---|---|
| `<prefix><id>-<sha8>` | a push to a branch of `publish_refs` |
| `<prefix><id>-v<x.y.z>` | a tag `v<x.y.z>` |

Its files:

| File | Content |
|---|---|
| `<id>.cor` | the core: bitstream, app, menu record, icon (`cor_pack.py check` passed in the core lane) |
| `<id>_100T.cor` | only for a core with `parts = ["t50", "t100"]`: the same core for the XC7A100T, from the same commit, with the same version and app. On the card it is `<id>.cor` too |
| `manifest.json` | `version` (the `.cor`'s own, see below), `core`, `name`, `commit`, `ref`, `source`, `tag`, `files` (SHA-256 and size of each), `bitstream` (entry, its release, the bitstream's SHA-256), `bitstream_100t` (the same for the XC7A100T, when there is one), `sdk` (the SDK that was built: the pin's, or the trial's of `[sdk] release`, from `.sdk/BUILT.json`) |
| `SHA256SUMS` | every other file |

The form is that of MultiCore's hand-over contract §1-2 ([multicore/handover-contract.md](multicore/handover-contract.md)): MultiCore
takes a core by the SHA-256 of its file.

A release is made as a draft, filled one file at a time, each upload's digest compared with `SHA256SUMS`, and published only then
(`ci/ghrel.py`). A half-made release is never public. A published release is immutable: the same files again are a no-op, other files
are an error.

The `.cor`'s own version: `x.y.z` on a tag, `x.y.z-dev+<sha8>` otherwise (`ci/lib.sh` `cor_version`); `manifest.json` `version` is the same text. A fork bumps `core.toml` `version` to the next one after each release, so the dev builds sort above it; the tag `v<x.y.z>` gives the release version.

## Bitstream entries

Each bitstream the pipeline or `tools/build_local.sh --publish` built is a pre-release `<prefix>bit-<id>-<key>`: `<id>.bit`, `wns.txt`,
`timing.rpt`, `utilization.rpt`, `route_status.rpt`, `vivado.log.gz`, `key` (entry and commit), `SHA256SUMS`. In the log and the reports,
Vivado's header lines that name the machine and the folder (`# Running On`, `# Current directory`, `| Host`) keep only their label
(`ci/bits.py stage`). The pipeline fetches them by key. They are never deleted by the cleanup.

## The cleanup

`ci/release.py cleanup` runs after each pre-release. Per core it keeps the newest `[releases] keep_prereleases` (default 10)
pre-releases `<prefix><id>-<sha8>` and deletes the older ones with their tags. It never touches a `v` release or a bitstream entry.

## A release

A `v<x.y.z>` tag gives the full release `<prefix><id>-v<x.y.z>` of every core, published by the pipeline (`ci/release.py prerelease`: a tag's
release is not a pre-release, as the table above says); nothing is turned into a release by hand. With `[registry] publish` on, the same run
then calls the registry's publish workflow for it ([registry.md](registry.md)).

## Another releases repository

`[releases] repository = "owner/builds"` publishes there instead. The secret `BUILDS_TOKEN` must have contents write on it. Use
`tag_prefix` when several sources share that repository, so their tags cannot collide.
