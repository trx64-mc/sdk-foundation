# SPDX-License-Identifier: GPL-3.0-or-later
"""Restore an exact sdk.pin and evaluate versioned service requirements."""
from pathlib import Path
import re
import shutil
import tarfile
import tempfile
from urllib.request import urlopen

from . import command, paths, report, tomlio
from .report import InputError
from .store import LocalStore, Store, StoreError

FIELDS = {"sdk": "sdk_version", "base_api": "base_api", "abi_major": "abi_major",
          "api_headers_sha256": "api_headers_sha256", "commit": "source_commit",
          "base_archive_sha256": "base_archive_sha256"}


def register(sub):
    p = command.add(sub, "restore", "restore the pinned SDK into .sdk", _restore)
    p.add_argument("--offline", action="store_true")
    p.add_argument("--archive", type=Path)


class ReleaseStore(Store):
    """Digest-keyed local cache for one GitHub release. Never resolve latest."""

    def __init__(self, directory, repository, release, offline=False):
        if not re.fullmatch(r"[\w-]+/[\w.-]+", repository) or not re.fullmatch(r"[\w-][\w.-]*", release):
            raise InputError("invalid repository or release")
        self.base = f"https://github.com/{repository}/releases/download/{release}/"
        self.directory = Path(directory)
        self.offline = offline

    def fetch(self, name, sha256):
        if not paths.SHA256.fullmatch(sha256) or not re.fullmatch(r"[\w-][\w.-]*", name):
            raise StoreError("invalid asset name or hash for " + name, artifact=name)
        paths.contained(self.directory, f"{sha256}/{name}")
        folder = self.directory / sha256
        target = folder / name
        if target.exists():
            return LocalStore(folder).fetch(name, sha256)
        if self.offline:
            raise StoreError(f"{name} missing offline, run trx64mc-cli restore or supply --archive", artifact=name)
        try:
            folder.mkdir(parents=True, exist_ok=True)
            with tempfile.TemporaryDirectory(dir=folder) as tmp:
                part = Path(tmp) / name
                with urlopen(self.base + name, timeout=60) as stream, part.open("wb") as out:
                    shutil.copyfileobj(stream, out)
                LocalStore(tmp).fetch(name, sha256)
                part.replace(target)
        except OSError as e:
            raise StoreError(f"cannot restore {name}: {e}", artifact=name) from e
        return str(target)


def requirements(release):
    """Read a requirements.toml path, SDK directory or parsed manifest. Missing legacy metadata is unknown."""
    if isinstance(release, dict):
        data = release
    else:
        path = Path(release)
        if path.is_dir():
            path /= "requirements.toml"
        if not path.exists():
            raise InputError(f"unknown SDK requirements for {release}, manual review required")
        try:
            data = tomlio.load(path)
        except (ValueError, OSError) as e:
            raise InputError(str(e), path=str(path)) from e
    items = data.get("requires")
    if data.get("schema") != 1 or not isinstance(items, list):
        raise InputError("expected schema 1 and a requires list")
    seen = set()
    for item in items:
        if not isinstance(item, dict) or not isinstance(item.get("id"), str) or not item["id"] or item["id"] in seen:
            raise InputError("expected unique SDK service IDs")
        seen.add(item["id"])
        if "major" in item or "min_minor" in item:
            if any(type(item.get(k)) is not int or item[k] < 0 for k in ("major", "min_minor")):
                raise InputError("invalid service revision for " + item["id"])
    return items


def check(required, provided):
    """Compare lists of service dictionaries. A presence-only declaration cannot prove a revision."""
    available = {}
    for p in provided:
        if not isinstance(p, dict) or not isinstance(p.get("id"), str) or p["id"] in available:
            raise InputError("expected unique provider IDs")
        available[p["id"]] = p
    gaps = []
    for need in requirements({"schema": 1, "requires": required}):
        have = available.get(need["id"])
        if have is None or ("major" in need and
                            (type(have.get("major")) is not int or have["major"] != need["major"]
                             or type(have.get("minor")) is not int or have["minor"] < need["min_minor"])):
            gaps.append(dict(id=need["id"], need=need, have=have))
    return gaps


def _pairs(path, separator):
    result = {}
    for line in path.read_text(encoding="utf-8").splitlines():
        if line.strip() and not line.lstrip().startswith("#"):
            parts = line.split(separator, 1)
            if len(parts) != 2 or not all(v.strip() for v in parts):
                raise InputError("invalid metadata line", path=str(path))
            key, value = parts
            if key in result:
                raise InputError("duplicate " + key, path=str(path))
            result[key] = value.strip()
    return result


def _verify(root, pin):
    version = _pairs(root / "VERSION", None)
    for k, field in FIELDS.items():
        if version.get(k) != pin[field]:
            raise StoreError("VERSION mismatch for " + field)
    if paths.sha256_file(root / "lib/libtrxbase.a") != pin["base_archive_sha256"]:
        raise StoreError("base library checksum mismatch")


def restore(root, offline=False, archive=None):
    root = Path(root)
    pin = _pairs(root / "sdk.pin", "=")
    missing = (set(FIELDS.values()) | {"sdk_release", "sdk_repository", "sdk_tarball", "sdk_tarball_sha256"}) - pin.keys()
    if missing:
        raise InputError("missing sdk.pin fields: " + ", ".join(sorted(missing)))
    version, digest = pin["sdk_version"], pin["sdk_tarball_sha256"]
    name, release = pin["sdk_tarball"], pin["sdk_release"]
    base = "trx64-sdk-" + version
    if (not re.fullmatch(r"[0-9]+\.[0-9]+\.[0-9]+", version) or release != "sdk-" + version
            or name != base + ".tar.gz" or not paths.SHA256.fullmatch(digest)):
        raise InputError("inconsistent SDK release, archive or digest")
    cache = Path(paths.contained(root, ".sdk"))
    target = Path(paths.contained(root, f".sdk/{digest}/{base}"))
    if archive is not None:
        archive = Path(archive)
        LocalStore(archive.parent).fetch(archive.name, digest)
    if target.exists():
        _verify(target, pin)
        return target
    if archive is None:
        paths.contained(root, f".sdk/downloads/{digest}/{name}")
        store = ReleaseStore(cache / "downloads", pin["sdk_repository"], release, offline)
        archive = store.fetch(name, digest)
    target.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=target.parent) as tmp:
        with tarfile.open(archive, "r:gz") as tar:
            for entry in tar:
                if entry.isdir() and entry.name == base:
                    continue
                if not entry.name.startswith(base + "/") or not (entry.isfile() or entry.isdir()):
                    raise StoreError("unexpected SDK member " + entry.name)
                path = Path(paths.contained(tmp, entry.name))
                if entry.isdir():
                    path.mkdir(parents=True, exist_ok=True)
                else:
                    path.parent.mkdir(parents=True, exist_ok=True)
                    with tar.extractfile(entry) as src, path.open("xb") as dest:
                        shutil.copyfileobj(src, dest)
                    path.chmod(0o755 if entry.mode & 0o111 else 0o644)
        _verify(Path(tmp) / base, pin)
        (Path(tmp) / base).rename(target)
    return target


def _restore(args):
    r = report.Report(args.command)
    try:
        path = restore(".", args.offline, args.archive)
    except (OSError, EOFError, ValueError, tarfile.TarError, StoreError) as e:
        r.check("sdk", report.FAILED, str(e))
        return r
    r.data["path"] = str(path)
    r.check("sdk", report.OK, "verified SDK", path=str(path))
    if not (path / "requirements.toml").exists():
        r.check("requirements", report.NOTICE, "legacy SDK, compatibility coverage unknown")
    return r
