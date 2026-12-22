# SPDX-License-Identifier: GPL-3.0-or-later
"""Set up the core repository here so that a tag v<x.y.z> publishes by itself (T342.06; replaces CoreExample's tools/register.py).

`trx64mc-cli setup-publish`, in the folder of a core repository (a trx64.toml, a GitHub remote; --repo names the repository):

  1. registers the account first, when that has not been done (registry.register: one account, one signing key, once). A registration that
     waits for the team does not stop this command: the setup of the repository goes on all the same;
  2. puts the private signing key into the repository's encrypted secret REGISTRY_SSH_KEY (`gh secret set`, the key on its standard input:
     never on a command line, never printed);
  3. lets `gh secret set REGISTRY_TOKEN` ask for the token itself in the terminal. This CLI never reads, stores or sees a token. It shows
     the page for a classic token with the scopes filled in; without a terminal it prints the exact command and stops there;
  4. sets `[registry] publish = true` and `maintainer = "<login>"` in trx64.toml (every comment and every other line stays) - last, so
     that publish is never on without both secrets.

Run again, it finds what is set and says so; after a stop it continues. Every remote write is announced first (--dry-run shows it and stops)
and asked for (--yes answers it). The variable REGISTRY_SSH_PUB of the old script is not set: only the registration workflow of
CoreExample read it, and that workflow is gone with the script (the Registry's own publish workflow reads the two secrets only).
"""
import os
import re
import subprocess
import urllib.parse

from . import command, registry, report, tomlio
from .registry import GitHubError, THE_EXAMPLE
from .report import FAILED, NOTICE, OK, InputError

SECRET_KEY, SECRET_TOKEN = "REGISTRY_SSH_KEY", "REGISTRY_TOKEN"
TOKEN_SCOPES = "public_repo,workflow"
REPO_RE = re.compile(r"[A-Za-z0-9][A-Za-z0-9-]{0,38}/[A-Za-z0-9._-]{1,100}")
REGISTRY_HEADER = re.compile(r"^\s*\[registry\]\s*(#.*)?$")
# notes of earlier trx64.toml seeds that say publish is off; taken out when it is turned on (as CoreExample's trx64cfg.registry_current did)
OFF_NOTES = (" Off until the registry repository exists.", " Off until tools/register.py sets publish = true.",
             " Off until `trx64mc-cli setup-publish` sets publish = true.")
MOVED = {"Jondalar/TRX64U-MC-CoreRegistry": "trx64-mc/registry"}


# ---------------------------------------------------------------- trx64.toml

def set_registry_keys(text, maintainer):
    """trx64.toml's text with publish = true and maintainer = "<login>" in [registry]; comments and every other line stay. A moved registry name
    is written as the new one and the seed's note "Off until ..." is dropped."""
    lines = text.splitlines(keepends=True)
    start = next((n for n, ln in enumerate(lines) if REGISTRY_HEADER.match(ln)), None)
    if start is None:
        return text + ("" if text.endswith("\n") or not text else "\n") + '\n[registry]\npublish = true\nmaintainer = "%s"\n' % maintainer
    end = next((n for n in range(start + 1, len(lines)) if lines[n].lstrip().startswith("[")), len(lines))
    want = {"publish": "publish = true\n", "maintainer": 'maintainer = "%s"\n' % maintainer}
    for n in range(start + 1, end):
        for k in want:
            if want[k] and re.match(r"^%s\s*=" % k, lines[n]):
                lines[n], want[k] = want[k], None
    at = start + 1
    for k, v in want.items():
        if v:
            lines.insert(at, v)
            at += 1
    text = "".join(lines)
    for old, new in MOVED.items():
        text = re.sub(r'(?m)^(repository\s*=\s*")%s(")' % re.escape(old), lambda m: m.group(1) + new + m.group(2), text)
    for note in OFF_NOTES:
        text = text.replace(note, "")
    return text


def find_folder(start):
    """The folder with a trx64.toml: start or the nearest one above it."""
    d = os.path.abspath(start)
    while True:
        if os.path.isfile(os.path.join(d, "trx64.toml")):
            return d
        up = os.path.dirname(d)
        if up == d:
            raise InputError("there is no trx64.toml in this folder or above it: run this in your core repository")
        d = up


def token_url(repo):
    return "https://github.com/settings/tokens/new?" + urllib.parse.urlencode(
        {"scopes": TOKEN_SCOPES, "description": "TRX64 registry (%s)" % repo})


def token_command(repo):
    return "gh secret set %s --repo %s" % (SECRET_TOKEN, repo)


# ---------------------------------------------------------------- the key

def passphrase_problem(keyfile):
    """None when keyfile opens without a passphrase, else the sentence that says why not (a workflow signs unattended)."""
    r = registry._keygen(["-y", "-P", "", "-f", keyfile], stdin=subprocess.DEVNULL)
    if r.returncode == 0:
        return None
    err = (r.stderr or "").lower()
    if "passphrase" in err:
        return ("the key %s has a passphrase. A workflow signs without you, so the secret needs a key without one. To keep the same key "
                "(it stays the registered one): make a copy without the passphrase, `cp %s %s.open && ssh-keygen -p -N \"\" -f %s.open`, "
                "and run this command again with `--key %s.open`. Or make a new key without a passphrase and register it "
                "(`--key NEWFILE --replace-key`): then your other repositories need the new key too."
                % (keyfile, keyfile, keyfile, keyfile, keyfile))
    raise InputError("%s is not a private SSH key: %s" % (keyfile, (r.stderr or "").strip()[:200]), path=keyfile)


def _key_choices(state, keyfile):
    if state == "key-differs":
        return ("your account is registered with another signing key than the one here (%s), and every repository of the account signs with "
                "the registered one. Choices: (1) put the registered key on this computer, copy it from the computer where you registered "
                "and give it with --key FILE (or place it at %s); (2) replace the registered key with this one: --replace-key (the "
                "registry's team must approve it, and your other repositories need the new key too). Nothing was changed." % (keyfile, keyfile))
    return ("a registration of your account is open and holds another key than the one here (%s). Choices: (1) give the key that "
            "registration holds with --key FILE; (2) put this key into that registration: --replace-key. Nothing was changed." % keyfile)


# ---------------------------------------------------------------- the command

def _finish(r, done, todo):
    """The last check: what was done and what was not (a failure says both)."""
    r.data["done"], r.data["not_done"] = done, todo
    if todo:
        r.check("summary", NOTICE if r.status != FAILED else FAILED,
                "done: %s. Not done: %s" % ("; ".join(done) or "nothing", "; ".join(todo)))
    else:
        r.check("summary", OK, "done: %s" % ("; ".join(done) or "nothing to do, everything was set already"))


def _setup(r, args, gh, ask, stack):
    done, todo = [], []
    folder = find_folder(os.getcwd())
    toml_path = os.path.join(folder, "trx64.toml")
    repo = args.repo
    if repo is not None and not REPO_RE.fullmatch(repo):
        raise InputError("--repo must be OWNER/NAME", field="repo")
    if not repo and gh.installed():
        try:
            repo = gh.repo_identity(folder)
        except GitHubError as e:
            r.check("github", FAILED, str(e))
            return _finish(r, done, ["everything (nothing was changed)"])
    if repo and repo.lower() in THE_EXAMPLE:
        r.check("repository", FAILED, "run this in your own repository, not in the example itself (%s). Nothing was changed." % repo)
        return _finish(r, done, ["everything"])
    if gh.installed() and not repo:
        r.check("repository", FAILED, "no GitHub repository found for %s (no git remote on github.com): give --repo OWNER/NAME. Nothing was changed." % folder)
        return _finish(r, done, ["everything"])
    keyfile = args.key or registry.default_key()
    if os.path.isfile(keyfile) and registry.programs()["ssh-keygen"]:
        why = passphrase_problem(keyfile)
        if why:
            r.check("key-passphrase", FAILED, why + " Nothing was changed.")
            return _finish(r, done, ["everything"])
    args.project = repo
    registry._register(r, args, gh, ask, stack, setup=True)
    state = r.data.get("registration")
    if r.status == FAILED or r.data.get("state") == "cancelled":
        return _finish(r, done, ["the registration and the setup of the repository"])
    if state in ("key-differs", "pending-key-differs"):
        r.check("key-choice", FAILED, _key_choices(state, keyfile))
        return _finish(r, done, ["the registration and the setup of the repository"])
    login = r.data["login"]
    if r.data.get("state") == "submitted":
        done.append("registration of %s submitted: %s" % (login, r.data.get("pull_request")))
    if state in ("pending", "none") and r.data.get("state") != "dry-run":
        r.check("registration-waits", NOTICE, "the registration waits for the team: the setup of %s goes on, and the releases wait for review "
                "until it is approved" % repo)
    # --- what the repository has
    try:
        have = gh.secrets(repo)
    except GitHubError as e:
        r.check("secrets", FAILED, "the secrets of %s cannot be read (%s): changing them needs admin rights on the repository. Nothing was set in "
                "the repository." % (repo, e))
        return _finish(r, done, ["the secrets and trx64.toml"])
    write_key = SECRET_KEY not in have or args.replace_key or args.resend_key
    token_present = SECRET_TOKEN in have
    existing = tomlio.load(toml_path).get("registry", {})
    toml_ok = existing.get("publish") is True and str(existing.get("maintainer", "")).lower() == login.lower()
    if not write_key:
        r.check("secret-key", OK, "%s is set in %s already (its value cannot be read back; --resend-key writes the key of this computer again)"
                % (SECRET_KEY, repo))
    replace_token = False
    terminal = gh.has_terminal()
    if token_present:
        if args.new_token:
            replace_token = True
        elif args.dry_run:
            r.check("secret-token", OK, "%s is set in %s already; a real run asks whether to replace it" % (SECRET_TOKEN, repo))
        elif not args.yes and ask("%s is set in %s already. Replace it with a new token?" % (SECRET_TOKEN, repo)):
            replace_token = True
        else:
            r.check("secret-token", OK, "%s is set in %s already and is kept (--new-token replaces it)" % (SECRET_TOKEN, repo))
    set_token = not token_present or replace_token
    plan = []
    if write_key:
        plan.append("set the secret %s of %s from the private key %s (on the standard input of `gh secret set`; it is not shown)" % (SECRET_KEY, repo, keyfile))
    if set_token:
        plan.append("set the secret %s of %s: %s" % (SECRET_TOKEN, repo, "`gh secret set` asks you for the token in this terminal" if terminal
                    else "no terminal here: you run `%s` yourself" % token_command(repo)))
    r.data["plan"] = plan
    if set_token:
        r.data["token_page"] = token_url(repo)
    if plan:
        r.check("destination", OK, "remote writes: %s" % "; ".join(plan))
    if set_token:
        report.say("The token: a CLASSIC token of your account with the scopes public_repo and workflow, no other scope (a fine-grained token cannot open a "
                   "pull request at the registry). Make it here: %s\nThis CLI never reads or stores the token: `gh` asks for it and keeps it as the "
                   "secret." % token_url(repo))
    if args.dry_run:
        if not toml_ok:
            plan.append("set publish = true and maintainer = %s in %s" % (login, toml_path))
        r.check("dry-run", NOTICE, "--dry-run: nothing was sent and no file was written%s" % ("; a real run would also: " + "; ".join(plan) if plan else ""))
        r.data["state"] = "dry-run"
        return
    if plan and not ask("Set up %s for publishing by tag (%d change%s above)?" % (repo, len(plan), "" if len(plan) == 1 else "s")):
        r.check("cancelled", NOTICE, "cancelled: nothing was changed in the repository")
        r.data["state"] = "cancelled"
        return _finish(r, done, ["the secrets and trx64.toml"])
    # --- the writes, each one reported
    if write_key:
        if not os.path.isfile(keyfile):
            r.check("secret-key", FAILED, "no key file at %s" % keyfile)
            return _finish(r, done, ["the secrets and trx64.toml"])
        with open(keyfile) as f:
            private = f.read()
        try:
            gh.set_secret(repo, SECRET_KEY, private)
        except GitHubError as e:
            r.check("secret-key", FAILED, "%s was not set (%s); run the same command again, it continues here" % (SECRET_KEY, e))
            return _finish(r, done, [SECRET_KEY, SECRET_TOKEN, "trx64.toml"])
        r.check("secret-key", OK, "%s is set in %s" % (SECRET_KEY, repo))
        done.append("secret " + SECRET_KEY)
    if set_token:
        if not terminal:
            r.check("secret-token", NOTICE, "no terminal here, so `gh` cannot ask for the token. Run this in a terminal: %s   (token page: %s)"
                    % (token_command(repo), token_url(repo)))
            r.step("%s, then run `trx64mc-cli setup-publish` again" % token_command(repo))
            return _finish(r, done, [SECRET_TOKEN + " (run the command above)", "trx64.toml (set by the next run)"])
        try:
            gh.set_secret_asking(repo, SECRET_TOKEN)
        except GitHubError as e:
            r.check("secret-token", FAILED, "%s was not set (%s); run the same command again, it continues here" % (SECRET_TOKEN, e))
            return _finish(r, done, [SECRET_TOKEN, "trx64.toml"])
        r.check("secret-token", OK, "%s is set in %s (the CLI never saw it; check that it is a classic token with public_repo and workflow)"
                % (SECRET_TOKEN, repo))
        done.append("secret " + SECRET_TOKEN)
    # --- trx64.toml, last
    if toml_ok:
        r.check("trx64-toml", OK, "trx64.toml has publish = true and maintainer = %s already" % login)
    else:
        with open(toml_path) as f:
            old = f.read()
        new = set_registry_keys(old, login)
        with open(toml_path, "w") as f:
            f.write(new)
        r.check("trx64-toml", OK, "trx64.toml: [registry] publish = true, maintainer = %s" % login)
        done.append("trx64.toml")
        r.step("commit and push trx64.toml (git add trx64.toml && git commit -m 'Publish by tag' && git push)")
    if not plan and toml_ok:
        r.check("already", OK, "everything was set up already")
    r.step("a tag v<x.y.z> now publishes your core's entry by itself; another repository of this account: run this command there too")
    _finish(r, done, [])


setup_cmd = registry._command("setup-publish", _setup)


def register(sub):
    p = command.add(sub, "setup-publish", "set up this core repository so that a tag v<x.y.z> publishes by itself (registers your account first "
                    "when that is not done)", lambda a: setup_cmd(a))
    p.add_argument("--repo", metavar="OWNER/NAME", help="the GitHub repository of this core (default: the git remote of this folder)")
    p.add_argument("--registry", default=registry.REGISTRY, help="the Registry repository (default %s)" % registry.REGISTRY)
    p.add_argument("--registry-checkout", help="a local checkout of the Registry instead of a fresh clone")
    p.add_argument("--key", help="the private signing key, without a passphrase (default %s)" % registry.default_key())
    p.add_argument("--replace-key", action="store_true", help="replace the key registered for your account by this one (never done silently)")
    p.add_argument("--resend-key", action="store_true", help="write the key into %s again although the secret exists" % SECRET_KEY)
    p.add_argument("--new-token", action="store_true", help="replace %s although it exists (a new token)" % SECRET_TOKEN)
    p.add_argument("--dry-run", action="store_true", help="show every remote write and stop before it")
    p.add_argument("--yes", action="store_true", help="answer the question before the remote writes with yes (an existing token is kept)")
