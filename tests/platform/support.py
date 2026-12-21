# SPDX-License-Identifier: GPL-3.0-or-later
"""Shared helpers of the platform tests (MultiCore T342; framework). Run from the foundation's root:

    python3 -m unittest discover -s tests/platform -p 'test_*.py'

Everything is synthetic and local: temporary git repositories, made-up kit releases in a folder (a LocalStore), no network, no
credentials. A test module imports this first: `import support` puts platform/ on sys.path.
"""
import gzip
import hashlib
import io
import json
import os
import subprocess
import sys
import tarfile
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
PLATFORM = os.path.join(ROOT, "platform")
if PLATFORM not in sys.path:
    sys.path.insert(0, PLATFORM)

from trx64mc import kitindex  # noqa: E402

GIT_ENV = {"GIT_AUTHOR_NAME": "test", "GIT_AUTHOR_EMAIL": "test@example.invalid", "GIT_COMMITTER_NAME": "test",
           "GIT_COMMITTER_EMAIL": "test@example.invalid", "GIT_CONFIG_GLOBAL": os.devnull, "GIT_CONFIG_NOSYSTEM": "1"}


def tempdir(test):
    """A temporary folder removed when the test ends."""
    d = tempfile.TemporaryDirectory(prefix="t342-")
    test.addCleanup(d.cleanup)
    return d.name


def run_cli(args, cwd=None, env=None):
    """Run the real entry point (python -m trx64mc) in a child process: (exit code, stdout, stderr)."""
    e = dict(os.environ)
    e["PYTHONPATH"] = PLATFORM
    e.update(env or {})
    r = subprocess.run([sys.executable, "-m", "trx64mc"] + list(args), cwd=cwd, env=e, capture_output=True, text=True)
    return r.returncode, r.stdout, r.stderr


def git(cwd, *args):
    e = dict(os.environ)
    e.update(GIT_ENV)
    r = subprocess.run(["git"] + list(args), cwd=cwd, env=e, capture_output=True, text=True)
    if r.returncode:
        raise RuntimeError("git %s: %s" % (" ".join(args), r.stderr.strip()))
    return r.stdout


def git_repo(path, files=None, message="initial"):
    """A git repository at path with files {relative path: bytes} committed on branch main."""
    os.makedirs(path, exist_ok=True)
    git(path, "init", "-q", "-b", "main")
    for rel, data in (files or {}).items():
        write(path, rel, data)
    git(path, "add", "-A")
    git(path, "commit", "-q", "--allow-empty", "-m", message)
    return path


def write(root, rel, data, mode=None):
    p = os.path.join(root, *rel.split("/"))
    os.makedirs(os.path.dirname(p), exist_ok=True)
    with open(p, "wb") as f:
        f.write(data if isinstance(data, bytes) else data.encode())
    if mode:
        os.chmod(p, mode)
    return p


def _tar_gz(entries):
    """Deterministic tar.gz bytes of {archive path: bytes}: sorted, mtime 0, owner 0, mode 0644."""
    raw = io.BytesIO()
    with tarfile.open(fileobj=raw, mode="w", format=tarfile.PAX_FORMAT) as t:
        for name in sorted(entries):
            ti = tarfile.TarInfo(name)
            ti.size = len(entries[name])
            ti.mtime, ti.uid, ti.gid, ti.mode = 0, 0, 0, 0o644
            t.addfile(ti, io.BytesIO(entries[name]))
    out = io.BytesIO()
    with gzip.GzipFile(fileobj=out, mode="wb", mtime=0) as g:
        g.write(raw.getvalue())
    return out.getvalue()


def make_kit(store_dir, release, components, repository="trx64-mc/sdk-foundation"):
    """A made-up kit release in store_dir: the archive trx64-<release>.tar.gz and <release>.kit-index.json.

    components: {"group/name": {"files": {"file.v": b"..."}, "provides": [...], "needs": [...], "licence": "...",
                                "notice": b"..." (optional: the file NOTICE, listed in files like any other and named by licence_files)}}
    Returns the KitIndex (kitindex.py). The commit is made up from the archive's bytes.
    """
    os.makedirs(store_dir, exist_ok=True)
    entries, comps = {}, []
    for cid in sorted(components):
        c = components[cid]
        base = "blocks/%s/" % cid
        named = dict(c.get("files", {}))
        lic = []
        if "notice" in c:
            named["NOTICE"] = c["notice"]
            lic.append(base + "NOTICE")
        files = []
        for name in sorted(named):
            data = named[name] if isinstance(named[name], bytes) else named[name].encode()
            entries[base + name] = data
            files.append({"path": base + name, "sha256": hashlib.sha256(data).hexdigest(), "mode": "100644"})
        comps.append({"id": cid, "summary": c.get("summary", cid), "licence": c.get("licence", "GPL-3.0-or-later"),
                      "licence_files": lic, "provides": c.get("provides", []), "needs": c.get("needs", []), "files": files})
    archive = "trx64-%s.tar.gz" % release
    data = _tar_gz(entries)
    with open(os.path.join(store_dir, archive), "wb") as f:
        f.write(data)
    index = {"schema": 1, "release": release, "repository": repository, "commit": hashlib.sha1(data).hexdigest(),
             "archive": archive, "archive_sha256": hashlib.sha256(data).hexdigest(), "components": comps}
    with open(os.path.join(store_dir, release + ".kit-index.json"), "w") as f:
        json.dump(index, f, indent=2, sort_keys=True)
    return kitindex.from_dict(index)
