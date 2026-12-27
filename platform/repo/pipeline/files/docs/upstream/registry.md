<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
# The registry

TRX64U MultiCore lists published cores in a registry: the GitHub repository [`trx64-mc/registry`](https://github.com/trx64-mc/registry)
with one TOML entry per core. The host menu reads its index and loads a core from the release asset the entry names, by its SHA-256.
The registry holds no `.cor`: your core stays a release asset of your own repository (or of any other GitHub release; where the file lies
does not matter, the SHA-256 is what the board trusts).

## Register your account and set up a repository

Install [`trx64mc-cli`](https://github.com/trx64-mc/sdk-foundation#start-a-core-with-trx64mc-cli) (version 0.2.1 or newer), then run this in the folder of each
core repository, with the GitHub CLI `gh` logged in (admin rights on the repository) and `ssh-keygen` installed:

```
trx64mc-cli setup-publish
```

It shows every remote write first and asks once (`--dry-run` shows them and stops, `--yes` answers the question). In this order it:

1. registers your account at the registry when that is not done: it makes an ed25519 signing key at `~/.config/trx64mc/registry_ed25519` (or takes the one there; `TRX64MC_REGISTRY_KEY`, `XDG_CONFIG_HOME` and
   `--key FILE` name another place; a key is never overwritten) and opens a pull request that adds your login and the public key to the registry's `maintainers.toml`;
2. puts the private key into the repository's secret `REGISTRY_SSH_KEY`, through `gh secret set` on its standard input (never in an argument, never printed);
3. lets `gh secret set REGISTRY_TOKEN` ask you for a token in the terminal. The CLI never reads or stores it. It shows the page for a classic token with the scopes `public_repo` and `workflow` filled in
   ([The token](#the-token)). Without a terminal it prints the exact command and stops, and you run it and run `setup-publish` again;
4. sets `[registry] publish = true` and `maintainer = "<your login>"` in `trx64.toml`, as the last step: commit and push that file.

It refuses the example itself. It refuses a key with a passphrase, because a workflow signs without you: make a copy without one (`cp KEY KEY.open && ssh-keygen -p -N "" -f KEY.open`) and give it with `--key KEY.open`.
It stops when your account is registered with another key than the one on this computer, and says what to do (see "A lost or leaked key"). Run again, it says what is set already; after a failure it names what was done and
what was not, and the next run continues there.

The registration is a pull request at the registry; its team reviews and merges it, because `maintainers.toml` is a code-owned file. Until then the setup of your repository goes on, and the entries of your tags wait for the team
(way 1 below). You register once per account, not per core: no core id is registered. Your first signed entry takes an id that is free (no entry yet, and not in the registry's `core-ids.toml`, which names the
person of an id); from then on the entry's `maintainer` field holds it. Once registered, you may also append lines `<id> = "<your login>"` at the end of `core-ids.toml` yourself (a pull request that the registry merges by itself)
to hold an id before its first release.

An older repository has `tools/register.py` and a workflow `registry-register.yml` for this: `trx64mc-cli update repo/tools repo/pipeline` removes them when you did not change them, and the variable `REGISTRY_SSH_PUB` is not used any more.

## Several repositories of one account

The registry knows one signing key per account, and every repository you publish from signs with it. Run `trx64mc-cli setup-publish` in each of them: it takes the key on this computer, sees that the account is registered
(or its registration is pending) and does not register again, and sets the two secrets and `trx64.toml` of that repository. On another computer, copy the private key file to the same place first, or give it with `--key FILE`.
`register` and `publish` of the CLI use the same file: a key made by one is taken by the others.

## Every build of `main` is checked first

A push to a branch of `[releases] publish_refs` (default `main`) runs the job `registry_check` of `pipeline.yml`: it calls the registry's
`publish-entry.yml` with `cor-artifact: deliver-*`, so the registry's own checks run on the `.cor` files this build made (the artifacts
`deliver-<id>`), as a dry run that opens nothing and needs no secret. A `.cor` the registry would refuse (its manifest, the bitstream's
IDCODE, the hooks, a version that is not SemVer) turns that run red, before a tag `v<x.y.z>` exists. The written entries are the run's
artifact `registry-entries`. The check runs whether `[registry] publish` is on or not. The registry's `.cor` check takes its tools from
the newest SDK release at each run, not from the commit in the `uses:` line.

## Every `v*` tag publishes by itself

With `[registry] publish = true`, the push of a tag `v<x.y.z>` runs, after the full release (a tag's release is not a pre-release:
`ci/release.py`), the job `registry` of `pipeline.yml`. It does not hold the publish code: it calls the registry's one reusable workflow,
`trx64-mc/registry/.github/workflows/publish-entry.yml`, pinned to a commit. The code lives in the registry; a fork changes nothing but
its secrets and `trx64.toml`. The job `registry_config` reads `[registry]` (publish, maintainer, and with `state = "maintained"` every
core of `[fork] cores` as maintained, and `listed`, which it hands on as `<id>=<value>` for every core of `[fork] cores`, empty for `stable`) and hands it to the call.

The registry's workflow reads the published release, downloads every `.cor`, checks it against GitHub's digest and `SHA256SUMS`, writes
`cores/<id>.toml` from the `.cor`'s manifest (id, name, version, IDCODE; the part from the IDCODE; URL, size and SHA-256 from the asset; a release with `<id>.cor` and `<id>_100T.cor`
gives one entry with both tables, `[t50]` and `[t100]`, under one signature),
runs the registry's own checks, signs the entries with `REGISTRY_SSH_KEY`, forks the registry into your account with `REGISTRY_TOKEN`
when needed and opens the pull request. The release carries no `registry-entry.json` any more. The call passes the secrets by name
(`REGISTRY_APP_KEY`, `REGISTRY_TOKEN`, `REGISTRY_SSH_KEY`) and the variable `REGISTRY_APP_ID` as an input: `secrets: inherit` does not
reach a workflow of another owner. Its inputs and the registry's own rules are in the registry's README, "Publish from your release
workflow". `trx64mc-cli update repo/tools repo/pipeline` moves the commit in the `uses:` lines.
The publish call always goes to `trx64-mc/registry`.

## What lands in the registry, and the two ways

An entry is `cores/<id>.toml` (id, name, kind `core`, state, maintainer, repository, and per part `[t50]` / `[t100]` the version, the
asset's URL, size, SHA-256 and IDCODE) and its `.sig`. `repository` is only the project page. The registry's checks download the file and
compare size and SHA-256 and run `cor_pack.py check` on it.

- **Way 1, the team merges.** Before you are in `maintainers.toml`, or when an entry is unsigned or does more than the way-2 rules allow,
  the pull request waits for the registry's team.
- **Way 2, merged by itself.** Once the registration is merged, the registry's workflow merges your pull request when the checks are green,
  the signature verifies against your key, every id is yours or free and none is of the kind `host`. A pull request holds at most 10 entries.

`maintainers.toml`, the scripts and the workflows of the registry are always the team's.

## A fork whose pipeline stays off

A fork that builds and releases by hand turns off the two workflows that start by themselves,
once, in the fork:

```
gh workflow disable pipeline.yml       # every push, tag and pull request
gh workflow disable vivado-sweep.yml   # every hour
```

`gh workflow enable <file>` turns a workflow on again. With `pipeline.yml`
off, a `v*` tag calls nothing: publish the entry from a caller workflow of your own (the registry's README, "Publish from your release
workflow") or open the pull request by hand (way 1).

## The token

`REGISTRY_TOKEN` must be a **classic** personal access token with the scopes `public_repo` and `workflow`. A fine-grained token cannot open a pull
request in a repository whose owner you are not a member of (GitHub documents this); only a classic token with `public_repo` can.
`workflow` lets your fork of the registry follow a change of the registry's workflow files: without it GitHub refuses that sync, and the
branch of an entry may be refused too (registry #26). With `workflow` the token may also change the workflow files of every public
repository of your account: keep it in the secret only.
`setup-publish` shows the page for a classic token with both scopes filled in and lets `gh secret set REGISTRY_TOKEN` ask for it; the CLI cannot check what you type, so make a classic one (a token
that starts with `github_pat_` is a fine-grained token and does not work). The token is of your account: the pull requests come from you.

## Renew a key or a token

**A new token:** run `trx64mc-cli setup-publish --new-token` in the repository: `gh` asks for the new token and replaces the secret. Without `--new-token` the question "Replace it?" is asked, and the default is no.
Nothing waits for the registry's team.

**A lost or leaked key:** make a new key and replace the registered one: `trx64mc-cli register --key NEWFILE --replace-key` (`NEWFILE` is made when it does not exist). That opens a pull request that replaces the key in your table.
Until the team merges it, way 2 is off and your entries wait for the team (way 1). After the merge run `trx64mc-cli setup-publish --key NEWFILE --resend-key` in each of your repositories (it writes the new key into
`REGISTRY_SSH_KEY`), and move `NEWFILE` to the place of the old key file. Tell the team if a leak matters before the merge. Taking your table out of `maintainers.toml` ends way 2.

## Settings

| `trx64.toml` `[registry]` | Meaning |
|---|---|
| `publish` | `true` once set up: a `v*` tag opens the entry's pull request. `trx64mc-cli setup-publish` sets it. |
| `repository` | `trx64-mc/registry` |
| `maintainer` | your GitHub login, as the registry's `maintainers.toml` names you. `trx64mc-cli setup-publish` sets it. |
| `state` | `maintained` (every core of `[fork] cores` is passed as maintained) or `experimental`; `orphaned` is the registry's |
| `listed` | `stable` (default), `test` or `hidden`: whether the board lists the entry of every core of `[fork] cores`; the host's F5 Download shows stable ones, test ones only on request, hidden ones never. |

| Name | Kind | Set by |
|---|---|---|
| `REGISTRY_TOKEN` | secret | `trx64mc-cli setup-publish` (`gh` asks for the token) |
| `REGISTRY_SSH_KEY` | secret | `trx64mc-cli setup-publish` |
| `REGISTRY_APP_ID`, `REGISTRY_APP_KEY` | variable, secret | only for an organization's GitHub App; a personal maintainer leaves them empty |
