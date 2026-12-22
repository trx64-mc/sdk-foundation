# SPDX-License-Identifier: GPL-3.0-or-later
"""Register as a maintainer and publish a release through the Registry (T342.06). Owner: Claude (MultiCore docs/specs/T342-00-coordination.md).

Commands: register, publish, advisories, publish-advisory; setup-publish (publishsetup.py) sets a repository up for publishing by tag.

The Registry stays the authority. This module holds no admission policy: it loads the tools of a fresh read-only clone of the Registry
(`GitHub.checkout`: the default branch's data, tools/ as of REGISTRY_TESTED, the commit this CLI was tested with) and calls them - the entry
schema (entry.py), the URL rule, the .cor format check (corhooks.py), the signature check (sigverify.py), and, as
a prediction, the pull request check (checkpr.py, offline) and the merge decision (mergepr.py / mergepolicy.py) on a copy of that checkout
that holds the new entry. What the Registry cannot give as a module is
mirrored narrowly and named here:
  - register: CoreExample's tools/registry_register.py (the text editing of maintainers.toml, the fork, the branch, the pull request).
    It is the CLI's now: CoreExample's script and workflow are gone (the account is registered by `register`, a repository is set up by
    `setup-publish`, publishsetup.py). This module never asks for or stores a token and never sends a private key anywhere (it uses
    the login of `gh`); the secrets of a repository are `setup-publish`'s, which hands the key to `gh secret set` on its standard input
    and lets `gh` ask for the token itself.
  - publish: the Registry's own tools/publish_entry.py is called as a module (fetch, derive, checked, toml, pull_request); only the
    signing (a local key file, so a passphrase works) and the pull request body are mirrored.
publish runs NO SDK code on this machine by default (T342.00 §9, Alex 2026-12-21): `package` checked the .cor with the project's pinned
SDK, and the Registry's pull request check (the newest reader, in a job without secrets) is the authority. Without --reader the Registry's
corcheck.check is replaced by its registry-code part (corhooks.read) and sdktools is forbidden, so any other way into SDK code fails loudly.
--reader TARBALL is the explicit opt-in: the Registry's full .cor check runs with that SDK.
All GitHub access (API, release assets, the checkout of the Registry) goes through one adapter class, `GitHub`; a test hands a fake with the
same methods. Every remote write is announced first (--dry-run shows it and stops) and asked for (--yes answers it). What the entry says
(state, listed, maintainer, the release repository) comes from trx64.toml as CoreExample's pipeline reads it, else from the entry on the
Registry's default branch. A failure of GitHub or of the Registry's code is a failed check of the report, never a traceback.
"""
import base64
import contextlib
import hashlib
import importlib
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time
import urllib.error
import urllib.parse
import urllib.request
from types import SimpleNamespace

from . import command, report, tomlio
from .report import FAILED, NOTICE, OK, InputError

PACKAGE, OWNER = "06", "Claude"
REGISTRY = "trx64-mc/registry"
THE_EXAMPLE = ("trx64-mc/core-example", "jondalar/trx64u-mc-coreexample")
CHANNEL = "trx64-mc/sdk-foundation"       # the release channel of advisories: releases whose tag starts "advisory-"
ADVISORY_PREFIX = "advisory-"
NAMESPACE = "trx64u-mc-registry"          # the Registry's signature namespace (tools/common.py SIG_NAMESPACE; compared with it when the tools load)
MAX_DOWNLOAD = 64 * 1024 * 1024
REGISTRY_TESTED = "c98ffd5ad8a05a9e83568ccbba679b11ebcc4f63"   # trx64-mc/registry main of 2026-12-21: the tools this CLI was tested with
CLONE_URL = "https://github.com/%s.git"
FORK_TRIES, FORK_WAIT = 30, 5             # a new fork appears asynchronously (as CoreExample registry_register.fork_ready waits)
PROGRAMS = {}


def programs():
    """gh, git and ssh-keygen, looked up on PATH once, before the first child process of a command (the --reader SDK runs its code in a
    child): a file a child placed in a folder of PATH later is not taken (as the Registry's publish_entry.programs())."""
    if not PROGRAMS:
        PROGRAMS.update({n: shutil.which(n) for n in ("gh", "git", "ssh-keygen")})
    return PROGRAMS


class GitHubError(SystemExit):
    """A failed GitHub call. A SystemExit on purpose: the Registry's publish_entry.pull_request catches SystemExit with the text of a refusal."""


# ---------------------------------------------------------------- the adapter (GitHub through `gh`, the Registry by a read-only clone)

class GitHub:
    """Everything that touches GitHub. The credential stays in `gh`; this class never sees a token."""

    def __init__(self, run=subprocess.run):
        self._run = run

    def _gh(self, args, stdin=None):
        try:
            return self._run([programs()["gh"] or "gh"] + args, input=stdin, capture_output=True, text=True, timeout=180)
        except FileNotFoundError:
            raise GitHubError("the GitHub CLI `gh` is not installed")
        except subprocess.TimeoutExpired:
            raise GitHubError("gh %s: timed out" % " ".join(args[:2]))

    def installed(self):
        return programs()["gh"] is not None

    def login(self):
        """The login of the ACTIVE account of `gh`, or None (not signed in, or its token is refused). `gh auth status` is not asked: it fails when
        any other account of a multi-account login has a problem."""
        r = self._gh(["api", "user", "--jq", ".login"])
        if r.returncode == 0 and r.stdout.strip():
            return r.stdout.strip()
        err = (r.stderr or "").strip()
        if "gh auth login" in err or "HTTP 401" in err:
            return None
        raise GitHubError("gh api user: %s" % (err[:300] or "failed"))

    def scopes(self):
        """The scopes of the token (a classic token); empty when GitHub names none (a fine-grained or app token)."""
        r = self._gh(["api", "-i", "user"])
        for line in r.stdout.splitlines():
            if line.lower().startswith("x-oauth-scopes:"):
                return {s.strip() for s in line.split(":", 1)[1].split(",") if s.strip()}
        return set()

    def repo_identity(self, cwd=None):
        """owner/name of the repository in cwd, or None."""
        try:
            r = self._run([programs()["gh"] or "gh", "repo", "view", "--json", "nameWithOwner", "--jq", ".nameWithOwner"], cwd=cwd, capture_output=True,
                          text=True, timeout=60)
        except (FileNotFoundError, subprocess.TimeoutExpired):
            return None
        return (r.stdout.strip() or None) if r.returncode == 0 else None

    def secrets(self, repo):
        """The names of the Actions secrets of repo (never their values). GitHubError when they cannot be listed (admin rights are needed)."""
        got = self.call("GET", "repos/%s/actions/secrets?per_page=100" % repo)
        if got is None:
            raise GitHubError("HTTP 404: no such repository, or no admin rights on it")
        return {s["name"] for s in got.get("secrets", [])}

    def set_secret(self, repo, name, value):
        """The secret `name` of repo, the value on the standard input of `gh secret set`: never in an argument, never printed (gh's own
        message and this class's errors do not hold it)."""
        r = self._gh(["secret", "set", name, "--repo", repo], stdin=value)
        if r.returncode != 0:
            raise GitHubError("gh secret set %s: %s" % (name, ((r.stderr or "").strip().splitlines() or ["failed"])[-1][:200]))

    def has_terminal(self):
        """gh can ask a person for a secret: standard input and output are a terminal. With the output redirected gh would not ask but read
        the value from standard input, where it shows while it is typed."""
        return sys.stdin.isatty() and sys.stdout.isatty() and sys.stderr.isatty()

    def set_secret_asking(self, repo, name):
        """`gh secret set NAME --repo repo` with this terminal: gh asks for the value itself (it is typed there, this class never sees it)."""
        try:
            r = self._run([programs()["gh"] or "gh", "secret", "set", name, "--repo", repo], timeout=900)
        except FileNotFoundError:
            raise GitHubError("the GitHub CLI `gh` is not installed")
        except subprocess.TimeoutExpired:
            raise GitHubError("gh secret set %s: no answer" % name)
        if r.returncode != 0:
            raise GitHubError("gh secret set %s stopped (exit %d)" % (name, r.returncode))

    def call(self, method, path, body=None):
        """The JSON of an API call, {} for an empty answer, None for a 404 of a GET (a 404 of a write is an error); GitHubError otherwise, with
        GitHub's errors[].message: gh prints only the status line ("Validation Failed (HTTP 422)") on stderr, the body with them on stdout."""
        args = ["api", "-X", method, path] + (["--input", "-"] if body is not None else [])
        r = self._gh(args, stdin=None if body is None else json.dumps(body))
        if r.returncode != 0:
            err = (r.stderr or r.stdout or "").strip()
            if method == "GET" and ("HTTP 404" in err or "Not Found" in err):
                return None
            raise GitHubError("%s %s: %s" % (method, path.split("?")[0], "; ".join([err[:300] or "failed"] + api_errors(r.stdout))))
        out = r.stdout.strip()
        try:
            return json.loads(out) if out else {}
        except ValueError:
            raise GitHubError("%s %s: the answer is not JSON" % (method, path.split("?")[0]))

    def fetch(self, url):
        """The bytes of a public https address (a release asset), without any credential."""
        if urllib.parse.urlsplit(url).scheme != "https":
            raise GitHubError("only https is downloaded: %s" % url)
        try:
            with urllib.request.urlopen(urllib.request.Request(url, headers={"User-Agent": "trx64mc-cli"}), timeout=120) as r:
                data = r.read(MAX_DOWNLOAD + 1)
        except (urllib.error.URLError, OSError) as e:
            raise GitHubError("download of %s failed: %s" % (url.split("?")[0], e))
        if len(data) > MAX_DOWNLOAD:
            raise GitHubError("%s is larger than %d MiB" % (url.rsplit("/", 1)[-1], MAX_DOWNLOAD >> 20))
        return data

    def checkout(self, repo, tested):
        """(folder, head) of a fresh read-only shallow clone of a public repository in a new temporary folder, which the caller removes: the
        files of the default branch at its head, tools/ as of the commit `tested`. Nothing of an earlier run (a planted module, a hook, a
        config) is reused."""
        d = tempfile.mkdtemp(prefix="trx64mc-registry-")
        try:
            _git(d, "clone", "--depth", "1", "--no-tags", "-q", CLONE_URL % repo, ".")
            head = _git(d, "rev-parse", "HEAD").strip()
            if head != tested:
                _git(d, "fetch", "--depth", "1", "--no-tags", "-q", "origin", tested)
                shutil.rmtree(os.path.join(d, "tools"), ignore_errors=True)
                _git(d, "checkout", "-q", tested, "--", "tools")
            return d, head
        except (RuntimeError, OSError, subprocess.TimeoutExpired) as e:
            shutil.rmtree(d, ignore_errors=True)
            raise GitHubError("registry checkout: %s" % e)


def api_errors(out):
    """The errors[].message of a GitHub error body (gh's stdout), [] when there are none."""
    try:
        d = json.loads(out or "")
    except ValueError:
        return []
    errs = d.get("errors") if isinstance(d, dict) else None
    if not isinstance(errs, list):
        return []
    return [str(m) for m in ((e.get("message") if isinstance(e, dict) else e) for e in errs) if m]


def _git(cwd, *args):
    """git without the hooks and the fsmonitor of the folder it runs in (the clone's own config can name neither)."""
    exe = programs()["git"]
    if not exe:
        raise RuntimeError("git is not installed")
    r = subprocess.run([exe, "-c", "core.hooksPath=/dev/null", "-c", "core.fsmonitor=false"] + list(args), cwd=cwd, capture_output=True, text=True,
                       timeout=300)
    if r.returncode:
        raise RuntimeError("git %s: %s" % (args[0], r.stderr.strip()[:200]))
    return r.stdout


class Releases:
    """The releases API of one repository in the shape publish_entry.fetch wants (release(tag), download(url, dest)); fetch_error is the exception
    class of a missing release (publish_entry.FetchError, or any class before the Registry's tools are loaded)."""

    def __init__(self, gh, repo, fetch_error=RuntimeError):
        self.gh, self.repo, self._err = gh, repo, fetch_error

    def release(self, tag):
        rel = self.gh.call("GET", "repos/%s/releases/tags/%s" % (self.repo, urllib.parse.quote(tag, safe="")))
        if rel is None:
            raise self._err("no published release %s in %s" % (tag, self.repo))
        return rel

    def lookup(self, owner, repo, tag):
        """releasecheck.lookup's shape: the release object or None."""
        return self.gh.call("GET", "repos/%s/%s/releases/tags/%s" % (owner, repo, urllib.parse.quote(tag, safe="")))

    def download(self, url, dest, limit=MAX_DOWNLOAD):
        data = self.gh.fetch(url)
        if len(data) > limit:
            raise self._err("%s is larger than %d MiB" % (url.rsplit("/", 1)[-1], limit >> 20))
        with open(dest, "wb") as f:
            f.write(data)
        return hashlib.sha256(data).hexdigest()


# ---------------------------------------------------------------- the Registry's tools

TOOL_MODULES = ("common", "entry", "sigverify", "mergepolicy", "mergepr", "checkpr", "corcheck", "corhooks", "download", "filerule", "hookscheck",
                "releasecheck", "urlrule", "sdktools", "publish_entry", "indexgen")


def _inside(module, folder):
    f = getattr(module, "__file__", None)
    return bool(f) and os.path.realpath(f).startswith(folder + os.sep)


@contextlib.contextmanager
def tools_of(checkout):
    """The Registry's tools of a checkout as a namespace of modules, for the duration of the block. They are plain top-level names (entry,
    common, ...): tools/ is on sys.path only while they import (every copy their own imports put there is taken out again), and when the block
    ends every module of that folder leaves sys.modules and the names hold what they held before, so no later import finds one of them. The
    modules stay in sys.modules inside the block: hookscheck imports corhooks when it is called."""
    tools = os.path.join(os.path.realpath(checkout), "tools")
    if not os.path.isfile(os.path.join(tools, "publish_entry.py")):
        raise RuntimeError("%s is not a checkout of the Registry (no tools/publish_entry.py)" % checkout)
    before = dict(sys.modules)
    for n in TOOL_MODULES:
        sys.modules.pop(n, None)
    try:
        sys.path.insert(0, tools)
        try:
            importlib.invalidate_caches()
            t = SimpleNamespace(**{n: importlib.import_module(n) for n in TOOL_MODULES})
        finally:
            sys.path[:] = [p for p in sys.path if os.path.realpath(p or ".") != tools]
        if getattr(t.common, "SIG_NAMESPACE", None) != NAMESPACE:
            raise RuntimeError("the Registry signs under the namespace %r, this CLI knows %r" % (getattr(t.common, "SIG_NAMESPACE", None), NAMESPACE))
        yield t
    finally:
        for n in [n for n, m in list(sys.modules.items()) if before.get(n) is not m and (n in TOOL_MODULES or _inside(m, tools))]:
            if n in before:
                sys.modules[n] = before[n]
            else:
                del sys.modules[n]
        for n in TOOL_MODULES:
            if n in before:
                sys.modules[n] = before[n]


@contextlib.contextmanager
def quiet():
    """The Registry's tools print progress on stdout; stdout is the report's (--json), so it goes to stderr."""
    with contextlib.redirect_stdout(sys.stderr):
        yield


@contextlib.contextmanager
def reader(tools, tarball):
    """The SDK of an explicit --reader for the duration: a local tarball/folder (the next candidate). None changes nothing."""
    old = os.environ.get("REGISTRY_SDK_TARBALL")
    if tarball:
        os.environ["REGISTRY_SDK_TARBALL"] = tarball
        for k in ("facts", "failed"):
            tools.sdktools._loaded.pop(k, None)
    try:
        yield
    finally:
        if tarball:
            if old is None:
                os.environ.pop("REGISTRY_SDK_TARBALL", None)
            else:
                os.environ["REGISTRY_SDK_TARBALL"] = old
            for k in ("facts", "failed"):
                tools.sdktools._loaded.pop(k, None)


NO_SDK = "trx64mc-cli publish runs no SDK code (T342.00 §9)"


@contextlib.contextmanager
def no_sdk(tools):
    """No SDK code on this machine for the duration: the Registry's corcheck.check does only its registry-code part (corhooks.read; the SDK's
    manifest check is the pull request check's), and sdktools refuses every other way in (ready, call)."""
    cc, st = tools.corcheck, tools.sdktools

    def check(blob, entry_id, version, part):
        try:
            return tools.corhooks.read(blob)
        except tools.corhooks.CorFormat as e:
            return {}, ["cor: %s" % e]

    old = cc.check
    cc.check = check
    st.forbid(NO_SDK)
    try:
        yield
    finally:
        cc.check = old
        st._loaded.pop("forbid", None)


# ---------------------------------------------------------------- keys (ssh-keygen; only public material is ever shown)

def default_key():
    return os.environ.get("TRX64MC_REGISTRY_KEY") or os.path.join(
        os.environ.get("XDG_CONFIG_HOME") or os.path.join(os.path.expanduser("~"), ".config"), "trx64mc", "registry_ed25519")


def _keygen(args, **kw):
    exe = programs()["ssh-keygen"]
    if not exe:
        raise InputError("ssh-keygen is not installed")
    return subprocess.run([exe] + args, capture_output=True, text=True, timeout=120, **kw)


def new_key(folder, login):
    """A fresh ed25519 key without passphrase in folder (a new one: nothing existing is touched); the path of the private key."""
    k = os.path.join(folder, "key")
    r = _keygen(["-q", "-t", "ed25519", "-N", "", "-C", "trx64-registry-" + login, "-f", k], stdin=subprocess.DEVNULL)
    if r.returncode != 0:
        raise InputError("ssh-keygen could not make a key: " + r.stderr.strip()[:200])
    return k


def public_key(keyfile):
    """The public key line of a key, derived from the private key by ssh-keygen -y; a .pub beside it must be the same key (its line, with its
    comment, is then the one shown)."""
    r = _keygen(["-y", "-f", keyfile])
    if r.returncode != 0:
        raise InputError("cannot read the public key of %s: %s" % (keyfile, r.stderr.strip()[:200]), path=keyfile)
    derived = r.stdout.strip()
    pub = keyfile + ".pub"
    if os.path.isfile(pub):
        with open(pub) as f:
            line = f.read().strip()
        if not same_key(line, derived):
            raise InputError("%s is not the public half of %s: move the wrong one away" % (pub, keyfile), path=pub)
        return line
    return derived


def fingerprint(pub):
    with tempfile.TemporaryDirectory(prefix="t342-") as d:
        p = os.path.join(d, "k.pub")
        with open(p, "w") as f:
            f.write(pub + "\n")
        r = _keygen(["-l", "-f", p])
    parts = r.stdout.split()
    if r.returncode != 0 or len(parts) < 2:
        raise InputError("not a public SSH key")
    return parts[1]


def same_key(a, b):
    return a.split()[:2] == b.split()[:2]


def sign_file(path, keyfile):
    """ssh-keygen -Y sign in the Registry's namespace: path.sig next to it (an old one is replaced; ssh-keygen would not)."""
    if os.path.exists(path + ".sig"):
        os.remove(path + ".sig")
    r = _keygen(["-Y", "sign", "-f", keyfile, "-n", NAMESPACE, path])
    if r.returncode != 0:
        raise InputError("signing failed: %s" % r.stderr.strip()[:200], path=keyfile)
    return path + ".sig"


def _place(src, dst, mode):
    """Copy src to a NEW dst: an existing file is never replaced (O_EXCL)."""
    os.makedirs(os.path.dirname(os.path.abspath(dst)), mode=0o700, exist_ok=True)
    fd = os.open(dst, os.O_WRONLY | os.O_CREAT | os.O_EXCL, mode)
    with os.fdopen(fd, "wb") as f, open(src, "rb") as s:
        f.write(s.read())


# ---------------------------------------------------------------- shared steps

def _asker(args):
    def ask(question):
        if args.yes:
            return True
        report.say(question + " [y/N] ")
        return sys.stdin.readline().strip().lower() in ("y", "yes", "j", "ja")
    return ask


def _prerequisites(r, gh, args):
    """gh, ssh-keygen, the login, the token's scopes, the repository identity. The login, or None (a failed check was added)."""
    programs()      # gh, git and ssh-keygen are found now, before any child process runs
    if not gh.installed():
        r.check("gh", FAILED, "the GitHub CLI `gh` is not installed (https://cli.github.com)")
        return None
    r.check("gh", OK, "the GitHub CLI is installed")
    if programs()["ssh-keygen"] is None:
        r.check("ssh-keygen", FAILED, "ssh-keygen is not installed: entries cannot be signed")
        return None
    r.check("ssh-keygen", OK, "ssh-keygen is installed")
    try:
        login = gh.login()
        if not login:
            r.check("gh-auth", FAILED, "`gh` is not signed in: run `gh auth login` (this CLI never asks for a token)")
            return None
        r.check("gh-auth", OK, "signed in to GitHub as %s" % login)
        scopes = gh.scopes()
        if scopes and not ({"public_repo", "repo"} & scopes):
            r.check("permissions", FAILED, "the token of `gh` has the scopes %s: public_repo (or repo) is needed to fork the Registry and open a pull request"
                    % ", ".join(sorted(scopes)))
            return None
        if scopes and "workflow" not in scopes:
            r.check("permissions", NOTICE, "the token has no `workflow` scope: GitHub may refuse to sync your fork of the Registry when it changed a workflow; "
                    "`gh auth refresh -s workflow` adds it")
        else:
            r.check("permissions", OK, "permission needed: public_repo (fork, branch, file, pull request) - %s" % (
                "granted" if scopes else "the token names no scopes (fine-grained or app token); a refusal is reported when it happens"))
        repo = args.project or gh.repo_identity(os.getcwd())
    except GitHubError as e:
        r.check("github", FAILED, str(e))
        return None
    if repo and repo.lower() in THE_EXAMPLE:
        r.check("repository", FAILED, "run this in your own repository, not in the example itself (%s)" % repo)
        return None
    r.check("repository", OK if repo else NOTICE, ("project repository %s" % repo) if repo else
            "no project repository here (registration is per account; publish needs --project)")
    r.data["login"], r.data["project"] = login, repo
    return login


def _checkout(r, gh, args, stack):
    """The Registry's tools (a fresh clone: its default branch's data, tools/ at REGISTRY_TESTED; or the --registry-checkout), loaded until the
    command ends; None when the Registry cannot be reached (a failed check names why)."""
    if args.registry_checkout:
        if not os.path.isfile(os.path.join(args.registry_checkout, "tools", "publish_entry.py")):
            raise InputError("%s is not a checkout of the Registry (no tools/publish_entry.py)" % args.registry_checkout, path=args.registry_checkout)
        path, head = args.registry_checkout, None
    else:
        try:
            path, head = gh.checkout(args.registry, REGISTRY_TESTED)
        except GitHubError as e:
            r.check("registry-unreachable", FAILED, "the Registry cannot be reached (%s); nothing was changed, run the same command again later" % e)
            return None
        stack.callback(shutil.rmtree, path, True)
    t = stack.enter_context(tools_of(path))
    if head is None:
        r.check("registry", OK, "Registry %s: the tools and data of the local checkout %s" % (args.registry, path))
    elif head == REGISTRY_TESTED:
        r.check("registry", OK, "Registry %s at %s (the commit this CLI was tested with)" % (args.registry, head[:12]))
    else:
        r.check("registry", NOTICE, "the default branch of %s is at %s, past the commit %s this CLI was tested with: its data (maintainers, core ids, "
                "entries) are read at the head, its tools run as of the tested commit; a newer trx64mc-cli knows the newer tools, "
                "--registry-checkout runs the tools of a checkout you choose" % (args.registry, head[:12], REGISTRY_TESTED[:12]))
    r.data["registry"] = {"repository": args.registry, "revision": head or "local", "tools": REGISTRY_TESTED if head else "local"}
    return SimpleNamespace(path=path, revision=head or "local", tools=t)


def _fork_of(gh, reg, login):
    """(name, exists, problem) of login's fork of the Registry: problem names why a repository of that name cannot be used (it is no fork of the
    Registry), else None."""
    fork = "%s/%s" % (login, reg.split("/")[1])
    cur = gh.call("GET", "repos/%s" % fork)
    if cur and not (cur.get("fork") and str((cur.get("parent") or {}).get("full_name", "")).lower() == reg.lower()):
        return fork, True, ("%s exists and is not a fork of %s (its parent: %s): rename or remove it, then run again; nothing was changed" % (
            fork, reg, (cur.get("parent") or {}).get("full_name") or "none"))
    return fork, bool(cur), None


def _wait_for_fork(gh, reg, fork, base):
    """A new fork appears asynchronously: wait until its default branch is there (as CoreExample registry_register.fork_ready)."""
    for _ in range(FORK_TRIES):
        if gh.call("GET", "repos/%s/git/ref/heads/%s" % (fork, base)):
            return
        time.sleep(FORK_WAIT)
    raise GitHubError("the fork %s of %s did not appear within %d s" % (fork, reg, FORK_TRIES * FORK_WAIT))


SETTINGS_STATES, SETTINGS_LISTED = ("maintained", "experimental", "orphaned"), ("hidden", "test", "stable")


def project_settings(folder):
    """What the entries say, from trx64.toml in folder as CoreExample's pipeline reads it (job registry_config): [registry] maintainer, state and
    listed, [fork] cores (the ids state and listed apply to), [releases] repository (empty: the project's own releases). None without a trx64.toml."""
    path = os.path.join(folder, "trx64.toml")
    if not os.path.isfile(path):
        return None
    d = tomlio.load(path)
    reg, rel, fork = d.get("registry", {}), d.get("releases", {}), d.get("fork", {})
    out = {"maintainer": reg.get("maintainer", ""), "state": reg.get("state", "experimental"), "listed": reg.get("listed", "stable"),
           "release_repository": rel.get("repository", ""), "cores": fork.get("cores", [])}
    for k, field in (("maintainer", "registry.maintainer"), ("state", "registry.state"), ("listed", "registry.listed"),
                     ("release_repository", "releases.repository")):
        if not isinstance(out[k], str):
            raise InputError("trx64.toml %s must be text" % field, field=field, path=path)
    if not (isinstance(out["cores"], list) and all(isinstance(c, str) for c in out["cores"])):
        raise InputError("trx64.toml fork.cores must be a list of core ids", field="fork.cores", path=path)
    if out["state"] not in SETTINGS_STATES:
        raise InputError("trx64.toml registry.state is none of %s" % ", ".join(SETTINGS_STATES), field="registry.state", path=path)
    if out["listed"] not in SETTINGS_LISTED:
        raise InputError("trx64.toml registry.listed is none of %s" % ", ".join(SETTINGS_LISTED), field="registry.listed", path=path)
    return out


def _current_entries(ck):
    """{id: dict} of the entries on the Registry's default branch (the checkout's cores/)."""
    out, cdir = {}, os.path.join(ck.path, "cores")
    for n in sorted(os.listdir(cdir)) if os.path.isdir(cdir) else []:
        if n.endswith(".toml"):
            d, _ = ck.tools.entry.parse(_read(os.path.join(cdir, n)).decode("utf-8", "replace"), n)
            if isinstance(d, dict):
                out[n[:-len(".toml")]] = d
    return out


def _command(name, body):
    """A command over the Registry: the report. A failure of GitHub, of the Registry's code or of an import of it ends the command as a failed
    check that names what broke, never as a traceback; bad input stays an InputError (exit 2). The clone and the loaded tools end with it."""
    def run(args, gh=None, ask=None):
        r = report.Report(name)
        with contextlib.ExitStack() as stack:
            try:
                body(r, args, gh or GitHub(), ask or _asker(args), stack)
            except InputError:
                raise
            except GitHubError as e:
                r.check("github", FAILED, "GitHub did not answer as expected (%s); the command stopped here, run it again to continue" % e)
            except (Exception, SystemExit) as e:
                r.check("registry-failed", FAILED, "the Registry's tools failed (%s: %s); the command stopped here" % (type(e).__name__, str(e)[:300]))
        return r
    return run


def _read(path):
    with open(path, "rb") as f:
        return f.read()


def _b64(b):
    return base64.b64encode(b).decode()


# ---------------------------------------------------------------- register

REGISTER_EXPLAIN = (
    "What this does: it adds your GitHub login and the PUBLIC half of a signing key to maintainers.toml of %s by a pull request from your fork. "
    "The Registry's team approves that file; until then your releases are submitted but wait for review. "
    "Credentials: the CLI uses the login of `gh` and stores nothing; the private key stays in its file (mode 600) and is never sent to the Registry. "
    "Revoke: ask the team to remove your table from maintainers.toml and delete the key file; a lost key is replaced by `register --replace-key`. "
    "Retry: running the same command again keeps the open pull request. "
    "Publishing by tag from a repository (optional): `trx64mc-cli setup-publish` puts the private key into a secret of that repository; this command does not.")


def _find_key(text, login):
    """The key of a maintainer's table ("" when it has none), or None. Case does not count in a login (mirror of registry_register.find)."""
    lines = text.splitlines(keepends=True)
    start = None
    for n, ln in enumerate(lines + ["[end]\n"]):
        if re.match(r"^\s*\[", ln):
            if start is not None:
                block = "".join(lines[start:n])
                m = re.search(r'(?m)^login\s*=\s*"([^"]*)"', block)
                if m and m.group(1).lower() == login.lower():
                    k = re.search(r'(?m)^key\s*=\s*"([^"]*)"', block)
                    return k.group(1) if k else ""
            start = n if re.match(r"^\s*\[\[maintainer\]\]\s*(#.*)?$", ln) else None
    return None


def _with_maintainer(text, login, key, replace):
    """(new text, "added" | "updated" | "unchanged") (mirror of registry_register.register: a new [[maintainer]] table at the end, or only the key line
    replaced - and only with --replace-key)."""
    have = _find_key(text, login)
    if have is None:
        if text and not text.endswith("\n"):
            text += "\n"
        return text + ("\n" if text.strip() else "") + '[[maintainer]]\nlogin = "%s"\nkey = "%s"\n' % (login, key.strip()), "added"
    if same_key(have, key):
        return text, "unchanged"
    if not replace:
        raise InputError("%s is in maintainers.toml with another key; --replace-key asks to replace it" % login, field="key")
    lines = text.splitlines(keepends=True)
    n = next(i for i, ln in enumerate(lines) if re.match(r'^\s*login\s*=\s*"%s"' % re.escape(login), ln, re.I))
    for i in range(n, len(lines)):
        if i > n and re.match(r"^\s*\[", lines[i]):
            break
        if re.match(r"^key\s*=", lines[i]):
            lines[i] = 'key = "%s"\n' % key.strip()
            break
    return "".join(lines), "updated"


def registration_state(tools, text, login, pub, gh, reg):
    """("approved" | "key-differs" | "pending" | "pending-key-differs" | "none", url of the open pull request or None, the key of that pull request
    or None), by the Registry's own parser of maintainers.toml; a pending request is compared by the key its branch holds."""
    maint, _ = tools.mergepolicy.parse_maintainers(text)
    me = maint.get(login.lower())
    if me is not None and same_key(me["key"], pub):
        return "approved", None, None
    branch = "register-" + login
    prs = gh.call("GET", "repos/%s/pulls?state=open&head=%s:%s" % (reg, login, branch)) or []
    if not prs:
        return ("none" if me is None else "key-differs"), None, None
    cur = gh.call("GET", "repos/%s/%s/contents/maintainers.toml?ref=%s" % (login, reg.split("/")[1], branch))
    have = _find_key(base64.b64decode(cur["content"]).decode("utf-8"), login) if cur else None
    if have and same_key(have, pub):
        return "pending", prs[0].get("html_url"), have      # also a replacement (--replace-key) that waits: the registered key is still the old one
    if me is not None:
        return "key-differs", None, None
    return "pending-key-differs", prs[0].get("html_url"), have


def _register(r, args, gh, ask, stack, setup=False):
    """register; setup=True is `setup-publish` calling it: it stops where the setup decides (another registered key) and gives no hint for `register`."""
    login = _prerequisites(r, gh, args)
    if not login:
        return
    ck = _checkout(r, gh, args, stack)
    if not ck:
        return
    T, reg = ck.tools, args.registry
    keyfile = args.key or default_key()
    td = stack.enter_context(tempfile.TemporaryDirectory(prefix="t342-key-"))
    fresh = not os.path.isfile(keyfile)
    if fresh and os.path.exists(keyfile + ".pub"):
        raise InputError("%s.pub exists without its private key; move it away or give --key" % keyfile, path=keyfile)
    src = new_key(td, login) if fresh else keyfile
    pub = public_key(src)
    fp = fingerprint(pub)
    if not fresh:
        r.check("key", OK, "the existing key %s is reused (never overwritten), fingerprint %s" % (keyfile, fp))
    elif args.dry_run:
        r.check("key", OK, "no key at %s: registering makes a new one there; %s is the fingerprint of a key made for this preview only, the key "
                "made when you register has its own" % (keyfile, fp))
    elif setup:
        r.check("key", OK, "no key at %s yet: one is made there when the registration is submitted, fingerprint %s" % (keyfile, fp))
    else:
        r.check("key", OK, "a new key is made at %s, fingerprint %s" % (keyfile, fp))
    r.data["key"] = {"path": keyfile, "new": fresh, "preview": fresh and args.dry_run, "fingerprint": fp, "public": pub}
    text = _read(os.path.join(ck.path, "maintainers.toml")).decode("utf-8")
    try:
        state, url, pr_key = registration_state(T, text, login, pub, gh, reg)
    except GitHubError as e:
        r.check("registry-unreachable", FAILED, "the Registry or GitHub did not answer (%s); nothing was changed" % e)
        return
    r.data["registration"] = state
    if state == "approved":
        r.check("registration", OK, "%s is in maintainers.toml with this key: approved" % login)
        return
    if state == "pending":
        r.check("registration", NOTICE, "the registration of %s is submitted and waits for the team: %s" % (login, url))
        r.data["pull_request"] = url
        return
    if state == "pending-key-differs" and not args.replace_key:
        r.check("registration", NOTICE, "the open registration %s holds another key (%s) than %s (%s): --replace-key puts this key into that "
                "pull request" % (url, fingerprint(pr_key) if pr_key else "none", keyfile, fp))
        r.data["pull_request"] = url
        if not setup:
            r.step("run `trx64mc-cli register --replace-key` to submit this key instead")
        return
    if setup and state == "key-differs" and not args.replace_key:
        return
    new, action = _with_maintainer(text, login, pub, args.replace_key)
    again, errs = T.mergepolicy.parse_maintainers(new)
    if errs or login.lower() not in again or not same_key(again[login.lower()]["key"], pub):
        raise InputError("the generated maintainers.toml does not pass the Registry's own parser: %s" % "; ".join(errs))
    branch = "register-" + login
    fork, fork_exists, problem = _fork_of(gh, reg, login)
    if problem:
        r.check("fork", FAILED, problem)
        return
    branch_exists = fork_exists and gh.call("GET", "repos/%s/git/ref/heads/%s" % (fork, branch))
    plan = [("POST", "repos/%s/forks" % reg, "fork %s to %s" % (reg, fork))] if not fork_exists else []
    plan.append(("POST", "repos/%s/merge-upstream" % fork, "bring the default branch of %s up to %s (a refusal is tolerated)" % (fork, reg)))
    plan.append(("PATCH", "repos/%s/git/refs/heads/%s" % (fork, branch), "reset the branch %s to the Registry's head (forced: what it held is "
                 "replaced)" % branch) if branch_exists else ("POST", "repos/%s/git/refs" % fork, "make the branch %s at the Registry's head" % branch))
    plan.append(("PUT", "repos/%s/contents/maintainers.toml" % fork, "branch %s: %s the table of %s with the key %s" % (branch, action, login, fp)))
    if not url:
        plan.append(("POST", "repos/%s/pulls" % reg, "open the pull request \"Register %s\" (the team approves it)" % login))
    plan = [{"method": m, "path": p, "what": w} for m, p, w in plan]
    r.data["plan"] = plan
    r.check("destination", OK, "destination %s, branch %s of %s; remote writes: %s%s" % (reg, branch, fork, "; ".join(p["what"] for p in plan),
            ("; the open pull request %s is kept and shows the new branch" % url) if url else ""))
    report.say(REGISTER_EXPLAIN % reg)
    if args.dry_run:
        r.check("dry-run", NOTICE, "--dry-run: nothing was sent and no key was kept; run again without it to register")
        r.data["state"] = "dry-run"
        return
    if not ask("Register %s with key %s at %s?" % (login, fp, reg)):
        r.check("cancelled", NOTICE, "cancelled: nothing was changed")
        r.data["state"] = "cancelled"
        return
    if fresh:
        _place(src, keyfile, 0o600)
        _place(src + ".pub", keyfile + ".pub", 0o644)
    try:
        url = _submit_registration(gh, reg, login, pub, args.replace_key, fp, fork_exists)
    except GitHubError as e:
        r.check("registration", FAILED, "the registration failed (%s); run the same command again, it continues where it stopped" % e)
        return
    r.check("registration", OK, "registration submitted: %s" % url)
    r.data.update({"state": "submitted", "registration": "pending", "pull_request": url})
    r.step("wait for the team to approve %s; then run `trx64mc-cli register` again to see it approved" % url)


register_cmd = _command("register", _register)


def _submit_registration(gh, reg, login, pub, replace, fp, fork_exists):
    """The writes (mirror of registry_register.run): the fork (waited for), its branch at the Registry's head, maintainers.toml, the pull request."""
    base = gh.call("GET", "repos/%s" % reg)["default_branch"]
    fork, branch = "%s/%s" % (login, reg.split("/")[1]), "register-" + login
    if not fork_exists:
        gh.call("POST", "repos/%s/forks" % reg, {"default_branch_only": True})
        _wait_for_fork(gh, reg, fork, base)
    try:
        gh.call("POST", "repos/%s/merge-upstream" % fork, {"branch": base})
    except GitHubError:
        pass    # a missing `workflow` scope or a diverged fork (as publish_entry.pull_request): the branch below starts at the Registry's head anyway
    head = gh.call("GET", "repos/%s/git/ref/heads/%s" % (reg, base))["object"]["sha"]
    old = (gh.call("GET", "repos/%s/pulls?state=open&head=%s:%s" % (reg, login, branch)) or [None])[0]
    if gh.call("GET", "repos/%s/git/ref/heads/%s" % (fork, branch)):
        gh.call("PATCH", "repos/%s/git/refs/heads/%s" % (fork, branch), {"sha": head, "force": True})
    else:
        gh.call("POST", "repos/%s/git/refs" % fork, {"ref": "refs/heads/" + branch, "sha": head})
    cur = gh.call("GET", "repos/%s/contents/maintainers.toml?ref=%s" % (fork, branch))
    new, action = _with_maintainer(base64.b64decode(cur["content"]).decode("utf-8"), login, pub, replace)
    put = {"message": "maintainers.toml: %s %s" % (action, login), "branch": branch, "content": _b64(new.encode())}
    if cur.get("sha"):
        put["sha"] = cur["sha"]
    gh.call("PUT", "repos/%s/contents/maintainers.toml" % fork, put)
    if old:
        return old["html_url"]
    body = ("Registration of `%s` as a maintainer, opened by `trx64mc-cli register`.\n\n- key fingerprint: `%s`\n- public key: `%s`\n\n"
            "`maintainers.toml` is a code-owned file: this pull request waits for the Registry's team. After its merge the signed entries of this "
            "account merge by themselves for every core id that is free or this account's.\n" % (login, fp, pub))
    pr = gh.call("POST", "repos/%s/pulls" % reg, {"title": "Register %s" % login, "head": "%s:%s" % (login, branch), "base": base, "body": body})
    return pr["html_url"]


# ---------------------------------------------------------------- publish

def _entries(r, ck, rel_api, args, person, project, repo, settings):
    """The entries of the release's files by the Registry's own publish_entry and checks, or None. Invalid bytes and an unavailable reader are told
    apart. State, listed and maintainer: trx64.toml as the pipeline passes them to publish_entry (Cfg maintained and listed), else the entry on the
    Registry's default branch."""
    P, T = ck.tools.publish_entry, ck.tools
    hosts, _ = T.hookscheck.free_hosts(_read(os.path.join(ck.path, "free-sources.toml")).decode("utf-8"))
    work = tempfile.mkdtemp(prefix="t342-rel-")
    try:
        with quiet(), (reader(T, args.reader) if args.reader else no_sdk(T)):
            if settings:
                cores = settings["cores"]
                cfg = P.Cfg(args.release, repo, project, person, registry=args.registry,
                            maintained=" ".join(cores) if settings["state"] == "maintained" else "",
                            listed=" ".join("%s=%s" % (c, settings["listed"]) for c in cores) if settings["listed"] != "stable" else "")
            else:
                cfg = P.Cfg(args.release, repo, project, person, registry=args.registry)
            names = P.fetch(args.release, work, rel_api)
            entries = P.derive(cfg, args.release, work, names, hosts, say=report.say)
            if not settings:
                current = _current_entries(ck)
                for e in entries:
                    cur = current.get(e["id"]) or {}
                    e["state"] = cur.get("state") or e["state"]
                    e["listed"] = cur.get("listed") or e["listed"]
                    e["maintainer"] = cur.get("maintainer") or e["maintainer"]
            if not entries:
                P.die("no .cor of %s qualifies" % args.release)
            P.checked(entries)
            sdk = T.sdktools.facts() if args.reader else None
    except T.sdktools.SdkError as e:
        r.check("reader-unavailable", FAILED, "the SDK reader of the .cor check is not available (%s); this says nothing about your file: "
                "retry later or name another with --reader" % e)
        return None
    except GitHubError as e:
        r.check("release", FAILED, "the release cannot be read: %s" % e)
        return None
    except SystemExit as e:
        msg = str(e).replace("publish_entry: ", "", 1)
        r.check("artifact-invalid" if ("registry's .cor check" in msg or "not a core file" in msg) else "release-invalid", FAILED, msg)
        return None
    finally:
        shutil.rmtree(work, ignore_errors=True)
    if args.reader:
        r.data["reader"] = sdk.get("release")
        r.check("reader", OK, "the .cor check ran on the SDK reader %s (%s)" % (sdk.get("release"), sdk.get("repository")))
    else:
        r.data["reader"] = None
        r.check("reader", NOTICE, "no SDK code ran on this machine; the Registry's pull request check runs the .cor check with the newest SDK "
                "reader; `package` checked the file with the project's pinned SDK")
    for e in entries:
        v = args.release[1:] if args.release[:1] in ("v", "V") else args.release
        r.check("identity", OK if v == e["version"] else NOTICE,
                "%s %s: url %s, size %d, sha256 %s, taken from the downloaded file%s" % (
                    e["id"], e["version"], e["url"], e["size"], e["sha256"], "" if v == e["version"] else " (the tag %s differs from the version)" % args.release))
    r.data["entries"] = [{k: e[k] for k in ("id", "name", "part", "version", "url", "size", "sha256", "state", "listed", "maintainer", "repository")}
                         for e in entries]
    return entries


def _release_repository(ck, settings, project):
    """(owner/name that holds the releases, where that was read): trx64.toml [releases] repository; else the release url of the project's entry on
    the Registry's default branch; else the project."""
    if settings is not None:
        return (settings["release_repository"] or project), "trx64.toml"
    for d in _current_entries(ck).values():
        if str(d.get("repository", "")).lower() != project.lower():
            continue
        for part in ck.tools.entry.parts_of(d):
            rel = ck.tools.urlrule.release_of(d[part].get("url"))
            if rel:
                return "%s/%s" % rel[:2], "the Registry's entry of %s" % d.get("id")
    return project, "the project"


def _listed_state(gh, ck, reg, base, entries):
    """(verdict, entry): "same" (every entry listed with these digests), "conflict" (an entry's version is listed with another digest: review;
    entry = the first such one, wherever it stands in the batch), or None (some entry not listed, or listed at another version)."""
    missing, conflict = False, None
    for e in entries:
        cur = gh.call("GET", "repos/%s/contents/cores/%s.toml?ref=%s" % (reg, e["id"], base))
        if not cur:
            missing = True
            continue
        d, _ = ck.tools.entry.parse(base64.b64decode(cur["content"]).decode("utf-8"), e["id"])
        part = (d or {}).get(e["part"])
        if not part or part.get("version") != e["version"]:
            missing = True
        elif part.get("sha256") != e["sha256"] and conflict is None:
            conflict = e
    if conflict:
        return "conflict", conflict
    return ("same" if entries and not missing else None), None


def _indexed(gh, reg, entries):
    try:
        rel = gh.call("GET", "repos/%s/releases/tags/index" % reg) or {}
        for e in entries:
            asset = next((a for a in rel.get("assets", []) if a["name"] == "index-%s.json" % e["part"]), None)
            if not asset:
                return False
            rows = json.loads(gh.fetch(asset["browser_download_url"]))["entries"]
            if not any(x["id"] == e["id"] and x["version"] == e["version"] and x["sha256"] == e["sha256"] for x in rows):
                return False
        return True
    except (GitHubError, ValueError, KeyError):
        return False


def _pr_state(gh, reg, pr):
    """(state, detail) of a submitted pull request: merged; rejected (closed unmerged, or a failed check); submitted (checks still running);
    waiting (checks green and no merge job: the team's review)."""
    cur = gh.call("GET", "repos/%s/pulls/%d" % (reg, pr["number"])) or pr
    if cur.get("merged"):
        return "merged", "merged"
    if cur.get("state") == "closed":
        return "rejected", "closed without a merge"
    runs = (gh.call("GET", "repos/%s/commits/%s/check-runs" % (reg, cur["head"]["sha"])) or {}).get("check_runs", [])
    bad = [c["name"] for c in runs if c.get("conclusion") in ("failure", "cancelled", "timed_out")]
    if bad:
        return "rejected", "failed checks: %s" % ", ".join(bad)
    if not runs or any(c.get("status") != "completed" for c in runs):
        return "submitted", "checks are running"
    return "waiting", "checks are green; the team's review is needed"


def _held_ids(gh, reg, pr):
    """The core ids whose entry files a pull request changes."""
    files = gh.call("GET", "repos/%s/pulls/%d/files?per_page=100" % (reg, pr["number"])) or []
    return {m.group(1) for f in files for m in [re.fullmatch(r"cores/([^/]+)\.toml(?:\.sig)?", str(f.get("filename", "")))] if m}


def _prediction(gh, ck, rel_api, files_data, me, base_branch, offline=True):
    """What the Registry's own check and merge decision say about the new files: its checkpr and mergepr on a copy of its checkout that holds them.
    offline (the CLI): no download, no release lookup and no .cor check (checkpr skips them offline, so no SDK code runs; the Registry's pull
    request check does them with the newest reader) - what it covers is the URL rule, the entry schema and the merge decision. {"checks": [errors], "merge": bool, "reasons": [...]}"""
    T = ck.tools

    def fetch(url):
        try:
            return gh.fetch(url)
        except GitHubError as e:
            raise T.common.RegError(str(e))

    def lookup(owner, repo, tag):
        try:
            return rel_api.lookup(owner, repo, tag)
        except GitHubError as e:
            raise T.common.RegError(str(e))

    with no_sdk(T), tempfile.TemporaryDirectory(prefix="t342-head-") as head:
        shutil.copytree(ck.path, head, dirs_exist_ok=True, ignore=shutil.ignore_patterns(".git", ".sdk", "tests", "__pycache__"))
        files = []
        for rel, data in sorted(files_data.items()):
            p = os.path.join(head, rel)
            files.append((rel, "modified" if os.path.exists(p) else "added"))
            os.makedirs(os.path.dirname(p), exist_ok=True)
            with open(p, "wb") as f:
                f.write(data)
        with quiet():
            errs = T.checkpr.check(head, ck.path, files, fetch=fetch, offline=offline, release=lookup)
            merge, why = T.mergepr.decide(head, ck.path, files, me, base_branch, base_branch, checks_green=not errs)
    return {"checks": errs, "merge": merge, "reasons": why}


def _publish(r, args, gh, ask, stack):
    login = _prerequisites(r, gh, args)
    if not login:
        return
    project = args.project or r.data.get("project")
    if not project:
        raise InputError("no project repository: give --project owner/name", field="project")
    settings = project_settings(os.getcwd())
    ck = _checkout(r, gh, args, stack)
    if ck is None:
        # the Registry is down: the release is a fact of its own repository and is never touched
        repo = (settings or {}).get("release_repository") or project
        try:
            rel = Releases(gh, repo).release(args.release)
            if not (rel.get("draft") or rel.get("prerelease")):
                r.data["state"] = "published"
                r.check("release", OK, "release %s of %s is published and untouched" % (args.release, repo))
        except (RuntimeError, GitHubError) as e:
            r.check("release", FAILED, str(e))
        r.step("run the same command again when the Registry answers")
        return
    P = ck.tools.publish_entry
    repo, where = _release_repository(ck, settings, project)
    rel_api = Releases(gh, repo, P.FetchError)
    try:
        rel = rel_api.release(args.release)
    except (P.FetchError, GitHubError) as e:
        r.check("release", FAILED, str(e))
        return
    if rel.get("draft") or rel.get("prerelease"):
        r.check("release", FAILED, "%s is a draft or pre-release; the Registry takes published full releases only" % args.release)
        return
    if "SHA256SUMS" not in {a["name"] for a in rel.get("assets", [])}:
        r.check("release", FAILED, "%s has no SHA256SUMS asset" % args.release)
        return
    r.check("release", OK, "release %s of %s (from %s) is published (full release, SHA256SUMS present); it is never written to" % (args.release, repo, where))
    r.data["state"] = "published"
    me = login
    maint, _ = ck.tools.mergepolicy.parse_maintainers(_read(os.path.join(ck.path, "maintainers.toml")).decode("utf-8"))
    row = maint.get(me.lower())
    person = (settings or {}).get("maintainer") or (row["person"] if row else me)
    r.check("settings", OK, "state, listed and maintainer: %s" % ("trx64.toml [registry]" if settings else
            "no trx64.toml here, so the entry on the Registry's default branch (a new id: experimental, stable, you)"))
    r.check("maintainer", OK if row else NOTICE, "%s submits as maintainer %s%s" % (me, person, "" if row else
            " (not in maintainers.toml: the pull request waits for the team; `register` asks to be trusted)"))
    try:
        entries = _entries(r, ck, rel_api, args, person, project, repo, settings)
        if not entries:
            return
        reg = args.registry
        ids = sorted({e["id"] for e in entries})
        version = entries[0]["version"]
        r.data["identity"] = [{"release_repository": repo, "tag": args.release, "id": e["id"], "version": e["version"], "sha256": e["sha256"]} for e in entries]
        base = gh.call("GET", "repos/%s" % reg)["default_branch"]
        # where does this release identity stand at the Registry?
        listed, bad = _listed_state(gh, ck, reg, base, entries)
        if listed == "conflict":
            r.check("digest-conflict", FAILED, "the Registry lists %s (%s) %s with a different sha256: a different artifact for the same version needs the team's review; "
                    "nothing was signed or sent" % (bad["id"], bad["part"], bad["version"]))
            return
        if listed == "same":
            idx = _indexed(gh, reg, entries)
            r.data["state"] = "indexed" if idx else "merged"
            r.check("listed", OK, "already listed: %s %s is in the Registry%s" % (", ".join(ids), version, " and in its index" if idx else " (not in the index yet)"))
            return
        branch = re.sub(r"[^A-Za-z0-9._-]", "-", "entry-%s-cores-1" % P.label_of([args.release]))
        fork, fork_exists, problem = _fork_of(gh, reg, me)
        if problem:
            r.check("fork", FAILED, problem)
            return
        text = {c: P.toml(entries, c) for c in ids}
        prs = gh.call("GET", "repos/%s/pulls?state=all&head=%s:%s" % (reg, me, branch)) or []
        open_pr = next((p for p in prs if p.get("state") == "open"), None)
        if open_pr:
            # the branch is named by the tag alone: another repository's release with the same tag uses it too
            other = sorted(_held_ids(gh, reg, open_pr) - set(ids))
            if other:
                r.check("branch-in-use", FAILED, "your open pull request %s (branch %s) holds the entries of %s, which the release %s of %s does not "
                        "make: it was opened for another release with the same tag, and submitting this one would rewrite it. Run again when it is "
                        "merged or closed; nothing was sent" % (open_pr["html_url"], branch, ", ".join(other), args.release, repo))
                r.data["pull_request"] = open_pr["html_url"]
                return
            same = True
            for c in ids:
                cur = gh.call("GET", "repos/%s/contents/cores/%s.toml?ref=%s" % (fork, c, branch))
                have = base64.b64decode(cur["content"]).decode("utf-8") if cur else None
                if have != text[c]:
                    same = False
                    d = ck.tools.entry.parse(have, c)[0] if have else None
                    for e in (x for x in entries if x["id"] == c):
                        old = (d or {}).get(e["part"]) or {}
                        if old.get("version") == e["version"] and old.get("sha256") != e["sha256"]:
                            r.check("digest-conflict", FAILED, "the open pull request %s holds %s (%s) %s with another sha256 than this release: it needs review; "
                                    "nothing was re-signed" % (open_pr["html_url"], c, e["part"], e["version"]))
                            r.data["pull_request"] = open_pr["html_url"]
                            return
            if same:
                st, detail = _pr_state(gh, reg, open_pr)
                r.data.update({"state": st, "pull_request": open_pr["html_url"]})
                r.check("submission", FAILED if st == "rejected" else OK,
                        "the matching pull request %s is reused, nothing is sent again: %s (%s)" % (open_pr["html_url"], st, detail))
                if st == "merged" and _indexed(gh, reg, entries):
                    r.data["state"] = "indexed"
                return
        if prs and prs[0].get("state") == "closed":
            st, detail = _pr_state(gh, reg, prs[0])
            r.check("earlier-submission", NOTICE, "an earlier pull request of this release (%s) is %s (%s); a new one is opened if you go on" % (
                prs[0].get("html_url"), st, detail))
        # sign (locally), predict with the Registry's own checks, announce
        td = stack.enter_context(tempfile.TemporaryDirectory(prefix="t342-sign-"))
        keyfile = args.key or default_key()
        signed = os.path.isfile(keyfile)
        files, files_data = [], {}
        for c in ids:
            p = os.path.join(td, c + ".toml")
            with open(p, "w") as f:
                f.write(text[c])
            files.append(("cores/%s.toml" % c, p))
            files_data["cores/%s.toml" % c] = text[c].encode()
            if signed:
                s = sign_file(p, keyfile)
                files.append(("cores/%s.toml.sig" % c, s))
                files_data["cores/%s.toml.sig" % c] = _read(s)
        if signed:
            r.check("signature", OK, "the exact entry is signed with %s (fingerprint %s, namespace %s)" % (keyfile, fingerprint(public_key(keyfile)), NAMESPACE))
        else:
            r.check("signature", NOTICE, "no key at %s: the entry goes unsigned and waits for the team (`register` makes a key)" % keyfile)
        pred = _prediction(gh, ck, rel_api, files_data, me, base)
        r.data["prediction"] = pred
        if pred["checks"]:
            r.check("registry-checks", FAILED, "the Registry's checks would refuse this: " + "; ".join(pred["checks"]))
            r.data["state"] = "rejected"
            return
        r.check("merge-prediction", OK if pred["merge"] else NOTICE,
                "the Registry would merge it by itself" if pred["merge"] else "the Registry would leave it for the team's review: " + "; ".join(pred["reasons"]))
        branch_exists = fork_exists and gh.call("GET", "repos/%s/git/ref/heads/%s" % (fork, branch))
        plan = [("POST", "repos/%s/forks" % reg, "fork %s to %s" % (reg, fork))] if not fork_exists else []
        plan.append(("POST", "repos/%s/merge-upstream" % fork, "bring the default branch of %s up to %s" % (fork, reg)))
        plan.append(("PATCH", "repos/%s/git/refs/heads/%s" % (fork, branch), "reset the branch %s to the Registry's head (forced: what it held is "
                     "replaced)" % branch) if branch_exists else ("POST", "repos/%s/git/refs" % fork, "make the branch %s at the Registry's head" % branch))
        plan.append(("PUT", "repos/%s/contents/cores/<id>.toml" % fork, "the entry%s of %s" % (" and its signature" if signed else "", ", ".join(ids))))
        if open_pr:
            plan.append(("PATCH", "repos/%s/pulls/%d" % (reg, open_pr["number"]), "replace the title and text of the open pull request %s" % open_pr["html_url"]))
        else:
            plan.append(("POST", "repos/%s/pulls" % reg, "open the pull request for %s %s" % (", ".join(ids), version)))
        plan = [{"method": m, "path": p, "what": w} for m, p, w in plan]
        r.data.update({"plan": plan, "entry_text": text})
        r.check("destination", OK, "destination %s; remote writes: %s" % (reg, "; ".join(p["what"] for p in plan)))
        if args.dry_run:
            r.check("dry-run", NOTICE, "--dry-run: nothing was sent; the release stays published")
            return
        if not ask("Submit %s %s to %s?" % (", ".join(ids), version, reg)):
            r.check("cancelled", NOTICE, "cancelled: nothing was sent")
            return
        title = "%s %s (%s)" % (", ".join(ids), version, args.release)
        body = "Entries of %s from the release `%s` of %s: %s. %s, submitted by `trx64mc-cli publish`." % (
            ", ".join("`%s`" % c for c in ids), args.release, repo,
            ", ".join("%s %d bytes sha256 `%s`" % (os.path.basename(e["url"]), e["size"], e["sha256"]) for e in entries),
            ("Signed (namespace %s)" % NAMESPACE) if signed else "Unsigned")
        with quiet():
            url = P.pull_request(gh, reg, me, branch, title, body, files, pause=0)
    except SystemExit as e:
        msg = str(e).replace("publish_entry: ", "", 1)
        if isinstance(e, GitHubError):
            r.check("registry-unreachable", FAILED, "the Registry or GitHub did not answer (%s); the release stays published and untouched: run the same command again" % msg)
        else:
            r.check("submission", FAILED, msg)
        return
    if url is None:
        r.data["state"] = "merged"
        r.check("submission", OK, "the Registry already holds these files (a repeat after the merge): no pull request")
        return
    r.data.update({"state": "submitted", "pull_request": url})
    r.check("submission", OK, "submitted: %s (%s)" % (url, "expected to merge by itself" if pred["merge"] else "waits for the team's review"))
    r.step("run the same command again to see the state: published, submitted, waiting or rejected, merged, indexed")


publish_cmd = _command("publish", _publish)


# ---------------------------------------------------------------- advisories (T342.06 §3.5; format and channel are decisions of this package, see the spec's §5)

SEMVER = re.compile(r"(\d+)\.(\d+)\.(\d+)(?:-([0-9A-Za-z-]+(?:\.[0-9A-Za-z-]+)*))?(?:\+[0-9A-Za-z.-]+)?")
PRODUCTS = ("sdk", "kit", "tools")
FENCE = re.compile(r"```json\n(.*?)\n```", re.S)


def _ver(v):
    """The order key of a SemVer version: a pre-release sorts before its release ("1.0.0-rc1" < "1.0.0"), its numeric identifiers as numbers,
    before alphanumeric ones; build metadata does not count."""
    m = SEMVER.fullmatch(v) if isinstance(v, str) else None
    if not m:
        raise InputError("not a version x.y.z[-pre]: %r" % (v,), field="version")
    pre = m.group(4)
    ids = tuple((0, int(x), "") if x.isdigit() else (1, 0, x) for x in pre.split(".")) if pre else ()
    return int(m.group(1)), int(m.group(2)), int(m.group(3)), 0 if pre else 1, ids


def parse_advisory(text):
    """The advisory dict of a JSON text (schema 1): id, product (sdk|kit|tools), title, affected {min, max} inclusive (at least one), optional
    fixed_in, services [text], migration text. InputError names the field."""
    try:
        d = json.loads(text)
    except ValueError as e:
        raise InputError("the advisory is not valid JSON: %s" % e)
    if not isinstance(d, dict) or d.get("schema") != 1:
        raise InputError("the advisory must be an object with schema 1", field="schema")
    for k in ("id", "product", "title"):
        if not isinstance(d.get(k), str) or not d[k]:
            raise InputError("advisory: %s is missing" % k, field=k)
    if d["product"] not in PRODUCTS:
        raise InputError("advisory: product must be one of %s" % ", ".join(PRODUCTS), field="product")
    if not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9._-]{0,80}", d["id"]):
        raise InputError("advisory: id is not usable as a tag", field="id")
    aff = d.get("affected")
    if not isinstance(aff, dict) or not (set(aff) & {"min", "max"}) or set(aff) - {"min", "max"}:
        raise InputError("advisory: affected needs min and/or max", field="affected")
    for k in aff:
        _ver(aff[k])
    if "fixed_in" in d:
        _ver(d["fixed_in"])
    if not isinstance(d.get("services", []), list) or not all(isinstance(s, str) for s in d.get("services", [])):
        raise InputError("advisory: services must be a list of text", field="services")
    if not isinstance(d.get("migration", ""), str):
        raise InputError("advisory: migration must be text", field="migration")
    return d


def relevant(adv, installed):
    """Whether an advisory concerns the installed versions {product: "x.y.z"} (the hook for `outdated`)."""
    v = installed.get(adv["product"])
    if v is None:
        return False
    t, aff = _ver(v), adv["affected"]
    return ("min" not in aff or t >= _ver(aff["min"])) and ("max" not in aff or t <= _ver(aff["max"]))


def advisory_body(adv):
    span = " ".join(w for w in ("from %s" % adv["affected"]["min"] if "min" in adv["affected"] else "",
                                "up to %s" % adv["affected"]["max"] if "max" in adv["affected"] else "") if w)
    lines = [adv["title"], "", "Product: %s. Affected: %s.%s" % (adv["product"], span, (" Fixed in %s." % adv["fixed_in"]) if "fixed_in" in adv else "")]
    if adv.get("services"):
        lines.append("Required services: %s." % ", ".join(adv["services"]))
    if adv.get("migration"):
        lines += ["", "Migration: " + adv["migration"]]
    lines += ["", "To be notified of such notes: open the repository on GitHub, Watch, Custom, Releases.", "", "```json", json.dumps(adv, indent=1, sort_keys=True), "```"]
    return "\n".join(lines)


def read_advisories(gh, repo):
    """[advisory dicts] of all releases of `repo` (every page) whose tag starts advisory- (no draft); a release whose block does not parse is skipped."""
    out, page, rels = [], 1, []
    while True:
        batch = gh.call("GET", "repos/%s/releases?per_page=100&page=%d" % (repo, page)) or []
        rels += batch
        if len(batch) < 100:
            break
        page += 1
    for rel in rels:
        if rel.get("draft") or not str(rel.get("tag_name", "")).startswith(ADVISORY_PREFIX):
            continue
        m = FENCE.search(rel.get("body") or "")
        if not m:
            continue
        try:
            a = parse_advisory(m.group(1))
        except InputError:
            continue
        a["url"] = rel.get("html_url")
        out.append(a)
    return out


def advisories_cmd(args, gh=None, ask=None):
    gh = gh or GitHub()
    r = report.Report("advisories")
    installed = {}
    for pair in args.installed or []:
        p, eq, v = pair.partition("=")
        if not eq or p not in PRODUCTS:
            raise InputError("--installed takes PRODUCT=x.y.z with the product one of %s" % ", ".join(PRODUCTS), field="installed")
        _ver(v)
        installed[p] = v
    try:
        found = read_advisories(gh, args.channel)
    except GitHubError as e:
        r.check("channel", FAILED, "the release channel %s cannot be read: %s" % (args.channel, e))
        return r
    for a in found:
        a["relevant"] = relevant(a, installed) if installed else None
    r.data["advisories"] = found
    n = sum(1 for a in found if a["relevant"])
    r.check("advisories", NOTICE if n else OK, ("%d advisory(ies) in %s, %d concern the installed versions" % (len(found), args.channel, n)) if installed
            else "%d advisory(ies) in %s" % (len(found), args.channel))
    for a in found:
        if a["relevant"] is not False:
            r.check("advisory-" + a["id"], NOTICE if a["relevant"] else OK, "%s [%s %s..%s]%s: %s" % (
                a["id"], a["product"], a["affected"].get("min", ""), a["affected"].get("max", ""), (" fixed in " + a["fixed_in"]) if "fixed_in" in a else "", a["title"]))
    r.step("to be notified: open %s on GitHub, Watch, Custom, Releases" % args.channel)
    return r


def publish_advisory_cmd(args, gh=None, ask=None):
    gh, ask = gh or GitHub(), ask or _asker(args)
    r = report.Report("publish-advisory")
    try:
        with open(args.file, encoding="utf-8") as f:
            adv = parse_advisory(f.read())
    except OSError as e:
        raise InputError("cannot read %s: %s" % (args.file, e), path=args.file)
    tag = ADVISORY_PREFIX + adv["id"]
    r.data.update({"tag": tag, "repository": args.channel})
    r.check("advisory", OK, "advisory %s for %s, affected %s" % (adv["id"], adv["product"], adv["affected"]))
    try:
        if gh.call("GET", "repos/%s/releases/tags/%s" % (args.channel, tag)):
            r.check("published", NOTICE, "%s is published in %s already: nothing to do" % (tag, args.channel))
            return r
        r.data["plan"] = [{"method": "POST", "path": "repos/%s/releases" % args.channel, "what": "publish the release %s (not marked as the latest release)" % tag}]
        r.check("destination", OK, "remote write: publish the release %s in %s, not marked as the latest release" % (tag, args.channel))
        if args.dry_run:
            r.check("dry-run", NOTICE, "--dry-run: nothing was sent")
            return r
        if not ask("Publish the advisory %s in %s?" % (tag, args.channel)):
            r.check("cancelled", NOTICE, "cancelled: nothing was sent")
            return r
        rel = gh.call("POST", "repos/%s/releases" % args.channel, {"tag_name": tag, "name": adv["title"], "body": advisory_body(adv), "draft": False, "prerelease": False,
                                                                     "make_latest": "false"})
    except GitHubError as e:
        r.check("channel", FAILED, "the release channel %s did not take it: %s" % (args.channel, e))
        return r
    r.check("published", OK, "published: %s" % rel.get("html_url"))
    return r


# ---------------------------------------------------------------- the commands

def _common(p):
    p.add_argument("--registry", default=REGISTRY, help="the Registry repository (default %s)" % REGISTRY)
    p.add_argument("--registry-checkout", help="a local checkout of the Registry instead of a fresh clone (offline use, or other tools than the tested commit's)")
    p.add_argument("--key", help="the private signing key (default %s)" % default_key())
    p.add_argument("--project", help="owner/name of the project repository (default: the repository here)")
    p.add_argument("--dry-run", action="store_true", help="show every remote write and stop before it")
    p.add_argument("--yes", action="store_true", help="answer the question before a remote write with yes")


def register(sub):
    p = command.add(sub, "register", "register as a maintainer of the Registry (--dry-run shows every remote write first)", lambda a: register_cmd(a))
    _common(p)
    p.add_argument("--replace-key", action="store_true", help="replace the key of your table in maintainers.toml (never done silently)")
    p = command.add(sub, "publish", "submit a published release to the Registry (state, listed, maintainer and the release repository: trx64.toml "
                    "[registry] and [releases] here, else the Registry's current entry)", lambda a: publish_cmd(a))
    _common(p)
    p.add_argument("--release", required=True, metavar="TAG", help="the tag of your published full release")
    p.add_argument("--reader", metavar="TARBALL", help="opt in to the Registry's full .cor check on THIS SDK (a trx64-sdk tarball or its folder), e.g. the next candidate; "
                   "without it publish runs no SDK code on this machine")
    p = command.add(sub, "advisories", "list the SDK, kit and tools advisories of the release channel", lambda a: advisories_cmd(a))
    p.add_argument("--channel", default=CHANNEL, help="the repository whose releases carry advisories (default %s)" % CHANNEL)
    p.add_argument("--installed", action="append", metavar="PRODUCT=VERSION", help="mark the advisories that concern this version (sdk, kit, tools; repeatable)")
    p = command.add(sub, "publish-advisory", "publish an advisory file to the release channel (maintainers of the channel)", lambda a: publish_advisory_cmd(a))
    p.add_argument("file", help="the advisory JSON (schema 1)")
    p.add_argument("--channel", default=CHANNEL, help="the repository whose releases carry advisories (default %s)" % CHANNEL)
    p.add_argument("--dry-run", action="store_true", help="show the remote write and stop")
    p.add_argument("--yes", action="store_true", help="answer the question before the remote write with yes")
