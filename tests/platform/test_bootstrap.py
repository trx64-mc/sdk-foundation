# SPDX-License-Identifier: GPL-3.0-or-later
"""T342.01 S1-S5: init and doctor. Synthetic and local: made-up kit and SDK releases in a store folder (support.make_kit), temporary
folders, the real entry point in a child process; S1 builds the wheel and installs it offline into a fresh venv."""
import hashlib
import json
import os
import re
import shutil
import stat
import subprocess
import sys
import tomllib
import unittest
import zipfile

import support
from trx64mc import VERSION, bootstrap, updates
from trx64mc.delivery import REPO as SCRIPTS

REPO = "trx64-mc/sdk-foundation"
TEMPLATES = os.path.join(support.PLATFORM, "trx64mc", "templates")


def sha(b):
    return hashlib.sha256(b).hexdigest()


def standard_kit(store, release="kit-1.0.0", extra=None):
    """A made-up kit holding every file the Standard map stages (synthetic bytes), the Standard needs on large-core-host, and extra."""
    std = bootstrap.standard()
    comps = {c: {"files": {}} for c in std["components"]}
    for kit_path in std["stage"].values():
        cid = "/".join(kit_path.split("/")[1:3])
        comps[cid]["files"][kit_path[len("blocks/%s/" % cid):]] = "// %s %s\n" % (release, kit_path)
    comps["host-platform/large-core-host"]["needs"] = sorted(std["bindings"])
    comps.update(extra or {})
    return support.make_kit(store, release, comps)


def sdk_pin(store, release="sdk-1.0.0"):
    v = release[4:]
    text = ("sdk_version=%s\nsdk_release=%s\nsdk_repository=%s\nsdk_tarball=trx64-sdk-%s.tar.gz\nsdk_tarball_sha256=%s\nsource_commit=1234abcd\n"
            "base_api=4.5\nabi_major=4\napi_headers_sha256=%s\nbase_archive_sha256=%s\n" % (v, release, REPO, v, "a" * 64, "b" * 64, "c" * 64))
    support.write(store, release + ".sdk.pin", text)
    return text.encode()


def store_with_all(test, extra=None):
    store = os.path.join(support.tempdir(test), "store")
    standard_kit(store, extra=extra)
    sdk_pin(store)
    return store


def write_answers(path, **kw):
    a = {"schema": 1, "id": "mycore", "name": "My Core", "profile": "standard", "kit": "kit-1.0.0", "sdk": "sdk-1.0.0",
         "ci": "none", "git": True}
    a.update(kw)
    lines = ["%s = %s" % (k, str(v).lower() if isinstance(v, bool) else json.dumps(v)) for k, v in a.items() if k != "bindings"]
    if "bindings" in a:
        lines += ["[bindings]"] + ["%s = %s" % (json.dumps(k), json.dumps(v)) for k, v in a["bindings"].items()]
    support.write(os.path.dirname(path), os.path.basename(path), "\n".join(lines) + "\n")
    return path


def tree(root):
    """{relative path: (sha256, executable)} without git metadata and caches."""
    out = {}
    for dp, dns, fns in os.walk(root):
        dns[:] = [d for d in dns if d not in (".git", "__pycache__", ".sdk", "build")]
        for fn in fns:
            p = os.path.join(dp, fn)
            with open(p, "rb") as f:
                out[os.path.relpath(p, root).replace(os.sep, "/")] = (sha(f.read()), bool(os.stat(p).st_mode & 0o100))
    return out


def run(argv, cwd, env=None, **kw):
    e = dict(os.environ, PYTHON=sys.executable)
    e.update(env or {})
    return subprocess.run(argv, cwd=cwd, env=e, capture_output=True, text=True, **kw)


def checks(d, cid=None):
    return [c for c in d["checks"] if cid is None or c["id"] == cid]


def umask():
    u = os.umask(0o022)
    os.umask(u)
    return u


# S1's child: the installed CLI under an audit hook that records every path the process opens or lists (Python's own reads included)
AUDIT = """import json, os, sys
seen = []
def hook(event, args):
    if event in ("open", "os.listdir", "os.scandir") and args and isinstance(args[0], (str, bytes)):
        seen.append(os.path.realpath(os.fsdecode(args[0])))
sys.addaudithook(hook)
from trx64mc.cli import main
rc = main(sys.argv[2:])
data = json.dumps(seen)
with open(sys.argv[1], "w") as f:
    f.write(data)
sys.exit(rc)
"""


def fake_bin(test, docker_rc):
    """A PATH folder with git and bash (links to the real ones) and a docker that logs its arguments and exits docker_rc."""
    b = os.path.join(support.tempdir(test), "bin")
    os.makedirs(b)
    for tool in ("git", "bash"):
        os.symlink(shutil.which(tool), os.path.join(b, tool))
    log = os.path.join(b, "docker.log")
    support.write(b, "docker", "#!/bin/sh\necho \"$*\" >> '%s'\nexit %d\n" % (log, docker_rc), 0o755)
    return b, log


class Bootstrap(unittest.TestCase):
    def init(self, cwd, answers, target, store, *more, expected=0):
        rc, out, err = support.run_cli(["init", "--answers", answers, "--non-interactive", "--store", store, target, "--json", *more], cwd=cwd)
        self.assertEqual(rc, expected, out + err)
        return json.loads(out)

    def test_s01_wheel_in_isolation_standard_without_ci(self):
        """Build the wheel, install it into a fresh venv offline, run init outside any checkout: Standard, CI off, git init only."""
        d = support.tempdir(self)

        def cannot(why):                    # CI (platform.yml) provides setuptools, wheel and venv: there S1 must run
            (self.fail if os.environ.get("CI") else self.skipTest)(why)
        try:
            import setuptools  # noqa: F401
        except ImportError:
            cannot("no setuptools in this Python to build the wheel offline (S1 runs in python:3.11-slim)")
        build = os.path.join(d, "src")
        shutil.copytree(support.PLATFORM, build, ignore=shutil.ignore_patterns("__pycache__", "build", "*.egg-info"))
        r = run([sys.executable, "-m", "pip", "wheel", "--no-deps", "--no-build-isolation", "-q", "-w", os.path.join(d, "dist"), build], d)
        if r.returncode and "No module named pip" in r.stderr:
            cannot("no pip in this Python")
        self.assertEqual(r.returncode, 0, r.stderr)
        whl = [os.path.join(d, "dist", n) for n in os.listdir(os.path.join(d, "dist")) if n.endswith(".whl")]
        self.assertEqual(len(whl), 1)
        with zipfile.ZipFile(whl[0]) as z:
            names = set(z.namelist())
        for dp, dns, fns in os.walk(TEMPLATES):
            dns[:] = [x for x in dns if x != "__pycache__"]
            for fn in fns:
                rel = "trx64mc/templates/" + os.path.relpath(os.path.join(dp, fn), TEMPLATES).replace(os.sep, "/")
                self.assertIn(rel, names, "the wheel lacks a template file")
        venv = os.path.join(d, "venv")
        r = run([sys.executable, "-m", "venv", venv], d)
        if r.returncode:
            cannot("no venv with pip on this Python: " + r.stderr.strip()[-200:])
        vbin = os.path.join(venv, "bin")
        r = run([os.path.join(vbin, "python"), "-m", "pip", "install", "-q", "--no-index", "--no-deps", whl[0]], d)
        self.assertEqual(r.returncode, 0, r.stderr)
        store = store_with_all(self)
        # CoreExample checkouts where a developer has them, beside the empty working and home folders: init must reach none of them
        decoys = [support.write(os.path.join(d, n), "core.toml", "decoy\n") for n in ("TRX64U-MC-CoreExample", "core-example")]
        work, home, aux, tmp = os.path.join(d, "work"), os.path.join(d, "home"), os.path.join(d, "aux"), os.path.join(d, "tmp")
        for x in (work, home, aux, tmp):
            os.makedirs(x)
        answers = write_answers(os.path.join(aux, "answers.toml"), ci="none", git=True)
        support.write(aux, "audit.py", AUDIT)
        # TMPDIR: the scratch of the pin check (updates.pin_problem runs 03's offline restore in a temporary folder)
        env = {"PATH": vbin + os.pathsep + "/usr/bin:/bin", "HOME": home, "TRX64MC_STORE": store, "LANG": "C.UTF-8", "TMPDIR": tmp}
        log = os.path.join(aux, "opened.json")
        argv = [os.path.join(vbin, "python"), "-I", os.path.join(aux, "audit.py"), log, "init", "--answers", answers, "--non-interactive",
                "proj", "--json"]
        r = subprocess.run(argv, cwd=work, env=env, capture_output=True, text=True)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertEqual(json.loads(r.stdout)["status"], "notice", r.stdout)     # notice: no build flow yet (H1)
        proj = os.path.join(work, "proj")
        with open(log) as f:
            opened = sorted(set(json.load(f)))
        real = os.path.realpath
        allowed = [real(p) + os.sep for p in (work, store, venv, sys.base_prefix, tmp)] + [real(answers), os.devnull]
        outside = [p for p in opened if not any(p == a or p.startswith(a) for a in allowed)]
        self.assertEqual(outside, [], "init read outside the target, the store, the answers and its own Python")
        self.assertFalse([p for p in opened if real(work) + os.sep in p and not p.startswith(real(proj)) and
                          ".trx64mc-init-" not in p], "init read in the working folder outside the target and its stage")
        self.assertFalse([x for x in argv + list(env.values()) if "CoreExample" in x or "core-example" in x], "no path to a checkout given")
        self.assertEqual(os.listdir(home), [], "nothing in HOME")
        self.assertEqual(os.listdir(tmp), [], "the pin check's scratch is removed")
        files = tree(proj)
        for rel in ("cores/mycore/core.toml", "cores/mycore/layer2_mycore.v", "cores/mycore/stage.toml", "cores/mycore/app/desc.toml",
                    "cores/mycore/app/sdk.toml", "tests/test_project.py", "tools/build_core.sh", "tools/build_part.py", "ci/lint.sh",
                    ".github/workflows/pipeline.yml", "docs/upstream/both-parts.md", "sdk.pin", "trx64.toml", "trx64.sources.toml", "trx64.answers.toml", ".gitignore", "README.md"):
            self.assertIn(rel, files)
        self.assertTrue(files["tools/build_core.sh"][1], "tools/build_core.sh is executable")
        self.assertFalse([p for p in files if p in ("tools/build.sh", "tools/large_core.tcl", ".github/workflows/checks.yml")], "the older script set is gone")
        with open(os.path.join(proj, "sdk.pin"), "rb") as f:
            self.assertEqual(f.read(), sdk_pin(os.path.join(d, "pin")))
        self.assertTrue(os.path.isdir(os.path.join(proj, ".git")))
        self.assertEqual(support.git(proj, "remote").strip(), "", "no remote")
        self.assertEqual(support.git(proj, "branch", "--all").strip(), "", "no commit, so no branch (no vendor branch)")
        for rel in files:
            with open(os.path.join(proj, rel), "rb") as f:
                data = f.read()
            for bad in [b"TRX64U-MC-CoreExample", home.encode(), aux.encode()] + [os.path.dirname(x).encode() for x in decoys]:
                self.assertNotIn(bad, data, rel)
        self.assertEqual(stat.S_IMODE(os.stat(proj).st_mode), 0o777 & ~umask(), "the project root has the umask's mode, not mkdtemp's")
        r = run([sys.executable, "-m", "unittest", "discover", "-s", "tests", "-p", "test_*.py"], proj, env=env)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)

    def test_s02_custom_cpu_local_provider(self):
        extra = {"cpus/cpu-x": {"files": {"cpu.v": "module cpu; endmodule\n"}, "needs": ["clock:enable", "bus:z"], "provides": ["cpu:x"],
                                "notice": "cpu-x notice\n"},
                 "buses/bus-z": {"files": {"bus.v": "module bus; endmodule\n"}, "provides": ["bus:z"]},
                 "video/unrelated": {"files": {"vid.v": "module vid; endmodule\n"}, "provides": ["video:x"]}}
        store = store_with_all(self, extra)
        d = support.tempdir(self)
        hdl = os.path.join(d, "myhdl")
        support.write(hdl, "clk_en.v", "module clk_en(output ce); assign ce = 1; endmodule\n")
        support.write(hdl, "layer2_mycore.v", "module layer2_mycore; cpu u(); clk_en c(); endmodule\n")
        base = dict(profile="custom", app="none", sdk="", hdl=hdl)
        # a declared requirement of the CPU (bus:z) must be in the answers: in batch mode the answers are the acceptance
        res = self.init(d, write_answers(os.path.join(d, "a1.toml"), components=["cpus/cpu-x"], bindings={"clock:enable": "local"}, **base),
                        "p", store, expected=2)
        self.assertEqual(checks(res, "input")[0]["field"], "components")
        self.assertIn("buses/bus-z", checks(res, "input")[0]["message"])
        # clock:enable has no provider and no binding: stop, naming bindings
        res = self.init(d, write_answers(os.path.join(d, "a2.toml"), components=["cpus/cpu-x", "buses/bus-z"], **base), "p", store, expected=2)
        self.assertEqual(checks(res, "input")[0]["field"], "bindings")
        self.assertFalse(os.path.exists(os.path.join(d, "p")))
        # the plan lists the missing wiring before anything is written
        a = write_answers(os.path.join(d, "a3.toml"), components=["cpus/cpu-x", "buses/bus-z"], bindings={"clock:enable": "local"}, **base)
        plan = self.init(d, a, "p", store, "--dry-run")
        self.assertFalse(plan["data"]["created"])
        self.assertFalse(os.path.exists(os.path.join(d, "p")))
        wiring = plan["data"]["wiring"]
        self.assertIn("cpus/cpu-x: wire local clock:enable", wiring)
        self.assertTrue(any(w.startswith("cpus/cpu-x: verify wiring") for w in wiring))
        self.assertTrue(any(w.startswith("cpus/cpu-x: 1 of its files have no stage path") for w in wiring))
        self.assertTrue(any(w.startswith("no app:") for w in wiring))
        self.assertEqual(sorted(c["id"] for c in plan["data"]["components"]), sorted(["buses/bus-z", "cpus/cpu-x", *SCRIPTS]))
        res = self.init(d, a, "p", store)
        self.assertEqual(res["data"]["wiring"], wiring)
        proj = os.path.join(d, "p")
        self.assertEqual(sorted(p for p in tree(proj) if p.startswith("blocks/")),
                         ["blocks/buses/bus-z/bus.v", "blocks/cpus/cpu-x/NOTICE", "blocks/cpus/cpu-x/cpu.v"])
        self.assertTrue(os.path.isfile(os.path.join(proj, "cores/mycore/layer2_mycore.v")))
        with open(os.path.join(proj, "cores/mycore/core.toml"), "rb") as f:
            self.assertEqual(tomllib.load(f)["rtl"], ["rtl/clk_en.v"])
        for absent in ("cores/mycore/app", "sdk.pin", "cores/mycore/stage.toml"):
            self.assertFalse(os.path.exists(os.path.join(proj, absent)), absent)
        with open(os.path.join(proj, "cores/mycore/wiring.toml"), "rb") as f:
            self.assertEqual(tomllib.load(f)["open"], wiring)
        with open(os.path.join(proj, "trx64.sources.toml"), "rb") as f:
            self.assertEqual(sorted(s["id"] for s in tomllib.load(f)["source"]), sorted(["buses/bus-z", "cpus/cpu-x", *SCRIPTS]))
        rc, out, _ = support.run_cli(["doctor", "--json", "--root", proj])
        doc = json.loads(out)
        self.assertEqual([c["message"] for c in checks(doc, "unresolved")], wiring)
        self.assertEqual((rc, checks(doc, "build")[0]["status"]), (1, "failed"), out)      # no build flow for a custom core either

    def test_s03_replay_is_identical(self):
        store = store_with_all(self)
        d = support.tempdir(self)
        hdl = os.path.join(d, "hdl")
        support.write(hdl, "top.v", "module top; endmodule\n")
        cases = {"standard": dict(ci="github"),
                 "custom": dict(profile="custom", app="standard", hdl=hdl, components=["host-platform/av-port"])}
        for name, kw in cases.items():
            with self.subTest(profile=name):
                self.init(d, write_answers(os.path.join(d, name + ".toml"), **kw), name + "-a", store)
                os.makedirs(os.path.join(d, name + "-b"))                       # a second, empty folder
                self.init(d, os.path.join(d, name + "-a", bootstrap.ANSWERS), name + "-b", store)
                ta, tb = tree(os.path.join(d, name + "-a")), tree(os.path.join(d, name + "-b"))
                self.assertEqual(ta, tb)
                self.assertGreater(len(ta), 10)
        self.assertIn(".github/workflows/pipeline.yml", tree(os.path.join(d, "standard-a")))

    def test_s04_cancel_occupied_invalid(self):
        store = store_with_all(self)
        d = support.tempdir(self)
        parent = os.path.join(d, "parent")
        os.makedirs(parent)
        support.write(parent, "taken/keep.txt", "mine\n")
        # cancel at the confirmation: an occupied ./<id> is refused right after the id, then every default taken, then "no"
        p = subprocess.run([sys.executable, "-m", "trx64mc", "init", "--store", store, "--json"], cwd=parent,
                           env=dict(os.environ, PYTHONPATH=support.PLATFORM), input="taken\nmycore\n" + "\n" * 9 + "no\n",
                           capture_output=True, text=True)
        res = json.loads(p.stdout)                                          # stdout is the report alone; the prompts are on stderr
        self.assertEqual((p.returncode, res["status"]), (1, "failed"), p.stderr)
        self.assertEqual(os.path.basename(checks(res, "cancelled")[0]["path"]), "mycore")
        self.assertIn("Create it?", p.stderr)
        self.assertLess(p.stderr.index("taken is not empty"), p.stderr.index("Display name"), "the target is checked before the next question")
        self.assertEqual(p.stderr.count("Core id"), 2)
        self.assertEqual(sorted(os.listdir(parent)), ["taken"], "nothing created, no stage left behind")
        self.assertEqual(tree(os.path.join(parent, "taken")), {"keep.txt": (sha(b"mine\n"), False)})
        # an occupied path given on the command line: refused before the first question
        p = subprocess.run([sys.executable, "-m", "trx64mc", "init", "--store", store, "--json", "taken"], cwd=parent,
                           env=dict(os.environ, PYTHONPATH=support.PLATFORM), input="", capture_output=True, text=True)
        self.assertEqual((p.returncode, json.loads(p.stdout)["checks"][0]["field"]), (2, "path"), p.stdout)
        self.assertNotIn("Core id", p.stderr)
        # occupied, a file, a link to an empty folder, a missing parent: batch mode, nothing changes
        a = write_answers(os.path.join(d, "a.toml"))
        occ = os.path.join(d, "occ")
        support.write(occ, "keep.txt", "mine\n")
        afile = support.write(d, "afile", "mine\n")
        os.makedirs(os.path.join(d, "empty"))
        link = os.path.join(d, "link")
        os.symlink(os.path.join(d, "empty"), link)
        for target, named in ((occ, occ), (afile, afile), (link, link), (os.path.join(d, "no", "proj"), os.path.join(d, "no"))):
            with self.subTest(target=os.path.basename(target)):
                res = self.init(d, a, target, store, expected=2)
                self.assertEqual((res["checks"][0]["field"], res["checks"][0]["path"]), ("path", named))
        self.assertEqual(tree(occ), {"keep.txt": (sha(b"mine\n"), False)})
        self.assertTrue(os.path.islink(link))
        self.assertEqual(os.listdir(os.path.join(d, "empty")), [])
        with open(afile) as f:
            self.assertEqual(f.read(), "mine\n")
        # an invalid id: one the answers file refuses, and one valid in the file but too long for the standard app (M1)
        res = self.init(d, write_answers(os.path.join(d, "bad.toml"), id="9bad"), "bad", store, expected=2)
        self.assertEqual(res["checks"][0]["field"], "id")
        res = self.init(d, write_answers(os.path.join(d, "long.toml"), id="a234567890123456"), "long", store, expected=2)
        self.assertEqual(res["checks"][0]["field"], "id")
        self.assertIn("at most 15", res["checks"][0]["message"])
        # a display name with @ (tokens are rendered one after another)
        res = self.init(d, write_answers(os.path.join(d, "at.toml"), name="My @CORE_ID@"), "at", store, expected=2)
        self.assertEqual(res["checks"][0]["field"], "name")
        self.assertEqual(sorted(os.listdir(d)), ["a.toml", "afile", "at.toml", "bad.toml", "empty", "link", "long.toml", "occ", "parent"],
                         "no folder, no repository created")

    def test_s04_write_errors_and_the_move(self):
        """M3: an OSError while staging or moving is a FAILED check naming the path (JSON, exit 1), and nothing stays behind. M4: an
        empty target folder is replaced by one rename of the stage. L1: the root gets the umask's mode."""
        store = store_with_all(self)
        d = support.tempdir(self)
        a = write_answers(os.path.join(d, "a.toml"), git=False)
        # the move fails: a target name longer than the file system allows
        long_target = os.path.join(d, "x" * 300)
        res = self.init(d, a, long_target, store, expected=1)
        self.assertEqual(checks(res, "write")[0]["status"], "failed", res)
        self.assertEqual(checks(res, "write")[0]["path"], long_target)
        self.assertFalse(res["data"]["created"])
        self.assertEqual(sorted(os.listdir(d)), ["a.toml"], "the stage is removed")
        # staging fails: the parent folder is not writable (root writes anyway)
        ro = os.path.join(d, "ro")
        os.makedirs(ro)
        os.chmod(ro, 0o555)
        self.addCleanup(os.chmod, ro, 0o755)
        if os.geteuid() != 0:
            res = self.init(d, a, os.path.join(ro, "proj"), store, expected=1)
            self.assertTrue(checks(res, "write")[0]["path"].startswith(ro + os.sep), res)
            self.assertEqual(os.listdir(ro), [])
        # an existing empty folder: replaced by the stage in one rename (a new folder), with the umask's mode
        empty = os.path.join(d, "empty")
        os.makedirs(empty)
        os.chmod(empty, 0o700)
        ino = os.stat(empty).st_ino
        self.init(d, a, empty, store)
        self.assertNotEqual(os.stat(empty).st_ino, ino, "the target folder is the stage, renamed once")
        self.assertEqual(stat.S_IMODE(os.stat(empty).st_mode), 0o777 & ~umask())
        self.assertIn("cores/mycore/core.toml", tree(empty))
        self.assertFalse([n for n in os.listdir(d) if n.startswith(".trx64mc-init-")])

    def test_s03_answers_version_unknown_keys_dry_run_text(self):
        """M2: the CLI version is saved, and a replay by another version gives a NOTICE; L8: unknown keys give a NOTICE; L2: --dry-run in
        text mode shows the plan; L9: the plan says only stage.toml's files are built."""
        store = store_with_all(self)
        d = support.tempdir(self)
        a = write_answers(os.path.join(d, "a.toml"), cli="0.0.1", colour="blue")
        res = self.init(d, a, "proj", store)
        self.assertEqual(checks(res, "answers")[0]["field"], "colour")
        self.assertEqual((checks(res, "answers")[1]["field"], checks(res, "answers")[1]["status"]), ("cli", "notice"))
        self.assertIn("0.0.1", checks(res, "answers")[1]["message"])
        self.assertIn("only the files cores/mycore/stage.toml lists are built", checks(res, "build-inputs")[0]["message"])
        with open(os.path.join(d, "proj", bootstrap.ANSWERS), "rb") as f:
            saved = tomllib.load(f)
        self.assertEqual(saved["cli"], VERSION)
        self.assertNotIn("colour", saved)
        res = self.init(d, os.path.join(d, "proj", bootstrap.ANSWERS), "again", store, "--dry-run")
        self.assertEqual(checks(res, "answers"), [], "the same version replays without a notice")
        rc, out, err = support.run_cli(["init", "--answers", a, "--non-interactive", "--store", store, "again", "--dry-run"], cwd=d)
        self.assertEqual(rc, 0, out + err)
        self.assertIn("Plan: %s" % os.path.join(os.path.realpath(d), "again"), err)        # the child's cwd is the resolved path
        self.assertIn("import host-platform/large-core-host", err)
        self.assertFalse(os.path.exists(os.path.join(d, "again")))

    def test_s02_custom_folders_copy_regular_files_only(self):
        """L3: a .git folder of the developer's HDL is left out; a FIFO is refused naming it."""
        store = store_with_all(self)
        d = support.tempdir(self)
        hdl = os.path.join(d, "hdl")
        support.write(hdl, "top.v", "module top; endmodule\n")
        support.write(hdl, ".git/config", "[core]\n")
        support.write(hdl, "sub/.git", "gitdir: elsewhere\n")
        base = dict(profile="custom", app="none", sdk="", kit="", hdl=hdl)
        self.init(d, write_answers(os.path.join(d, "a.toml"), **base), "p", store)
        self.assertEqual(sorted(p for p in tree(os.path.join(d, "p")) if p.startswith("cores/mycore/rtl/")), ["cores/mycore/rtl/top.v"])
        fifo = os.path.join(hdl, "pipe.v")
        os.mkfifo(fifo)
        res = self.init(d, write_answers(os.path.join(d, "b.toml"), **base), "q", store, expected=2)
        self.assertEqual((res["checks"][0]["field"], res["checks"][0]["path"]), ("hdl", fifo))
        self.assertFalse(os.path.exists(os.path.join(d, "q")))

    def test_s05_generated_standard_runs_its_own_checks(self):
        """The generated-Standard half of S5: lint, tests and doctor of a fresh project through its own scripts and the CLI. The
        CoreExample half is the pilot (T342.05) and is not here; platform.yml's job standard-from-checkout runs this half on the real kit."""
        store = store_with_all(self)
        d = support.tempdir(self)
        res = self.init(d, write_answers(os.path.join(d, "a.toml"), ci="github"), "proj", store)
        # the starter stages from stage.toml (05): init offers the build
        self.assertEqual(checks(res, "build"), [])
        self.assertIn("trx64mc-cli build", res["next_steps"])
        proj = os.path.join(d, "proj")
        r = run([sys.executable, "-m", "unittest", "discover", "-s", "tests", "-p", "test_*.py"], proj)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        # lint and test run ci/lint.sh; what it finds in a real project is platform.yml's job (the kit here is made up)
        os.rename(os.path.join(proj, "ci/lint.sh"), os.path.join(d, "lint.sh"))
        support.write(proj, "ci/lint.sh", 'echo "$1" >> calls\n')
        for stage in ("lint", "test"):
            rc, out, err = support.run_cli([stage, "--json"], cwd=proj)
            self.assertEqual((rc, json.loads(out)["data"]["exit_code"]), (0, 0), err)
        with open(os.path.join(proj, "calls")) as f:
            self.assertEqual(f.read(), "tree\ncore:mycore\n")
        os.unlink(os.path.join(proj, "calls"))
        os.replace(os.path.join(d, "lint.sh"), os.path.join(proj, "ci/lint.sh"))
        rc, out, _ = support.run_cli(["package", "--json"], cwd=proj)
        self.assertEqual(rc, 2, "no bitstream yet")
        b, log = fake_bin(self, 1)
        rc, out, _ = support.run_cli(["doctor", "--json", "--root", proj, "--store", store], env={"PATH": b, "BUILD_IMAGE": ""})
        doc = json.loads(out)
        self.assertEqual(rc, 0, out)         # the image is missing: tools/pack_core.sh fetches it at the first link
        self.assertEqual(checks(doc, "stage")[0]["status"], "ok")
        self.assertEqual(checks(doc, "build")[0]["status"], "ok")
        with open(os.path.join(proj, "ci/images.env")) as f:
            image = re.search(r"(?m)^BUILD_IMAGE=(\S+)", f.read()).group(1)
        self.assertEqual(checks(doc, "build-image")[0]["status"], "notice")
        self.assertIn(image, checks(doc, "build-image")[0]["message"])
        with open(log) as f:
            calls = f.read().splitlines()
        self.assertIn("image inspect " + image, calls)
        self.assertFalse([c for c in calls if "pull" in c], "doctor never pulls")
        self.assertEqual(checks(doc, "history"), [], "the source history is the project's own test (test_source_history)")
        self.assertEqual([c["status"] for c in checks(doc, "sdk-requirements")], ["notice"], "sdk-1.0.0 has no requirements file: legacy")
        self.assertEqual(checks(doc, "sdk")[0]["status"], "notice")         # not restored: doctor provisions nothing
        self.assertIn("python3 tools/sdk_pin.py --fetch", doc["next_steps"])
        self.assertTrue(any(s.startswith("trx64mc-cli outdated") for s in doc["next_steps"]))
        self.assertFalse(os.path.exists(os.path.join(proj, ".sdk")))
        # the image there: both checks pass
        b, _ = fake_bin(self, 0)
        rc, out, _ = support.run_cli(["doctor", "--json", "--root", proj, "--store", store], env={"PATH": b, "BUILD_IMAGE": ""})
        doc = json.loads(out)
        self.assertEqual((rc, checks(doc, "build")[0]["status"], checks(doc, "build-image")[0]["status"]), (0, "ok", "ok"), out)
        # a pack_core.sh of the project's own that finds its image elsewhere: unknown, no failure
        support.write(proj, "tools/pack_core.sh", ". my/images.env\n")
        os.unlink(os.path.join(proj, "ci/images.env"))
        rc, out, _ = support.run_cli(["doctor", "--json", "--root", proj, "--store", store], env={"PATH": b, "BUILD_IMAGE": ""})
        self.assertEqual((rc, checks(json.loads(out), "build-image")[0]["status"]), (0, "notice"), out)
        with open(os.path.join(proj, "cores/mycore/stage.toml"), "rb") as f:
            smap = tomllib.load(f)
        self.assertEqual(smap["schema"], 1)
        self.assertEqual(smap["files"]["host/top.v"], "blocks/host-platform/large-core-host/variants/core-example/top.v")
        self.assertEqual(len(smap["files"]), len(bootstrap.standard()["stage"]))

    def test_s05_doctor_checks_the_pinned_sdk_requirements(self):
        """Coordination §3: doctor checks the pinned SDK's requirements with 04's updates.pinned_requirements (03's sdk.requirements and
        sdk.check), per core: met, a gap, a malformed requirements file, no store."""
        store = store_with_all(self)
        d = support.tempdir(self)
        self.init(d, write_answers(os.path.join(d, "a.toml"), git=False), "proj", store)
        proj = os.path.join(d, "proj")
        support.write(store, "sdk-1.0.0.requirements.toml", 'schema = 1\n[[requires]]\nid = "test:display"\nmajor = 1\nmin_minor = 1\n')

        def req():
            rc, out, err = support.run_cli(["doctor", "--json", "--root", proj, "--store", store])
            return [(c["status"], c["message"]) for c in checks(json.loads(out), "sdk-requirements")]
        found = req()
        self.assertEqual([s for s, _ in found], ["failed"], found)
        self.assertIn("test:display 1.1+", found[0][1])
        self.assertIn("core mycore", found[0][1])
        with open(os.path.join(proj, "trx64.toml"), "a") as f:
            f.write('\n[[provides]]\nid = "test:display"\nmajor = 1\nminor = 2\n')
        self.assertEqual([s for s, _ in req()], ["ok"])
        support.write(store, "sdk-1.0.0.requirements.toml", "schema = 1\nrequires = 1\n")
        found = req()
        self.assertEqual([s for s, _ in found], ["failed"], found)
        self.assertIn("is invalid", found[0][1])
        rc, out, _ = support.run_cli(["doctor", "--json", "--root", proj], env={"TRX64MC_STORE": ""})
        self.assertEqual([c["status"] for c in checks(json.loads(out), "sdk-requirements")], ["notice"], out)

    def test_s04_doctor_reports_malformed_project_files(self):
        """doctor --json keeps its contract on malformed project files: a FAILED check naming file and field, never a traceback."""
        d = support.tempdir(self)
        support.write(d, "trx64.toml", "[fork]\ncores = 1\n")
        rc, out, err = support.run_cli(["doctor", "--json", "--root", d])
        self.assertEqual(rc, 1, out + err)
        self.assertEqual([(c["status"], c["path"], c["field"]) for c in checks(json.loads(out), "cores")],
                         [("failed", "trx64.toml", "fork.cores")])
        support.write(d, "trx64.toml", '[fork]\ncores = ["xc"]\n')
        support.write(d, "cores/xc/core.toml", "rtl = 1\n")
        support.write(d, "cores/xc/layer2_xc.v", "module layer2_xc; endmodule\n")
        support.write(d, "cores/xc/stage.toml", "schema = 1\nfiles = 1\n")
        support.write(d, "cores/xc/wiring.toml", "open = 1\n")
        rc, out, err = support.run_cli(["doctor", "--json", "--root", d])
        self.assertEqual(rc, 1, out + err)
        doc = json.loads(out)
        failed = {(c["id"], c.get("path"), c.get("field")) for c in doc["checks"] if c["status"] == "failed"}
        for want in (("path", "cores/xc/core.toml", "rtl"), ("stage", "cores/xc/stage.toml", "files"), ("wiring", "cores/xc/wiring.toml", "open")):
            self.assertIn(want, failed, out)
        self.assertEqual(checks(doc, "cores"), [])
        support.write(d, "cores/xc/stage.toml", "schema = 1\n")           # no [files] at all: not "0 staged files, OK"
        rc, out, _ = support.run_cli(["doctor", "--json", "--root", d])
        self.assertEqual([(c["status"], c["field"]) for c in checks(json.loads(out), "stage")], [("failed", "files")], out)

    def test_s01_id_that_collides_with_a_template_file(self):
        """The standard app's helper lib/bmp.cc and lib/@CORE_ID@.cc become one path with the id bmp: exit 2 naming it, no target. A path
        two parts of the plan write stops init the same way."""
        store = store_with_all(self)
        d = support.tempdir(self)
        a = write_answers(os.path.join(d, "a.toml"), id="bmp")
        for more in ((), ("--dry-run",)):
            with self.subTest(more=more):
                res = self.init(d, a, "bmp", store, *more, expected=2)
                self.assertEqual((res["checks"][0]["field"], res["checks"][0]["path"]), ("id", "cores/bmp/app/lib/bmp.cc"), res)
                self.assertEqual(sorted(os.listdir(d)), ["a.toml"])
        p = bootstrap.Plan.__new__(bootstrap.Plan)
        p.files = {"README.md": (b"a", "100644")}
        with self.assertRaises(bootstrap.InputError) as e:
            p._add({"README.md": (b"b", "100644")})
        self.assertEqual((e.exception.field, e.exception.path), ("path", "README.md"))

    def test_s03_release_inputs_must_be_the_requested_release(self):
        """An index renamed to another release's file name, and a pin 03 refuses: exit 2 naming the field, nothing created, --dry-run
        included."""
        def renamed(kind):
            def change(store):
                os.rename(os.path.join(store, "%s-1.0.0.kit-index.json" % kind), os.path.join(store, "%s-2.0.0.kit-index.json" % kind))
                return {kind: "%s-2.0.0" % kind}
            return change

        def short_pin(store):
            support.write(store, "sdk-1.0.0.sdk.pin", "sdk_release=sdk-1.0.0\n")
            return {}
        for field, change in (("kit", renamed("kit")), ("sdk", short_pin)):
            store = store_with_all(self)
            d = support.tempdir(self)
            a = write_answers(os.path.join(d, "a.toml"), **change(store))
            for more in ((), ("--dry-run",)):
                with self.subTest(field=field, more=more):
                    res = self.init(d, a, "proj", store, *more, expected=2)
                    self.assertEqual(res["checks"][0]["field"], field, res)
                    self.assertEqual(sorted(os.listdir(d)), ["a.toml"])

    def test_s05_scripts_and_pipeline_under_history(self):
        """init records repo/stage, repo/tools and repo/pipeline at the newest release the CLI carries; both parts are on; update has nothing to do."""
        store = store_with_all(self)
        d = support.tempdir(self)
        self.init(d, write_answers(os.path.join(d, "a.toml"), ci="none"), "proj", store)
        proj = os.path.join(d, "proj")
        with open(os.path.join(proj, "trx64.sources.toml"), "rb") as f:
            got = {s["id"]: s["release"] for s in tomllib.load(f)["source"]}
        carried = updates.Releases().newest_components()
        self.assertEqual({c: got[c] for c in SCRIPTS}, {c: carried[c][0].release for c in SCRIPTS})
        with open(os.path.join(proj, "cores/mycore/core.toml"), "rb") as f:
            self.assertEqual(tomllib.load(f)["parts"], ["t50", "t100"])
        support.git(proj, "init", "-q")
        support.git(proj, "add", "-A")
        support.git(proj, "commit", "-q", "-m", "x")
        rc, out, _ = support.run_cli(["update", *SCRIPTS, "--non-interactive", "--json"], cwd=proj)
        self.assertEqual((rc, support.git(proj, "status", "--porcelain")), (0, ""), out)

    def test_build_flow_of_a_partly_adopted_project(self):
        """A stage map without tools/stage_core.py is a gap even beside an old build_core.sh: build_local.sh would pick the map."""
        d = support.tempdir(self)
        for rel in ("tools/build_local.sh", "tools/build_core.sh"):
            support.write(d, rel, "")
        self.assertEqual(bootstrap.build_flow(d, "demo"), ("tools/build_core.sh", None))
        support.write(d, "cores/demo/stage.toml", "")
        flow, gap = bootstrap.build_flow(d, "demo")
        self.assertIsNone(flow)
        self.assertIn("tools/stage_core.py", gap)
        support.write(d, "tools/stage_core.py", "")
        self.assertIsNone(bootstrap.build_flow(d, "demo")[1])


if __name__ == "__main__":
    unittest.main()
