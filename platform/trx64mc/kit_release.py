# SPDX-License-Identifier: GPL-3.0-or-later
"""Build a local kit asset pair. Run python -m trx64mc.kit_release kit-X.Y.Z OUT at the Foundation root."""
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


def produce(root, release, out):
    if not re.fullmatch(r"kit-[0-9]+\.[0-9]+\.[0-9]+", release):
        raise InputError("expected kit-X.Y.Z")
    root, out = Path(root), Path(out)
    def git(*args):
        return subprocess.check_output(["git", *args], cwd=root, text=True).strip()
    if git("status", "--porcelain", "--untracked-files=all", "--", "blocks"):
        raise InputError("commit block changes before making a release")
    commit = git("rev-parse", "HEAD")
    tracked = set(git("ls-files", "-z", "--", "blocks").split("\0"))
    archive = "trx64-" + release + ".tar.gz"
    out.mkdir(parents=True, exist_ok=True)
    components = []
    with tempfile.TemporaryDirectory(dir=out) as tmp:
        asset = Path(tmp) / archive
        with asset.open("wb") as stream, gzip.GzipFile(filename="", fileobj=stream, mode="wb", mtime=0) as gz, \
                tarfile.open(fileobj=gz, mode="w|") as tar:
            for manifest in sorted(root.glob("blocks/*/*/block.toml")):
                d = tomlio.load(manifest)
                cid = d["group"] + "/" + d["name"]
                base = "blocks/" + cid + "/"
                if manifest.relative_to(root).as_posix() != base + "block.toml" or base + "block.toml" not in tracked:
                    raise InputError("unexpected block path", path=str(manifest))
                notices = d.pop("licence_files")
                hashes = d.pop("sha256")
                files = []
                # Legacy locks select individual variant paths under the original component ID.
                variants = {v["file"] for v in d.get("variant", [])}
                for rel in sorted(set(d.pop("files")) | set(notices) | variants):
                    name = base + paths.check_rel(rel)
                    p = Path(paths.contained(root, name))
                    if name not in tracked or not p.is_file() or p.is_symlink():
                        raise InputError("missing or untracked kit file", path=name)
                    data = p.read_bytes()
                    digest = paths.sha256_bytes(data)
                    if rel in hashes and hashes[rel] != digest:
                        raise InputError("block checksum mismatch", path=name)
                    mode = paths.git_mode(p)
                    info = tarfile.TarInfo(name)
                    info.size, info.mode = len(data), int(mode, 8) & 0o777
                    tar.addfile(info, io.BytesIO(data))
                    files.append(dict(path=name, sha256=digest, mode=mode))
                d.setdefault("targets", ["unverified"])
                components.append(dict(d, id=cid, files=files, licence_files=[base + n for n in notices]))
        index = kitindex.from_dict(dict(schema=1, release=release, repository="trx64-mc/sdk-foundation",
                                        commit=commit, archive=archive, archive_sha256=paths.sha256_file(asset),
                                        components=components))
        if not components:
            raise InputError("empty kit")
        encoded = kitindex.dumps(index)
        asset.replace(out / archive)
        (out / (release + "." + kitindex.NAME)).write_text(encoded, encoding="utf-8")
        return index


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("release")
    parser.add_argument("out")
    args = parser.parse_args()
    produce(".", args.release, args.out)
