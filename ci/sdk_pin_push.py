#!/usr/bin/env python3
"""The commit that moves the SDK pin of trx64-mc/core-example after a tag sdk-<version> of this repository published the release (job pin-push of
.github/workflows/sdk.yml). PROVENANCE: TRX64U-MultiCore ci/sdk_pin_push.py (GPL-3.0-or-later, commit ddeb30a9c, T303 D10). Changed: the pin alone, from
this repository (tools/sdk_pin.py <release> --repository trx64-mc/sdk-foundation in the example); MultiCore's sync of its files into the example
(tools/sync_from_multicore.py) is not part of this commit (T334 D1: the example keeps taking its gateware blocks from MultiCore by hand until the kit exists).
No pull request and no merge step (Alex, 2026-12-16: "When we make an SDK release, it shall apply automatically at the next build."); forks take the commit
with their next merge of upstream.

  ci/sdk_pin_push.py --release sdk-<version> --sha FULL-SHA
    one commit on main of trx64-mc/core-example: its own tools/sdk_pin.py <release> --repository <this repository>. A push made with an App token starts the
    example's workflows by itself.

The push: an installation token of the organization's GitHub App trx64-mc-publisher (REGISTRY_APP_ID, REGISTRY_APP_KEY) for trx64-mc/core-example alone,
contents write; the actor is that App, to refs/heads/main, which the App bypasses in that repository's ruleset. A push rejected as non-fast-forward is
repeated on the new head: fetch, redo the change, push, at most 3 times. Without the App's credential the push is skipped with a warning; a failure is an
error: the release is published either way and the pin is moved by hand. A pin that already names the release makes no commit. Exit 1 only when the push
had a credential and failed.
"""
import argparse
import base64
import json
import os
import re
import subprocess
import sys
import tempfile
import time
import urllib.error
import urllib.request

EXAMPLE = "trx64-mc/core-example"
FOUNDATION = "trx64-mc/sdk-foundation"
RELEASE_OK = re.compile(r"^sdk-[0-9]+\.[0-9]+\.[0-9]+(-[0-9a-f]{8})?$")
API = "https://api.github.com"


class PrError(Exception):
    def __init__(self, msg, full=""):
        super().__init__(msg)
        self.full = full or msg


def b64u(b):
    return base64.urlsafe_b64encode(b).rstrip(b"=").decode()


def app_jwt(app_id, pem, now=None):
    """The App's JWT (RS256, 9 minutes) signed by openssl; the key goes through a 0600 file in a temporary directory, never argv (as the registry's tools/publish_entry.py)."""
    now = int(time.time() if now is None else now)
    head = b64u(json.dumps({"alg": "RS256", "typ": "JWT"}, separators=(",", ":")).encode())
    body = b64u(json.dumps({"iat": now - 60, "exp": now + 540, "iss": str(app_id)}, separators=(",", ":")).encode())
    with tempfile.TemporaryDirectory() as td:
        k = os.path.join(td, "key.pem")
        fd = os.open(k, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
        with os.fdopen(fd, "wb") as f:
            f.write(pem.encode() + (b"" if pem.endswith("\n") else b"\n"))
        try:
            r = subprocess.run(["openssl", "dgst", "-sha256", "-sign", k], input=(head + "." + body).encode(), capture_output=True)
        except FileNotFoundError:
            raise PrError("openssl is not installed in this environment: no App token")
    if r.returncode:
        raise PrError("openssl could not sign with the App's key: %s" % r.stderr.decode(errors="replace").strip()[:200])
    return head + "." + body + "." + b64u(r.stdout)


def call(method, url, token, body=None):
    hdr = {"Accept": "application/vnd.github+json", "Authorization": "Bearer " + token, "User-Agent": "trx64-sdk-pin-push"}
    data = json.dumps(body).encode() if body is not None else None
    if data is not None:
        hdr["Content-Type"] = "application/json"
    try:
        with urllib.request.urlopen(urllib.request.Request(url, data=data, headers=hdr, method=method), timeout=60) as r:
            raw = r.read()
            return json.loads(raw) if raw else {}
    except urllib.error.HTTPError as e:
        raise PrError("%s %s: HTTP %d %s" % (method, url, e.code, e.read()[:300].decode("utf-8", "replace")))
    except (urllib.error.URLError, OSError) as e:
        raise PrError("%s %s: %s" % (method, url, e))


def app_token(app_id, pem, repo, api=API):
    """An installation token of the App for repo alone (contents write); PrError when the App is not installed there."""
    jwt = app_jwt(app_id, pem)
    inst = call("GET", "%s/repos/%s/installation" % (api, repo), jwt)
    tok = call("POST", "%s/app/installations/%d/access_tokens" % (api, inst["id"]), jwt,
               {"repositories": [repo.split("/")[1]], "permissions": {"contents": "write"}})
    if not tok.get("token"):
        raise PrError("the App's installation %d gave no token for %s" % (inst["id"], repo))
    return tok["token"]


def credential(env, mint=app_token):
    """(token, where it came from), or (None, why not)"""
    if env.get("REGISTRY_APP_ID") and env.get("REGISTRY_APP_KEY"):
        try:
            return mint(env["REGISTRY_APP_ID"], env["REGISTRY_APP_KEY"], EXAMPLE), "the App trx64-mc-publisher (REGISTRY_APP_ID, REGISTRY_APP_KEY)"
        except (PrError, KeyError, OSError) as e:
            return None, "the App has no installation token for %s: %s" % (EXAMPLE, e)
    return None, "no REGISTRY_APP_ID and REGISTRY_APP_KEY"


def git(*a, cwd, token=None):
    env = None
    if token:       # the header goes through git's environment config, not argv (argv is visible to every process on the runner)
        env = dict(os.environ, GIT_CONFIG_COUNT="1", GIT_CONFIG_KEY_0="http.https://github.com/.extraheader",
                   GIT_CONFIG_VALUE_0="AUTHORIZATION: basic " + base64.b64encode(("x-access-token:" + token).encode()).decode())
    r = subprocess.run(["git"] + list(a), cwd=cwd, capture_output=True, text=True, env=env)
    if r.returncode:
        raise PrError("git %s: %s" % (a[0], r.stderr.strip()[-300:]), r.stderr)
    return r.stdout


def run(*a, cwd):
    r = subprocess.run(list(a), cwd=cwd, capture_output=True, text=True)
    if r.returncode:
        raise PrError("%s: %s" % (" ".join(a), (r.stderr or r.stdout).strip()[-300:]))
    return r.stdout


def retry(fn, tries=4, wait=10):
    for i in range(tries):
        try:
            return fn()
        except PrError:
            if i == tries - 1:
                raise
            time.sleep(wait)


PIPELINE = ("trx64-pipeline", "trx64-pipeline@users.noreply.github.com")
TRIES = 3


def commit_text(release, sha):
    return ("sdk.pin %s from %s\n\nThe tag %s of %s (commit `%s`) published the SDK release. `tools/sdk_pin.py %s --repository %s`."
            % (release, FOUNDATION, release, FOUNDATION, sha, release, FOUNDATION))


def make_commit(release, work):
    """the pin in work; True when there is something to commit"""
    retry(lambda: run(sys.executable, "-I", "tools/sdk_pin.py", release, "--repository", FOUNDATION, cwd=work))
    return bool(git("status", "--porcelain", cwd=work).strip())


def push_commit(release, sha, token, url):
    """commit on the head of main and push it; True when pushed, False when the pin was current already"""
    work = tempfile.mkdtemp(prefix="sdkpin-push-")
    git("clone", "--quiet", "--branch", "main", "--depth", "50", url, work, cwd=tempfile.gettempdir(), token=token)
    for attempt in range(TRIES):
        if attempt:         # another commit landed on the branch: start again from its head
            git("fetch", "--quiet", "--depth", "50", "origin", "main", cwd=work, token=token)
            git("reset", "--quiet", "--hard", "FETCH_HEAD", cwd=work)
        if not make_commit(release, work):
            return False
        git("add", "-A", cwd=work)
        git("-c", "user.name=" + PIPELINE[0], "-c", "user.email=" + PIPELINE[1], "commit", "-q", "-m", commit_text(release, sha), cwd=work)
        try:
            git("push", "-q", "origin", "HEAD:refs/heads/main", cwd=work, token=token)
            return True
        except PrError as e:
            if attempt == TRIES - 1 or not re.search(r"non-fast-forward|fetch first", e.full):
                raise
    return False


def main(argv=None, env=None, url=None, mint=app_token):
    env = os.environ if env is None else env
    ap = argparse.ArgumentParser()
    ap.add_argument("--release", required=True)
    ap.add_argument("--sha", required=True)
    args = ap.parse_args(argv)
    if not RELEASE_OK.match(args.release) or not re.match(r"^[0-9a-f]{40}$", args.sha):
        raise PrError("release or commit is malformed")
    token, why = credential(env, mint)
    if not token:
        print("::warning::sdk pin push to %s skipped: %s. The release %s is published; move the pin by hand (tools/sdk_pin.py %s)." % (EXAMPLE, why, args.release, args.release))
        print("skipped: %s" % why)
        return 0
    try:
        if not push_commit(args.release, args.sha, token, url or "https://github.com/%s.git" % EXAMPLE):
            print("nothing to commit, the pin is already %s" % args.release)
            return 0
        print("the pin %s is committed to main of %s (credential: %s)" % (args.release, EXAMPLE, why))
    except PrError as e:
        print("::error::sdk pin push to %s failed: %s" % (EXAMPLE, e))
        return 1
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except PrError as e:
        print("ci/sdk_pin_push.py: %s" % e, file=sys.stderr)
        sys.exit(1)
