# SPDX-License-Identifier: GPL-3.0-or-later
"""The repository components (repo/stage, repo/tools, repo/pipeline; repo_release.py): their releases, `adopt` without --core and the update after it.

  R1  the releases the CLI carries: every archive matches its index, the newest one of each component is platform/repo as committed
  R2  adopt records each file with the version it came from: the same bytes, or the nearest version when the file has changes of its own; it writes nothing else
  R3  update merges: an own line stays, an unchanged file follows, a file of the new release comes, one that is gone upstream goes
  R4  an own change on the same line stops the whole update, nothing is written
  R5  repo/tools and repo/pipeline go together: one alone is refused and names the other; repo/stage is never part of it
  R6  what adopt refuses: a pin-model core, a core without stage.toml, a dirty tree; a second adopt has nothing to do
  R7  a file that is mostly different stays without history
  R9  Windows line endings are no change: recognised, merged and written back with them; a second update writes nothing; uncommitted changes stop both commands
  R10 two scope files that record the same file: the message names the one that can go, and that settles it
  R11 adopt --stage-map writes cores/<id>/stage.toml from the stage of the present scripts; a made file is named
  R12 the script set of an older init: adopt says what goes and how today's come, and that works; a kit block's tools/ file stays the block's
  R8  the carried releases on a repository in the shape of the maintained cores: BUILD_FILES, CORE_KEYS and an own lint step survive, the files in the
      bitstream key keep their bytes, the 100T's files come
"""
import contextlib
import io
import json
import os
import subprocess
import tarfile
import unittest
from pathlib import Path
from unittest import mock

import support
from trx64mc import cli, delivery, kitindex, repo_release, sources, updates
from trx64mc.paths import sha256_bytes, sha256_file

TOML = 'id = "repo/%s"\nproduct = "%s"\nsummary = "s"\nlicence = "GPL-3.0-or-later"\nrequires = [%s]\noptional = [%s]\nhistory = [%s]\nnotes = ["do this next"]\n'
BASE = "".join("line %d\n" % i for i in range(12))


def cli_json(*args):
    out = io.StringIO()
    with contextlib.redirect_stdout(out), contextlib.redirect_stderr(io.StringIO()):
        rc = cli.main(list(args) + ["--json"])
    return rc, json.loads(out.getvalue())


def commit(repo, msg="x"):
    support.git(repo, "add", "-A")
    support.git(repo, "commit", "-q", "-m", msg)


def write(root, files):
    for p, t in files.items():
        f = Path(root, p)
        f.parent.mkdir(parents=True, exist_ok=True)
        f.write_text(t)


def repo(d, files):
    os.makedirs(d, exist_ok=True)
    support.git(d, "init", "-q", "-b", "main")
    write(d, files)
    commit(d)
    return d


class Made(unittest.TestCase):
    """A made-up core-example history (three commits), its 0.0.0 releases and a 1.0.0 of each component."""

    def setUp(self):
        t = support.tempdir(self)
        ce = repo(t + "/ce", {"tools/a.sh": BASE, "tools/old.py": "old\n", "tools/build_core.sh": "build 1\n", "tools/build_core.tcl": "tcl\n", "ci/lane.sh": "lane 1\n",
                              "README.md": "no component's\n"})
        self.v1 = subprocess.check_output(["git", "-C", ce, "rev-parse", "HEAD"], text=True).strip()
        write(ce, {"tools/a.sh": BASE.replace("line 11", "line 11 two")})
        commit(ce)
        write(ce, {"ci/lane.sh": "lane 2\n"})
        os.unlink(ce + "/tools/old.py")
        commit(ce)
        new = BASE.replace("line 11", "line 11 two").replace("line 6", "line 6 new")
        f = repo(t + "/f", {
            "platform/repo/stage/component.toml": TOML % ("stage", "stage", "", '"tools/build_core.tcl"', '"tools/build_core.sh", "tools/build_core.tcl"'),
            "platform/repo/stage/files/tools/build_core.sh": "build 1\n", "platform/repo/stage/files/tools/build_core.tcl": "tcl\n",
            "platform/repo/tools/component.toml": TOML % ("tools", "tools", '"repo/pipeline@1.0"', "", '"tools/"'),
            "platform/repo/tools/files/tools/a.sh": new, "platform/repo/tools/files/tools/part.py": "the 100T\n",
            "platform/repo/pipeline/component.toml": TOML % ("pipeline", "pipeline", '"repo/tools@1.0"', "", '"ci/"'),
            "platform/repo/pipeline/files/ci/lane.sh": "lane 3\n"})
        self.bundle = t + "/releases"
        repo_release.produce_history(f, ce, {}, self.bundle, rev="main")
        for p in ("stage", "tools", "pipeline"):
            repo_release.produce(f, p + "-1.0.0", self.bundle)
        p = mock.patch.object(updates, "BUNDLE", self.bundle)
        p.start()
        self.addCleanup(p.stop)
        self.foundation, self.new = f, new
        self.files = {"tools/a.sh": BASE.replace("line 1\n", "line 1\nmine\n"), "tools/old.py": "old\n", "tools/build_core.sh": "build 1\nown\n", "tools/own.py": "own\n",
                      "ci/lane.sh": "lane 2\n", "trx64.toml": '[fork]\ncores = ["c"]\n', "cores/c/core.toml": 'id = "c"\n', "cores/c/stage.toml": "schema = 1\n"}
        self.dir = t + "/core"

    def core(self, **change):
        files = dict(self.files, **change)
        return repo(self.dir, {k: v for k, v in files.items() if v is not None})

    def adopted(self, **change):
        d = self.core(**change)
        rc, r = cli_json("adopt", "--root", d)
        self.assertEqual(rc, 0, r)
        self.assertEqual(support.git(d, "status", "--porcelain").strip(), "?? trx64.sources.toml")
        commit(d)
        return d, r

    def update(self, d, *ids):
        return cli_json("update", "--root", d, "--non-interactive", *(ids or ("repo/tools", "repo/pipeline")))

    def test_r2_each_file_with_its_version(self):
        d, r = self.adopted()
        rows = {f["path"]: f for f in r["data"]["files"]}
        self.assertEqual(sorted(rows), ["ci/lane.sh", "tools/a.sh", "tools/build_core.sh", "tools/old.py"])       # own.py and README.md are nobody's
        self.assertEqual((rows["tools/a.sh"]["own_lines"], rows["tools/a.sh"]["version"]["commit"]), (1, self.v1))
        self.assertEqual(rows["ci/lane.sh"]["own_lines"], 0)
        s = {x.id: x for x in sources.load(d + "/trx64.sources.toml").sources}
        self.assertEqual({i: x.release for i, x in s.items()}, {"repo/stage": "stage-0.0.0", "repo/tools": "tools-0.0.0", "repo/pipeline": "pipeline-0.0.0"})
        a = next(f for f in s["repo/tools"].files if f.to == "tools/a.sh")
        self.assertEqual(a.sha256, sha256_bytes(BASE.encode()))                      # the pristine bytes, not the local file's

    def test_r3_update_merges(self):
        d, _ = self.adopted()
        rc, r = self.update(d)
        self.assertEqual(rc, 0, r)
        self.assertEqual(Path(d, "tools/a.sh").read_text(), self.new.replace("line 1\n", "line 1\nmine\n"))
        self.assertEqual(Path(d, "ci/lane.sh").read_text(), "lane 3\n")
        self.assertEqual(Path(d, "tools/part.py").read_text(), "the 100T\n")
        self.assertFalse(os.path.exists(d + "/tools/old.py"))
        self.assertEqual(Path(d, "tools/build_core.sh").read_text(), "build 1\nown\n")
        self.assertIn("do this next", r["next_steps"])
        commit(d)
        self.assertEqual(self.update(d)[1]["data"]["plan"]["selections"][0]["to"], "tools-1.0.0")
        self.assertEqual(support.git(d, "status", "--porcelain").strip(), "")
        rc, r = self.update(d, "repo/stage")                       # nothing upstream changed: the own version stays, the missing build_core.tcl is not added
        self.assertEqual((rc, Path(d, "tools/build_core.sh").read_text(), os.path.exists(d + "/tools/build_core.tcl")), (0, "build 1\nown\n", False))

    def test_r4_the_same_line_stops_all(self):
        d, _ = self.adopted(**{"tools/a.sh": BASE.replace("line 6", "line 6 mine")})
        rc, r = self.update(d)
        self.assertEqual((rc, r["data"]["plan"]["unresolved"]), (1, ["tools/a.sh"]))
        self.assertEqual(support.git(d, "status", "--porcelain").strip(), "")

    def test_r5_together(self):
        d, _ = self.adopted()
        rc, r = self.update(d, "repo/tools")
        self.assertEqual((rc, [a["id"] for a in r["data"]["plan"]["required_additions"]]), (1, ["repo/pipeline"]))
        self.assertTrue(any("update repo/tools repo/pipeline" in s for s in r["next_steps"]))
        rc, r = cli_json("outdated", "--root", d)
        got = {i["id"]: (i["latest"], i["changed"], i["added"]) for i in r["data"]["items"]}
        self.assertEqual(got["repo/stage"], ("stage-1.0.0", [], []))
        self.assertEqual(got["repo/tools"], ("tools-1.0.0", ["tools/a.sh", "tools/old.py"], ["blocks/repo/tools/tools/part.py"]))

    def test_r6_refusals(self):
        d = self.core(**{"cores/c/stage.toml": None})
        rc, r = cli_json("adopt", "--root", d)
        self.assertEqual((rc, [c["id"] for c in r["checks"] if c["status"] == "failed"], os.path.exists(d + "/trx64.sources.toml")), (1, ["no-stage-map"], False))
        write(d, {"cores/c/blocks.lock": ""})
        commit(d)
        self.assertEqual([c["id"] for c in cli_json("adopt", "--root", d)[1]["checks"] if c["status"] == "failed"], ["pin-model"])
        os.unlink(d + "/cores/c/blocks.lock")
        write(d, {"cores/c/stage.toml": "schema = 1\n"})
        self.assertEqual([c["id"] for c in cli_json("adopt", "--root", d)[1]["checks"] if c["status"] == "failed"], ["git"])
        commit(d)
        self.assertEqual(cli_json("adopt", "--root", d, "--dry-run")[0], 0)
        self.assertFalse(os.path.exists(d + "/trx64.sources.toml"))
        self.assertEqual(cli_json("adopt", "--root", d)[0], 0)
        commit(d)
        rc, r = cli_json("adopt", "--root", d)
        self.assertEqual((rc, r["data"]["components"]), (0, []))

    def test_r7_not_ours(self):
        d, r = self.adopted(**{"tools/a.sh": "something else\nof this repository\n"})
        self.assertNotIn("tools/a.sh", [f.to for x in sources.load(d + "/trx64.sources.toml").sources for f in x.files])
        rc, r = self.update(d)                     # the new release has a file there: occupied, never overwritten
        self.assertEqual((rc, r["data"]["plan"]["unresolved"]), (1, ["tools/a.sh"]))

    def test_r9_windows_lines_dirty_twice(self):
        d = self.core()
        for n in ("tools/a.sh", "ci/lane.sh"):
            Path(d, n).write_bytes(Path(d, n).read_bytes().replace(b"\n", b"\r\n"))
        rc, r = cli_json("adopt", "--root", d)
        self.assertEqual((rc, [c["id"] for c in r["checks"] if c["status"] == "failed"]), (1, ["git"]))       # not committed: nothing written
        commit(d)
        rc, r = cli_json("adopt", "--root", d)
        rows = {f["path"]: f["own_lines"] for f in r["data"]["files"]}
        self.assertEqual((rc, rows["ci/lane.sh"], rows["tools/a.sh"]), (0, 0, 1))
        self.assertIn("line-endings", [c["id"] for c in r["checks"]])
        self.assertEqual([c["id"] for c in self.update(d)[1]["checks"] if c["status"] == "failed"], ["git"])    # trx64.sources.toml not committed yet
        commit(d)
        self.assertEqual(self.update(d)[0], 0)
        self.assertEqual(Path(d, "tools/a.sh").read_bytes(), self.new.replace("line 1\n", "line 1\nmine\n").replace("\n", "\r\n").encode())
        self.assertEqual(Path(d, "ci/lane.sh").read_bytes(), b"lane 3\r\n")
        commit(d)
        self.assertEqual((self.update(d)[0], support.git(d, "status", "--porcelain")), (0, ""))

    def test_r10_one_file_two_scopes(self):
        d, _ = self.adopted()
        write(d, {"cores/c/trx64.sources.toml": Path(d, "trx64.sources.toml").read_text()})
        commit(d)
        rc, r = cli_json("adopt", "--root", d)
        self.assertEqual(rc, 2)
        self.assertIn("git rm ", json.dumps(r))
        self.assertNotIn(d, json.dumps(r["checks"]))
        support.git(d, "rm", "-q", "cores/c/trx64.sources.toml")
        commit(d)
        self.assertEqual(self.update(d)[0], 0)

    def test_r11_stage_map(self):
        d = self.core(**{"cores/c/stage.toml": None, "blocks/x/host/top.v": "module top;\n", "blocks/y/other/top.v": "module top;\n", ".gitignore": "/build/\n",
                         "cores/c/core.toml": 'id = "c"\ndata_files = ["rtl/a.mem"]\n', "cores/c/rtl/a.mem": "00\n"})
        self.assertIn("--stage-map c", json.dumps(cli_json("adopt", "--root", d)[1]["next_steps"]))
        self.assertEqual(cli_json("adopt", "--root", d, "--stage-map", "c")[0], 1)                       # no stage yet
        write(d, {"build/c/stage/host/top.v": "module top;\n", "build/c/stage/host/a.mem": "00\n", "build/c/stage/cores/c/rtl/a.mem": "00\n", "build/c/stage/host/made.v": "made\n"})
        rc, r = cli_json("adopt", "--root", d, "--stage-map", "c")
        self.assertEqual((rc, [c["path"] for c in r["checks"]], os.path.exists(d + "/cores/c/stage.toml")), (1, ["host/made.v"], False))
        os.unlink(d + "/build/c/stage/host/made.v")
        rc, r = cli_json("adopt", "--root", d, "--stage-map", "c")
        self.assertEqual((rc, r["data"]["files"]), (0, {"host/top.v": "blocks/x/host/top.v"}))
        commit(d)
        self.assertEqual(cli_json("adopt", "--root", d)[0], 0)

    def test_r12_the_older_scripts(self):
        old = {"tools/%s" % n: "old\n" for n in delivery.OLD_SET}
        d = self.core(**dict(old, **{"tools/a.sh": None, "tools/old.py": None, "tools/build_core.sh": None, "ci/lane.sh": None}))
        rc, r = cli_json("adopt", "--root", d)
        self.assertEqual((rc, [c["id"] for c in r["checks"]]), (1, ["old-scripts"]))
        self.assertIn("old-scripts", [c["id"] for c in cli_json("outdated", "--root", d)[1]["checks"]])
        support.git(d, "rm", "-q", *old)
        commit(d)
        here = os.getcwd()
        self.addCleanup(os.chdir, here)
        os.chdir(d)
        for c in delivery.REPO:
            self.assertEqual(cli_json("add", c)[0], 0, c)
        self.assertEqual(Path(d, "tools/a.sh").read_text(), self.new)
        commit(d)
        self.assertEqual((self.update(d)[0], support.git(d, "status", "--porcelain")), (0, ""))

    def test_a_release_is_made_once(self):
        with self.assertRaises(repo_release.InputError):
            repo_release.produce(self.foundation, "tools-1.0.0", self.bundle)


class Carried(unittest.TestCase):
    def test_r1_the_carried_releases(self):
        rel, products = updates.Releases(), repo_release.manifests(support.ROOT)
        self.assertEqual(sorted(k.release for k in rel.kits if k.release.endswith("-0.0.0")), sorted(p + "-0.0.0" for p in products))
        for k in rel.kits:
            p = os.path.join(updates.BUNDLE, k.archive)
            self.assertEqual(sha256_file(p), k.archive_sha256, k.release)
            with tarfile.open(p) as t:
                self.assertEqual({m.name: sha256_bytes(t.extractfile(m).read()) for m in t.getmembers()}, {f.path: f.sha256 for f in k.components[0].files}, k.release)
        for d in products.values():
            k, c = rel.newest_components()[d["id"]]
            head = "blocks/%s/" % d["id"]
            self.assertEqual({f.path[len(head):]: (f.sha256, f.mode) for f in c.files},
                             {n: (sha256_bytes(b), m) for n, (b, m) in repo_release.tree(support.ROOT, d).items()},
                             "%s is not platform/repo/%s: make a new release (python3 -m trx64mc.repo_release)" % (k.release, d["id"].split("/")[1]))
            self.assertEqual([c.extra[x] for x in ("requires", "optional", "notes")], [d[x] for x in ("requires", "optional", "notes")])

    def test_r8_a_maintained_core(self):
        rel = updates.Releases()
        files = {}
        for k in rel.kits:
            for v in k.components[0].extra.get("versions", []):
                files[v["to"]] = (k, v["from"])                          # the newest version core-example or we handed out
        d = support.tempdir(self)
        want = {}
        for to, (k, frm) in files.items():
            want.setdefault(k.release, (k, {}))[1][frm] = to
        for k, m in want.values():
            for frm, data in updates._read_archive(rel.store, k.archive, k.archive_sha256, list(m)).items():
                write(d, {m[frm]: data.decode()})
        keys = Path(d, "ci/keys.py")
        t = keys.read_text().replace('BUILD_FILES = ["tools/build_core.sh", "tools/build_core.tcl", "tools/stage_core.py"]', 'BUILD_FILES = ["tools/build_core.sh", "tools/stage_core.py"]')
        t = t.replace("CORE_KEYS = CORE_KEYS_ALWAYS + []", 'CORE_KEYS = CORE_KEYS_ALWAYS + ["sv"]')
        self.assertIn('+ ["sv"]', t)
        keys.write_text(t)
        lint = Path(d, "ci/lint.sh")
        t = lint.read_text()
        lint.write_text(t.replace('    step "workflows"\n', '    step "my own check"\n    python3 -I tools/mine.py\n    step "workflows"\n'))
        self.assertNotEqual(t, lint.read_text())
        script = Path(d, "tools/build_core.sh")
        script.write_text(script.read_text() + "# mine\n")
        os.unlink(d + "/tools/build_core.tcl")
        write(d, {"trx64.toml": '[fork]\ncores = ["c"]\n', "cores/c/core.toml": 'id = "c"\n', "cores/c/stage.toml": "schema = 1\n"})
        repo(d, {})
        stage = {n: Path(d, "tools", n).read_bytes() for n in ("build_core.sh", "stage_core.py", "vivado_lib.tcl")}
        self.assertEqual(cli_json("adopt", "--root", d)[0], 0)
        commit(d)
        rc, r = cli_json("update", "--root", d, "--non-interactive", "repo/tools", "repo/pipeline")
        self.assertEqual(rc, 0, [c for c in r["checks"] if c["status"] == "failed"])
        got = keys.read_text()
        for line in ('BUILD_FILES = ["tools/build_core.sh", "tools/stage_core.py"]\n', 'CORE_KEYS = CORE_KEYS_ALWAYS + ["sv"]\n', "PART_FILES = "):
            self.assertIn(line, got)
        self.assertIn("python3 -I tools/mine.py\n", lint.read_text())
        self.assertIn("test_parts.py", lint.read_text())
        self.assertEqual(stage, {n: Path(d, "tools", n).read_bytes() for n in stage})
        self.assertFalse(os.path.exists(d + "/tools/build_core.tcl") or os.path.exists(d + "/tools/register.py"))
        self.assertTrue(all(os.path.isfile(os.path.join(d, "tools", n)) for n in ("build_part.py", "cor_part.py")))
        for f in ("ci/keys.py", "ci/bits.py", "ci/dispatch.py", "tools/build_part.py", "tools/trx64cfg.py", "tests/tools/test_parts.py"):
            compile(Path(d, f).read_text(), f, "exec")
        self.assertEqual(subprocess.run(["bash", "-n", str(lint)]).returncode, 0)


if __name__ == "__main__":
    unittest.main()
