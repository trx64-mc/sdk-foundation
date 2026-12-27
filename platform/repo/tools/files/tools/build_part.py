#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""The bitstream of a core for the other FPGA part, the XC7A100T (MultiCore T53): the core's own build with the part exchanged in the stage.

    tools/build_part.py <id>_100t [--stage-only] [--stop synth|place|route] [--out DIR]

tools/build_core.sh, tools/build_core.tcl and tools/stage_core.py build the XC7A50T and are in its bitstream key (ci/keys.py). They stay as they are, so no
50T key moves; this script is in the 100T key only. It stages the same files (stage_core.inputs) into build/<id>_100t/stage and replaces, in the staged
Tcl files, these lines (the way of MultiCore's tools/mono_part.py):
    set part xc7a50tfgg484-1   ->   set part xc7a100tfgg484-1
    set fpga_type 2            ->   set fpga_type 3        (capability bits 29:28: the boot ROM and the host take the flash addresses from them)
The first may be in several staged Tcl files, once in each (a script that synthesises a block on its own names the part too); the second is in one. A line that is in no
file, or twice in one, stops the script.
Another full 50T part name in a staged .tcl, .xdc, .prj or .xci file (a MIG project, say) stops it too: that file needs a 100T version of its own.
Vivado then runs as in tools/build_core.sh. Output in build/<id>_100t/out: <id>_100t.bit, the reports, vivado.log, wns.txt. Exit 1: no bitstream, no
WNS or a negative one, a bitstream that is not the XC7A100T's, or a constraint on a site this part does not have (Vivado only warns and places it anywhere).
Run it where `vivado` is on the PATH, as tools/build_core.sh. --stage-only needs no Vivado (what lint uses).
"""
import argparse
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))
import stage_core  # noqa: E402
import trx64cfg  # noqa: E402

# (the line, its replacement, its name in a message, may several files have it)
LINES = ((r"^set part xc7a50tfgg484-1[ \t]*$", "set part %s" % trx64cfg.PARTS["t100"]["part"], "set part xc7a50tfgg484-1", True),
         (r"^set fpga_type 2[ \t]*$", "set fpga_type %d" % trx64cfg.PARTS["t100"]["type"], "set fpga_type 2", False))
FIXED = re.compile(r"xc7a50t[a-z]*484")
# Vivado's words for a LOC or a pblock range on a site the part does not have
NO_SITE = re.compile(r"^(?:CRITICAL WARNING|ERROR): .*(?:not a valid site|invalid site|site .*(?:does not exist|not found)|cannot set LOC)", re.I | re.M)
ENV = ("rtl", "features", "defs", "vhdl2008", "sv", "include_dirs")      # core.toml keys the build's Tcl reads as TRX_<KEY>


def die(msg):
    raise SystemExit("build_part: " + msg)


def code(text, comment):
    """text without its whole-line comments."""
    return "\n".join(ln for ln in text.splitlines() if not ln.lstrip().startswith(comment))


def exchange(files):
    """{path: text} of the staged .tcl files -> the changed ones; stops when a line is missing or not clear (LINES)."""
    out = dict(files)
    for pat, new, what, many in LINES:
        n = {p: len(re.findall(pat, t, re.M)) for p, t in out.items()}
        if not any(n.values()) or max(n.values()) > 1 or (sum(n.values()) > 1 and not many):
            die("the line `%s` must be in the build's Tcl files once%s; it is in: %s" % (
                what, " per file" if many else "", ", ".join("%s (%d)" % (p, n[p]) for p in n if n[p]) or "none"))
        for p in n:
            if n[p]:
                out[p] = re.sub(pat, new, out[p], flags=re.M)
    return {p: t for p, t in out.items() if t != files[p]}


def fixed_parts(tree):
    """The staged files that still name a whole 50T part outside a comment line."""
    bad = []
    for p in sorted(tree.rglob("*")):
        if p.suffix in (".tcl", ".xdc", ".prj", ".xci") and FIXED.search(code(p.read_text(encoding="utf-8", errors="replace"), "#")):
            bad.append(str(p.relative_to(tree)))
    return bad


def stage(cid, target):
    """build/<target>/stage: the 50T's stage, the part exchanged. Returns (the stage, the Tcl file Vivado sources, relative to stage/host)."""
    core = Path("cores") / cid
    files = stage_core.inputs(core, stage_core.read(core / "core.toml"))
    top = Path("build") / target
    top.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=top) as td:
        tree = Path(td) / "stage"
        (tree / "host").mkdir(parents=True)
        own = (core / "build.tcl").is_file()
        if not own:
            files.setdefault(Path("tools/build_core.tcl"), Path("tools/build_core.tcl"))
        for dest, src in sorted(files.items()):
            (tree / dest).parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(stage_core.local(src), tree / dest)
        tcl = {p: p.read_text(encoding="utf-8") for p in sorted(tree.rglob("*.tcl"))}
        for p, t in exchange(tcl).items():
            p.write_text(t, encoding="utf-8")
            print("build_part: %s: %s" % (p.relative_to(tree), trx64cfg.PARTS["t100"]["part"]))
        bad = fixed_parts(tree)
        if bad:
            die("%s: these staged files are for the 50T only: %s" % (cid, ", ".join(bad)))
        dest = top / "stage"
        shutil.rmtree(dest, ignore_errors=True)
        tree.rename(dest)
    return dest, ("../cores/%s/build.tcl" % cid) if own else "../tools/build_core.tcl"


def wns_of(timing):
    """The WNS of a timing summary as text, None when it has none (as tools/build_core.sh reads it)."""
    lines = timing.splitlines()
    for i, ln in enumerate(lines):
        if "WNS(ns)" in ln and i + 2 < len(lines) and lines[i + 2].split():
            return lines[i + 2].split()[0]
    return None


def results(b, out, cid, target, rc, stop):
    """Vivado's files from its folder b to out, and the verdict: None, or why the build is red."""
    out.mkdir(parents=True, exist_ok=True)
    for f in ("vivado.log", "timing.rpt", "utilization.rpt", "utilization_synth.rpt", "route_status.rpt"):
        if (b / f).is_file():
            shutil.copyfile(b / f, out / f)
    log = (out / "vivado.log").read_text(encoding="utf-8", errors="replace") if (out / "vivado.log").is_file() else ""
    if rc:
        return "Vivado exited %d; see %s/vivado.log" % (rc, out)
    sites = [m.group(0) for m in NO_SITE.finditer(log)]
    if sites:
        return "%d constraints name a site the XC7A100T does not have:\n  %s" % (len(sites), "\n  ".join(s[:200] for s in sites[:8]))
    if stop != "route":
        return None
    bit = b / (cid + ".bit")
    if not bit.is_file() or not bit.stat().st_size or not (out / "timing.rpt").is_file():
        return "no bitstream; see %s/vivado.log" % out
    if trx64cfg.part_of_bit(bit.read_bytes()) != "t100":
        return "%s is not a bitstream of the XC7A100T" % bit
    shutil.copyfile(bit, out / (target + ".bit"))
    wns = wns_of((out / "timing.rpt").read_text(encoding="utf-8", errors="replace"))
    (out / "wns.txt").write_text("%s %s\n" % (target, wns or "none"))
    try:
        ok = float(wns) >= 0
    except (TypeError, ValueError):
        return "no WNS in %s/timing.rpt" % out
    print("WNS %s ns" % wns)
    return None if ok else "timing failed (WNS %s ns)" % wns


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("target", help="<id>_100t")
    ap.add_argument("--stage-only", action="store_true")
    ap.add_argument("--stop", choices=("synth", "place", "route"), default="route")
    ap.add_argument("--out")
    a = ap.parse_args(argv)
    os.chdir(ROOT)
    cid, part = trx64cfg.split_target(a.target)
    if part != "t100":
        die("%s: the 50T is built by tools/build_core.sh; here <id>_100t" % a.target)
    cfg = trx64cfg.core(cid)
    st, tcl = stage(cid, a.target)
    print("build_part: staged %s" % st, flush=True)
    if a.stage_only:
        return 0
    if not shutil.which("vivado"):
        die("no vivado on the PATH (run it in your vivado-env image: tools/build_local.sh)")
    bd = "build_" + a.target
    b = st / "host" / bd
    b.mkdir(parents=True)                     # Vivado opens -log before the Tcl makes the directory
    env = dict(os.environ, TRX_CORE=cid, TRX_BUILD=bd, TRX_STOP=a.stop, TRX_CACHE=os.environ.get("TRX_CACHE") or str(ROOT / ".cache"),
               HOME=os.environ.get("HOME_VIVADO") or os.path.join(os.environ.get("TMPDIR") or "/tmp", "vivado-home"))
    for k in ENV:
        v = cfg.get(k, "")
        env["TRX_" + k.upper()] = " ".join(v) if isinstance(v, list) else str(v)
    os.makedirs(env["HOME"], exist_ok=True)
    rc = subprocess.run(["vivado", "-mode", "batch", "-nojournal", "-log", bd + "/vivado.log", "-source", tcl], cwd=st / "host", env=env).returncode
    out = Path(a.out) if a.out else Path("build") / a.target / "out"
    why = results(b, out, cid, a.target, rc, a.stop)
    if why:
        die("%s: %s" % (a.target, why))
    if a.stop == "route":
        print("%s %d bytes" % (out / (a.target + ".bit"), (out / (a.target + ".bit")).stat().st_size))
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except (OSError, ValueError) as e:
        die(str(e))
