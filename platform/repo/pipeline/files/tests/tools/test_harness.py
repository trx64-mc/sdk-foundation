#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""The foundation's harness in a core's repository (T341): tools/harness.py over a made-up foundation tree and a made-up repository. No network,
no real data: the cache (TRX_FOUNDATION_CACHE) is seeded with a small fake harness whose run.sh sources every core's units.sh, as the real one does.

    python3 -I tests/tools/test_harness.py

  S1  a core with a units.sh of two units: `run` stages the fake foundation with the repository's cores/ over it and runs its units with
      CA_GROUP=<core>; both PASS lines appear, rc 0; another core's library is in the stage too (amiga1200 reads amiga's)
  S2  one unit fails: rc is not 0 and the run says which core's units failed
  S3  `fetch` takes the tree of sdk.pin's source_commit from the cache without the network; a pin that moves to another commit takes that
      commit's tree; a failed download says what failed
  S4  a core without units.sh: `has` is false (lint keeps its own path)
  R1  a core whose TOML B says render = true gets its render build after the units; TEST_TIER=fast on a branch, not on main
  F2  a downloaded archive (made up, served by a fake urlopen): the commit its pax header names is checked; blocks/, .github/ and cores/ are
      left out (also spelt top//blocks); a relative link inside the tree is made, a link out of the tree stops the fetch, so does a chain of
      links that each look inside (a link under a link) and an archive with two folders at its top; the tree of an earlier pin is removed
"""
import io
import os
import sys
import tarfile
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import harness  # noqa: E402

FAILS = []
C1, C2 = "1a2b3c4d", "5e6f7a8b"

RUN_SH = """#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
echo "harness %s: group $CA_GROUP tier ${TEST_TIER:-full} cache $CONTROLS_CACHE"
for f in "$ROOT"/cores/*/app/tests/units.sh; do if [ -f "$f" ]; then source "$f"; fi; done
echo "tests/coreapp: done"
"""
RENDER_SH = """#!/usr/bin/env bash
echo "render of $RENDER_CORE"
"""
CORE_TOML = """import os, sys
cores = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "cores")
print(" ".join(n for n in sorted(os.listdir(cores)) if os.path.isfile(os.path.join(cores, n, "app", "render"))))
"""
UNITS = """[ "$CA_GROUP" = "%(id)s" ] || return 0
[ -f "$ROOT/cores/%(lib)s/app/lib/lib.cc" ] || { echo "no library of %(lib)s in the stage"; exit 1; }
echo "test %(id)s_one: PASS"
%(second)s
"""


def check(ok, msg):
    print(("PASS " if ok else "FAIL ") + msg)
    if not ok:
        FAILS.append(msg)


def put(path, data, mode=None):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w") as f:
        f.write(data)
    if mode:
        os.chmod(path, mode)


def foundation(cache, commit):
    t = os.path.join(cache, "harness-" + commit)
    put(os.path.join(t, "tests", "coreapp", "run.sh"), RUN_SH % commit, 0o755)
    put(os.path.join(t, "tests", "coreapp", "render", "run.sh"), RENDER_SH, 0o755)
    put(os.path.join(t, "tools", "core_toml.py"), CORE_TOML)
    put(os.path.join(t, "COMMIT"), commit + "0" * (40 - len(commit)) + "\n")


def repo(root, commit):
    put(os.path.join(root, "sdk.pin"), "sdk_version=0.7.2\nsdk_repository=owner/found\nsource_commit=%s\n" % commit)
    put(os.path.join(root, "cores", "amiga", "app", "lib", "lib.cc"), "int a;\n")
    put(os.path.join(root, "cores", "amiga", "app", "tests", "units.sh"),
        UNITS % {"id": "amiga", "lib": "amiga", "second": 'echo "test amiga_two: PASS"'})
    put(os.path.join(root, "cores", "a1200", "app", "tests", "units.sh"),
        UNITS % {"id": "a1200", "lib": "amiga", "second": 'echo "test a1200_two: FAIL"; exit 1'})
    put(os.path.join(root, "cores", "a1200", "app", "render"), "")
    put(os.path.join(root, "cores", "plain", "app", "tests", "test_plain.cc"), "int main() { return 0; }\n")


def archive(top, commit, files, links, raw=()):
    """A made-up codeload archive: {path: text} files and {path: link target} links under top/ (in that order), the commit in its pax header;
    raw: (name, text) files whose names are taken as they are."""
    buf = io.BytesIO()
    with tarfile.open(fileobj=buf, mode="w:gz", format=tarfile.PAX_FORMAT, pax_headers={"comment": commit}) as tf:
        for name, data in [(top + "/" + r, d) for r, d in files.items()] + list(raw):
            b = data.encode()
            ti = tarfile.TarInfo(name)
            ti.size = len(b)
            ti.mode = 0o755
            tf.addfile(ti, io.BytesIO(b))
        for rel, target in links.items():
            ti = tarfile.TarInfo(top + "/" + rel)
            ti.type = tarfile.SYMTYPE
            ti.linkname = target
            tf.addfile(ti)
    return buf.getvalue()


class Resp(io.BytesIO):
    def __enter__(self):
        return self

    def __exit__(self, *a):
        return False


def run_captured(cid):
    """harness.run with its children's output captured (they write to fd 1)."""
    with tempfile.TemporaryFile(mode="w+") as out:
        saved = os.dup(1)
        sys.stdout.flush()
        os.dup2(out.fileno(), 1)
        try:
            rc = harness.run(cid)
        finally:
            sys.stdout.flush()
            os.dup2(saved, 1)
            os.close(saved)
        out.seek(0)
        return rc, out.read()


def main():
    with tempfile.TemporaryDirectory() as tmp:
        cache, root = os.path.join(tmp, "cache"), os.path.join(tmp, "repo")
        os.environ["TRX_FOUNDATION_CACHE"] = cache
        os.environ["GITHUB_REF"] = "refs/heads/feature"
        foundation(cache, C1)
        foundation(cache, C2)
        repo(root, C1)
        harness.ROOT = root

        # S3: the cache serves the pinned commit; a moved pin serves the other one
        check(harness.fetch() == os.path.join(cache, "harness-" + C1), "S3 fetch takes the tree of the pinned source_commit from the cache")
        put(os.path.join(root, "sdk.pin"), "sdk_repository=owner/found\nsource_commit=%s\n" % C2)
        check(harness.fetch() == os.path.join(cache, "harness-" + C2), "S3 a moved pin takes the tree of its commit")
        put(os.path.join(root, "sdk.pin"), "sdk_repository=owner/found\nsource_commit=%s\n" % C1)

        # S4
        check(harness.has("amiga") and not harness.has("plain"), "S4 has: true for a core with units.sh, false for one without")

        # S1: the units of amiga, both PASS; another core's library in the stage
        rc, out = run_captured("amiga")
        check(rc == 0, "S1 run amiga: rc 0 (got %d)" % rc)
        check("test amiga_one: PASS" in out and "test amiga_two: PASS" in out, "S1 both units of amiga ran in the stage")
        check("harness %s: group amiga tier fast" % C1 in out, "S1/R1 the foundation's run.sh of the pinned commit ran with CA_GROUP=amiga, TEST_TIER=fast on a branch")
        check("cache %s" % os.path.join(root, "build", "harness-cache") in out, "S1 the unit cache is build/harness-cache")
        check("render of" not in out, "R1 no render build for a core without render = true")

        # S2 + R1: a1200 reads amiga's library, its second unit fails; the render build does not run after a red unit
        rc, out = run_captured("a1200")
        check(rc != 0, "S2 run a1200: a failing unit makes rc not 0 (got %d)" % rc)
        check("test a1200_one: PASS" in out and "no library of amiga" not in out, "S1 a1200's units see amiga's library in the stage")
        check("the units of a1200: exit" in out, "S2 the run names the core whose units failed")

        # R1: render after green units; main runs the full tier
        put(os.path.join(root, "cores", "a1200", "app", "tests", "units.sh"),
            UNITS % {"id": "a1200", "lib": "amiga", "second": 'echo "test a1200_two: PASS"'})
        os.environ["GITHUB_REF"] = "refs/heads/main"
        rc, out = run_captured("a1200")
        check(rc == 0 and "render of a1200" in out, "R1 render = true: the render build runs after green units")
        check("group a1200 tier full" in out, "R1 on main the controls run (no TEST_TIER)")

        # S3: no tree in the cache and no network: the download fails with a message, no half tree is left
        put(os.path.join(root, "sdk.pin"), "sdk_repository=owner/found\nsource_commit=deadbeef\n")
        orig = harness.urllib.request.urlopen

        def nonet(*a, **k):
            raise harness.urllib.error.URLError("no network (test)")
        harness.urllib.request.urlopen = nonet
        try:
            harness.fetch()
            check(False, "S3 a failed download stops fetch")
        except SystemExit as e:
            check("the download of https://codeload.github.com/owner/found/tar.gz/deadbeef failed" in str(e), "S3 a failed download names the URL")
        finally:
            harness.urllib.request.urlopen = orig
        check(not os.path.exists(os.path.join(cache, "harness-deadbeef")) and not [n for n in os.listdir(cache) if n.startswith(".fetch-")],
              "S3 a failed download leaves no half tree")

    # F2: the archive path, with a fake download
    with tempfile.TemporaryDirectory() as tmp:
        cache, root = os.path.join(tmp, "cache"), os.path.join(tmp, "repo")
        os.environ["TRX_FOUNDATION_CACHE"] = cache
        harness.ROOT = root
        full = "abcdef12" + "0" * 32
        files = {"tests/coreapp/run.sh": "echo run\n", "vendor/lib/x.h": "int x;\n", "blocks/b/a.v": "module a; endmodule\n",
                 ".github/workflows/w.yml": "on: push\n", "cores/vc20/app/sdk.toml": "x = 1\n"}
        served = {}
        orig = harness.urllib.request.urlopen

        def fake(req, timeout=None):
            return Resp(served["data"])
        harness.urllib.request.urlopen = fake
        try:
            put(os.path.join(root, "sdk.pin"), "sdk_repository=owner/found\nsource_commit=abcdef12\n")
            served["data"] = archive("found-abcdef12", full, files, {"host-app/software/lib": "../../vendor/lib"})
            t = harness.fetch()
            check(os.path.islink(os.path.join(t, "host-app", "software", "lib")) and os.path.isfile(os.path.join(t, "host-app", "software", "lib", "x.h")),
                  "F2 a relative link inside the tree is made and leads to its file")
            check(not any(os.path.exists(os.path.join(t, d)) for d in ("blocks", ".github", "cores")), "F2 blocks/, .github/ and cores/ are left out")
            check(open(os.path.join(t, "COMMIT")).read().strip() == full, "F2 COMMIT holds the full commit the archive names")

            def refused(sc, data, words, name):
                put(os.path.join(root, "sdk.pin"), "sdk_repository=owner/found\nsource_commit=%s\n" % sc)
                served["data"] = data
                try:
                    harness.fetch()
                    check(False, name)
                except SystemExit as e:
                    check(words in str(e) and not os.path.exists(os.path.join(cache, "harness-" + sc)), name + ": " + str(e)[:90])
            refused("abcdef15", archive("found-abcdef15", "abcdef15" + "0" * 32, files,
                                        {"d/e/a": "..", "d/e/a/b": "../../../x"}),
                    "lies under the link", "F2 a link under a link (each looks inside the tree) stops the fetch")
            refused("abcdef16", archive("found-abcdef16", "abcdef16" + "0" * 32, files, {}, raw=[("other/x.h", "int y;\n")]),
                    "2 folders at its top", "F2 an archive with two folders at its top stops the fetch")
            put(os.path.join(root, "sdk.pin"), "sdk_repository=owner/found\nsource_commit=abcdef17\n")
            served["data"] = archive("found-abcdef17", "abcdef17" + "0" * 32, files, {}, raw=[("found-abcdef17//blocks/c.v", "module c; endmodule\n")])
            t17 = harness.fetch()
            check(not os.path.exists(os.path.join(t17, "blocks")), "F2 blocks/ spelt top//blocks is left out too")
            check(not os.path.exists(os.path.join(cache, "harness-abcdef12")), "F2 the tree of the earlier pin is removed")
            put(os.path.join(root, "sdk.pin"), "sdk_repository=owner/found\nsource_commit=abcdef13\n")
            served["data"] = archive("found-abcdef13", "abcdef13" + "0" * 32, files, {"host-app/software/lib": "../../../outside"})
            try:
                harness.fetch()
                check(False, "F2 a link out of the tree stops the fetch")
            except SystemExit as e:
                check("links outside the tree" in str(e) and not os.path.exists(os.path.join(cache, "harness-abcdef13")),
                      "F2 a link out of the tree stops the fetch, no tree is left")
            put(os.path.join(root, "sdk.pin"), "sdk_repository=owner/found\nsource_commit=abcdef14\n")
            served["data"] = archive("found-abcdef14", "ffffffff" + "0" * 32, files, {})
            try:
                harness.fetch()
                check(False, "F2 an archive of another commit stops the fetch")
            except SystemExit as e:
                check("names the commit" in str(e), "F2 an archive that names another commit stops the fetch")
        finally:
            harness.urllib.request.urlopen = orig

    print("test_harness: %s" % ("%d failed" % len(FAILS) if FAILS else "green"))
    return 1 if FAILS else 0


if __name__ == "__main__":
    sys.exit(main())
