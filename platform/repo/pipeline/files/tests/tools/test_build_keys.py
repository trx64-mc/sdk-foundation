#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""The three optional core.toml build keys vhdl2008, include_dirs, data_files (MultiCore T329 D4, S3).

    python3 -I tests/tools/test_build_keys.py

  B1  a core.toml without the keys is read as before (the keys are absent: the defaults are false, [] and [])
  B2  the three keys are accepted with valid values
  B3  a wrong value stops with a message naming core.toml and the key: wrong type, .., absolute path, missing path, a file for a directory,
      a directory for a file, a path under sim/
  B4  the keys are in CORE_KEYS and move the key's build values one by one; a core that names none has "" for each
  B6  sv (read_verilog -sv): a bool, validated; a later key: a core that does not set it keeps its build values
  B7  tools/layer2_ports.py reads the ports of a layer2 module that has a parameter list #( ... ) before them (the Amiga's), as of one without
  B5  a build key added to CORE_KEYS later moves no build values of a core that does not set it, and moves them when it does
"""
import os
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, os.path.join(ROOT, "tools"))
sys.path.insert(0, os.path.join(ROOT, "ci"))
import trx64cfg  # noqa: E402
import keys  # noqa: E402
import layer2_ports  # noqa: E402

FAILS = []
KEYS = ("vhdl2008", "include_dirs", "data_files")


def check(ok, msg):
    print(("PASS " if ok else "FAIL ") + msg)
    if not ok:
        FAILS.append(msg)


def read(td, extra):
    """trx64cfg.core("t") over a throw-away tree whose cores/t/ holds rtl/inc/ (a directory), rtl/t.uc (a file) and sim/s.uc."""
    d = os.path.join(td, "cores", "t")
    for sub in ("rtl/inc", "sim"):
        os.makedirs(os.path.join(d, sub), exist_ok=True)
    os.makedirs(os.path.join(d, "logo"), exist_ok=True)
    if not os.path.islink(os.path.join(d, "rtl", "lnk")):
        os.symlink("../sim", os.path.join(d, "rtl", "lnk"))
    for f in ("rtl/t.uc", "sim/s.uc", "logo/l.uc", "rtl/inc/t.uc"):
        open(os.path.join(d, f), "w").write("0\n")
    open(os.path.join(d, "core.toml"), "w").write('id = "t"\nname = "T"\nversion = "0.1.0"\nblocks = ["host"]\n' + extra)
    old = trx64cfg.ROOT
    trx64cfg.ROOT = td
    try:
        return trx64cfg.core("t"), None
    except SystemExit as e:
        return None, str(e)
    finally:
        trx64cfg.ROOT = old


def main():
    with tempfile.TemporaryDirectory() as td:
        c, err = read(td, "")
        check(err is None and not any(k in c for k in KEYS), "B1 a core.toml without the keys is read, none of them set")
        v = keys.build_values(c)
        check(all(v[k] == "" for k in KEYS), "B1 an unset key is \"\" in the build values (the default)")

        good = 'vhdl2008 = true\ninclude_dirs = ["rtl/inc"]\ndata_files = ["rtl/t.uc"]\n'
        c, err = read(td, good)
        check(err is None and c["vhdl2008"] is True and c["include_dirs"] == ["rtl/inc"] and c["data_files"] == ["rtl/t.uc"], "B2 all three keys accepted (%s)" % err)
        c, err = read(td, 'sv = true\n')
        check(err is None and c["sv"] is True, "B6 sv = true accepted (%s)" % err)
        for text in ('sv = "yes"\n', 'sv = 1\n', 'sv = [true]\n'):
            c, err = read(td, text)
            check(err is not None and "cores/t/core.toml" in err and "sv" in err, "B6 refused, naming file and key: %s" % text.strip())
        c, err = read(td, 'vhdl2008 = false\ninclude_dirs = []\ndata_files = []\n')
        check(err is None, "B2 false and empty lists accepted (%s)" % err)

        bad = [
            ("vhdl2008", 'vhdl2008 = "yes"\n'),
            ("vhdl2008", 'vhdl2008 = 1\n'),
            ("include_dirs", 'include_dirs = "rtl/inc"\n'),
            ("include_dirs", 'include_dirs = [1]\n'),
            ("include_dirs", 'include_dirs = ["../x"]\n'),
            ("include_dirs", 'include_dirs = ["rtl/../../x"]\n'),
            ("include_dirs", 'include_dirs = ["/etc"]\n'),
            ("include_dirs", 'include_dirs = ["rtl/missing"]\n'),
            ("include_dirs", 'include_dirs = ["rtl/t.uc"]\n'),
            ("include_dirs", 'include_dirs = ["sim"]\n'),
            ("data_files", 'data_files = ["rtl/missing.uc"]\n'),
            ("data_files", 'data_files = ["rtl/inc"]\n'),
            ("data_files", 'data_files = ["../t/rtl/t.uc"]\n'),
            ("data_files", 'data_files = ["sim/s.uc"]\n'),
            ("data_files", 'data_files = "rtl/t.uc"\n'),
            ("data_files", 'data_files = ["./sim/s.uc"]\n'),
            ("data_files", 'data_files = ["rtl/lnk/s.uc"]\n'),
            ("data_files", 'data_files = ["logo/l.uc"]\n'),
            ("data_files", 'data_files = ["rtl/a b.uc"]\n'),
            ("data_files", 'data_files = ["rtl/t.uc", "rtl/inc/t.uc"]\n'),
            ("include_dirs", 'include_dirs = ["rtl/lnk"]\n'),
            ("include_dirs", 'include_dirs = ["./sim"]\n'),
            ("include_dirs", 'include_dirs = ["logo"]\n'),
            ("include_dirs", 'include_dirs = ["rtl/in c"]\n'),
            ("include_dirs", 'include_dirs = ["rtl/$x"]\n'),
        ]
        c, err = read(td, 'include_dirs = ["."]\n')
        check(err is None, "B2 include_dirs = [\".\"] (the core folder) is accepted (%s)" % err)
        for key, text in bad:
            c, err = read(td, text)
            check(err is not None and "cores/t/core.toml" in err and key in err, "B3 refused, naming file and key: %s" % text.strip())

    check(all(k in keys.CORE_KEYS for k in KEYS), "B4 the three keys are in CORE_KEYS")
    base = {}
    ref = keys.build_values(base)
    for k, val in (("vhdl2008", True), ("include_dirs", ["rtl/inc"]), ("data_files", ["rtl/t.uc"])):
        moved = keys.build_values(dict(base, **{k: val}))
        others = [o for o in ref if o != k and moved[o] != ref[o]]
        check(moved[k] != ref[k] and not others, "B4 %s moves the build values, and only its own" % k)
    check("sv" in keys.CORE_KEYS and "sv" not in keys.CORE_KEYS_ALWAYS, "B6 sv is a later key: in CORE_KEYS, not in CORE_KEYS_ALWAYS")
    check(keys.build_values(base) == ref and "sv" not in ref, "B6 a core that does not set sv has the same build values as before")
    moved = keys.build_values(dict(base, sv=True))
    check(moved.get("sv") is True and {o: moved[o] for o in ref} == ref, "B6 sv = true moves the build values by its own key only")
    check(keys.build_values(dict(base, sv=False)) != ref, "B6 sv = false, once set, is in the build values")
    with tempfile.TemporaryDirectory() as td:
        ports = "(\n  input wire clk, // the clock\n  output reg [7:0] q,\n  input signed [3:0] s\n);\nendmodule\n"
        want = {"clk": ("input", "[0:0]", False), "q": ("output", "[7:0]", False), "s": ("input", "[3:0]", True)}
        for name, head in (("plain", "module layer2_t "), ("params", "module layer2_t #(\n  parameter integer A = (2 * 3), // (a comment)\n  parameter B = 1\n) ")):
            f = os.path.join(td, name + ".v")
            open(f, "w").write(head + ports)
            check(layer2_ports.module_ports(f, "layer2_t") == want, "B7 layer2_ports reads the ports of a module (%s)" % name)
    saved = keys.CORE_KEYS
    keys.CORE_KEYS = saved + ["t_later"]
    try:
        check(keys.build_values(base) == ref, "B5 a later build key that the core does not set moves no build values")
        check(keys.build_values(dict(base, t_later="x")) != ref, "B5 a later build key that the core sets moves the build values")
    finally:
        keys.CORE_KEYS = saved
    if FAILS:
        sys.exit("%d check(s) failed" % len(FAILS))


main()
