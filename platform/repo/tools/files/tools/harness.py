#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""The app tests of a core with the foundation's harness (T341, T336 D6): the repository carries only the core's own test list.

    python3 -I tools/harness.py fetch          put the foundation tree of sdk.pin's source_commit into the cache, print its folder
    python3 -I tools/harness.py has <id>       exit 0 when cores/<id>/app/tests/units.sh exists (the core's tests run through the harness)
    python3 -I tools/harness.py run <id>       stage that tree with this repository's cores/ and run the core's units, then its render build

The harness is the foundation's tests/coreapp/run.sh at the commit the pinned SDK was built from (sdk.pin `sdk_repository`, `source_commit`), so a
test compiles the base the board app links (coreapp/, uicore/, host/app/lib, the fakes, the unit cache tests/ctlcache.sh). The tree comes as
https://codeload.github.com/<repository>/tar.gz/<source_commit>, checked against the commit the archive names (its pax header), unpacked with
tarfile's "data" filter into ${TRX_FOUNDATION_CACHE:-<repository>/build/foundation}/harness-<source_commit>/ without the foundation's blocks/,
.github/ and cores/ (the gateware and the cores are this repository's).

`run` copies that tree to build/harness/<id>/, lays this repository's cores/ over it (each core.toml also as mono/core.toml of the copy) (every core: one core's tests may read another's library, as
amiga1200 reads amiga's), and runs there, as MultiCore's lane does:
    CA_GROUP=<id> tests/coreapp/run.sh                  the units of cores/<id>/app/tests/units.sh (the harness sources every core's units.sh)
    RENDER_CORE=<id> tests/coreapp/render/run.sh        when the core's TOML B says [app] render = true (tools/core_toml.py render)
The unit cache lies in build/harness-cache/ (CONTROLS_CACHE; the CI keeps it between runs): a unit whose reads are unchanged is "cached PASS".
TEST_TIER=fast (the flash and persistence controls are not run) on every ref but main and tags, as MultiCore runs them on integration only.
"""
import os
import re
import shutil
import subprocess
import sys
import tarfile
import tempfile
import time
import urllib.error
import urllib.request

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
LEAVE = ("blocks", ".github", "cores")      # top folders of the foundation the harness does not take
HEX = re.compile(r"^[0-9a-f]{7,40}$")


def read_sdk_pin():
    p = os.path.join(ROOT, "sdk.pin")
    v = {}
    try:
        for line in open(p):
            line = line.strip()
            if line and not line.startswith("#") and "=" in line:
                k, _, x = line.partition("=")
                v[k.strip()] = x.strip()
    except OSError as e:
        raise SystemExit("harness: %s cannot be read: %s" % (p, e))
    repo, commit = v.get("sdk_repository", ""), v.get("source_commit", "")
    if not re.match(r"^[A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+$", repo):
        raise SystemExit("harness: sdk.pin names no sdk_repository (owner/name): %r" % repo)
    if not HEX.match(commit):
        raise SystemExit("harness: sdk.pin's source_commit %r is no hex commit" % commit)
    return repo, commit


def cache_dir():
    return os.environ.get("TRX_FOUNDATION_CACHE") or os.path.join(ROOT, "build", "foundation")


def fetch():
    """The folder cache/harness-<source_commit>, holding the foundation tree. Downloads it when it is not there."""
    repo, commit = read_sdk_pin()
    dest = os.path.join(cache_dir(), "harness-" + commit)
    if os.path.isfile(os.path.join(dest, "tests", "coreapp", "run.sh")):
        return dest
    os.makedirs(cache_dir(), exist_ok=True)
    now = time.time()
    for n in os.listdir(cache_dir()):              # the temp folders of a killed fetch, older than a day
        p = os.path.join(cache_dir(), n)
        if n.startswith(".fetch-") and os.path.isdir(p) and now - os.path.getmtime(p) > 86400:
            shutil.rmtree(p, ignore_errors=True)
    for n in os.listdir(cache_dir()):              # the tree of an earlier pin (a restored cache carries it): only the pinned one is kept
        if n.startswith("harness-") and n != "harness-" + commit:
            shutil.rmtree(os.path.join(cache_dir(), n), ignore_errors=True)
    tmp = tempfile.mkdtemp(prefix=".fetch-", dir=cache_dir())
    try:
        url = "https://codeload.github.com/%s/tar.gz/%s" % (repo, commit)
        tgz = os.path.join(tmp, "src.tar.gz")
        try:
            with urllib.request.urlopen(urllib.request.Request(url, headers={"User-Agent": "trx64-harness"}), timeout=180) as r, open(tgz, "wb") as f:
                shutil.copyfileobj(r, f)
        except (urllib.error.URLError, OSError) as e:
            raise SystemExit("harness: the download of %s failed: %s (no network, a wrong repository or commit, or GitHub is down; "
                             "TRX_FOUNDATION_CACHE can hold the tree already)" % (url, e))
        if not hasattr(tarfile, "data_filter"):
            raise SystemExit("harness: this Python (%s) has no tarfile 'data' filter (3.10.12, 3.11.4, 3.12 or newer): the archive is not unpacked unchecked"
                             % sys.version.split()[0])
        x = os.path.join(tmp, "x")
        try:
            with tarfile.open(tgz) as tf:
                named = tf.pax_headers.get("comment", "")
                if not named.startswith(commit):
                    raise SystemExit("harness: %s names the commit %r, not %s" % (url, named, commit))
                tops = {os.path.normpath(m.name).split(os.sep)[0] for m in tf.getmembers()}
                if len(tops) != 1:
                    raise SystemExit("harness: %s holds %d folders at its top, not the one of a codeload archive" % (url, len(tops)))
                top = tops.pop()
                members = [m for m in tf.getmembers() if len(os.path.normpath(m.name).split(os.sep)) >= 2
                           and os.path.normpath(m.name).split(os.sep)[1] not in LEAVE]
                # symbolic links are made here, not by the "data" filter: Python 3.10.12 (the CI image's) resolves a relative link from the
                # wrong folder and refuses the foundation's host-app/software/<x> -> ../../vendor/gideon/software/<x> (gh-107845). Each link
                # is checked on the disk: no folder on its way is a link (a link made before would carry it out of the tree), and what it
                # points to, resolved, is inside the tree
                tf.extractall(x, members=[m for m in members if not m.issym()], filter="data")
                root = os.path.realpath(os.path.join(x, top))
                for m in (m for m in members if m.issym()):
                    rel = os.path.normpath(m.name)
                    p = x
                    for part in os.path.dirname(rel).split(os.sep):
                        p = os.path.join(p, part)
                        if os.path.islink(p):
                            raise SystemExit("harness: %s links outside the tree: %s lies under the link %s" % (url, m.name, os.path.relpath(p, x)))
                    os.makedirs(os.path.join(x, os.path.dirname(rel)), exist_ok=True)
                    target = os.path.realpath(os.path.join(x, os.path.dirname(rel), m.linkname))
                    if os.path.isabs(m.linkname) or not target.startswith(root + os.sep):
                        raise SystemExit("harness: %s links outside the tree: %s -> %s" % (url, m.name, m.linkname))
                    os.symlink(m.linkname, os.path.join(x, rel))
        except (tarfile.TarError, OSError) as e:
            raise SystemExit("harness: the archive of %s cannot be unpacked: %s" % (url, e))
        top = os.path.join(x, top)
        if not os.path.isfile(os.path.join(top, "tests", "coreapp", "run.sh")):
            raise SystemExit("harness: %s holds no tests/coreapp/run.sh" % url)
        with open(os.path.join(top, "COMMIT"), "w") as f:
            f.write(named + "\n")
        if os.path.isdir(dest):
            shutil.rmtree(dest, ignore_errors=True)     # a folder of that commit without the harness (a broken copy): replaced
        try:
            os.rename(top, dest)
        except OSError:
            if not os.path.isfile(os.path.join(dest, "tests", "coreapp", "run.sh")):    # a parallel fetch won the rename: its tree is the same
                raise
    finally:
        shutil.rmtree(tmp, ignore_errors=True)
    return dest


def has(cid):
    return os.path.isfile(os.path.join(ROOT, "cores", cid, "app", "tests", "units.sh"))


def stage(cid):
    tree = fetch()
    st = os.path.join(ROOT, "build", "harness", cid)
    shutil.rmtree(st, ignore_errors=True)
    shutil.copytree(tree, st, symlinks=True)
    shutil.copytree(os.path.join(ROOT, "cores"), os.path.join(st, "cores"), symlinks=True)
    # the foundation's tools/core_toml.py finds the cores with an app of their own ("lanes", which tests/coreapp/srclist.sh reads to declare their descriptors, so
    # the render build of a core can name its own) in cores/<id>/mono/core.toml, the layout of MultiCore's tree; this repository's descriptor is cores/<id>/core.toml
    # (the same flat table), so the staged copy gets it there too.
    cores = os.path.join(st, "cores")
    for n in sorted(os.listdir(cores)):
        d, mono = os.path.join(cores, n), os.path.join(cores, n, "mono")
        if os.path.isfile(os.path.join(d, "core.toml")) and not os.path.exists(os.path.join(mono, "core.toml")):
            os.makedirs(mono, exist_ok=True)
            shutil.copy(os.path.join(d, "core.toml"), os.path.join(mono, "core.toml"))
    return st


def run(cid):
    if not has(cid):
        raise SystemExit("harness: cores/%s/app/tests/units.sh does not exist: the core's tests do not run through the harness" % cid)
    st = stage(cid)
    env = dict(os.environ)
    env["CA_GROUP"] = cid
    env["CONTROLS_CACHE"] = os.path.join(ROOT, "build", "harness-cache")
    ref = os.environ.get("GITHUB_REF", "")
    if ref != "refs/heads/main" and not ref.startswith("refs/tags/"):
        env["TEST_TIER"] = "fast"
    else:
        env.pop("TEST_TIER", None)
    with open(os.path.join(st, "COMMIT")) as f:
        print("=== harness: the foundation at %s, the units of %s (CA_GROUP=%s, %s)"
              % (f.read().strip()[:12], cid, cid, "fast tier" if env.get("TEST_TIER") else "with the controls"), flush=True)
    rc = subprocess.run(["bash", "tests/coreapp/run.sh"], cwd=st, env=env).returncode
    if rc:
        print("harness: the units of %s: exit %d" % (cid, rc), flush=True)
        return rc
    own = subprocess.run([sys.executable, "-I", "tools/core_toml.py", "render"], cwd=st, capture_output=True, text=True)
    if own.returncode:
        print("harness: tools/core_toml.py render failed: %s" % own.stderr.strip(), flush=True)
        return own.returncode
    if cid in own.stdout.split():
        print("=== harness: the render build of %s" % cid, flush=True)
        env["RENDER_CORE"] = cid
        rc = subprocess.run(["bash", "tests/coreapp/render/run.sh"], cwd=st, env=env).returncode
        if rc:
            print("harness: the render build of %s: exit %d" % (cid, rc), flush=True)
    return rc


def main(argv):
    if argv == ["fetch"]:
        print(fetch())
        return 0
    if len(argv) == 2 and argv[0] == "has":
        return 0 if has(argv[1]) else 1
    if len(argv) == 2 and argv[0] == "run":
        return run(argv[1])
    raise SystemExit(__doc__)


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
