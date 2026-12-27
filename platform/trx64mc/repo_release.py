# SPDX-License-Identifier: GPL-3.0-or-later
"""The releases of the repository components (MultiCore T342): the build scripts and the release pipeline of a core repository.

A component is platform/repo/<name>/: component.toml and files/, the files at their places in a core repository. A release is a kit release like any other
(kitindex.py), of one component and with its own version: <product>-X.Y.Z.kit-index.json beside trx64-<product>-X.Y.Z.tar.gz. The CLI carries them all in
trx64mc/releases/ (updates.BUNDLE), so `adopt` and `update` need no store and no network for them.

    PYTHONPATH=platform python3 -m trx64mc.repo_release tools-1.0.0                  the committed platform/repo/tools as release tools-1.0.0
    PYTHONPATH=platform python3 -m trx64mc.repo_release --history --core-example DIR [--clone OWNER/NAME=DIR ...]
                                                                                     <product>-0.0.0 of every component: each version of each of its files
                                                                                     that core-example's history (origin/main) or handed-out.toml holds

A release is never made again under its number: its archive is the base of later merges. The fields beside the kit's:
    install = "root"        a file's place in the project is its path after blocks/<id>/
    requires = ["id@M.m"]   an update needs that component at release M.m or a later one of the same M
    optional = [...]        places a repository may lack on purpose: an adoption does not record them, the first update names them and does not add them
    notes = [...]           next steps after an update
    versions = [...]        history releases only: {from, to, repository, commit, date}, oldest first; the files are at blocks/<id>/history/<sha256, 12 digits>/<place>
"""
import argparse
import gzip
import io
from pathlib import Path
import re
import subprocess
import tarfile
import tempfile

from . import kitindex, paths, tomlio
from .report import InputError

REPOSITORY = "trx64-mc/sdk-foundation"
BUNDLE = Path(__file__).parent / "releases"
HISTORY = "0.0.0"


def git(cwd, *args, text=True):
    r = subprocess.run(["git", "-C", str(cwd), *args], capture_output=True)
    if r.returncode:
        raise InputError("git %s: %s" % (args[0], r.stderr.decode("utf-8", "replace").strip()), path=str(cwd))
    return r.stdout.decode("utf-8") if text else r.stdout


def manifests(root):
    out = {}
    for p in sorted(Path(root).glob("platform/repo/*/component.toml")):
        d = tomlio.load(p)
        if d["id"] != "repo/" + p.parent.name or d["product"] in out:
            raise InputError("component id or product", path=str(p))
        out[d["product"]] = d
    return out


def owner(products, path):
    """The product a file of a core repository belongs to: the longest matching history entry (a folder ends with /), None for no component's file."""
    hits = [(len(h), n) for n, d in products.items() for h in d["history"] if path == h or (h.endswith("/") and path.startswith(h))]
    return max(hits)[1] if hits else None


def pack(d, release, commit, files, out, notices=(), **extra):
    """Write one release of component table d. files: {archive path: (bytes, mode)}; notices: those of them that are licence texts."""
    archive = "trx64-%s.tar.gz" % release
    out = Path(out)
    out.mkdir(parents=True, exist_ok=True)
    if (out / archive).exists():
        raise InputError("%s exists: a release is never made again" % release, path=str(out / archive))
    if not files:
        raise InputError("no files", path=release)
    with tempfile.TemporaryDirectory(dir=out) as tmp:
        asset = Path(tmp) / archive
        with asset.open("wb") as stream, gzip.GzipFile(filename="", fileobj=stream, mode="wb", mtime=0) as gz, tarfile.open(fileobj=gz, mode="w|") as tar:
            for name, (data, mode) in sorted(files.items()):
                info = tarfile.TarInfo(paths.check_rel(name))
                info.size, info.mode = len(data), int(mode, 8) & 0o777
                tar.addfile(info, io.BytesIO(data))
        comp = dict(id=d["id"], summary=d["summary"], licence=d["licence"], licence_files=list(notices), provides=[], needs=[], install="root",
                    files=[dict(path=n, sha256=paths.sha256_bytes(b), mode=m) for n, (b, m) in sorted(files.items())], **extra)
        index = kitindex.from_dict(dict(schema=1, release=release, repository=REPOSITORY, commit=commit, archive=archive,
                                        archive_sha256=paths.sha256_file(asset), components=[comp]))
        encoded = kitindex.dumps(index)
        asset.replace(out / archive)
        (out / (release + "." + kitindex.NAME)).write_text(encoded, encoding="utf-8")
    return index


def tree(root, d):
    """{place: (bytes, mode)} of the component's files/ as git tracks them."""
    base = "platform/repo/%s/files/" % d["id"].split("/")[1]
    out = {}
    for n in git(root, "ls-files", "-z", "--", base).split("\0"):
        if n:
            p = Path(root, n)
            out[n[len(base):]] = (p.read_bytes(), paths.git_mode(p))
    return out


def produce(root, release, out=BUNDLE):
    m = re.fullmatch(r"([a-z]+)-(\d+\.\d+\.\d+)", release)
    products = manifests(root)
    if not m or m.group(1) not in products or m.group(2) == HISTORY:
        raise InputError("expected one of %s and a version above %s" % (", ".join(p + "-X.Y.Z" for p in products), HISTORY))
    d = products[m.group(1)]
    if git(root, "status", "--porcelain", "--untracked-files=all", "--", "platform/repo").strip():
        raise InputError("commit platform/repo before making a release")
    files = {"blocks/%s/%s" % (d["id"], n): v for n, v in tree(root, d).items()}
    notices = ["blocks/%s/%s" % (d["id"], n) for n in d["licence_files"]]
    if not notices or set(notices) - set(files):
        raise InputError("licence_files: a component names its licence text", field="licence_files", path=release)
    return pack(d, release, git(root, "rev-parse", "HEAD").strip(), files, out, notices, requires=d["requires"], optional=d["optional"], notes=d["notes"])


def history_versions(repo, rev):
    """[(path, mode, blob, commit, date)] of every version of every file on the way to rev, oldest first."""
    out, seen, cur = [], set(), None
    for line in git(repo, "log", "--reverse", "--topo-order", "-m", "--format=C %H %cs", "--raw", "--no-abbrev", "--no-renames", rev).splitlines():
        if line.startswith("C "):
            cur = line.split()[1:]
        elif line.startswith(":"):
            meta, path = line.split("\t", 1)
            _, mode, _, blob, _ = meta.split()
            if mode in ("100644", "100755") and (path, blob) not in seen:
                seen.add((path, blob))
                out.append((path, mode, blob, cur[0], cur[1]))
    return out


def produce_history(root, core_example, clones, out=BUNDLE, rev="origin/main"):
    products = manifests(root)
    rows = [("trx64-mc/core-example", core_example) + v for v in history_versions(core_example, rev)]
    handed = Path(root, "platform/repo/handed-out.toml")
    for v in tomlio.load(handed).get("version", []) if handed.is_file() else []:
        repo = clones.get(v["repository"])
        if not repo:
            raise InputError("handed-out.toml names %s: give --clone %s=DIR" % (v["repository"], v["repository"]))
        commit, date = git(repo, "log", "-1", "--format=%H %cs", v["commit"]).split()
        mode, _, blob = git(repo, "ls-tree", commit, "--", v["path"]).split()[:3]
        rows.append((v["repository"], repo, v["path"], mode, blob, commit, date))
    files, versions = {n: {} for n in products}, {n: [] for n in products}
    for name, repo, path, mode, blob, commit, date in rows:
        product = owner(products, path)
        if not product:
            continue
        data = git(repo, "cat-file", "blob", blob, text=False)
        frm = "blocks/%s/history/%s/%s" % (products[product]["id"], paths.sha256_bytes(data)[:12], path)
        if frm not in files[product]:
            files[product][frm] = (data, mode)
            versions[product].append({"from": frm, "to": path, "repository": name, "commit": commit, "date": date})
    commit = git(core_example, "rev-parse", rev).strip()
    return [pack(d, "%s-%s" % (n, HISTORY), commit, files[n], out, versions=versions[n]) for n, d in products.items()]


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("release", nargs="?")
    ap.add_argument("--history", action="store_true")
    ap.add_argument("--core-example")
    ap.add_argument("--clone", action="append", default=[], metavar="OWNER/NAME=DIR")
    ap.add_argument("--out", default=str(BUNDLE))
    a = ap.parse_args(argv)
    if a.history == bool(a.release) or a.history != bool(a.core_example):
        ap.error("a release, or --history --core-example DIR")
    made = produce_history(".", a.core_example, dict(c.split("=", 1) for c in a.clone), a.out) if a.history else [produce(".", a.release, a.out)]
    for k in made:
        print("%s: %d files, sha256 %s" % (k.release, len(k.components[0].files), k.archive_sha256))


if __name__ == "__main__":
    main()
