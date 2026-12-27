# SPDX-License-Identifier: GPL-3.0-or-later
"""Stage a core for Vivado from the files of this repository: cores/<id>/stage.toml maps each stage path to its file, the core's own
files and core.toml data_files beside them. Run from the repository root (tools/build_core.sh does).

From trx64-mc/sdk-foundation platform/trx64mc/templates/tools/tools/stage_core.py (tools 0.1.0). Changed here: the TOML reader is
tools/trx64cfg.py's (the CI image has Python 3.10), and it only stages; tools/build_core.sh runs Vivado."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import sys
import tempfile


def relative(name):
    if (not isinstance(name, str) or "\\" in name or any(ord(c) < 32 for c in name)
            or any(p.lower() in ("", ".", "..", ".git") for p in name.split("/"))):
        raise ValueError(f"expected a project-relative path: {name!r}")
    return Path(name)


def local(path):
    if path.parts[0] in ("build", ".sdk") or any(p.is_symlink() for p in (path, *path.parents)):
        raise ValueError(f"not a local source: {path}")
    return path


def read(path):
    sys.path.insert(0, str(Path(__file__).resolve().parent))
    import trx64cfg
    return trx64cfg.toml_load(str(local(path)))


def paths(cfg, key):
    items = cfg.get(key, [])
    if not isinstance(items, list):
        raise ValueError(f"{key} must be a list")
    return [relative(x) for x in items]


def inputs(core, cfg):
    m = read(core / "stage.toml")
    if type(m.get("schema")) is not int or m["schema"] != 1 or not isinstance(m.get("files"), dict):
        raise ValueError("stage.toml needs schema = 1 and a [files] table")
    files = {relative(k): relative(v) for k, v in m["files"].items()}
    mapped = set(files.values())
    # Standard shares the same HDMI licence text at two distinct stage paths.

    def add(dest, src):
        if dest in files:
            raise ValueError(f"stage collision at {dest}: {files[dest]} and {src}")
        files[dest] = src

    for p in sorted(core.rglob("*")):
        rel = p.relative_to(core)
        if rel.parts[0] in ("app", "sim") or str(rel) in ("stage.toml", "trx64.sources.toml"):
            continue
        if not local(p).is_dir() and p not in mapped:
            add(p, p)
    for p in paths(cfg, "data_files"):
        add(Path("host") / p.name, core / p)
    for p in paths(cfg, "rtl"):
        if core / p not in files:
            raise ValueError(f"missing staged RTL: {core / p}")
    return files


def stage(cid, image):
    core = Path("cores") / cid
    cfg = read(core / "core.toml")
    files = inputs(core, cfg)
    out = Path("build") / cid
    if any(p.is_symlink() for p in (out.parent, out, out / "stage", out / "out", out / "inputs.json")):
        raise ValueError(f"symlink in build output: {out}")
    out.mkdir(parents=True, exist_ok=True)
    dest = out / "stage"
    manifest = {"core": cid, "image": image, "part": "xc7a50tfgg484-1", "files": {}, "scripts": {}}
    with tempfile.TemporaryDirectory(dir=out) as tmp:
        tree = Path(tmp) / "stage"
        (tree / "host").mkdir(parents=True)
        for target, source in sorted(files.items()):
            if not local(source).is_file():
                raise ValueError(f"missing input: {source} for {target}")
            data = source.read_bytes()
            p = tree / target
            p.parent.mkdir(parents=True, exist_ok=True)
            with p.open("xb") as f:
                f.write(data)
            manifest["files"][str(target)] = hashlib.sha256(data).hexdigest()
        for name in ("build_core.sh", "build_core.tcl", "stage_core.py"):
            manifest["scripts"][name] = hashlib.sha256(local(Path("tools") / name).read_bytes()).hexdigest()
        manifest["key"] = hashlib.sha256(json.dumps(manifest, sort_keys=True).encode()).hexdigest()
        record = Path(tmp) / "inputs.json"
        record.write_text(json.dumps(manifest, indent=2, sort_keys=True) + "\n")
        if dest.exists():
            shutil.rmtree(dest)
        tree.rename(dest)
        record.replace(out / "inputs.json")
    print(f"Staged {len(files)} inputs in {dest}, key {manifest['key']}", flush=True)
    return cfg, dest


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("id")
    parser.add_argument("--image", default="", help="recorded in build/<id>/inputs.json")
    args = parser.parse_args()
    if not re.fullmatch("[a-z][a-z0-9_]{1,23}", args.id):
        parser.error("invalid core ID")
    stage(args.id, args.image)
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except (OSError, ValueError) as e:
        raise SystemExit(f"stage_core: {e}")
