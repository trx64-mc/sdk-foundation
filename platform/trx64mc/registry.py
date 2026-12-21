# SPDX-License-Identifier: GPL-3.0-or-later
"""Register as a maintainer and publish a release through the Registry (T342.06). Owner: Claude (MultiCore docs/specs/T342-00-coordination.md).

Commands: register, publish, advisories, publish-advisory.

The Registry stays the authority. This module holds no admission policy: it loads the tools of a checkout of the Registry (its default
branch, a read-only clone; `GitHub.checkout`) and calls them - the entry schema (entry.py), the URL rule, the .cor check (corcheck.py with
the SDK reader of sdktools.py), the signature check (sigverify.py), and, as a prediction, the pull request check (checkpr.py) and the merge
decision (mergepr.py / mergepolicy.py) on a copy of that checkout that holds the new entry. What the Registry cannot give as a module is
mirrored narrowly and named here:
  - register: CoreExample's tools/registry_register.py (the text editing of maintainers.toml, the fork, the branch, the pull request).
    CoreExample's tools/register.py (a pasted token, repository secrets, trx64.toml, the workflow) is NOT mirrored: this CLI never asks
    for or stores a token or a private key (it uses the login of `gh`); setting up a release workflow stays a manual step that
    `register` explains.
  - publish: the Registry's own tools/publish_entry.py is called as a module (fetch, derive, checked, toml, pull_request); only the
    signing (a local key file, so a passphrase works) and the pull request body are mirrored.
All GitHub access (API, release assets, the checkout of the Registry) goes through one adapter class, `GitHub`; a test hands a fake with the
same methods. Every remote write is announced first (--dry-run shows it and stops) and asked for (--yes answers it).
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
import urllib.error
import urllib.parse
import urllib.request
from types import SimpleNamespace

from . import command, report
from .report import FAILED, NOTICE, OK, InputError

PACKAGE, OWNER = "06", "Claude"
REGISTRY = "trx64-mc/registry"
THE_EXAMPLE = ("trx64-mc/core-example", "jondalar/trx64u-mc-coreexample")
CHANNEL = "trx64-mc/sdk-foundation"       # the release channel of advisories: releases whose tag starts "advisory-"
ADVISORY_PREFIX = "advisory-"
NAMESPACE = "trx64u-mc-registry"          # the Registry's signature namespace (tools/common.py SIG_NAMESPACE; compared with it when the tools load)
MAX_DOWNLOAD = 64 * 1024 * 1024


class GitHubError(SystemExit):
    """A failed GitHub call. A SystemExit on purpose: the Registry's publish_entry.pull_request catches SystemExit with the text of a refusal."""


# ---------------------------------------------------------------- the adapter (GitHub through `gh`, the Registry by a read-only clone)

class GitHub:
    """Everything that touches GitHub. The credential stays in `gh`; this class never sees a token."""

    def __init__(self, run=subprocess.run, cache=None):
        self._run = run
        self.cache = cache or os.path.join(os.environ.get("XDG_CACHE_HOME") or os.path.join(os.path.expanduser("~"), ".cache"), "trx64mc")

    def _gh(self, args, stdin=None):
        try:
            return self._run(["gh"] + args, input=stdin, capture_output=True, text=True, timeout=180)
        except FileNotFoundError:
            raise GitHubError("the GitHub CLI `gh` is not installed")
        except subprocess.TimeoutExpired:
            raise GitHubError("gh %s: timed out" % " ".join(args[:2]))

    def installed(self):
        return shutil.which("gh") is not None

    def login(self):
        """The login of the account `gh` is signed in as, or None (not signed in)."""
        if self._gh(["auth", "status"]).returncode != 0:
            return None
        r = self._gh(["api", "user", "--jq", ".login"])
        return r.stdout.strip() if r.returncode == 0 and r.stdout.strip() else None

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
            r = self._run(["gh", "repo", "view", "--json", "nameWithOwner", "--jq", ".nameWithOwner"], cwd=cwd, capture_output=True, text=True, timeout=60)
        except (FileNotFoundError, subprocess.TimeoutExpired):
            return None
        return (r.stdout.strip() or None) if r.returncode == 0 else None

    def call(self, method, path, body=None):
        """The JSON of an API call, {} for an empty answer, None for a 404; GitHubError otherwise."""
        args = ["api", "-X", method, path] + (["--input", "-"] if body is not None else [])
        r = self._gh(args, stdin=None if body is None else json.dumps(body))
        if r.returncode != 0:
            err = (r.stderr or r.stdout).strip()
            if "HTTP 404" in err or "Not Found" in err:
                return None
            raise GitHubError("%s %s: %s" % (method, path.split("?")[0], err[:300] or "failed"))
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

    def checkout(self, repo):
        """(folder, revision) of a read-only shallow clone of the default branch of a public repository, kept in the cache and renewed."""
        dest = os.path.join(self.cache, "registry", repo.replace("/", "__"))
        try:
            if os.path.isdir(os.path.join(dest, ".git")):
                _git(dest, "fetch", "--depth", "1", "-q", "origin", "HEAD")
                _git(dest, "reset", "--hard", "-q", "FETCH_HEAD")
            else:
                os.makedirs(os.path.dirname(dest), exist_ok=True)
                _git(os.path.dirname(dest), "clone", "--depth", "1", "-q", "https://github.com/%s.git" % repo, dest)
            return dest, _git(dest, "rev-parse", "HEAD").strip()
        except (RuntimeError, OSError, subprocess.TimeoutExpired) as e:
            raise GitHubError("registry checkout: %s" % e)


def _git(cwd, *args):
    r = subprocess.run(["git"] + list(args), cwd=cwd, capture_output=True, text=True, timeout=300)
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
_loaded_from = None


def load_tools(checkout):
    """The Registry's tools of a checkout as a namespace of modules. The Registry's modules are plain top-level names (entry, common, ...):
    a checkout at another path replaces them. InputError when the folder is no Registry checkout."""
    global _loaded_from
    tools = os.path.join(os.path.realpath(checkout), "tools")
    if not os.path.isfile(os.path.join(tools, "publish_entry.py")):
        raise InputError("%s is not a checkout of the Registry (no tools/publish_entry.py)" % checkout, path=checkout)
    if _loaded_from != tools:
        for n in TOOL_MODULES:
            sys.modules.pop(n, None)
        if _loaded_from in sys.path:
            sys.path.remove(_loaded_from)
        sys.path.insert(0, tools)
        _loaded_from = tools
        importlib.invalidate_caches()
    t = SimpleNamespace(**{n: importlib.import_module(n) for n in TOOL_MODULES})
    if t.common.SIG_NAMESPACE != NAMESPACE:
        raise InputError("the Registry signs under the namespace %r, this CLI knows %r" % (t.common.SIG_NAMESPACE, NAMESPACE))
    return t


@contextlib.contextmanager
def quiet():
    """The Registry's tools print progress on stdout; stdout is the report's (--json), so it goes to stderr."""
    with contextlib.redirect_stdout(sys.stderr):
        yield


@contextlib.contextmanager
def reader(tools, tarball):
    """The SDK reader of the .cor check for the duration: the newest release (None), or a local tarball/folder (the next candidate)."""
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


# ---------------------------------------------------------------- keys (ssh-keygen; only public material is ever shown)

def default_key():
    return os.environ.get("TRX64MC_REGISTRY_KEY") or os.path.join(
        os.environ.get("XDG_CONFIG_HOME") or os.path.join(os.path.expanduser("~"), ".config"), "trx64mc", "registry_ed25519")


def _keygen(args, **kw):
    try:
        return subprocess.run(["ssh-keygen"] + args, capture_output=True, text=True, timeout=120, **kw)
    except FileNotFoundError:
        raise InputError("ssh-keygen is not installed")


def new_key(folder, login):
    """A fresh ed25519 key without passphrase in folder (a new one: nothing existing is touched); the path of the private key."""
    k = os.path.join(folder, "key")
    r = _keygen(["-q", "-t", "ed25519", "-N", "", "-C", "trx64-registry-" + login, "-f", k], stdin=subprocess.DEVNULL)
    if r.returncode != 0:
        raise InputError("ssh-keygen could not make a key: " + r.stderr.strip()[:200])
    return k


def public_key(keyfile):
    """The public key line of a key (its .pub, else derived by ssh-keygen -y)."""
    pub = keyfile + ".pub"
    if os.path.isfile(pub):
        with open(pub) as f:
            return f.read().strip()
    r = _keygen(["-y", "-f", keyfile])
    if r.returncode != 0:
        raise InputError("cannot read the public key of %s: %s" % (keyfile, r.stderr.strip()[:200]), path=keyfile)
    return r.stdout.strip()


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
    if not gh.installed():
        r.check("gh", FAILED, "the GitHub CLI `gh` is not installed (https://cli.github.com)")
        return None
    r.check("gh", OK, "the GitHub CLI is installed")
    if shutil.which("ssh-keygen") is None:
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


def _checkout(r, gh, args):
    """The Registry's tools of its default branch, or None (a failed check names why)."""
    try:
        path, rev = (args.registry_checkout, "local") if args.registry_checkout else gh.checkout(args.registry)
    except GitHubError as e:
        r.check("registry-unreachable", FAILED, "the Registry cannot be reached (%s); nothing was changed, run the same command again later" % e)
        return None
    t = load_tools(path)
    r.check("registry", OK, "Registry %s at %s" % (args.registry, rev[:12]))
    r.data["registry"] = {"repository": args.registry, "revision": rev}
    return SimpleNamespace(path=path, revision=rev, tools=t)


def _read(path):
    with open(path, "rb") as f:
        return f.read()


def _b64(b):
    return base64.b64encode(b).decode()


# ---------------------------------------------------------------- register

REGISTER_EXPLAIN = (
    "What this does: it adds your GitHub login and the PUBLIC half of a signing key to maintainers.toml of %s by a pull request from your fork. "
    "The Registry's team approves that file; until then your releases are submitted but wait for review. "
    "Credentials: the CLI uses the login of `gh` and stores nothing; the private key stays in its file (mode 600) and is never sent. "
    "Revoke: ask the team to remove your table from maintainers.toml and delete the key file; a lost key is replaced by `register --replace-key`. "
    "Retry: running the same command again keeps the open pull request. "
    "Publishing from a release workflow (optional): keep a copy of the private key as a secret of your repository yourself; this CLI sets no secret.")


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
    """("approved" | "key-differs" | "pending" | "none", url of the open pull request or None), by the Registry's own parser of maintainers.toml."""
    maint, _ = tools.mergepolicy.parse_maintainers(text)
    me = maint.get(login.lower())
    if me is not None:
        return ("approved" if same_key(me["key"], pub) else "key-differs"), None
    prs = gh.call("GET", "repos/%s/pulls?state=open&head=%s:register-%s" % (reg, login, login)) or []
    return ("pending", prs[0].get("html_url")) if prs else ("none", None)


def register_cmd(args, gh=None, ask=None):
    gh, ask = gh or GitHub(), ask or _asker(args)
    r = report.Report("register")
    login = _prerequisites(r, gh, args)
    if not login:
        return r
    ck = _checkout(r, gh, args)
    if not ck:
        return r
    T = ck.tools
    keyfile = args.key or default_key()
    with tempfile.TemporaryDirectory(prefix="t342-key-") as td:
        fresh = not os.path.isfile(keyfile)
        if fresh and os.path.exists(keyfile + ".pub"):
            raise InputError("%s.pub exists without its private key; move it away or give --key" % keyfile, path=keyfile)
        src = new_key(td, login) if fresh else keyfile
        pub = public_key(src)
        fp = fingerprint(pub)
        r.check("key", OK, ("a new key will be made at %s" % keyfile if fresh else "the existing key %s is reused (never overwritten)" % keyfile)
                + ", fingerprint %s" % fp)
        r.data["key"] = {"path": keyfile, "new": fresh, "fingerprint": fp, "public": pub}
        try:
            state, url = registration_state(T, _read(os.path.join(ck.path, "maintainers.toml")).decode("utf-8"), login, pub, gh, args.registry)
        except GitHubError as e:
            r.check("registry-unreachable", FAILED, "the Registry or GitHub did not answer (%s); nothing was changed" % e)
            return r
        r.data["registration"] = state
        if state == "approved":
            r.check("registration", OK, "%s is in maintainers.toml with this key: approved" % login)
            return r
        if state == "pending":
            r.check("registration", NOTICE, "the registration of %s is submitted and waits for the team: %s" % (login, url))
            r.data["pull_request"] = url
            return r
        text = _read(os.path.join(ck.path, "maintainers.toml")).decode("utf-8")
        new, action = _with_maintainer(text, login, pub, args.replace_key)
        again, errs = T.mergepolicy.parse_maintainers(new)
        if errs or login.lower() not in again or not same_key(again[login.lower()]["key"], pub):
            raise InputError("the generated maintainers.toml does not pass the Registry's own parser: %s" % "; ".join(errs))
        branch, fork = "register-" + login, "%s/%s" % (login, args.registry.split("/")[1])
        plan = [{"method": m, "path": p, "what": w} for m, p, w in (
            ("POST", "repos/%s/forks" % args.registry, "fork %s to %s (when missing)" % (args.registry, fork)),
            ("PUT", "repos/%s/contents/maintainers.toml" % fork, "branch %s: %s the table of %s with the key %s" % (branch, action, login, fp)),
            ("POST", "repos/%s/pulls" % args.registry, "open the pull request \"Register %s\" (the team approves it)" % login))]
        r.data["plan"] = plan
        r.check("destination", OK, "destination %s, branch %s of %s; remote writes: %s" % (args.registry, branch, fork, "; ".join(p["what"] for p in plan)))
        report.say(REGISTER_EXPLAIN % args.registry)
        if args.dry_run:
            r.check("dry-run", NOTICE, "--dry-run: nothing was sent and no key was kept; run again without it to register")
            r.data["state"] = "dry-run"
            return r
        if not ask("Register %s with key %s at %s?" % (login, fp, args.registry)):
            r.check("cancelled", NOTICE, "cancelled: nothing was changed")
            r.data["state"] = "cancelled"
            return r
        if fresh:
            _place(src, keyfile, 0o600)
            _place(src + ".pub", keyfile + ".pub", 0o644)
        try:
            url = _submit_registration(gh, args.registry, login, pub, args.replace_key, fp)
        except GitHubError as e:
            r.check("registration", FAILED, "the registration failed (%s); run the same command again, it continues where it stopped" % e)
            return r
    r.check("registration", OK, "registration submitted: %s" % url)
    r.data.update({"state": "submitted", "registration": "pending", "pull_request": url})
    r.step("wait for the team to approve %s; then run `trx64mc-cli register` again to see it approved" % url)
    return r


def _submit_registration(gh, reg, login, pub, replace, fp):
    """The writes (mirror of registry_register.run): the fork, its branch at the Registry's head, maintainers.toml, the pull request."""
    base = gh.call("GET", "repos/%s" % reg)["default_branch"]
    fork, branch = "%s/%s" % (login, reg.split("/")[1]), "register-" + login
    if not gh.call("GET", "repos/%s" % fork):
        gh.call("POST", "repos/%s/forks" % reg, {"default_branch_only": True})
    gh.call("POST", "repos/%s/merge-upstream" % fork, {"branch": base})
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

def _entries(r, ck, rel_api, args, person, project, repo):
    """The entries of the release's files by the Registry's own publish_entry and checks, or None. Invalid bytes and an unavailable reader are told apart."""
    P, T = ck.tools.publish_entry, ck.tools
    hosts, _ = T.hookscheck.free_hosts(_read(os.path.join(ck.path, "free-sources.toml")).decode("utf-8"))
    cfg = P.Cfg(args.release, repo, project, person, registry=args.registry)
    work = tempfile.mkdtemp(prefix="t342-rel-")
    try:
        with quiet(), reader(T, args.reader):
            names = P.fetch(args.release, work, rel_api)
            entries = P.derive(cfg, args.release, work, names, hosts, say=report.say)
            if args.id:
                entries = [e for e in entries if e["id"] in args.id]
            for e in entries:
                e["state"] = args.state
                if args.listed:
                    e["listed"] = args.listed
            if not entries:
                P.die("no .cor of %s qualifies%s" % (args.release, (" for the ids " + ", ".join(args.id)) if args.id else ""))
            P.checked(entries)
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
    for e in entries:
        v = args.release[1:] if args.release[:1] in ("v", "V") else args.release
        r.check("identity", OK if v == e["version"] else NOTICE,
                "%s %s: url %s, size %d, sha256 %s, taken from the downloaded file%s" % (
                    e["id"], e["version"], e["url"], e["size"], e["sha256"], "" if v == e["version"] else " (the tag %s differs from the version)" % args.release))
    r.data["entries"] = [{k: e[k] for k in ("id", "name", "part", "version", "url", "size", "sha256", "state", "maintainer", "repository")} for e in entries]
    return entries


def _listed_state(gh, ck, reg, base, entries):
    """"same" (listed with these digests), "conflict" (this version listed with another digest: review), or None (not listed, or another version)."""
    verdict = None
    for e in entries:
        cur = gh.call("GET", "repos/%s/contents/cores/%s.toml?ref=%s" % (reg, e["id"], base))
        if not cur:
            return None
        d, _ = ck.tools.entry.parse(base64.b64decode(cur["content"]).decode("utf-8"), e["id"])
        part = (d or {}).get(e["part"])
        if not part or part.get("version") != e["version"]:
            return None
        if part.get("sha256") != e["sha256"]:
            return "conflict"
        verdict = "same"
    return verdict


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


def _prediction(gh, ck, rel_api, files_data, me, base_branch):
    """What the Registry's own check and merge decision say about the new files: its checkpr and mergepr on a copy of its checkout that holds them.
    {"checks": [errors], "merge": bool, "reasons": [...]}"""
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

    with tempfile.TemporaryDirectory(prefix="t342-head-") as head:
        shutil.copytree(ck.path, head, dirs_exist_ok=True, ignore=shutil.ignore_patterns(".git", ".sdk", "tests", "__pycache__"))
        files = []
        for rel, data in sorted(files_data.items()):
            p = os.path.join(head, rel)
            files.append((rel, "modified" if os.path.exists(p) else "added"))
            os.makedirs(os.path.dirname(p), exist_ok=True)
            with open(p, "wb") as f:
                f.write(data)
        with quiet():
            errs = T.checkpr.check(head, ck.path, files, fetch=fetch, release=lookup)
            merge, why = T.mergepr.decide(head, ck.path, files, me, base_branch, base_branch, checks_green=not errs)
    return {"checks": errs, "merge": merge, "reasons": why}


def publish_cmd(args, gh=None, ask=None):
    gh, ask = gh or GitHub(), ask or _asker(args)
    r = report.Report("publish")
    login = _prerequisites(r, gh, args)
    if not login:
        return r
    project = args.project or r.data.get("project")
    if not project:
        raise InputError("no project repository: give --project owner/name", field="project")
    repo = args.release_repo or project
    ck = _checkout(r, gh, args)
    if ck is None:
        # the Registry is down: the release is a fact of its own repository and is never touched
        try:
            rel = Releases(gh, repo).release(args.release)
            if not (rel.get("draft") or rel.get("prerelease")):
                r.data["state"] = "published"
                r.check("release", OK, "release %s of %s is published and untouched" % (args.release, repo))
        except (RuntimeError, GitHubError) as e:
            r.check("release", FAILED, str(e))
        r.step("run the same command again when the Registry answers")
        return r
    P = ck.tools.publish_entry
    rel_api = Releases(gh, repo, P.FetchError)
    try:
        rel = rel_api.release(args.release)
    except (P.FetchError, GitHubError) as e:
        r.check("release", FAILED, str(e))
        return r
    if rel.get("draft") or rel.get("prerelease"):
        r.check("release", FAILED, "%s is a draft or pre-release; the Registry takes published full releases only" % args.release)
        return r
    if "SHA256SUMS" not in {a["name"] for a in rel.get("assets", [])}:
        r.check("release", FAILED, "%s has no SHA256SUMS asset" % args.release)
        return r
    r.check("release", OK, "release %s of %s is published (full release, SHA256SUMS present); it is never written to" % (args.release, repo))
    r.data["state"] = "published"
    me = login
    maint, _ = ck.tools.mergepolicy.parse_maintainers(_read(os.path.join(ck.path, "maintainers.toml")).decode("utf-8"))
    row = maint.get(me.lower())
    person = args.maintainer or (row["person"] if row else me)
    r.check("maintainer", OK if row else NOTICE, "%s submits as maintainer %s%s" % (me, person, "" if row else
            " (not in maintainers.toml: the pull request waits for the team; `register` asks to be trusted)"))
    try:
        entries = _entries(r, ck, rel_api, args, person, project, repo)
        if not entries:
            return r
        reg = args.registry
        ids = sorted({e["id"] for e in entries})
        version, part = entries[0]["version"], entries[0]["part"]
        r.data["identity"] = [{"release_repository": repo, "tag": args.release, "id": e["id"], "version": e["version"], "sha256": e["sha256"]} for e in entries]
        base = gh.call("GET", "repos/%s" % reg)["default_branch"]
        # where does this release identity stand at the Registry?
        listed = _listed_state(gh, ck, reg, base, entries)
        if listed == "conflict":
            r.check("digest-conflict", FAILED, "the Registry lists %s %s with a different sha256: a different artifact for the same version needs the team's review; "
                    "nothing was signed or sent" % (", ".join(ids), version))
            return r
        if listed == "same":
            idx = _indexed(gh, reg, entries)
            r.data["state"] = "indexed" if idx else "merged"
            r.check("listed", OK, "already listed: %s %s is in the Registry%s" % (", ".join(ids), version, " and in its index" if idx else " (not in the index yet)"))
            return r
        branch = re.sub(r"[^A-Za-z0-9._-]", "-", "entry-%s-cores-1" % P.label_of([args.release]))
        fork = "%s/%s" % (me, reg.split("/")[1])
        text = {c: P.toml(entries, c) for c in ids}
        prs = gh.call("GET", "repos/%s/pulls?state=all&head=%s:%s" % (reg, me, branch)) or []
        open_pr = next((p for p in prs if p.get("state") == "open"), None)
        if open_pr:
            same = True
            for c in ids:
                cur = gh.call("GET", "repos/%s/contents/cores/%s.toml?ref=%s" % (fork, c, branch))
                have = base64.b64decode(cur["content"]).decode("utf-8") if cur else None
                if have != text[c]:
                    same = False
                    d = ck.tools.entry.parse(have, c)[0] if have else None
                    old = (d or {}).get(part) or {}
                    if old.get("version") == version and old.get("sha256") != next(e["sha256"] for e in entries if e["id"] == c):
                        r.check("digest-conflict", FAILED, "the open pull request %s holds %s %s with another sha256 than this release: it needs review; "
                                "nothing was re-signed" % (open_pr["html_url"], c, version))
                        r.data["pull_request"] = open_pr["html_url"]
                        return r
            if same:
                st, detail = _pr_state(gh, reg, open_pr)
                r.data.update({"state": st, "pull_request": open_pr["html_url"]})
                r.check("submission", FAILED if st == "rejected" else OK,
                        "the matching pull request %s is reused, nothing is sent again: %s (%s)" % (open_pr["html_url"], st, detail))
                if st == "merged" and _indexed(gh, reg, entries):
                    r.data["state"] = "indexed"
                return r
        if prs and prs[0].get("state") == "closed":
            st, detail = _pr_state(gh, reg, prs[0])
            r.check("earlier-submission", NOTICE, "an earlier pull request of this release (%s) is %s (%s); a new one is opened if you go on" % (
                prs[0].get("html_url"), st, detail))
        # sign (locally), predict with the Registry's own checks, announce
        with tempfile.TemporaryDirectory(prefix="t342-sign-") as td:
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
                return r
            r.check("merge-prediction", OK if pred["merge"] else NOTICE,
                    "the Registry would merge it by itself" if pred["merge"] else "the Registry would leave it for the team's review: " + "; ".join(pred["reasons"]))
            plan = [{"method": m, "path": p, "what": w} for m, p, w in (
                ("POST", "repos/%s/forks" % reg, "fork %s to %s (when missing)" % (reg, fork)),
                ("POST", "repos/%s/git/refs" % fork, "branch %s at the Registry's head" % branch),
                ("PUT", "repos/%s/contents/cores/<id>.toml" % fork, "the entry%s of %s" % (" and its signature" if signed else "", ", ".join(ids))),
                ("POST", "repos/%s/pulls" % reg, "open the pull request for %s %s" % (", ".join(ids), version)))]
            r.data.update({"plan": plan, "entry_text": text})
            r.check("destination", OK, "destination %s; remote writes: %s" % (reg, "; ".join(p["what"] for p in plan)))
            if args.dry_run:
                r.check("dry-run", NOTICE, "--dry-run: nothing was sent; the release stays published")
                return r
            if not ask("Submit %s %s to %s?" % (", ".join(ids), version, reg)):
                r.check("cancelled", NOTICE, "cancelled: nothing was sent")
                return r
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
        return r
    if url is None:
        r.data["state"] = "merged"
        r.check("submission", OK, "the Registry already holds these files (a repeat after the merge): no pull request")
        return r
    r.data.update({"state": "submitted", "pull_request": url})
    r.check("submission", OK, "submitted: %s (%s)" % (url, "expected to merge by itself" if pred["merge"] else "waits for the team's review"))
    r.step("run the same command again to see the state: published, submitted, waiting or rejected, merged, indexed")
    return r


# ---------------------------------------------------------------- advisories (T342.06 §3.5; format and channel are decisions of this package, see the spec's §5)

SEMVER = re.compile(r"^(\d+)\.(\d+)\.(\d+)")
PRODUCTS = ("sdk", "kit", "tools")
FENCE = re.compile(r"```json\n(.*?)\n```", re.S)


def _ver(v):
    m = SEMVER.match(v) if isinstance(v, str) else None
    if not m:
        raise InputError("not a version x.y.z: %r" % (v,), field="version")
    return tuple(int(x) for x in m.groups())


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
    """[advisory dicts] of the releases of `repo` whose tag starts advisory- (no draft); a release whose block does not parse is skipped."""
    out = []
    for rel in gh.call("GET", "repos/%s/releases?per_page=100" % repo) or []:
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
        r.data["plan"] = [{"method": "POST", "path": "repos/%s/releases" % args.channel, "what": "publish the release %s" % tag}]
        r.check("destination", OK, "remote write: publish the release %s in %s" % (tag, args.channel))
        if args.dry_run:
            r.check("dry-run", NOTICE, "--dry-run: nothing was sent")
            return r
        if not ask("Publish the advisory %s in %s?" % (tag, args.channel)):
            r.check("cancelled", NOTICE, "cancelled: nothing was sent")
            return r
        rel = gh.call("POST", "repos/%s/releases" % args.channel, {"tag_name": tag, "name": adv["title"], "body": advisory_body(adv), "draft": False, "prerelease": False})
    except GitHubError as e:
        r.check("channel", FAILED, "the release channel %s did not take it: %s" % (args.channel, e))
        return r
    r.check("published", OK, "published: %s" % rel.get("html_url"))
    return r


# ---------------------------------------------------------------- the commands

def _common(p):
    p.add_argument("--registry", default=REGISTRY, help="the Registry repository (default %s)" % REGISTRY)
    p.add_argument("--registry-checkout", help="a local checkout of the Registry instead of a clone (offline use)")
    p.add_argument("--key", help="the private signing key (default %s)" % default_key())
    p.add_argument("--project", help="owner/name of the project repository (default: the repository here)")
    p.add_argument("--dry-run", action="store_true", help="show every remote write and stop before it")
    p.add_argument("--yes", action="store_true", help="answer the question before a remote write with yes")


def register(sub):
    p = command.add(sub, "register", "register as a maintainer of the Registry (--dry-run shows every remote write first)", lambda a: register_cmd(a))
    _common(p)
    p.add_argument("--replace-key", action="store_true", help="replace the key of your table in maintainers.toml (never done silently)")
    p = command.add(sub, "publish", "submit a published release to the Registry", lambda a: publish_cmd(a))
    _common(p)
    p.add_argument("--release", required=True, metavar="TAG", help="the tag of your published full release")
    p.add_argument("--release-repo", help="owner/name that holds the release (default: the project)")
    p.add_argument("--maintainer", help="the person the entry names (default: you, or the person of your table in maintainers.toml)")
    p.add_argument("--id", action="append", help="submit only this core id of the release (repeatable)")
    p.add_argument("--state", choices=("experimental", "maintained"), default="experimental", help="the state of the entry (default experimental)")
    p.add_argument("--listed", choices=("hidden", "test", "stable"), help="whether the board lists the entry (default: stable)")
    p.add_argument("--reader", metavar="TARBALL", help="check with this SDK reader (a trx64-sdk tarball or its folder) instead of the newest release, e.g. the next candidate")
    p = command.add(sub, "advisories", "list the SDK, kit and tools advisories of the release channel", lambda a: advisories_cmd(a))
    p.add_argument("--channel", default=CHANNEL, help="the repository whose releases carry advisories (default %s)" % CHANNEL)
    p.add_argument("--installed", action="append", metavar="PRODUCT=VERSION", help="mark the advisories that concern this version (sdk, kit, tools; repeatable)")
    p = command.add(sub, "publish-advisory", "publish an advisory file to the release channel (maintainers of the channel)", lambda a: publish_advisory_cmd(a))
    p.add_argument("file", help="the advisory JSON (schema 1)")
    p.add_argument("--channel", default=CHANNEL, help="the repository whose releases carry advisories (default %s)" % CHANNEL)
    p.add_argument("--dry-run", action="store_true", help="show the remote write and stop")
    p.add_argument("--yes", action="store_true", help="answer the question before the remote write with yes")
