#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""The bitstream key of a core (T279.1 P-5): 16 hex digits over the normalised content (ci/code_hash.py: comments and documentation drop
out) of every tracked file its gateware reads, as the git index of a commit holds them, and the build values of core.toml.

    python3 ci/keys.py <id> [--commit C]       print the entry <id>-<key>
    python3 ci/keys.py --all [--commit C]      print {"<id>": "<id>-<key>", ...} for trx64.toml [fork] cores
    python3 ci/keys.py names                   print the entry of each of trx64.toml [fork] cores, one per line
    python3 ci/keys.py specs <id>              print the pathspecs, one per line
    --data DIR (any form): the tree whose trx64.toml, core.toml files and git index are hashed is DIR, not
    this one; DIR is only read, and only this tree's code runs (ci/keys.sh --data, the key run of the maintainer's builder, D17)

The files: cores/<id> without app/, sim/, logo/, core.toml and the install paths (core.toml install_dir, install_stage: record 8 of the .cor,
packaging, not gateware; tools/trx64cfg.py keeps every gateware input out of them; a core's own version of a host file is in); the build scripts tools/build_core.sh,
tools/build_core.tcl and tools/stage_core.py; and every file cores/<id>/stage.toml names outside the core's folder (the staged host, common and
vendor files, all in this repository). The text beside them: the part, trx64.toml vivado.image, core.toml's features, defs, rtl, layer2_extra, vhdl2008, include_dirs and
data_files, sv (set only; a new version or name moves no key; a build key added later enters only when the core sets it). The same content gives the same key in every
fork that has not changed it. Needs the pinned code-hash libraries
(CODE_HASH_LIBS; the build image has them): without them there is no key.

A core for both FPGA parts (core.toml `parts`, MultiCore T53) has two bitstreams, the targets <id> and <id>_100t: each its own entry. <id> above is a target.
The 100T's key has its part in the text and tools/build_part.py beside the files, nothing else is different; `parts` itself is in no key, so naming the 100T
moves no 50T key. A name of BUILD_FILES this repository does not have adds nothing to a key.
"""
import hashlib
import json
import os
import posixpath
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
sys.path.insert(0, os.path.join(ROOT, "tools"))
import trx64cfg  # noqa: E402

DATA = ROOT   # the tree that is hashed (--data DIR); the code is always this tree's
PART = "xc7a50tfgg484-1"
BUILD_FILES = ["tools/build_core.sh", "tools/build_core.tcl", "tools/stage_core.py"]
# The core.toml values in every key, set or not (v0.1.6). A build key added later goes into CORE_KEYS only: it enters the build values when a
# core sets it, so a new key moves no key of a core that does not use it.
CORE_KEYS_ALWAYS = ["features", "defs", "rtl", "layer2_extra", "vhdl2008", "include_dirs", "data_files"]
CORE_KEYS = CORE_KEYS_ALWAYS + ["sv"]


def staged(cid, commit=None):
    """The files of this repository cores/<id>/stage.toml names, outside the core's folder (stage.toml itself is in it)."""
    rel = "cores/%s/stage.toml" % cid
    if commit:
        text = run(["git", "show", "%s:%s" % (commit, rel)]).decode()
    elif os.path.exists(os.path.join(DATA, rel)):
        text = open(os.path.join(DATA, rel), encoding="utf-8").read()
    else:
        return []
    files = trx64cfg.toml_loads(text, rel).get("files", {})
    return sorted(set(f for f in files.values() if not f.startswith("cores/%s/" % cid)))


PART_FILES = {"t50": [], "t100": ["tools/build_part.py"]}      # beside BUILD_FILES in that part's key


def specs(target, core, commit=None):
    cid, part = trx64cfg.split_target(target)
    s = ["cores/%s" % cid] + BUILD_FILES + PART_FILES[part] + [":(literal)" + f for f in staged(cid, commit)]
    s += [":(exclude)cores/%s/%s" % (cid, x) for x in ("app/**", "sim/**", "logo/**", "core.toml") + install_paths(core)]
    return s


def install_paths(core):
    """The sources of record 8 that stay out of the key: core.toml install_dir (its files) and install_stage (the script). A core without them gives
    () and the same pathspecs as before the keys. A value tools/trx64cfg.py would refuse (the core folder, a path that leaves it) stays in the key."""
    out = []
    for k, tail in (("install_dir", "/**"), ("install_stage", "")):
        v = core.get(k)
        p = posixpath.normpath(v) if isinstance(v, str) and v else "."
        if p != "." and not p.startswith("/") and p.split("/")[0] != "..":
            out.append(p + tail)
    return tuple(out)


def run(args, **kw):
    r = subprocess.run(args, cwd=DATA, capture_output=True, **kw)
    if r.returncode != 0:
        raise SystemExit("keys: %s failed: %s" % (" ".join(args[:4]), (r.stderr or b"").decode(errors="replace").strip()))
    return r.stdout


def core_at(cid, commit):
    if not commit:
        return trx64cfg.core(cid)
    text = run(["git", "show", "%s:cores/%s/core.toml" % (commit, cid)]).decode()
    return trx64cfg.toml_loads(text, "cores/%s/core.toml@%s" % (cid, commit[:8]))


def build_values(core):
    """The core.toml text that goes into the key: CORE_KEYS_ALWAYS (an unset key is ""), each later key of CORE_KEYS that the core sets."""
    return {k: core.get(k, "") for k in CORE_KEYS if k in CORE_KEYS_ALWAYS or k in core}


def entry(target, commit=None, image=None):
    cid, part = trx64cfg.split_target(target)
    core = core_at(cid, commit)
    if part not in trx64cfg.parts(core, "cores/%s/core.toml" % cid):
        raise SystemExit("keys: cores/%s/core.toml `parts` does not name %s" % (cid, part))
    if image is None:
        image = trx64cfg.load(strict=True)[0]["vivado"]["image"]
    code_hash = [sys.executable, "-I", os.path.join(HERE, "code_hash.py")]
    run(code_hash + ["check"])
    env = dict(os.environ)
    with tempfile.TemporaryDirectory() as td:
        if commit:
            env["GIT_INDEX_FILE"] = os.path.join(td, "index")
            run(["git", "read-tree", commit], env=env)
        idx = run(["git", "ls-files", "-s", "--"] + specs(target, core, commit), env=env)
    if not idx.strip():
        raise SystemExit("keys: no tracked file of core %s" % cid)
    body = run(code_hash + ["index"], input=idx)
    build = build_values(core)
    name = PART if part == "t50" else trx64cfg.PARTS[part]["part"]
    extra = "%s %s %s\n" % (name, image, json.dumps(build, sort_keys=True))
    return "%s-%s" % (target, hashlib.sha256(body + extra.encode()).hexdigest()[:16])


def all_targets(cfg, commit=None):
    """Every bitstream of trx64.toml [fork] cores: each core's targets, as its core.toml of the commit names the parts."""
    return [t for c in cfg["fork"]["cores"] for t in trx64cfg.targets(c, core_at(c, commit))]


def use_data(d):
    """Hash the tree d instead of this one: trx64cfg reads its trx64.toml and cores/, git runs in it (its index, its objects)."""
    global DATA
    d = os.path.abspath(d)
    if not os.path.isdir(os.path.join(d, ".git")):
        raise SystemExit("keys: --data %s is no git checkout" % d)
    DATA = d
    trx64cfg.ROOT = d


def main(argv):
    commit = None
    for opt in ("--commit", "--data"):
        if opt in argv:
            i = argv.index(opt)
            if i + 1 >= len(argv):
                raise SystemExit(__doc__)
            if opt == "--commit":
                commit = argv[i + 1]
            else:
                use_data(argv[i + 1])
            argv = argv[:i] + argv[i + 2:]
    if argv == ["names"]:
        cfg = trx64cfg.load(strict=True)[0]
        for c in all_targets(cfg, commit):
            print(entry(c, commit, cfg["vivado"]["image"]))
    elif len(argv) == 2 and argv[0] == "specs":
        print("\n".join(specs(argv[1], trx64cfg.core(trx64cfg.split_target(argv[1])[0]))))
    elif argv == ["--all"]:
        cfg = trx64cfg.load(strict=True)[0]
        print(json.dumps({c: entry(c, commit, cfg["vivado"]["image"]) for c in all_targets(cfg, commit)}, sort_keys=True))
    elif len(argv) == 1 and not argv[0].startswith("-"):
        print(entry(argv[0], commit))
    else:
        raise SystemExit(__doc__)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
