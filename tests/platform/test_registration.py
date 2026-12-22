# SPDX-License-Identifier: GPL-3.0-or-later
"""T342.06 registration and publication through the Registry: one test (or small group) per scenario S1-S7 of docs/specs/T342-06-registry.md.

A fake GitHub (FakeGitHub: the adapter's methods over in-memory repositories, forks, pull requests and releases) stands in for GitHub; no live
request is made and no credential is used; keys are made up in a temp folder. The Registry's own code does the checking: these tests need a
CHECKOUT OF THE REGISTRY and its SDK reader, given by the environment (a test that needs them is skipped, with the reason, when they are absent;
TestS7Advisories and TestAdapterShape need neither and run in the foundation's CI):

    T342_REGISTRY_CHECKOUT   a checkout of trx64-mc/registry, with .sdk/ made by `python3 -I tools/sdktools.py --fetch .sdk`
    T342_SDK_OLD             a folder with an older trx64-sdk-X.Y.Z.tar.gz and a SHA256SUMS naming it (the "older SDK" of S5 and the next candidate)
"""
import base64
import contextlib
import hashlib
import importlib.util
import io
import json
import os
import re
import shutil
import stat
import subprocess
import sys
import unittest
import urllib.parse
from unittest import mock

import support
from trx64mc import cli, registry
from trx64mc.registry import GitHubError
from trx64mc.report import InputError

REG = "trx64-mc/registry"
CHECKOUT = os.environ.get("T342_REGISTRY_CHECKOUT")
SDK_OLD = os.environ.get("T342_SDK_OLD")
needs_registry = unittest.skipUnless(CHECKOUT and os.path.isfile(os.path.join(CHECKOUT, "tools", "publish_entry.py")),
                                     "T342_REGISTRY_CHECKOUT is not set to a checkout of the Registry")
needs_old_sdk = unittest.skipUnless(SDK_OLD and os.path.isdir(SDK_OLD), "T342_SDK_OLD is not set to a folder with an older SDK tarball")

_work = {}


def setUpModule():
    if not (CHECKOUT and os.path.isdir(CHECKOUT)):
        return
    import tempfile
    d = tempfile.TemporaryDirectory(prefix="t342-reg-")
    _work["tmp"] = d
    work = os.path.join(d.name, "registry")
    shutil.copytree(CHECKOUT, work, ignore=shutil.ignore_patterns(".git", ".sdk", "tests", "__pycache__"))
    _work["path"] = work
    os.environ["REGISTRY_SDK_TARBALL"] = os.path.join(CHECKOUT, ".sdk")
    # the tests' own copy of the Registry's tools, loaded for the whole module (the fixtures import them by their short names); every command
    # loads its own and gives these back when it ends
    stack = contextlib.ExitStack()
    _work["stack"] = stack
    t = stack.enter_context(registry.tools_of(work))
    spec = importlib.util.spec_from_file_location("registry_fixtures", os.path.join(CHECKOUT, "tests", "fixtures.py"))
    fx = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(fx)
    _work["tools"], _work["fx"] = t, fx


def tearDownModule():
    if "stack" in _work:
        _work["stack"].close()
    if "tmp" in _work:
        _work["tmp"].cleanup()


def rd(path, mode="rb"):
    with open(path, mode) as f:
        return f.read()


def wr(path, data):
    with open(path, "wb" if isinstance(data, bytes) else "w") as f:
        f.write(data)


def sha(b):
    return hashlib.sha256(b).hexdigest()


def b64(s):
    return base64.b64encode(s if isinstance(s, bytes) else s.encode()).decode()


def silent(fn, *a, **kw):
    with contextlib.redirect_stderr(io.StringIO()) as err:
        r = fn(*a, **kw)
    return r, err.getvalue()


class FakeGitHub:
    """The adapter's methods over in-memory state. The default branch of the Registry is the work copy of the checkout (maintainers.toml,
    core-ids.toml, cores/ may be changed by a test: restore_registry puts them back). Every write is recorded in `writes`.

    As GitHub does: a new fork appears asynchronously (its first `fork_delay` GETs answer 404, a write to it then is a 404 error); a GET of a
    missing thing is None, a write to one is an error; `refuse_merge_upstream` and `no_commits` make GitHub refuse those calls (the latter
    as the real adapter reports a 422: gh's status line plus errors[].message of the body)."""

    def __init__(self, login="alice", scopes=("public_repo", "workflow"), project="alice/demo"):
        self.login_name, self.scope_set, self.project = login, set(scopes), project
        self.writes, self.down, self.assets, self.releases = [], set(), {}, {}
        self.forks, self.prs, self.advisory_releases, self.index = {}, [], [], None
        self.checks, self.repos, self.pending = {}, {}, {}
        self.fork_delay, self.refuse_merge_upstream, self.no_commits = 0, None, False
        self.clones, self.head = [], None
        self.secret_store, self.calls, self.fail_secret, self.terminal, self.typed_token = {}, [], set(), True, "ghp_typed_by_the_person"

    # --- what the CLI asks of GitHub
    def installed(self):
        return True

    def login(self):
        return self.login_name

    def scopes(self):
        return self.scope_set

    def repo_identity(self, cwd=None):
        return self.project

    # --- the secrets of a repository (setup-publish): names and values in memory, every call recorded; a value is on `stdin`, never in `argv`
    def secrets(self, repo):
        if repo in self.down:
            raise GitHubError("HTTP 404: no such repository, or no admin rights on it")
        return set(self.secret_store.setdefault(repo, {}))

    def set_secret(self, repo, name, value):
        self.calls.append({"argv": ["gh", "secret", "set", name, "--repo", repo], "stdin": value})
        if name in self.fail_secret:
            raise GitHubError("gh secret set %s: HTTP 403" % name)
        self.secret_store.setdefault(repo, {})[name] = value

    def has_terminal(self):
        return self.terminal

    def set_secret_asking(self, repo, name):
        self.calls.append({"argv": ["gh", "secret", "set", name, "--repo", repo], "stdin": None})
        if name in self.fail_secret:
            raise GitHubError("gh secret set %s stopped (exit 1)" % name)
        self.secret_store.setdefault(repo, {})[name] = self.typed_token

    def checkout(self, repo, tested):
        if repo in self.down:
            raise GitHubError("registry checkout: could not resolve host")
        import tempfile
        d = tempfile.mkdtemp(prefix="t342-clone-")       # a fresh folder per run, as the real one; the CLI removes it
        shutil.copytree(_work["path"], d, dirs_exist_ok=True)
        self.clones.append(d)
        return d, self.head or tested

    def fetch(self, url):
        if url not in self.assets:
            raise GitHubError("download of %s failed: HTTP 404" % url)
        return self.assets[url]

    # --- releases of a project
    def add_release(self, repo, tag, files, draft=False, prerelease=False, sums=None):
        files = dict(files)
        files["SHA256SUMS"] = sums if sums is not None else "".join("%s  %s\n" % (sha(b), n) for n, b in sorted(files.items())).encode()
        assets = []
        for n, b in files.items():
            url = "https://github.com/%s/releases/download/%s/%s" % (repo, tag, n)
            self.assets[url] = b
            assets.append({"name": n, "digest": "sha256:" + sha(b), "browser_download_url": url})
        self.releases[(repo, tag)] = {"tag_name": tag, "draft": draft, "prerelease": prerelease, "assets": assets,
                                      "html_url": "https://github.com/%s/releases/tag/%s" % (repo, tag)}

    def replace_asset(self, repo, tag, name, data):
        url = "https://github.com/%s/releases/download/%s/%s" % (repo, tag, name)
        self.assets[url] = data
        rel = self.releases[(repo, tag)]
        for a in rel["assets"]:
            if a["name"] == name:
                a["digest"] = "sha256:" + sha(data)
        sums = "".join("%s  %s\n" % (sha(self.assets["https://github.com/%s/releases/download/%s/%s" % (repo, tag, a["name"])]), a["name"])
                       for a in sorted(rel["assets"], key=lambda a: a["name"]) if a["name"] != "SHA256SUMS")
        self.assets["https://github.com/%s/releases/download/%s/SHA256SUMS" % (repo, tag)] = sums.encode()
        for a in rel["assets"]:
            if a["name"] == "SHA256SUMS":
                a["digest"] = "sha256:" + sha(sums.encode())

    # --- the API
    def _blob(self, repo, path, ref):
        if repo in self.forks and ref in self.forks[repo]["branches"] and path in self.forks[repo]["branches"][ref]:
            return self.forks[repo]["branches"][ref][path]
        p = os.path.join(_work["path"], path)
        return rd(p) if os.path.isfile(p) else None

    def _missing(self, method, path):
        if method == "GET":
            return None
        raise GitHubError("%s %s: gh: Not Found (HTTP 404)" % (method, path))

    def call(self, method, path, body=None):
        repo_part = path.split("?")[0]
        m = re.match(r"repos/([^/]+/[^/]+)", repo_part)
        if m and m.group(1) in self.down:
            raise GitHubError("%s %s: could not resolve host" % (method, repo_part))
        q = urllib.parse.parse_qs(urllib.parse.urlsplit(path).query)
        base = repo_part
        if method != "GET":
            self.writes.append((method, base))
        if base == "user":
            return {"login": self.login_name}
        if m is None:
            raise AssertionError("unknown call %s %s" % (method, path))
        repo, rest = m.group(1), base[len(m.group(0)):].lstrip("/")
        if self.pending.get(repo):              # a fork GitHub is still making
            if method == "GET":
                self.pending[repo] -= 1
            return self._missing(method, path)
        if rest == "" and method == "GET":
            if repo == REG:
                return {"default_branch": "main"}
            if repo in self.forks:
                return {"default_branch": "main", "fork": True, "parent": {"full_name": REG}}
            return self.repos.get(repo)
        if rest == "forks":
            fork = "%s/%s" % (self.login_name, repo.split("/")[1])
            self.forks.setdefault(fork, {"branches": {}})
            self.pending[fork] = self.fork_delay
            return {}
        if rest == "merge-upstream":
            if self.refuse_merge_upstream:
                raise GitHubError("POST %s: %s" % (base, self.refuse_merge_upstream))
            return {}
        if repo != REG and repo not in self.forks and rest.startswith(("git/", "contents/")):
            return self._missing(method, path)
        if rest == "git/ref/heads/main":
            return {"object": {"sha": "head0"}}
        mm = re.fullmatch(r"git/ref/heads/(.+)", rest)
        if mm and method == "GET":
            return {"object": {"sha": "head0"}} if mm.group(1) in self.forks.get(repo, {}).get("branches", {}) else None
        if rest == "git/refs" and method == "POST":
            self.forks[repo]["branches"][body["ref"].split("/", 2)[2]] = {}
            return {}
        mm = re.fullmatch(r"git/refs/heads/(.+)", rest)
        if mm and method == "PATCH":
            if mm.group(1) not in self.forks[repo]["branches"]:
                return self._missing(method, path)
            self.forks[repo]["branches"][mm.group(1)] = {}
            return {}
        mm = re.fullmatch(r"contents/(.+)", rest)
        if mm and method == "GET":
            ref = q.get("ref", ["main"])[0]
            data = self._blob(repo, mm.group(1), ref)
            return None if data is None else {"content": b64(data), "sha": hashlib.sha1(data).hexdigest()}
        if mm and method == "PUT":
            self.forks[repo]["branches"][body["branch"]][mm.group(1)] = base64.b64decode(body["content"])
            return {}
        if rest == "pulls" and method == "GET":
            head, state = q.get("head", [None])[0], q.get("state", ["open"])[0]
            return [p for p in self.prs if (head is None or p["headref"] == head) and (state == "all" or p["state"] == state)]
        if rest == "pulls" and method == "POST":
            if self.no_commits:
                raise GitHubError("POST %s: gh: Validation Failed (HTTP 422); No commits between main and %s" % (base, body["head"]))
            n = len(self.prs) + 1
            pr = {"number": n, "state": "open", "merged": False, "html_url": "https://github.com/%s/pull/%d" % (repo, n), "headref": body["head"],
                  "head": {"sha": "pr%d" % n}, "title": body["title"], "body": body["body"]}
            self.prs.append(pr)
            return pr
        mm = re.fullmatch(r"pulls/(\d+)/files", rest)
        if mm and method == "GET":
            return [{"filename": f, "status": "added"} for f in sorted(self.pr_files(int(mm.group(1))))]
        mm = re.fullmatch(r"pulls/(\d+)", rest)
        if mm:
            pr = self.prs[int(mm.group(1)) - 1]
            if method == "PATCH":
                pr.update(title=body["title"], body=body["body"])
            return pr
        mm = re.fullmatch(r"commits/(.+)/check-runs", rest)
        if mm:
            return {"check_runs": self.checks.get(mm.group(1), [])}
        if rest == "releases/tags/index":
            return self.index
        mm = re.fullmatch(r"releases/tags/(.+)", rest)
        if mm and method == "GET":
            tag = urllib.parse.unquote(mm.group(1))
            for r in self.advisory_releases:
                if repo == r["repo"] and r["tag_name"] == tag:
                    return r
            return self.releases.get((repo, tag))
        raise AssertionError("unknown call %s %s" % (method, path))

    # --- helpers of the tests
    def pr_files(self, n=1):
        """{path: bytes} of the branch of pull request n in its fork."""
        pr = self.prs[n - 1]
        owner, branch = pr["headref"].split(":", 1)
        return dict(self.forks["%s/registry" % owner]["branches"][branch])


class FakeChannel(FakeGitHub):
    """A release channel (any repository's releases, paged as GitHub pages them), without the Registry."""

    def call(self, method, path, body=None):
        repo_part = path.split("?")[0]
        m = re.match(r"repos/([^/]+/[^/]+)/(.*)", repo_part)
        if m and m.group(1) in self.down:
            raise GitHubError("%s %s: could not resolve host" % (method, repo_part))
        if method != "GET":
            self.writes.append((method, repo_part))
        q = urllib.parse.parse_qs(urllib.parse.urlsplit(path).query)
        repo, rest = m.group(1), m.group(2)
        if rest == "releases" and method == "GET":
            size, page = int(q.get("per_page", ["30"])[0]), int(q.get("page", ["1"])[0])
            return [r for r in self.advisory_releases if r["repo"] == repo][(page - 1) * size:page * size]
        if rest == "releases" and method == "POST":
            rel = {"repo": repo, "tag_name": body["tag_name"], "body": body["body"], "draft": False, "make_latest": body.get("make_latest"),
                   "html_url": "https://github.com/%s/releases/tag/%s" % (repo, body["tag_name"])}
            self.advisory_releases.append(rel)
            return rel
        mm = re.fullmatch(r"releases/tags/(.+)", rest)
        if mm and method == "GET":
            return next((r for r in self.advisory_releases if r["repo"] == repo and r["tag_name"] == urllib.parse.unquote(mm.group(1))), None)
        raise AssertionError("unknown call %s %s" % (method, path))


def restore_registry():
    """The work copy of the Registry's default branch as the checkout has it."""
    work = _work["path"]
    shutil.rmtree(os.path.join(work, "cores"))
    shutil.copytree(os.path.join(CHECKOUT, "cores"), os.path.join(work, "cores"))
    for f in ("maintainers.toml", "core-ids.toml"):
        shutil.copyfile(os.path.join(CHECKOUT, f), os.path.join(work, f))


def add_maintainer(login, pub, person=None):
    with open(os.path.join(_work["path"], "maintainers.toml"), "a") as f:
        f.write('\n[[maintainer]]\nlogin = "%s"\n%skey = "%s"\n' % (login, 'person = "%s"\n' % person if person else "", pub))


def add_core_id(cid, who):
    with open(os.path.join(_work["path"], "core-ids.toml"), "a") as f:
        f.write('%s = "%s"\n' % (cid, who))


def make_key(folder, login="alice", name="key"):
    d = os.path.join(folder, name)
    os.makedirs(d)
    k = registry.new_key(d, login)
    return k, registry.public_key(k)


def sdk_of(folder):
    """sdk-X.Y.Z of the one SDK tarball in a folder."""
    return "sdk-" + next(re.fullmatch(r"trx64-sdk-(.+)\.tar\.gz", n).group(1) for n in os.listdir(folder) if re.fullmatch(r"trx64-sdk-.+\.tar\.gz", n))


def parse(argv):
    return cli.parser().parse_args(argv)


def in_folder(test, folder):
    """The test runs with folder as the current directory (where publish reads trx64.toml)."""
    old = os.getcwd()
    os.makedirs(folder, exist_ok=True)
    os.chdir(folder)
    test.addCleanup(os.chdir, old)


class Base(unittest.TestCase):
    def setUp(self):
        restore_registry()
        self.tmp = support.tempdir(self)
        in_folder(self, os.path.join(self.tmp, "project"))
        self.gh = FakeGitHub()
        self.T = _work["tools"]
        self.fx = _work["fx"]
        self.keyfile, self.pub = make_key(self.tmp)
        sleep = mock.patch("time.sleep")       # the waits for a new fork (this module's and publish_entry's)
        self.sleeps = sleep.start()
        self.addCleanup(sleep.stop)

    def settings(self, **registry_keys):
        """A trx64.toml in the project folder, as CoreExample writes it: [fork] cores, [releases], [registry]."""
        cores = registry_keys.pop("cores", ["demo"])
        release_repo = registry_keys.pop("release_repository", "")
        lines = ["[fork]", "cores = %s" % json.dumps(cores), "", "[releases]", "repository = %s" % json.dumps(release_repo), "", "[registry]",
                 "publish = true", 'repository = "trx64-mc/registry"'] + ["%s = %s" % (k, json.dumps(v)) for k, v in registry_keys.items()]
        wr(os.path.join(os.getcwd(), "trx64.toml"), "\n".join(lines) + "\n")

    def cor(self, cid="demo", version="1.0.0", **kw):
        return self.fx.make_cor(cid, version, **kw)

    def run_publish(self, *extra, gh=None, ask=None, tag="v1.0.0"):
        args = parse(["publish", "--release", tag, "--registry-checkout", _work["path"], "--key", self.keyfile] + list(extra))
        return silent(registry.publish_cmd, args, gh=gh or self.gh, ask=ask or (lambda q: True))[0]

    def run_register(self, *extra, gh=None, ask=None, key=None):
        args = parse(["register", "--registry-checkout", _work["path"], "--key", key or os.path.join(self.tmp, "newkey", "k")] + list(extra))
        return silent(registry.register_cmd, args, gh=gh or self.gh, ask=ask or (lambda q: True))[0]

    @staticmethod
    def check(r, cid):
        return next((c for c in r.checks if c["id"] == cid), None)


@needs_registry
class TestS1Register(Base):
    def test_s01_dry_run_previews_login_fingerprint_destination_permissions_and_writes_nothing(self):
        key = os.path.join(self.tmp, "fresh", "k")
        r = self.run_register("--dry-run", key=key)
        self.assertEqual(r.exit_code(), 0, r.to_dict())
        d = r.data
        self.assertEqual((d["login"], d["state"]), ("alice", "dry-run"))
        self.assertTrue(d["key"]["fingerprint"].startswith("SHA256:"))
        self.assertTrue(d["key"]["new"])
        self.assertIn(REG, self.check(r, "destination")["message"])
        self.assertIn("public_repo", self.check(r, "permissions")["message"])
        # every remote write is listed: fork, sync, branch, file, pull request
        self.assertEqual([(p["method"], p["path"]) for p in d["plan"]], [
            ("POST", "repos/%s/forks" % REG), ("POST", "repos/alice/registry/merge-upstream"), ("POST", "repos/alice/registry/git/refs"),
            ("PUT", "repos/alice/registry/contents/maintainers.toml"), ("POST", "repos/%s/pulls" % REG)])
        self.assertEqual(self.gh.writes, [])
        self.assertFalse(os.path.exists(key), "a dry run keeps no key")
        # L1: the fingerprint is of a preview key, not of the key that will be registered
        self.assertTrue(d["key"]["preview"])
        self.assertIn("for this preview only", self.check(r, "key")["message"])

    def test_s01_cancellation_leaves_no_remote_change_and_no_key(self):
        key = os.path.join(self.tmp, "fresh", "k")
        r = self.run_register(ask=lambda q: False, key=key)
        self.assertEqual(r.data["state"], "cancelled")
        self.assertEqual((self.gh.writes, self.gh.prs, self.gh.forks), ([], [], {}))
        self.assertFalse(os.path.exists(key))

    def test_s01_a_submitted_request_stays_pending_until_the_team_approves(self):
        key = os.path.join(self.tmp, "fresh", "k")
        r = self.run_register(key=key)
        self.assertEqual((r.exit_code(), r.data["state"], r.data["registration"]), (0, "submitted", "pending"))
        # the fork branch holds the Registry's own text plus one table for alice with the PUBLIC key, and it passes the Registry's parser
        text = self.gh.pr_files()["maintainers.toml"].decode()
        maint, errs = self.T.mergepolicy.parse_maintainers(text)
        self.assertEqual(errs, [])
        self.assertTrue(registry.same_key(maint["alice"]["key"], r.data["key"]["public"]))
        self.assertTrue(text.startswith(rd(os.path.join(CHECKOUT, "maintainers.toml"), "r")), "every other line stays")
        # the default branch is the trust source and has not changed
        self.assertNotIn("alice", rd(os.path.join(_work["path"], "maintainers.toml"), "r"))
        # again: pending, the same pull request, no write
        n = len(self.gh.writes)
        r2 = self.run_register(key=key)
        self.assertEqual((r2.data["registration"], r2.data["pull_request"]), ("pending", r.data["pull_request"]))
        self.assertEqual(len(self.gh.writes), n)
        # approved by the team (the default branch lists the key)
        add_maintainer("alice", r.data["key"]["public"])
        r3 = self.run_register(key=key)
        self.assertEqual(r3.data["registration"], "approved")
        self.assertEqual(len(self.gh.writes), n)

    def test_s01_only_public_material_is_shown_and_an_existing_key_is_reused_untouched(self):
        before = rd(self.keyfile)
        r = self.run_register("--dry-run", key=self.keyfile)
        self.assertFalse(r.data["key"]["new"])
        self.assertIn("reused", self.check(r, "key")["message"])
        shown = json.dumps(r.to_dict())
        private = rd(self.keyfile, "r")
        self.assertNotIn("PRIVATE KEY", shown)
        self.assertNotIn(private.strip().splitlines()[1], shown)
        r = self.run_register(key=self.keyfile)
        self.assertEqual(rd(self.keyfile), before, "an existing key is never overwritten")
        # a fresh key goes to the place only when none is there, mode 600
        fresh = os.path.join(self.tmp, "x", "k")
        self.run_register(key=fresh, gh=FakeGitHub(login="carol"))
        self.assertEqual(stat.S_IMODE(os.stat(fresh).st_mode), 0o600)

    def test_s01_another_key_of_the_same_login_is_never_replaced_silently(self):
        other, otherpub = make_key(self.tmp, name="other")
        add_maintainer("alice", otherpub)
        with self.assertRaises(InputError):
            self.run_register(key=self.keyfile)
        self.assertEqual(self.gh.writes, [])
        r = self.run_register("--replace-key", key=self.keyfile)
        self.assertEqual(r.data["state"], "submitted")
        self.assertTrue(registry.same_key(self.T.mergepolicy.parse_maintainers(self.gh.pr_files()["maintainers.toml"].decode())[0]["alice"]["key"], self.pub))

    def test_s01_missing_login_scope_or_example_repository_stops_before_any_write(self):
        for gh in (FakeGitHub(login=None), FakeGitHub(scopes=("read:org",)), FakeGitHub(project="trx64-mc/core-example")):
            r = self.run_register(gh=gh)
            self.assertEqual(r.exit_code(), 1, r.to_dict())
            self.assertEqual(gh.writes, [])

    def test_s01_registry_down_changes_nothing(self):
        gh = FakeGitHub()
        gh.down.add(REG)
        r = self.run_register(gh=gh)
        self.assertIsNotNone(self.check(r, "registry-unreachable"))
        self.assertEqual(gh.writes, [])


@needs_registry
class PublishBase(Base):
    def listed_alice(self):
        add_maintainer("alice", self.pub)

    def release(self, cid="demo", version="1.0.0", tag="v1.0.0", gh=None, **kw):
        gh = gh or self.gh
        blob = self.cor(cid, version, **kw)
        gh.add_release(gh.project, tag, {cid + ".cor": blob})
        return blob

    def decide(self, files, author="alice", base=None):
        """The Registry's own checkpr (with its downloads and release lookups, which the CLI leaves to its own checks) and mergepr on the files
        (a head made of the work copy plus the files)."""
        gh = self.gh
        ck = type("C", (), {"path": _work["path"], "tools": self.T})()
        return registry._prediction(gh, ck, registry.Releases(gh, gh.project, self.T.publish_entry.FetchError), files, author, "main", offline=False)


@needs_registry
class TestS2UnlistedAuthor(PublishBase):
    def test_s02_an_unlisted_author_is_submitted_but_never_merged_automatically(self):
        self.release()
        r = self.run_publish("--dry-run")
        self.assertEqual(r.exit_code(), 0, r.to_dict())
        self.assertFalse(r.data["prediction"]["merge"])
        self.assertIn("author alice is not in maintainers.toml", "\n".join(r.data["prediction"]["reasons"]))
        self.assertEqual(r.data["prediction"]["checks"], [], "the release itself is valid")
        self.assertEqual(self.gh.writes, [])
        r = self.run_publish()
        self.assertEqual(r.data["state"], "submitted")
        self.assertIn("waits for the team", self.check(r, "submission")["message"])

    def test_s02_adding_the_own_key_in_the_same_pull_request_does_not_make_it_trusted(self):
        self.release()
        r = self.run_publish("--dry-run")
        files = {"cores/demo.toml": r.data["entry_text"]["demo"].encode(), "maintainers.toml":
                 rd(os.path.join(_work["path"], "maintainers.toml"), "r").encode() + ('\n[[maintainer]]\nlogin = "alice"\nkey = "%s"\n' % self.pub).encode()}
        files["cores/demo.toml.sig"] = rd(registry.sign_file(self._write("demo.toml", r.data["entry_text"]["demo"]), self.keyfile))
        p = self.decide(files)
        self.assertFalse(p["merge"])
        self.assertTrue(any("maintainers.toml changes" in x for x in p["reasons"]), p["reasons"])

    def _write(self, name, text):
        p = os.path.join(self.tmp, name)
        wr(p, text)
        return p


@needs_registry
class TestS3Trusted(PublishBase):
    def test_s03_an_approved_human_with_a_free_id_merges_by_itself_and_the_signature_verifies(self):
        self.listed_alice()
        self.release("freshcore")
        r = self.run_publish("--dry-run")
        self.assertEqual((r.data["prediction"]["checks"], r.data["prediction"]["merge"], r.data["prediction"]["reasons"]), ([], True, []))
        r = self.run_publish()
        self.assertEqual(r.data["state"], "submitted")
        files = self.gh.pr_files()
        self.assertEqual(sorted(files), ["cores/freshcore.toml", "cores/freshcore.toml.sig"])
        self.assertTrue(self.T.sigverify.verify(files["cores/freshcore.toml"], files["cores/freshcore.toml.sig"], "alice", self.pub))
        self.assertEqual(self.T.entry.validate(files["cores/freshcore.toml"].decode(), "cores/freshcore.toml")[1], [])

    def test_s03_a_mapped_bot_submits_for_its_person_and_merges_by_itself(self):
        bot = "trx64-test-publisher[bot]"
        add_maintainer(bot, self.pub, person="alice")
        add_core_id("ownedbyalice", "alice")
        gh = FakeGitHub(login=bot)
        gh.project = "alice/demo"
        self.release("ownedbyalice", gh=gh)
        r = self.run_publish("--dry-run", gh=gh)
        self.assertEqual((r.data["prediction"]["merge"], r.data["prediction"]["checks"]), (True, []), r.data["prediction"])
        self.assertIn("as maintainer alice", self.check(r, "maintainer")["message"])
        r = self.run_publish(gh=gh)
        entry = gh.pr_files()["cores/ownedbyalice.toml"].decode()
        self.assertIn('maintainer = "alice"', entry)

    def test_s03_workflow_text_the_registrys_merge_job_names_the_head_the_checks_ran_on(self):
        # a text assertion on the Registry's check.yml, not a run of it
        yml = rd(os.path.join(CHECKOUT, ".github", "workflows", "check.yml"), "r")
        self.assertIn('--match-head-commit "$PR_SHA"', yml)
        self.assertIn("PR_SHA: ${{ github.event.pull_request.head.sha }}", yml)
        self.assertIn("needs.decide.outputs.merge == 'true'", yml)


@needs_registry
class TestS4Refused(PublishBase):
    def entry_files(self, **kw):
        r = self.run_publish("--dry-run", **kw)
        self.assertEqual(r.exit_code(), 0, r.to_dict())
        text = r.data["entry_text"]
        out = {}
        for cid, t in text.items():
            p = os.path.join(self.tmp, cid + ".toml")
            wr(p, t)
            out["cores/%s.toml" % cid] = t.encode()
            out["cores/%s.toml.sig" % cid] = rd(registry.sign_file(p, self.keyfile))
        return out

    def merge_reasons(self, files, author="alice"):
        p = self.decide(files, author)
        return p["merge"], "\n".join(p["reasons"]), p["checks"]

    def test_s04_an_occupied_id_a_revoked_maintainer_and_a_mismatched_person_never_merge(self):
        self.listed_alice()
        add_core_id("taken", "bob")
        self.release("taken")
        ok, why, _ = self.merge_reasons(self.entry_files())
        self.assertFalse(ok)
        self.assertIn("core-ids.toml gives this core to bob", why)
        # a free id the entry of another person holds: the entry on the default branch names bob
        restore_registry()
        self.listed_alice()
        self.release("demo")
        self.settings(maintainer="bob")
        r = self.run_publish("--dry-run")
        self.assertFalse(r.data["prediction"]["merge"])
        self.assertIn("names maintainer bob, not alice", "\n".join(r.data["prediction"]["reasons"]))
        # revoked: the table is gone from the default branch
        os.remove("trx64.toml")
        restore_registry()
        r = self.run_publish("--dry-run")
        self.assertIn("not in maintainers.toml", "\n".join(r.data["prediction"]["reasons"]))
        self.assertFalse(r.data["prediction"]["merge"])

    def test_s04_a_signature_by_another_key_does_not_verify_and_waits(self):
        other, _ = make_key(self.tmp, name="other")
        self.listed_alice()
        self.release()
        args = ["--dry-run", "--key", other]
        r = silent(registry.publish_cmd, parse(["publish", "--release", "v1.0.0", "--registry-checkout", _work["path"]] + args), gh=self.gh)[0]
        self.assertFalse(r.data["prediction"]["merge"])
        self.assertIn("signature does not verify", "\n".join(r.data["prediction"]["reasons"]))

    def test_s04_a_host_entry_never_merges(self):
        self.listed_alice()
        text = self.fx.entry_text(cid="host-demo", kind="host", maintainer="alice", repo="alice/demo", parts={"t50": {"url": "https://github.com/alice/demo/releases/download/v1.0.0/demo.txu"}})
        p = os.path.join(self.tmp, "host-demo.toml")
        wr(p, text)
        files = {"cores/host-demo.toml": text.encode(), "cores/host-demo.toml.sig": rd(registry.sign_file(p, self.keyfile))}
        ok, why, _ = self.merge_reasons(files)
        self.assertFalse(ok)
        self.assertIn("an entry of the kind host is Alex's", why)

    def test_s04_workflow_text_a_different_head_is_a_different_merge_the_registry_pins_it(self):
        # the merge command of the Registry's workflow names the head sha the checks ran on; GitHub refuses it when the head moved (workflow text, not run here)
        yml = rd(os.path.join(CHECKOUT, ".github", "workflows", "check.yml"), "r")
        self.assertRegex(yml, r'gh pr merge "\$PR_NUMBER" --squash --delete-branch --match-head-commit "\$PR_SHA"')

    def test_s04_a_wrong_artifact_hash_url_target_draft_or_prerelease_fails_its_technical_check(self):
        self.listed_alice()
        self.release()
        files = self.entry_files()
        entry = files["cores/demo.toml"].decode()
        url = re.search(r'url = "([^"]+)"', entry).group(1)

        def checks(text, **kw):
            f = dict(files)
            f["cores/demo.toml"] = text.encode()
            return "\n".join(self.decide(f)["checks"])

        # hash: the file at the url is not the one the entry names
        self.gh.assets[url] = self.gh.assets[url] + b"x"
        self.assertIn("sha256: the entry says", checks(entry))
        self.gh.assets[url] = self.gh.assets[url][:-1]
        self.assertEqual(checks(entry), "")
        # target and url
        self.assertIn(".cfw files are not in the registry", checks(entry.replace("demo.cor", "demo.cfw")))
        self.assertIn("url: must be exactly", checks(entry.replace(url, url + "?x=1")))
        # draft and pre-release: the Registry's release rule
        for flag in ("draft", "prerelease"):
            self.gh.releases[("alice/demo", "v1.0.0")][flag] = True
            self.assertIn("full releases only", checks(entry), flag)
            self.gh.releases[("alice/demo", "v1.0.0")][flag] = False
        # and the CLI itself refuses to go on from such a release
        self.gh.releases[("alice/demo", "v1.0.0")]["prerelease"] = True
        r = self.run_publish("--dry-run")
        self.assertEqual((r.exit_code(), self.check(r, "release")["status"]), (1, "failed"))
        self.assertEqual(self.gh.writes, [])

    def test_s04_a_release_whose_sums_do_not_match_its_file_is_refused_by_the_cli(self):
        blob = self.cor()
        self.gh.add_release("alice/demo", "v1.0.0", {"demo.cor": blob}, sums=("%s  demo.cor\n" % ("0" * 64)).encode())
        r = self.run_publish("--dry-run")
        self.assertEqual((r.exit_code(), self.check(r, "release-invalid")["status"]), (1, "failed"))
        self.assertIn("SHA256SUMS says", self.check(r, "release-invalid")["message"])


@needs_registry
class TestS5Readers(PublishBase):
    def packed_with(self, tarball, *a, **kw):
        with registry.reader(self.T, tarball):
            self.fx._pack.cache_clear()
            try:
                return self.fx.make_cor(*a, **kw)
            finally:
                self.fx._pack.cache_clear()

    def publish_dry(self, *extra):
        r = self.run_publish("--dry-run", *extra)
        return r, ("reader-unavailable", "artifact-invalid", "release-invalid")

    @needs_old_sdk
    def test_s05_an_artifact_of_an_older_sdk_and_a_custom_built_one_pass_the_same_checks(self):
        old = self.packed_with(SDK_OLD, "oldcore", "1.0.0")
        custom = self.fx.make_cor("handbuilt", "2.1.0", manifest_edit=lambda m: m.update(name="Hand built", extra_note="no template involved"))
        self.gh.add_release("alice/demo", "v1.0.0", {"oldcore.cor": old})
        self.gh.add_release("alice/demo", "v2.1.0", {"handbuilt.cor": custom})
        for tag, cid in (("v1.0.0", "oldcore"), ("v2.1.0", "handbuilt")):
            r = self.run_publish("--dry-run", "--reader", SDK_OLD, tag=tag)
            self.assertEqual(r.exit_code(), 0, r.to_dict())
            self.assertEqual((r.data["entries"][0]["id"], r.data["prediction"]["checks"]), (cid, []))
            for bad in ("reader-unavailable", "artifact-invalid", "release-invalid"):
                self.assertIsNone(self.check(r, bad))

    @needs_old_sdk
    def test_s05_the_next_candidate_reader_gives_the_same_verdict_on_the_same_artifacts(self):
        old = self.packed_with(SDK_OLD, "oldcore", "1.0.0")
        self.gh.add_release("alice/demo", "v1.0.0", {"oldcore.cor": old})
        newest = self.run_publish("--dry-run", "--reader", os.path.join(CHECKOUT, ".sdk"), tag="v1.0.0")
        candidate = self.run_publish("--dry-run", "--reader", SDK_OLD, tag="v1.0.0")
        self.assertEqual((newest.exit_code(), candidate.exit_code()), (0, 0))
        self.assertEqual(newest.data["entries"], candidate.data["entries"])
        # each ran on the reader it names: the newest (the checkout's .sdk) and the candidate (--reader)
        self.assertEqual((newest.data["reader"], candidate.data["reader"]), (sdk_of(os.path.join(CHECKOUT, ".sdk")), sdk_of(SDK_OLD)))
        self.assertNotEqual(newest.data["reader"], candidate.data["reader"], "the fixtures hold two different SDK versions")
        # a later publish without --reader runs no SDK code at all
        later = self.run_publish("--dry-run", tag="v1.0.0")
        self.assertEqual((later.exit_code(), later.data["reader"]), (0, None))

    def test_s05_a_publish_without_reader_runs_no_sdk_code(self):
        self.release()
        calls = []
        # the command loads its own copy of the tools: patch the doors on that copy
        orig_load = registry.tools_of

        @contextlib.contextmanager
        def watched(checkout):
            with orig_load(checkout) as t:
                t.sdktools.ready = lambda *a, **k: calls.append("ready") or self.fail("sdktools.ready ran")
                t.sdktools.call = lambda *a, **k: calls.append("call") or self.fail("sdktools.call ran")
                yield t
        with mock.patch.object(registry, "tools_of", watched):
            r = self.run_publish("--dry-run")
        self.assertEqual((r.exit_code(), calls), (0, []), r.to_dict())
        self.assertIsNone(r.data["reader"])
        self.assertEqual(self.check(r, "reader")["status"], "notice")
        self.assertIn("no SDK code ran", self.check(r, "reader")["message"])
        self.assertEqual(r.data["prediction"]["checks"], [])
        self.assertNotIn("forbid", _work["tools"].sdktools._loaded)

    def test_s05_an_unavailable_reader_is_not_reported_as_invalid_bytes_and_bad_bytes_are_not_a_reader_problem(self):
        self.release()
        r = self.run_publish("--dry-run", "--reader", os.path.join(self.tmp, "nowhere"))
        self.assertEqual(r.exit_code(), 1)
        self.assertEqual(self.check(r, "reader-unavailable")["status"], "failed")
        self.assertIsNone(self.check(r, "artifact-invalid"))
        gh = FakeGitHub()
        gh.add_release("alice/demo", "v1.0.0", {"demo.cor": self.cor()[:-40]})
        r = self.run_publish("--dry-run", gh=gh)
        self.assertEqual(r.exit_code(), 1)
        self.assertEqual(self.check(r, "artifact-invalid")["status"], "failed")
        self.assertIsNone(self.check(r, "reader-unavailable"))
        self.assertEqual(self.run_publish("--dry-run").exit_code(), 0, "the newest reader is in place again")


@needs_registry
class TestS6Retry(PublishBase):
    def snapshot(self):
        return repr(sorted(self.gh.releases.items())), {u: sha(b) for u, b in self.gh.assets.items()}

    def test_s06_registry_downtime_leaves_the_release_alone_and_the_retry_submits_once(self):
        self.listed_alice()
        self.release()
        before = self.snapshot()
        self.gh.down.add(REG)
        r = self.run_publish()
        self.assertEqual((r.exit_code(), r.data["state"]), (1, "published"))
        self.assertIsNotNone(self.check(r, "registry-unreachable"))
        self.assertEqual((self.gh.writes, self.snapshot()), ([], before))
        self.gh.down.clear()
        r1 = self.run_publish()
        self.assertEqual(r1.data["state"], "submitted")
        writes = len(self.gh.writes)
        r2 = self.run_publish()
        self.assertEqual(r2.data["pull_request"], r1.data["pull_request"])
        self.assertIn("is reused, nothing is sent again", self.check(r2, "submission")["message"])
        self.assertEqual((len(self.gh.writes), len(self.gh.prs), self.snapshot()), (writes, 1, before))

    def test_s06_a_downtime_in_the_middle_is_reported_and_the_repeat_continues(self):
        self.listed_alice()
        self.release()
        orig = self.gh.call
        calls = {"n": 0}

        def flaky(method, path, body=None):
            if method == "PUT":
                calls["n"] += 1
                if calls["n"] == 2:
                    raise GitHubError("PUT contents: HTTP 502")
            return orig(method, path, body)
        self.gh.call = flaky
        r = self.run_publish()
        self.assertEqual(self.check(r, "registry-unreachable")["status"], "failed")
        self.assertEqual(self.gh.prs, [])
        self.gh.call = orig
        r = self.run_publish()
        self.assertEqual((r.data["state"], len(self.gh.prs)), ("submitted", 1))

    def test_s06_the_state_is_reported_as_the_pull_request_moves(self):
        self.listed_alice()
        self.release()
        url = self.run_publish().data["pull_request"]
        pr = self.gh.prs[0]
        self.assertEqual(self.run_publish().data["state"], "submitted", "no check ran yet")
        self.gh.checks["pr1"] = [{"name": "check", "status": "in_progress"}]
        self.assertEqual(self.run_publish().data["state"], "submitted")
        self.gh.checks["pr1"] = [{"name": "check", "status": "completed", "conclusion": "success"}, {"name": "decide", "status": "completed", "conclusion": "success"}]
        self.assertEqual(self.run_publish().data["state"], "waiting")
        self.gh.checks["pr1"] = [{"name": "check", "status": "completed", "conclusion": "failure"}]
        r = self.run_publish()
        self.assertEqual((r.data["state"], r.exit_code()), ("rejected", 1))
        self.assertIn("failed checks: check", self.check(r, "submission")["message"])
        pr.update(merged=True, state="closed")
        # a merged request: its branch is closed, the entry is on the default branch: listed (merged), and in the index when the index has it
        entry = self.gh.pr_files()
        os.makedirs(os.path.join(_work["path"], "cores"), exist_ok=True)
        for k, v in entry.items():
            wr(os.path.join(_work["path"], k), v)
        r = self.run_publish()
        self.assertEqual((r.data["state"], r.exit_code()), ("merged", 0))
        e = r.data["entries"][0]
        idx = json.dumps({"format": 1, "part": e["part"], "entries": [{"id": e["id"], "version": e["version"], "sha256": e["sha256"]}]}).encode()
        iurl = "https://github.com/%s/releases/download/index/index-%s.json" % (REG, e["part"])
        self.gh.assets[iurl] = idx
        self.gh.index = {"assets": [{"name": "index-%s.json" % e["part"], "browser_download_url": iurl}]}
        r = self.run_publish()
        self.assertEqual((r.data["state"], r.exit_code()), ("indexed", 0))
        self.assertEqual(url, "https://github.com/%s/pull/1" % REG)

    def test_s06_a_closed_request_is_told_and_a_new_one_needs_the_go(self):
        self.listed_alice()
        self.release()
        self.run_publish()
        self.gh.prs[0].update(state="closed")
        r = self.run_publish("--dry-run")
        self.assertIn("earlier pull request", self.check(r, "earlier-submission")["message"])
        self.assertIn("closed without a merge", self.check(r, "earlier-submission")["message"])
        n = len(self.gh.writes)
        r = self.run_publish(ask=lambda q: False)
        self.assertEqual((r.data.get("pull_request"), len(self.gh.writes)), (None, n))

    def test_s06_a_different_digest_for_the_same_version_needs_review_and_is_not_resigned(self):
        self.listed_alice()
        self.release()
        self.run_publish()
        writes = len(self.gh.writes)
        # the release was rebuilt under the same tag and version: another file
        self.gh.replace_asset("alice/demo", "v1.0.0", "demo.cor", self.fx.make_cor("demo", "1.0.0", manifest_edit=lambda m: m.update(name="Rebuilt")))
        r = self.run_publish()
        self.assertIsNotNone(self.check(r, "digest-conflict"), r.checks)
        self.assertEqual(r.exit_code(), 1)
        self.assertIn("needs review", self.check(r, "digest-conflict")["message"])
        self.assertEqual(len(self.gh.writes), writes)
        self.assertEqual(len(self.gh.prs), 1)

    def batch(self, new, old):
        """One release v1.0.0 holding `new` (1.0.0) and `old` (2.0.0), in the file order of the names; returns the .cor of `old`."""
        files = {new + ".cor": self.cor(new, "1.0.0"), old + ".cor": self.cor(old, "2.0.0")}
        self.gh.add_release(self.gh.project, "v1.0.0", files)
        return files

    def rebuilt(self, cid):
        self.gh.replace_asset("alice/demo", "v1.0.0", cid + ".cor", self.fx.make_cor(cid, "2.0.0", manifest_edit=lambda m: m.update(name="Rebuilt")))

    def test_s06_a_conflict_anywhere_in_a_multi_core_batch_is_a_digest_conflict(self):
        for new, old in (("aaa", "zzz"), ("zzz", "aaa")):
            with self.subTest(new=new, old=old):
                self.setUp()
                self.listed_alice()
                self.batch(new, old)
                text = self.run_publish("--dry-run").data["entry_text"][old]
                wr(os.path.join(_work["path"], "cores", old + ".toml"), text)
                self.rebuilt(old)
                r = self.run_publish()
                m = self.check(r, "digest-conflict")
                self.assertIsNotNone(m, r.checks)
                self.assertEqual(r.exit_code(), 1)
                self.assertIn("%s (" % old, m["message"])
                self.assertIn("2.0.0", m["message"])
                self.assertIsNone(self.check(r, "signature"))
                self.assertEqual((self.gh.writes, self.gh.prs), ([], []))

    def test_s06_the_open_pull_request_compares_every_entry_with_its_own_digest(self):
        for new, old in (("aaa", "zzz"), ("zzz", "aaa")):
            with self.subTest(new=new, old=old):
                self.setUp()
                self.listed_alice()
                self.batch(new, old)
                r1 = self.run_publish()
                self.assertEqual(r1.data["state"], "submitted")
                writes, prs = list(self.gh.writes), repr(self.gh.prs)
                self.rebuilt(old)
                r = self.run_publish()
                m = self.check(r, "digest-conflict")
                self.assertIsNotNone(m, r.checks)
                self.assertEqual(r.exit_code(), 1)
                self.assertIn("%s (" % old, m["message"])
                self.assertIn("2.0.0", m["message"])
                self.assertIsNone(self.check(r, "signature"))
                self.assertEqual((self.gh.writes, repr(self.gh.prs)), (writes, prs))

    def test_s06_a_version_listed_with_another_digest_needs_review_and_a_listed_one_is_already_listed(self):
        self.listed_alice()
        self.release()
        r = self.run_publish("--dry-run")
        text = r.data["entry_text"]["demo"]
        wr(os.path.join(_work["path"], "cores", "demo.toml"), text)
        r = self.run_publish()
        self.assertEqual((r.exit_code(), r.data["state"]), (0, "merged"))
        self.assertIn("already listed", self.check(r, "listed")["message"])
        self.assertEqual(self.gh.writes, [])
        self.gh.replace_asset("alice/demo", "v1.0.0", "demo.cor", self.fx.make_cor("demo", "1.0.0", manifest_edit=lambda m: m.update(name="Rebuilt")))
        r = self.run_publish()
        self.assertIsNotNone(self.check(r, "digest-conflict"), r.checks)
        self.assertEqual(self.gh.writes, [])


@needs_registry
class TestReviewFindings(PublishBase):
    """The findings of the independent review of T342.06 (H1-H3, M1-M6, L1-L3), each against the fake GitHub and the Registry's own code."""

    def test_h1_a_command_leaves_no_tools_on_the_path_and_no_clone_behind(self):
        self.release()
        r = silent(registry.publish_cmd, parse(["publish", "--release", "v1.0.0", "--key", self.keyfile, "--dry-run"]), gh=self.gh)[0]
        self.assertEqual(r.exit_code(), 0, r.to_dict())
        self.assertEqual(self.check(r, "registry")["status"], "ok")
        self.assertEqual(len(self.gh.clones), 1)
        self.assertFalse(os.path.exists(self.gh.clones[0]), "the clone of the run is removed")
        self.assertFalse([p for p in sys.path if os.path.basename(os.path.realpath(p or ".")) == "tools"], sys.path)
        for n in registry.TOOL_MODULES:      # the names hold what they held before: this module's own copy
            self.assertIs(sys.modules[n], getattr(self.T, n), n)

    def test_m3_a_moved_default_branch_is_told_and_a_broken_tool_is_a_report(self):
        self.release()
        self.gh.head = "f" * 40
        r = silent(registry.publish_cmd, parse(["publish", "--release", "v1.0.0", "--key", self.keyfile, "--dry-run"]), gh=self.gh)[0]
        self.assertEqual((r.exit_code(), self.check(r, "registry")["status"]), (0, "notice"))
        self.assertIn("past the commit %s" % registry.REGISTRY_TESTED[:12], self.check(r, "registry")["message"])
        # a Registry whose tools do not import: a failed check that names it, no traceback
        broken = os.path.join(self.tmp, "broken")
        shutil.copytree(_work["path"], broken)
        wr(os.path.join(broken, "tools", "mergepr.py"), "import nothing_of_this_name\n")
        r = silent(registry.publish_cmd, parse(["publish", "--release", "v1.0.0", "--registry-checkout", broken, "--dry-run"]), gh=self.gh)[0]
        self.assertEqual((r.exit_code(), self.check(r, "registry-failed")["status"]), (1, "failed"))
        self.assertIn("nothing_of_this_name", self.check(r, "registry-failed")["message"])
        self.assertIs(sys.modules["mergepr"], self.T.mergepr)

    def test_h2_two_repositories_with_the_same_tag_never_rewrite_each_others_pull_request(self):
        self.listed_alice()
        self.gh.add_release("alice/demo", "v0.3.5", {"demo.cor": self.cor("demo", "0.3.5")})
        r = self.run_publish(tag="v0.3.5")
        self.assertEqual(r.data["state"], "submitted", r.to_dict())
        before, writes = self.gh.pr_files(1), len(self.gh.writes)
        self.gh.project = "alice/other"
        self.gh.add_release("alice/other", "v0.3.5", {"othercore.cor": self.cor("othercore", "0.3.5")})
        r = self.run_publish(tag="v0.3.5")
        self.assertEqual((r.exit_code(), self.check(r, "branch-in-use")["status"]), (1, "failed"), r.to_dict())
        self.assertIn("demo", self.check(r, "branch-in-use")["message"])
        self.assertEqual((self.gh.pr_files(1), len(self.gh.writes), len(self.gh.prs)), (before, writes, 1))

    def test_m1_state_listed_maintainer_and_release_repository_come_from_trx64_toml(self):
        self.listed_alice()
        self.settings(state="maintained", listed="test", maintainer="alice", release_repository="alice/builds", cores=["demo"])
        self.gh.add_release("alice/builds", "v1.0.0", {"demo.cor": self.cor()})
        r = self.run_publish("--dry-run")
        e = r.data["entries"][0]
        self.assertEqual((e["state"], e["listed"], e["maintainer"], e["repository"]), ("maintained", "test", "alice", "alice/demo"), r.to_dict())
        self.assertTrue(e["url"].startswith("https://github.com/alice/builds/releases/download/v1.0.0/"))
        self.assertIn('listed = "test"', r.data["entry_text"]["demo"])
        self.assertIn("trx64.toml", self.check(r, "settings")["message"])
        # an id that [fork] cores does not name stays experimental and stable, as the pipeline passes it; no [releases] repository: the project's
        self.release()
        self.settings(state="maintained", listed="test", cores=["another"])
        e = self.run_publish("--dry-run").data["entries"][0]
        self.assertEqual((e["state"], e["listed"], e["url"].split("/")[3:5]), ("experimental", "stable", ["alice", "demo"]))

    def test_m1_without_trx64_toml_the_entry_on_the_default_branch_decides(self):
        self.listed_alice()
        self.release()
        text = self.run_publish("--dry-run").data["entry_text"]["demo"]
        text = text.replace('version = "1.0.0"', 'version = "0.9.0"').replace('state = "experimental"', 'state = "maintained"\nlisted = "test"')
        wr(os.path.join(_work["path"], "cores", "demo.toml"), re.sub(r'maintainer = "[^"]*"', 'maintainer = "bob"', text))
        r = self.run_publish("--dry-run")
        e = r.data["entries"][0]
        self.assertEqual((e["state"], e["listed"], e["maintainer"]), ("maintained", "test", "bob"), r.to_dict())
        self.assertIn("names maintainer bob, not alice", "\n".join(r.data["prediction"]["reasons"]))

    def test_h3_m4_a_fork_that_appears_later_is_waited_for_and_a_refused_sync_is_tolerated(self):
        self.gh.fork_delay = 2
        self.gh.refuse_merge_upstream = "gh: refusing to allow an OAuth App to create or update workflow `.github/workflows/check.yml` without `workflow` scope (HTTP 422)"
        r = self.run_register()
        self.assertEqual((r.exit_code(), r.data["state"]), (0, "submitted"), r.to_dict())
        self.assertGreaterEqual(self.sleeps.call_count, 2)
        gh = FakeGitHub()
        gh.fork_delay, gh.refuse_merge_upstream = 2, "gh: There are merge conflicts (HTTP 409)"
        r = self.run_register(gh=gh)
        self.assertEqual(r.data["state"], "submitted", "a diverged fork: the branch starts at the Registry's head anyway")
        # publish: publish_entry.pull_request waits for the fork itself
        gh = FakeGitHub()
        gh.fork_delay = 2
        self.listed_alice()
        self.release(gh=gh)
        r = self.run_publish(gh=gh)
        self.assertEqual(r.data["state"], "submitted", r.to_dict())

    def test_m4_a_repository_named_like_the_fork_that_is_no_fork_of_the_registry_stops_before_any_write(self):
        self.release()
        for parent in (None, {"full_name": "someone/registry"}):
            gh = FakeGitHub()
            gh.repos["alice/registry"] = {"default_branch": "main", "fork": parent is not None, "parent": parent}
            gh.releases, gh.assets = self.gh.releases, self.gh.assets
            for r in (self.run_register(gh=gh), self.run_publish(gh=gh)):
                self.assertEqual((r.exit_code(), self.check(r, "fork")["status"]), (1, "failed"), r.to_dict())
            self.assertEqual(gh.writes, [])

    def test_m4_no_commits_between_is_a_repeat_after_the_merge(self):
        self.listed_alice()
        self.release()
        self.gh.no_commits = True
        r = self.run_publish()
        self.assertEqual((r.exit_code(), r.data["state"]), (0, "merged"), r.to_dict())
        self.assertIn("already holds these files", self.check(r, "submission")["message"])

    def test_m5_an_unavailable_newest_reader_does_not_touch_a_check_on_the_chosen_reader(self):
        self.release()
        with mock.patch.dict(os.environ, {"REGISTRY_SDK_TARBALL": os.path.join(self.tmp, "nowhere")}):
            r = self.run_publish("--dry-run", "--reader", os.path.join(CHECKOUT, ".sdk"))
        self.assertEqual(r.exit_code(), 0, r.to_dict())
        self.assertEqual(r.data["reader"], sdk_of(os.path.join(CHECKOUT, ".sdk")))
        self.assertEqual(r.data["prediction"]["checks"], [])
        for bad in ("reader-unavailable", "registry-checks", "artifact-invalid"):
            self.assertIsNone(self.check(r, bad), bad)

    def test_m6_the_preview_names_the_rewrite_of_an_open_pull_request(self):
        self.listed_alice()
        self.release()
        url = self.run_publish().data["pull_request"]
        self.settings(listed="test")           # the same release, another entry text: the open pull request is rewritten
        r = self.run_publish("--dry-run")
        self.assertEqual([(p["method"], p["path"]) for p in r.data["plan"]], [
            ("POST", "repos/alice/registry/merge-upstream"), ("PATCH", "repos/alice/registry/git/refs/heads/entry-v1.0.0-cores-1"),
            ("PUT", "repos/alice/registry/contents/cores/<id>.toml"), ("PATCH", "repos/%s/pulls/1" % REG)])
        self.assertIn(url, self.check(r, "destination")["message"])

    def test_l3_m6_a_pending_request_with_another_key_is_told_and_replaced_only_with_replace_key(self):
        first = os.path.join(self.tmp, "first", "k")
        url = self.run_register(key=first).data["pull_request"]
        writes = len(self.gh.writes)
        r = self.run_register(key=self.keyfile)
        self.assertEqual((r.data["registration"], self.check(r, "registration")["status"]), ("pending-key-differs", "notice"))
        self.assertIn("--replace-key", self.check(r, "registration")["message"])
        self.assertEqual(len(self.gh.writes), writes)
        r = self.run_register("--replace-key", "--dry-run", key=self.keyfile)
        self.assertEqual([(p["method"], p["path"]) for p in r.data["plan"]], [
            ("POST", "repos/alice/registry/merge-upstream"), ("PATCH", "repos/alice/registry/git/refs/heads/register-alice"),
            ("PUT", "repos/alice/registry/contents/maintainers.toml")])
        r = self.run_register("--replace-key", key=self.keyfile)
        self.assertEqual((r.data["state"], r.data["pull_request"], len(self.gh.prs)), ("submitted", url, 1))
        maint = self.T.mergepolicy.parse_maintainers(self.gh.pr_files()["maintainers.toml"].decode())[0]
        self.assertTrue(registry.same_key(maint["alice"]["key"], self.pub))
        self.assertEqual(self.run_register(key=self.keyfile).data["registration"], "pending")

    def test_l2_a_pub_that_is_not_the_half_of_the_private_key_is_refused(self):
        _, otherpub = make_key(self.tmp, name="other")
        wr(self.keyfile + ".pub", otherpub + "\n")
        with self.assertRaises(InputError):
            self.run_register("--dry-run", key=self.keyfile)
        self.assertEqual(self.gh.writes, [])


class TestS7Advisories(unittest.TestCase):
    """No Registry needed: advisories are releases of the channel (runs in the foundation's CI)."""
    ADV = {"schema": 1, "id": "sdk-2026-12-21-1", "product": "sdk", "title": "Synthetic SDK advisory", "affected": {"min": "0.6.0", "max": "0.6.7"},
           "fixed_in": "0.6.8", "services": ["registry"], "migration": "Run `trx64mc-cli update` and rebuild."}

    def setUp(self):
        self.tmp = support.tempdir(self)
        self.gh = FakeChannel()

    def write_adv(self, adv=None):
        p = os.path.join(self.tmp, "adv.json")
        wr(p, json.dumps(adv or self.ADV))
        return p

    def tree_hash(self, root):
        h = hashlib.sha256()
        for d, _, files in sorted(os.walk(root)):
            for f in sorted(files):
                h.update(os.path.join(d, f).encode() + rd(os.path.join(d, f)))
        return h.hexdigest()

    def test_s07_an_advisory_is_published_retrieved_and_matched_against_the_installed_versions_without_touching_the_project(self):
        project = os.path.join(self.tmp, "project")
        support.write(project, "trx64.toml", "core = 'x'\n")
        support.write(project, "rtl/top.v", "module top; endmodule\n")
        before = self.tree_hash(project)
        pub = silent(registry.publish_advisory_cmd, parse(["publish-advisory", self.write_adv(), "--yes"]), gh=self.gh)[0]
        self.assertEqual((pub.exit_code(), self.gh.writes), (0, [("POST", "repos/%s/releases" % registry.CHANNEL)]))
        tag = self.gh.advisory_releases[0]["tag_name"]
        self.assertEqual(tag, "advisory-sdk-2026-12-21-1")
        self.assertEqual(self.gh.advisory_releases[0]["make_latest"], "false", "an advisory never becomes the channel's latest release")
        self.assertIn("Watch", self.gh.advisory_releases[0]["body"])
        # again: nothing more
        again = silent(registry.publish_advisory_cmd, parse(["publish-advisory", self.write_adv(), "--yes"]), gh=self.gh)[0]
        self.assertEqual((again.exit_code(), len(self.gh.advisory_releases)), (0, 1))
        # a subscribed maintainer retrieves it; the installed version decides what is relevant
        r = silent(registry.advisories_cmd, parse(["advisories", "--installed", "sdk=0.6.5", "--installed", "kit=1.0.0"]), gh=self.gh)[0]
        self.assertEqual([(a["id"], a["relevant"]) for a in r.data["advisories"]], [("sdk-2026-12-21-1", True)])
        self.assertIn("Synthetic SDK advisory", json.dumps(r.to_dict()))
        r = silent(registry.advisories_cmd, parse(["advisories", "--installed", "sdk=0.6.8"]), gh=self.gh)[0]
        self.assertEqual(r.data["advisories"][0]["relevant"], False)
        self.assertNotIn("advisory-sdk-2026-12-21-1", [c["id"] for c in r.checks])
        # the hook `outdated` uses: the same function over the retrieved advisories
        advs = registry.read_advisories(self.gh, registry.CHANNEL)
        self.assertEqual([registry.relevant(a, {"sdk": v}) for a in advs for v in ("0.5.9", "0.6.0", "0.6.7", "0.6.8")], [False, True, True, False])
        self.assertEqual(self.tree_hash(project), before)

    def test_s07_a_malformed_advisory_is_refused_and_a_dry_run_sends_nothing(self):
        for bad in ({"schema": 1, "id": "x", "product": "board", "title": "t", "affected": {"min": "1.0.0"}},
                    {"schema": 1, "id": "x", "product": "sdk", "title": "t", "affected": {}},
                    {"schema": 1, "id": "x", "product": "sdk", "title": "t", "affected": {"min": "one"}}):
            with self.assertRaises(InputError):
                silent(registry.publish_advisory_cmd, parse(["publish-advisory", self.write_adv(bad), "--yes"]), gh=self.gh)
        r = silent(registry.publish_advisory_cmd, parse(["publish-advisory", self.write_adv(), "--dry-run"]), gh=self.gh)[0]
        self.assertEqual((r.exit_code(), self.gh.writes), (0, []))
        r = silent(registry.publish_advisory_cmd, parse(["publish-advisory", self.write_adv()]), gh=self.gh, ask=lambda q: False)[0]
        self.assertEqual(self.gh.writes, [])

    def test_s07_every_page_of_the_channel_is_read(self):
        for n in range(130):
            self.gh.advisory_releases.append({"repo": registry.CHANNEL, "tag_name": "sdk-0.6.%d" % n, "body": "", "draft": False})
        silent(registry.publish_advisory_cmd, parse(["publish-advisory", self.write_adv(), "--yes"]), gh=self.gh)
        self.assertEqual([a["id"] for a in registry.read_advisories(self.gh, registry.CHANNEL)], ["sdk-2026-12-21-1"], "the advisory is on page 2")

    def test_s07_a_pre_release_sorts_before_its_release(self):
        adv = dict(self.ADV, affected={"min": "1.0.0", "max": "2.0.0"})
        self.assertEqual([registry.relevant(adv, {"sdk": v}) for v in ("1.0.0-rc1", "1.0.0", "2.0.0-rc.2", "2.0.0", "2.0.1-rc1")],
                         [False, True, True, True, False])
        self.assertLess(registry._ver("1.0.0-rc.2"), registry._ver("1.0.0-rc.10"))
        self.assertLess(registry._ver("1.0.0-alpha"), registry._ver("1.0.0-alpha.1"))
        self.assertLess(registry._ver("1.0.0-1"), registry._ver("1.0.0-alpha"))
        with self.assertRaises(InputError):
            registry._ver("1.0.0junk")

    def test_s07_a_channel_that_does_not_answer_is_reported(self):
        self.gh.down.add(registry.CHANNEL)
        r = silent(registry.advisories_cmd, parse(["advisories"]), gh=self.gh)[0]
        self.assertEqual((r.exit_code(), r.checks[0]["id"]), (1, "channel"))


class TestAdapterShape(unittest.TestCase):
    """No registry needed: the real adapter and the fake offer the same methods, and the commands are registered."""

    def test_the_fake_has_every_method_of_the_adapter(self):
        real = {n for n in dir(registry.GitHub) if not n.startswith("_")}
        self.assertLessEqual(real, {n for n in dir(FakeGitHub) if not n.startswith("_")})

    def test_the_adapter_uses_gh_and_keeps_no_token(self):
        calls = []

        def run(cmd, **kw):
            calls.append((cmd, kw.get("input")))
            return subprocess.CompletedProcess(cmd, 0, stdout='{"login": "x"}', stderr="")
        gh = registry.GitHub(run=run)
        self.assertEqual(gh.call("PUT", "repos/a/b/contents/f", {"content": "x"}), {"login": "x"})
        self.assertEqual((os.path.basename(calls[0][0][0]), calls[0][0][1:4]), ("gh", ["api", "-X", "PUT"]))
        self.assertFalse(any("token" in " ".join(c[0]).lower() for c in calls))

    def test_a_404_is_none_for_a_get_only_and_other_errors_are_github_errors(self):
        def run(cmd, **kw):
            return subprocess.CompletedProcess(cmd, 1, stdout='{"message": "Not Found"}', stderr="gh: Not Found (HTTP 404)")
        self.assertIsNone(registry.GitHub(run=run).call("GET", "repos/a/b"))
        for method in ("POST", "PUT", "PATCH"):
            with self.assertRaises(GitHubError, msg=method):
                registry.GitHub(run=run).call(method, "repos/a/b/merge-upstream", {})

        def boom(cmd, **kw):
            return subprocess.CompletedProcess(cmd, 1, stdout="", stderr="dial tcp: no such host")
        with self.assertRaises(GitHubError):
            registry.GitHub(run=boom).call("GET", "repos/a/b")

    def test_a_422_carries_githubs_error_messages(self):
        body = {"message": "Validation Failed", "errors": [{"resource": "PullRequest", "code": "custom", "message": "No commits between main and a:b"}]}

        def run(cmd, **kw):
            return subprocess.CompletedProcess(cmd, 1, stdout=json.dumps(body), stderr="gh: Validation Failed (HTTP 422)")
        with self.assertRaises(GitHubError) as e:
            registry.GitHub(run=run).call("POST", "repos/a/b/pulls", {"title": "t"})
        self.assertIn("Validation Failed (HTTP 422)", str(e.exception))
        self.assertIn("No commits between main and a:b", str(e.exception), "publish_entry.pull_request looks for this text")

    def test_login_is_the_active_account_and_another_accounts_problem_does_not_count(self):
        calls = []

        def run(cmd, **kw):
            calls.append(cmd[1:])
            if cmd[1:3] == ["auth", "status"]:       # an inactive account with an expired token
                return subprocess.CompletedProcess(cmd, 1, stdout="", stderr="X Failed to log in to github.com account other")
            return subprocess.CompletedProcess(cmd, 0, stdout="alice\n", stderr="")
        self.assertEqual(registry.GitHub(run=run).login(), "alice")
        self.assertNotIn(["auth", "status"], [c[:2] for c in calls])

        def signed_out(cmd, **kw):
            return subprocess.CompletedProcess(cmd, 4, stdout="", stderr="To get started with GitHub CLI, please run:  gh auth login")
        self.assertIsNone(registry.GitHub(run=signed_out).login())

        def offline(cmd, **kw):
            return subprocess.CompletedProcess(cmd, 1, stdout="", stderr="dial tcp: lookup api.github.com: no such host")
        with self.assertRaises(GitHubError):
            registry.GitHub(run=offline).login()

    def test_the_registry_is_a_fresh_clone_per_run_with_the_tools_of_the_tested_commit(self):
        base = support.tempdir(self)
        src = support.git_repo(os.path.join(base, "trx64-mc", "registry"), {"tools/marker": b"tested\n", "maintainers.toml": b"old\n"})
        tested = support.git(src, "rev-parse", "HEAD").strip()
        support.write(src, "tools/marker", b"newer\n")
        support.write(src, "tools/extra.py", b"x = 1\n")
        support.write(src, "maintainers.toml", b"new\n")
        support.git(src, "add", "-A")
        support.git(src, "commit", "-q", "-m", "later")
        support.git(src, "config", "uploadpack.allowReachableSHA1InWant", "true")     # as GitHub serves a commit by its sha
        with mock.patch.object(registry, "CLONE_URL", "file://" + base + "/%s"):
            gh = registry.GitHub()
            d1, head = gh.checkout("trx64-mc/registry", tested)
            self.addCleanup(shutil.rmtree, d1, True)
            self.assertNotEqual(head, tested)
            self.assertEqual((rd(os.path.join(d1, "tools", "marker")), rd(os.path.join(d1, "maintainers.toml"))), (b"tested\n", b"new\n"),
                             "tools as of the tested commit, data of the head")
            self.assertFalse(os.path.exists(os.path.join(d1, "tools", "extra.py")))
            support.write(d1, "tools/entry.py", b"planted = True\n")
            d2, _ = gh.checkout("trx64-mc/registry", tested)
            self.addCleanup(shutil.rmtree, d2, True)
            self.assertNotEqual(d1, d2)
            self.assertFalse(os.path.exists(os.path.join(d2, "tools", "entry.py")), "nothing of an earlier run is reused")
            d3, head3 = gh.checkout("trx64-mc/registry", head)
            self.addCleanup(shutil.rmtree, d3, True)
            self.assertEqual((head3, rd(os.path.join(d3, "tools", "marker"))), (head, b"newer\n"))

    def test_register_and_publish_are_commands_with_their_options(self):
        a = parse(["publish", "--release", "v1", "--dry-run", "--reader", "x"])
        self.assertEqual((a.command, a.release, a.dry_run, a.reader), ("publish", "v1", True, "x"))
        for gone in ("--maintainer", "--release-repo", "--id", "--state", "--listed"):      # trx64.toml or the Registry's entry says these
            with self.assertRaises(SystemExit), contextlib.redirect_stderr(io.StringIO()):
                parse(["publish", "--release", "v1", gone, "x"])
        self.assertTrue(parse(["register", "--replace-key"]).replace_key)


if __name__ == "__main__":
    unittest.main()
