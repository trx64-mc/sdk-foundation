#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""The two optional core.toml install keys install_dir and install_stage: record 8 of the .cor, the files a core writes into its folder.

    python3 -I tests/tools/test_install_keys.py

  I1  a core.toml without the keys is read as before; the key's pathspecs and build values are the ones of a core that never heard of them
  I2  install_dir: a committed folder is accepted; a wrong value stops with a message naming core.toml and the key (wrong type, empty, a
      character outside A-Z a-z 0-9 . _ + / -, absolute, .., a link that leaves the core, under app/, sim/, override/, logo/, missing, a file,
      the core folder itself, a folder that holds an rtl file, an include dir or a data file)
  I3  install_stage: a script is accepted; refused the same way (wrong type, the path cases, a directory, the script named in rtl)
  I4  the two keys together are refused (they exclude each other)
  I5  ci/keys.py leaves the install folder and the script out of the key's files, the gateware stays in; CORE_KEYS holds neither key
"""
import os
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, os.path.join(ROOT, "tools"))
sys.path.insert(0, os.path.join(ROOT, "ci"))
import trx64cfg  # noqa: E402
import keys  # noqa: E402

FAILS = []
KEYS = ("install_dir", "install_stage")
HEAD = 'id = "t"\nname = "T"\nversion = "0.1.0"\nblocks = ["host"]\nrtl = ["rtl/t.v"]\n'


def check(ok, msg):
    print(("PASS " if ok else "FAIL ") + msg)
    if not ok:
        FAILS.append(msg)


def tree(td):
    """A throw-away cores/t/: rtl/t.v, rtl/inc/, inst/ (files to install), gen/make.py (a script), and one file in each of app/, sim/, override/,
    logo/; rtl/lnk is a link to ../sim."""
    d = os.path.join(td, "cores", "t")
    for sub in ("rtl/inc", "inst/sub", "gen", "app", "sim", "override/host", "logo"):
        os.makedirs(os.path.join(d, sub), exist_ok=True)
    for f in ("rtl/t.v", "rtl/inc/t.vh", "inst/NOTICE", "inst/sub/a.db", "gen/make.py", "app/make.py", "sim/make.py", "override/host/make.py",
              "logo/make.py", "layer2_t.v"):
        open(os.path.join(d, f), "w").write("0\n")
    if not os.path.islink(os.path.join(d, "rtl", "lnk")):
        os.symlink("../sim", os.path.join(d, "rtl", "lnk"))
    return d


def read(td, extra):
    """trx64cfg.core("t") over the throw-away tree, with `extra` after the head of its core.toml."""
    tree(td)
    open(os.path.join(td, "cores", "t", "core.toml"), "w").write(HEAD + extra)
    old = trx64cfg.ROOT
    trx64cfg.ROOT = td
    try:
        return trx64cfg.core("t"), None
    except SystemExit as e:
        return None, str(e)
    finally:
        trx64cfg.ROOT = old


def refused(td, tag, key, bad):
    for text in bad:
        c, err = read(td, text)
        check(err is not None and "cores/t/core.toml" in err and key in err, "%s refused, naming file and key: %s (%s)" % (tag, text.strip().replace("\n", "; "), err))


def unit_install_dir(td):
    c, err = read(td, 'install_dir = "inst"\n')
    check(err is None and c["install_dir"] == "inst", "I2 install_dir = \"inst\" (a committed folder) is accepted (%s)" % err)
    c, err = read(td, 'install_dir = "inst/sub"\n')
    check(err is None, "I2 install_dir = \"inst/sub\" (a folder below one) is accepted (%s)" % err)
    refused(td, "I2", "install_dir", [
        'install_dir = ["inst"]\n',
        'install_dir = 1\n',
        'install_dir = ""\n',
        'install_dir = "in st"\n',
        'install_dir = "inst/$x"\n',
        'install_dir = "/etc"\n',
        'install_dir = "../t/inst"\n',
        'install_dir = "inst/../../x"\n',
        'install_dir = "rtl/lnk"\n',
        'install_dir = "app"\n',
        'install_dir = "sim"\n',
        'install_dir = "override"\n',
        'install_dir = "./logo"\n',
        'install_dir = "missing"\n',
        'install_dir = "inst/NOTICE"\n',
        'install_dir = "."\n',
        'install_dir = "rtl"\n',
        'install_dir = "rtl/inc"\ninclude_dirs = ["rtl/inc"]\n',
        'install_dir = "rtl/inc"\ndata_files = ["rtl/inc/t.vh"]\n',
    ])


def unit_install_stage(td):
    c, err = read(td, 'install_stage = "gen/make.py"\n')
    check(err is None and c["install_stage"] == "gen/make.py", "I3 install_stage = \"gen/make.py\" (a script) is accepted (%s)" % err)
    refused(td, "I3", "install_stage", [
        'install_stage = ["gen/make.py"]\n',
        'install_stage = true\n',
        'install_stage = ""\n',
        'install_stage = "gen/ma ke.py"\n',
        'install_stage = "/usr/bin/env"\n',
        'install_stage = "../t/gen/make.py"\n',
        'install_stage = "rtl/lnk/make.py"\n',
        'install_stage = "app/make.py"\n',
        'install_stage = "sim/make.py"\n',
        'install_stage = "override/host/make.py"\n',
        'install_stage = "logo/make.py"\n',
        'install_stage = "gen/missing.py"\n',
        'install_stage = "gen"\n',
        'install_stage = "."\n',
        'install_stage = "rtl/t.v"\n',
    ])


def unit_keys(td):
    """I5 over a throw-away git repository: the files git ls-files gives for the key's pathspecs."""
    d = tree(td)
    open(os.path.join(d, "core.toml"), "w").write(HEAD)
    git = ["git", "-C", td, "-c", "user.name=t", "-c", "user.email=t@t"]
    subprocess.run(git + ["init", "-q"], check=True)
    subprocess.run(git + ["add", "-A"], check=True)
    subprocess.run(git + ["commit", "-q", "-m", "t"], check=True)

    def files(core):
        out = subprocess.run(git + ["ls-files", "--"] + keys.specs("t", core), check=True, capture_output=True, text=True).stdout
        return set(out.split())

    plain = {}
    every = files(plain)
    check(keys.install_paths(plain) == () and "cores/t/inst/NOTICE" in every and "cores/t/gen/make.py" in every,
          "I1 without the keys the pathspecs are the old ones: the install folder and the script are in the key's files")
    got = files(dict(plain, install_dir="inst"))
    check(every - got == {"cores/t/inst/NOTICE", "cores/t/inst/sub/a.db"}, "I5 install_dir: its files leave the key, nothing else (%s)" % sorted(every - got))
    got = files(dict(plain, install_dir="./inst/"))
    check(every - got == {"cores/t/inst/NOTICE", "cores/t/inst/sub/a.db"}, "I5 install_dir = \"./inst/\" names the same folder (%s)" % sorted(every - got))
    got = files(dict(plain, install_stage="gen/make.py"))
    check(every - got == {"cores/t/gen/make.py"}, "I5 install_stage: the script leaves the key, nothing else (%s)" % sorted(every - got))
    for v in (".", "inst/..", "../x", "/etc"):
        check(files(dict(plain, install_dir=v)) == every, "I5 install_dir = %r (refused by trx64cfg) takes nothing out of the key" % v)
    check("cores/t/rtl/t.v" in got and "cores/t/layer2_t.v" in got, "I5 the gateware stays in the key's files")
    check(not any(k in keys.CORE_KEYS for k in KEYS), "I5 neither key is in CORE_KEYS (no build value)")


def main():
    with tempfile.TemporaryDirectory() as td:
        c, err = read(td, "")
        check(err is None and not any(k in c for k in KEYS), "I1 a core.toml without the keys is read, neither set (%s)" % err)
        check(keys.build_values(c) == keys.build_values(dict(c, install_dir="inst", install_stage="gen/make.py")),
              "I1 the keys move no build value")
    with tempfile.TemporaryDirectory() as td:
        unit_install_dir(td)
    with tempfile.TemporaryDirectory() as td:
        unit_install_stage(td)
    with tempfile.TemporaryDirectory() as td:
        c, err = read(td, 'install_dir = "inst"\ninstall_stage = "gen/make.py"\n')
        check(err is not None and "cores/t/core.toml" in err and "install_dir and install_stage exclude each other" in err,
              "I4 both keys together are refused (%s)" % err)
    with tempfile.TemporaryDirectory() as td:
        unit_keys(td)
    if FAILS:
        sys.exit("%d check(s) failed" % len(FAILS))


main()
