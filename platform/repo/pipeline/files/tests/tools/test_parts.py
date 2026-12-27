#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Both FPGA parts of a core (MultiCore T53): core.toml `parts`, the names, the 100T's stage, the checks, the .cor, the release (no network, no Vivado).

    python3 -I tests/tools/test_parts.py

  P1  without `parts` a core has one target; ["t50", "t100"] gives <id> and <id>_100t; another value stops
  P2  the files and build values of the 50T key are the same with and without the line; the 100T's key has tools/build_part.py and its part
  P3  tools/build_part.py exchanges the part (in every Tcl file that names it) and fpga_type (in one), in tools/build_core.tcl or in the core's own Tcl files
  P4  a missing or double line and a file for the 50T only (a MIG project) stop
  P5  the verdict of a build: the other part's bitstream, a negative or missing WNS and a site the part does not have are red
  P6  ci/bits.py: an entry takes the bitstream of its part only
  P7  tools/cor_part.py packs a .cor for the XC7A100T with an SDK that knows one part and with one that knows both
  P8  the dispatcher names both bitstreams in entries, missing and the work order; a core without the line has one, as before
  P9  ci/release.py: two .cor files in one release, with manifest.json bitstream_100t; one part: the files and the text of before
  P10 ci/bits.py publish: nothing built (every Vivado build failed) ends with a message and no traceback; rc 1 by hand, rc 0 with --allow-empty (the lanes of the other cores go on)
"""
import contextlib
import io
import json
import os
from pathlib import Path
import struct
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, os.path.join(ROOT, "tools"))
sys.path.insert(0, os.path.join(ROOT, "ci"))
import bits  # noqa: E402
import build_part  # noqa: E402
import cor_part  # noqa: E402
import dispatch  # noqa: E402
import keys  # noqa: E402
import release  # noqa: E402
import trx64cfg  # noqa: E402

fails = 0


def check(ok, what):
    global fails
    print("%s %s" % ("PASS" if ok else "FAIL", what))
    fails += 0 if ok else 1


def stops(fn, word):
    try:
        fn()
    except SystemExit as e:
        return word in str(e)
    return False


def w(*v):
    return b"".join(struct.pack(">I", x) for x in v)


def bit(idcode):
    return b"header" + w(0xFFFFFFFF, 0xAA995566, 0x20000000, 0x30008001, 0, 0x30018001, idcode, 0x20000000)


B50, B100 = bit(0x0362C093), bit(0x13631093)      # the 100T with a silicon version in the top 4 bits

# P1
check(trx64cfg.targets("x", {}) == ["x"] and trx64cfg.targets("x", {"parts": ["t50", "t100"]}) == ["x", "x_100t"], "P1 targets")
check(all(stops(lambda v=v: trx64cfg.parts({"parts": v}), "parts") for v in (["t100"], [], "t50", ["t100", "t50"], ["t50", "t200"])), "P1 another value stops")
check([trx64cfg.split_target(t) for t in ("pet", "pet_100t")] == [("pet", "t50"), ("pet", "t100")], "P1 split_target")
check([trx64cfg.part_of_bit(b) for b in (B50, B100, b"", bit(0x1234))] == ["t50", "t100", None, None], "P1 part_of_bit")
# P2
CID = trx64cfg.load(strict=True)[0]["fork"]["cores"][0]      # this repository's first core, whatever parts its core.toml names today
old = {k: v for k, v in trx64cfg.core(CID).items() if k != "parts"}
core = dict(old, parts=["t50", "t100"])
check(keys.specs(CID, core) == keys.specs(CID, old) and keys.build_values(core) == keys.build_values(old), "P2 `parts` is in no key")
check(not any("build_part" in s or "cor_part" in s for s in keys.specs(CID, core)), "P2 the 50T key does not hold the 100T's script")
check([s for s in keys.specs(CID + "_100t", core) if s not in keys.specs(CID, core)] == ["tools/build_part.py"], "P2 the 100T key holds it")
# P3, P4
tcl = "# a build script\nset part xc7a50tfgg484-1\nset fpga_type 2\nputs done\n"
got = build_part.exchange({"a.tcl": tcl, "b.tcl": "source a.tcl\n"})
check(list(got) == ["a.tcl"] and got["a.tcl"] == tcl.replace("set part xc7a50tfgg484-1", "set part xc7a100tfgg484-1").replace("set fpga_type 2", "set fpga_type 3"), "P3 two lines, nothing else")
check(stops(lambda: build_part.exchange({"a.tcl": "set part xc7a50tfgg484-1\n"}), "set fpga_type 2"), "P4 no fpga_type line")
check(sorted(build_part.exchange({"a.tcl": tcl, "ooc.tcl": "set part xc7a50tfgg484-1\nsynth_design\n"})) == ["a.tcl", "ooc.tcl"], "P3 a second script that names the part")
check(stops(lambda: build_part.exchange({"a.tcl": tcl, "b.tcl": tcl}), "b.tcl (1)"), "P4 fpga_type in two files")
check(stops(lambda: build_part.exchange({"a.tcl": tcl + "set part xc7a50tfgg484-1\n"}), "a.tcl (2)"), "P4 a line twice in one file")
with tempfile.TemporaryDirectory() as td:
    for n, t in (("a.xdc", "# xc7a50tfgg484\nset_property LOC X [get_ports a]\n"), ("mig.prj", "<TargetFPGA>xc7a50t-fgg484/-1</TargetFPGA>\n".replace("t-f", "tf")), ("l.tcl", "string match xc7a50t* $part\n")):
        Path(td, n).write_text(t)
    check(build_part.fixed_parts(Path(td)) == ["mig.prj"], "P4 a MIG project for the 50T is named; a comment and vivado_lib's match are not")
here = os.getcwd()
with contextlib.redirect_stdout(io.StringIO()):
    os.chdir(ROOT)
    st, src = build_part.stage(CID, CID + "_100t")
    text = "\n".join(p.read_text(encoding="utf-8") for p in sorted(Path(st).rglob("*.tcl")))
    n_files = sum(1 for p in Path(st).rglob("*") if p.is_file())
    os.chdir(here)
own = os.path.isfile(os.path.join(ROOT, "cores", CID, "build.tcl"))
check(src == ("../cores/%s/build.tcl" % CID if own else "../tools/build_core.tcl") and text.count("set part xc7a100tfgg484-1") >= 1 and "set part xc7a50t" not in text and n_files > 20,
      "P3 the stage of %s for the 100T (%d files)" % (CID, n_files))
# P5
with tempfile.TemporaryDirectory() as td:
    b, o = Path(td, "b"), Path(td, "o")

    def verdict(bitstream=B100, wns="0.012", log="", rc=0):
        b.mkdir(exist_ok=True)
        (b / "x.bit").write_bytes(bitstream)
        (b / "timing.rpt").write_text("    WNS(ns)      TNS(ns)\n    -------      -------\n%s\n" % ("      %s        0.000" % wns if wns else ""))
        (b / "vivado.log").write_text(log)
        with contextlib.redirect_stdout(io.StringIO()):
            return build_part.results(b, o, "x", "x_100t", rc, "route")
    check(verdict() is None and (o / "x_100t.bit").read_bytes() == B100 and (o / "wns.txt").read_text() == "x_100t 0.012\n", "P5 a good build")
    check("not a bitstream" in verdict(B50) and "timing failed" in verdict(wns="-0.010") and "no WNS" in verdict(wns=None) and "exited 1" in verdict(rc=1), "P5 wrong part, negative, no WNS, Vivado red")
    check("does not have" in verdict(log="CRITICAL WARNING: [Common 17-69] Command failed: 'SLICE_X26Y120' is not a valid site name\n"), "P5 a LOC on a missing site")
# P6
with tempfile.TemporaryDirectory() as td:
    def stage(target, data):
        for d in ("in", "out"):
            os.makedirs(os.path.join(td, d), exist_ok=True)
        open(os.path.join(td, "in", target + ".bit"), "wb").write(data)
        with contextlib.redirect_stdout(io.StringIO()):
            return bits.cmd_stage(target, os.path.join(td, "in"), os.path.join(td, "out"), "%s-%s" % (target, "0" * 16))
    check(stage("xy", B50) == 0 and stage("xy_100t", B100) == 0 and os.path.exists(os.path.join(td, "out", "xy_100t-" + "0" * 16, "xy_100t.bit")), "P6 each part's entry")
    check(stops(lambda: stage("xy", B100), "xy wants t50") and stops(lambda: stage("xy_100t", B50), "xy_100t wants t100") and stops(lambda: stage("xy_100t", b"0"), "wants t100"), "P6 the other part's bitstream")
# P7: two made-up cor_pack modules; the real SDK's is used by the lane (package, deliver)
OLD = '''IDCODE_XC7A50T = 0x0362C093
def pack_large(cid, name, bit, fpga="xc7a50t", short=None): return [cid, name, fpga, IDCODE_XC7A50T, short]
def main(argv):
    print(pack_large("a", "b", b"", "xc7a50t", short="s") if argv[0] == "pack-large" else IDCODE_XC7A50T); return 0
'''
NEW = "PARTS = {}\ndef main(argv):\n    print(argv); return 0\n"
with tempfile.TemporaryDirectory() as td:
    def run(src, *a):
        open(os.path.join(td, "cor_pack.py"), "w").write(src)
        sys.modules.pop("cor_pack", None)
        o = io.StringIO()
        sys.dont_write_bytecode, path = True, list(sys.path)
        with contextlib.redirect_stdout(o):
            cor_part.main([os.path.join(td, "cor_pack.py")] + list(a))
        sys.path[:] = path
        return o.getvalue().strip()
    check(run(OLD, "pack-large", "-o", "x") == str(["a", "b", "xc7a100t", 0x03631093, "s"]) and run(OLD, "check", "x") == str(0x03631093), "P7 an SDK for one part")
    check(run(NEW, "pack-large", "-o", "x") == str(["pack-large", "-o", "x", "--fpga", "xc7a100t"]) and run(NEW, "check", "x") == str(["check", "x"]), "P7 an SDK for both parts")
# P8
real = keys.entry, bits.where, trx64cfg.core, dict(os.environ)
with tempfile.TemporaryDirectory() as td:
    cfg = os.path.join(td, "t.toml")
    open(cfg, "w").write('[fork]\ncores = ["example"]\n[vivado]\nhost = "builder"\n')
    keys.entry, bits.where = lambda t, commit=None, image=None: t + "-" + "0" * 16, lambda e: (None, None)

    def plan(c):
        trx64cfg.core = lambda cid: c
        for k in ("GITHUB_STEP_SUMMARY",):
            os.environ.pop(k, None)
        os.environ.update(TRX64_TOML=cfg, GITHUB_EVENT_NAME="push", GITHUB_SHA="a" * 40, WORK_ORDER_OUT=os.path.join(td, "wo"))
        o = io.StringIO()
        with contextlib.redirect_stdout(o):
            dispatch.main([])
        return dict(ln.split("=", 1) for ln in o.getvalue().splitlines()), json.load(open(os.path.join(td, "wo")))
    two, wo2 = plan(core)
    one, wo1 = plan(old)
keys.entry, bits.where, trx64cfg.core = real[:3]
os.environ.clear()
os.environ.update(real[3])
check(json.loads(two["missing"]) == ["example", "example_100t"] and wo2["lanes"] == ["bits:example", "bits:example_100t"] and wo2["entries"][1] == "example_100t-" + "0" * 16
      and json.loads(two["cores"]) == ["example"] and two["hz_timeout"] == "340", "P8 both bitstreams in the plan and the work order")
check(json.loads(one["missing"]) == ["example"] and json.loads(one["entries"]) == {"example": "example-" + "0" * 16} and wo1["lanes"] == ["bits:example"] and one["hz_timeout"] == one["vivado_timeout"],
      "P8 one part: the plan of before")


# P9
class FakeApi:
    token = "t"
    out = None

    def __init__(self, repo):
        pass

    def publish(self, tag, sha, files, body, prerelease=True):
        FakeApi.out = (tag, {n: open(p, "rb").read() for n, p in files.items()}, body)


real_api, release.ghrel.Api = release.ghrel.Api, FakeApi
os.environ.update(GITHUB_REPOSITORY="o/r", GITHUB_SHA="b" * 40, GITHUB_REF_NAME="v1.0.0", GITHUB_REF_TYPE="tag")
with tempfile.TemporaryDirectory() as td:
    def rel(**more):
        dj = {"core": "example", "name": "Example", "commit": "b" * 40, "version": "1.0.0", "bitstream": {"entry": "e50"}, "sdk": {"sdk_release": "sdk-1"}}
        json.dump(dict(dj, **more), open(os.path.join(td, "deliver.json"), "w"))
        for n in ("example.cor", "example_100T.cor"):
            open(os.path.join(td, n), "wb").write(n.encode())
        with contextlib.redirect_stdout(io.StringIO()):
            release.prerelease([td])
        return FakeApi.out
    tag, files, body = rel(bitstream_100t={"entry": "e100"})
    man = json.loads(files["manifest.json"])
    check(tag == "example-v1.0.0" and sorted(files) == ["example.cor", "example_100T.cor", "manifest.json"] and man["bitstream_100t"] == {"entry": "e100"}
          and sorted(man["files"]) == ["example.cor", "example_100T.cor"] and "XC7A100T" in body, "P9 two .cor files in one release")
    _, files, body = rel()
    check(sorted(files) == ["example.cor", "manifest.json"] and "bitstream_100t" not in json.loads(files["manifest.json"])
          and body == "Release of core `example` (Example 1.0.0) from commit `bbbbbbbb` of o/r, made by its pipeline: example.cor, manifest.json, SHA256SUMS. Bitstream entry `e50`, SDK sdk-1.",
          "P9 one part: the files and the text of before")
release.ghrel.Api = real_api

# P10
with tempfile.TemporaryDirectory() as td:
    for top, allow in ((os.path.join(td, "none"), False), (td, False), (td, True), (os.path.join(td, "none"), True)):
        out = io.StringIO()
        try:
            with contextlib.redirect_stdout(out):
                rc = bits.cmd_publish(top, "b" * 40, allow)
            msg = out.getvalue()
        except SystemExit as e:
            rc, msg = 1, str(e)
        check(("nothing to publish" in msg) and rc == (0 if allow else 1), "P10 publish with nothing built: %s, allow_empty=%s: %s" % ("a missing folder" if "none" in top else "an empty folder", allow, msg.strip()[:60]))
print("test_parts: %s" % ("%d failed" % fails if fails else "ok"))
sys.exit(1 if fails else 0)
