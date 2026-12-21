# SPDX-License-Identifier: GPL-3.0-or-later
"""Stage a local LargeCore. Run from the project root with Python 3.11+."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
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
    import tomllib
    with local(path).open("rb") as f:
        return tomllib.load(f)


def paths(cfg, key):
    items = cfg.get(key, [])
    if not isinstance(items, list):
        raise ValueError(f"{key} must be a list")
    return [relative(x) for x in items]


def tcl_list(items):
    return " ".join(re.sub(r'([\\ "{}\[\]$;])', r'\\\1', str(x)) for x in items)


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
        for name in ("build.sh", "build_local.sh", "stage_core.py", "large_core.tcl"):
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
    if sys.argv[1:] == ["--version"]:
        os.execv(sys.executable, [sys.executable, "-I", str(Path(__file__).with_name("tools_version.py"))])
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("id")
    parser.add_argument("--image", required=True)
    parser.add_argument("--stage-only", action="store_true")
    args = parser.parse_args()
    cid = args.id
    if not re.fullmatch("[a-z][a-z0-9_]{1,23}", cid):
        parser.error("invalid core ID")
    # A tag can move. A real build records and runs the same local immutable image.
    image = args.image
    if not args.stage_only:
        image = subprocess.check_output(["docker", "image", "inspect", "--format", "{{.Id}}", args.image], text=True).strip()
        if not re.fullmatch("sha256:[0-9a-f]{64}", image):
            raise ValueError(f"cannot identify local image {args.image}")
    cfg, dest = stage(cid, image)
    if args.stage_only:
        return 0
    root = Path.cwd()
    out = root / dest.parent / "out"
    out.mkdir(exist_ok=True)
    env = dict(HOME="/tmp", TRX_CORE=cid, TRX_BUILD=out, TRX_STOP="route",
               TRX_RTL=tcl_list(paths(cfg, "rtl")), TRX_INCLUDE_DIRS=tcl_list(paths(cfg, "include_dirs")),
               TRX_FEATURES=cfg.get("features", "jtag"), TRX_DEFS=cfg.get("defs", ""),
               TRX_VHDL2008=str(cfg.get("vhdl2008", False)).lower(), TRX_CACHE=root / ".cache")
    script = root / dest / "cores" / cid / "build.tcl"
    if not script.is_file():
        script = root / "tools/large_core.tcl"
    opts = [arg for k, v in env.items() for arg in ("-e", f"{k}={v}")]
    return subprocess.call(["docker", "run", "--pull=never", "--rm", "--init", "-u", f"{os.getuid()}:{os.getgid()}",
                            *opts, "-v", f"{root}:{root}", "-w", root / dest / "host", image,
                            "nice", "-n", "15", "timeout", "4h", "vivado", "-mode", "batch", "-nojournal",
                            "-log", out / "vivado.log", "-source", script])


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except (OSError, ValueError, subprocess.CalledProcessError) as e:
        raise SystemExit(f"stage_core: {e}")
