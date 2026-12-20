#!/usr/bin/env python3
"""Unit tests of ci/sdk_pin_push.py: the App credential, no credential is skipped with a warning, and the commit it pushes to the example's main moves
the pin to this repository's release. PROVENANCE: TRX64U-MultiCore ci/test_sdk_pipeline.py class Prs (GPL-3.0-or-later, commit ddeb30a9c). Changed:
the commit holds the pin alone, made with --repository trx64-mc/sdk-foundation (no sync of MultiCore's files).

    python3 -I ci/test_sdk_pin_push.py
"""
import contextlib
import io
import json
import os
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import sdk_pin_push as PR  # noqa: E402


def local_repo(files, branch):
    """a bare repository with one commit on branch holding files {path: text}; returns its path"""
    work, bare = tempfile.mkdtemp(), tempfile.mkdtemp()
    run = lambda *a, cwd=work: subprocess.run(list(a), cwd=cwd, check=True, capture_output=True)   # noqa: E731
    run("git", "init", "-q", "-b", branch)
    for p, t in files.items():
        os.makedirs(os.path.dirname(os.path.join(work, p)) or work, exist_ok=True)
        open(os.path.join(work, p), "w").write(t)
    run("git", "add", "-A")
    run("git", "-c", "user.name=t", "-c", "user.email=t@t", "commit", "-q", "-m", "base")
    run("git", "clone", "-q", "--bare", work, bare, cwd=tempfile.gettempdir())
    return bare


def rev_count(bare, branch):
    return int(subprocess.run(["git", "rev-list", "--count", branch], cwd=bare, capture_output=True, text=True, check=True).stdout)


STUB = 'import sys\nopen("sdk.pin", "w").write("pinned " + " ".join(sys.argv[1:]) + "\\n")\n'
SHA = "c" * 40


class Prs(unittest.TestCase):
    def test_credentials(self):
        self.assertIsNone(PR.credential({"GITHUB_TOKEN": "g"})[0])          # the run's token is not the App's
        tok, why = PR.credential({"REGISTRY_APP_ID": "1", "REGISTRY_APP_KEY": "k", "GITHUB_TOKEN": "g"}, mint=lambda i, k, repo: "app-token-for-" + repo)
        self.assertEqual(tok, "app-token-for-trx64-mc/core-example")
        self.assertIn("trx64-mc-publisher", why)

        def refuse(*a):
            raise PR.PrError("Not Found")
        tok, why = PR.credential({"REGISTRY_APP_ID": "1", "REGISTRY_APP_KEY": "k"}, mint=refuse)
        self.assertIsNone(tok)
        self.assertIn("Not Found", why)

    def test_app_token_request(self):
        calls = []

        def fake(method, url, token, body=None):
            calls.append((method, url, body))
            return {"id": 9} if method == "GET" else {"token": "inst"}
        with mock.patch.object(PR, "call", fake), mock.patch.object(PR, "app_jwt", lambda i, k: "jwt"):
            self.assertEqual(PR.app_token("1", "pem", "trx64-mc/core-example", api="https://x"), "inst")
        self.assertEqual(calls[0][:2], ("GET", "https://x/repos/trx64-mc/core-example/installation"))
        self.assertEqual(calls[1], ("POST", "https://x/app/installations/9/access_tokens",
                                    {"repositories": ["core-example"], "permissions": {"contents": "write"}}))

    @unittest.skipUnless(shutil.which("openssl"), "openssl is not installed here")
    def test_jwt(self):
        key = tempfile.NamedTemporaryFile(suffix=".pem", delete=False)
        key.close()
        subprocess.run(["openssl", "genrsa", "-out", key.name, "2048"], check=True, capture_output=True)
        jwt = PR.app_jwt(7, open(key.name).read(), now=1000)
        h, b, s = jwt.split(".")
        pad = lambda x: x + "=" * (-len(x) % 4)   # noqa: E731
        import base64
        self.assertEqual(json.loads(base64.urlsafe_b64decode(pad(h))), {"alg": "RS256", "typ": "JWT"})
        self.assertEqual(json.loads(base64.urlsafe_b64decode(pad(b))), {"iat": 940, "exp": 1540, "iss": "7"})
        pub = subprocess.run(["openssl", "rsa", "-in", key.name, "-pubout"], check=True, capture_output=True).stdout
        pf = tempfile.NamedTemporaryFile(suffix=".pub", delete=False)
        pf.write(pub)
        pf.close()
        sf = tempfile.NamedTemporaryFile(suffix=".sig", delete=False)
        sf.write(base64.urlsafe_b64decode(pad(s)))
        sf.close()
        r = subprocess.run(["openssl", "dgst", "-sha256", "-verify", pf.name, "-signature", sf.name], input=(h + "." + b).encode(), capture_output=True)
        self.assertEqual(r.returncode, 0, r.stderr)
        for f in (key.name, pf.name, sf.name):
            os.unlink(f)

    def test_skip_without_credential(self):
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            rc = PR.main(["--release", "sdk-0.6.4", "--sha", SHA], env={})
        self.assertEqual(rc, 0)
        self.assertEqual(out.getvalue().count("::warning::"), 1)
        self.assertIn("The release sdk-0.6.4 is published", out.getvalue())

    def push(self, bare, env=None, wrap=None):
        env = {"REGISTRY_APP_ID": "1", "REGISTRY_APP_KEY": "k"} if env is None else env
        out = io.StringIO()
        with mock.patch.object(PR, "git", wrap or PR.git), contextlib.redirect_stdout(out):
            rc = PR.main(["--release", "sdk-0.6.4", "--sha", SHA], env=env, url=bare, mint=lambda i, k, r: "t")
        return rc, out.getvalue()

    def test_example_commit_pins_from_the_foundation(self):
        bare = local_repo({"sdk.pin": "old\n", "tools/sdk_pin.py": STUB}, "main")
        rc, _ = self.push(bare)
        self.assertEqual(rc, 0)
        files = subprocess.run(["git", "diff", "--name-only", "main~1", "main"], cwd=bare, capture_output=True, text=True, check=True).stdout.split()
        self.assertEqual(files, ["sdk.pin"])
        shown = subprocess.run(["git", "show", "main:sdk.pin"], cwd=bare, capture_output=True, text=True, check=True).stdout
        self.assertEqual(shown, "pinned sdk-0.6.4 --repository trx64-mc/sdk-foundation\n")
        self.assertEqual(rev_count(bare, "main"), 2)
        print("PASS: the example's main gets one commit: its sdk.pin from trx64-mc/sdk-foundation, no pull request")

    def test_example_retries_when_main_moved(self):
        bare = local_repo({"sdk.pin": "old\n", "tools/sdk_pin.py": STUB}, "main")
        real, state = PR.git, {"n": 0}

        def racing(*a, cwd, token=None):
            if a[0] == "push" and state["n"] == 0:      # a commit lands on main between the clone and the push
                state["n"] = 1
                w = tempfile.mkdtemp()
                subprocess.run(["git", "clone", "-q", "--branch", "main", bare, w], check=True, capture_output=True)
                open(os.path.join(w, "other.txt"), "w").write("x\n")
                subprocess.run(["git", "add", "other.txt"], cwd=w, check=True)
                subprocess.run(["git", "-c", "user.name=t", "-c", "user.email=t@t", "commit", "-q", "-m", "concurrent"], cwd=w, check=True)
                subprocess.run(["git", "push", "-q", "origin", "main"], cwd=w, check=True, capture_output=True)
            return real(*a, cwd=cwd, token=token)
        rc, out = self.push(bare, wrap=racing)
        self.assertEqual(rc, 0, out)
        self.assertEqual(rev_count(bare, "main"), 3)       # base, the concurrent commit, the pin on top of it
        shown = subprocess.run(["git", "show", "main:other.txt"], cwd=bare, capture_output=True, text=True, check=True).stdout
        self.assertEqual(shown, "x\n")
        print("PASS: a commit that landed on main meanwhile is kept; the pin is redone on top of it and pushed")

    def test_current_pin_makes_no_commit(self):
        bare = local_repo({"sdk.pin": "pinned sdk-0.6.4 --repository trx64-mc/sdk-foundation\n", "tools/sdk_pin.py": STUB}, "main")
        rc, out = self.push(bare)
        self.assertEqual(rc, 0)
        self.assertEqual(rev_count(bare, "main"), 1)
        self.assertIn("nothing to commit, the pin is already sdk-0.6.4", out)
        print("PASS: a pin that already names the release makes no commit")

    def test_rejected_push_that_is_not_a_race_is_red(self):
        bare = local_repo({"sdk.pin": "old\n", "tools/sdk_pin.py": STUB}, "main")
        real = PR.git

        def refused(*a, cwd, token=None):
            if a[0] == "push":
                raise PR.PrError("git push: ! [remote rejected] HEAD -> main (protected branch hook declined)", "remote rejected")
            return real(*a, cwd=cwd, token=token)
        rc, out = self.push(bare, wrap=refused)
        self.assertEqual(rc, 1)
        self.assertIn("::error::sdk pin push to %s failed" % PR.EXAMPLE, out)
        print("PASS: a refused push is an error of the job (red), not a retry")



if __name__ == "__main__":
    unittest.main(verbosity=1)
