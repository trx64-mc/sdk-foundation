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
  R13 a stopped update is settled with --keep, by the command it prints: a line both changed, a rewritten file, a dropped file with an own line
  R14 what changed while the update asked is not overwritten: a planned file, a new file, sdk.pin or scope file, the commit; Ctrl-C while writing: the recovery steps
  R15 a file the repository does not have: adopt lists it, the plan says it, --keep leaves it out for good
  R16 outdated: Windows line endings are no difference, a kit block's file is not counted, "changes the bitstream key" where it does, a licence text alone is not offered
  R17 a dropped file that a script or workflow of the repository still names: the plan says so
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

TOML = 'id = "repo/%s"\nproduct = "%s"\nsummary = "s"\nlicence = "GPL-3.0-or-later"\nlicence_files = ["%s"]\nrequires = [%s]\noptional = [%s]\nhistory = [%s]\nnotes = ["do this next"]\n'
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
            "platform/repo/stage/component.toml": TOML % ("stage", "stage", "tools/LIC-s", "", '"tools/build_core.tcl"', '"tools/build_core.sh", "tools/build_core.tcl"'),
            "platform/repo/stage/files/tools/build_core.sh": "build 1\n", "platform/repo/stage/files/tools/build_core.tcl": "tcl\n",
            "platform/repo/tools/component.toml": TOML % ("tools", "tools", "tools/LIC-t", '"repo/pipeline@1.0"', "", '"tools/"'),
            "platform/repo/tools/files/tools/a.sh": new, "platform/repo/tools/files/tools/part.py": "the 100T\n",
            "platform/repo/pipeline/component.toml": TOML % ("pipeline", "pipeline", "ci/LIC", '"repo/tools@1.0"', "", '"ci/"'),
            "platform/repo/pipeline/files/ci/lane.sh": "lane 3\n",
            "platform/repo/stage/files/tools/LIC-s": "GPL\n", "platform/repo/tools/files/tools/LIC-t": "GPL\n", "platform/repo/pipeline/files/ci/LIC": "GPL\n"})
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
        self.assertEqual(got["repo/stage"], ("stage-1.0.0", [], ["blocks/repo/stage/tools/LIC-s"]))
        self.assertEqual(got["repo/tools"], ("tools-1.0.0", ["tools/a.sh", "tools/old.py"], ["blocks/repo/tools/tools/LIC-t", "blocks/repo/tools/tools/part.py"]))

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

    def release(self, name, **files):
        """One more release of a component: files changed at platform/repo/<component>/files/."""
        write(self.foundation, {"platform/repo/%s/files/%s" % (name.split("-")[0], p): t for p, t in files.items()})
        commit(self.foundation)
        repo_release.produce(self.foundation, name, self.bundle)

    def recorded(self, d, path):
        return [(x.id, f.sha256) for x in sources.load(d + "/trx64.sources.toml").sources for f in x.files if f.to == path]

    def printed(self, d, r):
        """The command the stopped update prints, run as it is printed."""
        cmd = next(s for s in r["next_steps"] if "--keep" in s).partition(": trx64mc-cli ")[2]
        self.assertTrue(cmd, r["next_steps"])
        return cli_json(*cmd.split(), "--non-interactive")

    def test_r13_settled_by_hand(self):
        cases = {"text": ("tools/a.sh", BASE.replace("line 6", "line 6 mine"), "line 6 mine and new"), "occupied": ("tools/a.sh", "something else\nof this repository\n", "line 6 new"),
                 "edit-delete": ("tools/old.py", "old\nmine\n", "more of mine")}
        for kind, (path, mine, taken) in cases.items():
            with self.subTest(kind=kind):
                self.dir = support.tempdir(self) + "/core"
                d, _ = self.adopted(**{path: mine})
                rc, r = self.update(d)
                self.assertEqual((rc, [(p["path"], p["kind"]) for p in r["data"]["plan"]["paths"] if p["action"] == "conflict"]), (1, [(path, kind)]))
                self.assertEqual(support.git(d, "status", "--porcelain"), "")
                write(d, {path: mine + taken + "\n"})
                commit(d, "settled by hand")
                self.assertEqual(self.update(d)[0], 1)              # git cannot know it is settled
                rc, r = self.printed(d, self.update(d)[1])
                self.assertEqual(rc, 0, r)
                self.assertEqual(Path(d, path).read_text(), mine + taken + "\n")
                self.assertEqual(Path(d, "ci/lane.sh").read_text(), "lane 3\n")               # the rest of the update came
                self.assertEqual(self.recorded(d, path), [] if kind == "edit-delete" else [("repo/tools", sha256_bytes(self.new.encode()))])
                commit(d)
                self.assertEqual((self.update(d)[0], support.git(d, "status", "--porcelain")), (0, ""))

    def test_r13_the_next_update_merges_from_there(self):
        d, _ = self.adopted(**{"tools/a.sh": BASE.replace("line 6", "line 6 mine")})
        self.assertEqual(cli_json("update", "--root", d, "--non-interactive", "--keep", "tools/a.sh")[0], 0)      # no id: its component and the one that goes with it
        self.assertEqual({x.id: x.release for x in sources.load(d + "/trx64.sources.toml").sources}["repo/pipeline"], "pipeline-1.0.0")
        commit(d)
        self.release("tools-1.1.0", **{"tools/a.sh": self.new.replace("line 9", "line 9 later")})
        self.assertEqual(self.update(d)[0], 0)
        self.assertEqual(Path(d, "tools/a.sh").read_text(), BASE.replace("line 6", "line 6 mine").replace("line 9", "line 9 later"))
        rc, r = cli_json("update", "--root", d, "repo/tools", "--dry-run", "--keep", "nothing/there")
        self.assertEqual((rc, r["checks"][0]["path"]), (2, "nothing/there"))
        self.assertEqual(cli_json("update", "--root", d, "--dry-run", "--keep", "../out")[0], 2)

    def asked(self, d, during, *extra):
        """An update on a terminal: during() runs while "Apply this plan?" is open, then yes."""
        def yes(question):
            if question.startswith("Apply"):
                during()
            return True
        with mock.patch.object(updates, "_interactive", return_value=True), mock.patch.object(updates, "_yes", side_effect=yes):
            return cli_json("update", "--root", d, "repo/tools", "repo/pipeline", *extra)

    def test_r14_changed_while_it_asks(self):
        cases = {"ci/lane.sh was changed": {"ci/lane.sh": "late\n"}, "tools/part.py was created": {"tools/part.py": "late\n"},
                 "trx64.sources.toml was changed": {"trx64.sources.toml": "schema = 1\n"}, "not clean": {"notes.txt": "late\n"}}
        for said, files in cases.items():
            for committed in (False, True):
                with self.subTest(said=said, committed=committed):
                    self.dir = support.tempdir(self) + "/core"
                    d, _ = self.adopted()

                    def during():
                        write(d, files)
                        if committed:
                            commit(d)
                    rc, r = self.asked(d, during)
                    got = [c["message"] for c in r["checks"] if c["status"] == "failed"]
                    self.assertEqual((rc, {c["id"] for c in r["checks"] if c["status"] == "failed"}), (1, {"changed-meanwhile"}))
                    self.assertTrue(any(("another commit" if committed and said == "not clean" else said) in m for m in got), got)
                    for p, t in files.items():
                        self.assertEqual(Path(d, p).read_text(), t)
                    self.assertTrue(os.path.exists(d + "/tools/old.py"))                 # nothing of the plan was written
                    self.assertEqual(len(support.git(d, "status", "--porcelain").split("\n")) - 1, 0 if committed else 1)
        self.dir = support.tempdir(self) + "/core"
        d, _ = self.adopted()
        self.assertEqual(self.asked(d, lambda: None)[0], 0)

    def test_r14_ctrl_c_while_it_writes(self):
        d, _ = self.adopted()
        real, n = updates._write_file, []

        def write_file(full, data, mode):
            n.append(full)
            if len(n) == 2:
                raise KeyboardInterrupt
            return real(full, data, mode)
        with mock.patch.object(updates, "_write_file", side_effect=write_file):
            rc, r = self.update(d)
        self.assertEqual((rc, [c["id"] for c in r["checks"] if c["status"] == "failed"], len(r["data"]["written"])), (1, ["write"], 1))
        self.assertTrue(any("git restore --source=HEAD" in s for s in r["next_steps"]))
        self.assertIn("tools/part.py", r["data"]["recovery"]["remove"])

    def test_r15_a_file_you_do_not_have(self):
        d, r = self.adopted(**{"ci/lane.sh": None, "ci/own.sh": "own\n"})       # nothing of repo/pipeline here
        self.assertIn("absent", [c["id"] for c in r["checks"]])
        self.dir = support.tempdir(self) + "/core"
        d, r = self.adopted(**{"tools/a.sh": None})
        self.assertEqual([c["absent"] for c in r["data"]["components"] if c["id"] == "repo/tools"], [["tools/a.sh"]])
        self.assertIn("you do not have tools/a.sh", json.dumps(r["checks"]))
        rc, r = cli_json("update", "--root", d, "--dry-run", "repo/tools", "repo/pipeline")
        said = {c["path"]: c["message"] for c in r["checks"] if c["id"] == "add"}
        self.assertIn("you do not have this file", said["tools/a.sh"])
        self.assertNotIn("you do not have", said["tools/part.py"])               # a new one
        self.assertEqual(self.update(d, "repo/tools", "repo/pipeline", "--keep", "tools/a.sh")[0], 0)
        self.assertFalse(os.path.exists(d + "/tools/a.sh"))
        commit(d)
        self.release("tools-1.1.0", **{"tools/a.sh": "later\n", "tools/part.py": "later\n"})
        self.assertEqual({i["id"]: i["added"] for i in cli_json("outdated", "--root", d)[1]["data"]["items"]}["repo/tools"], [])
        self.assertEqual(self.update(d)[0], 0)
        self.assertEqual((os.path.exists(d + "/tools/a.sh"), Path(d, "tools/part.py").read_text()), (False, "later\n"))

    def test_r16_outdated(self):
        d, _ = self.adopted(**{"tools/build_core.sh": "build 1\n"})
        self.update(d)
        for n in ("tools/a.sh", "ci/lane.sh"):
            Path(d, n).write_bytes(Path(d, n).read_bytes().replace(b"\n", b"\r\n"))
        commit(d)

        def items():
            r = cli_json("outdated", "--root", d)[1]
            return {i["id"]: i for i in r["data"]["items"]}, {c["id"]: c["message"] for c in r["checks"]}, [i["id"] for i in cli_json("update", "--root", d)[1]["data"]["choices"]]
        got, said, offered = items()
        self.assertEqual((got["repo/tools"]["diverged"], got["repo/pipeline"]["diverged"]), (["tools/a.sh"], []))       # a.sh has an own line
        self.assertEqual((got["repo/stage"]["offer"], offered), (False, []))                         # the licence text alone
        self.release("stage-1.1.0", **{"tools/build_core.sh": "build 2\n"})
        got, said, offered = items()
        self.assertIn("changes the bitstream key: costs a Vivado build", said["repo/stage"])
        self.assertEqual(offered, ["repo/stage"])
        rc, r = cli_json("update", "--root", d, "--dry-run", "repo/stage")
        self.assertIn("bitstream-key", [c["id"] for c in r["checks"]])
        self.assertNotIn("bitstream-key", [c["id"] for c in cli_json("diff", "--root", d, "repo/tools")[1]["checks"]])
        self.release("stage-1.2.0", **{"tools/lib.tcl": "lib\n", "tools/build_core.sh": "build 1\n"})       # against 0.0.0 only lib.tcl is new, and a kit block brought it
        s = sources.load(d + "/trx64.sources.toml")
        s.sources.append(sources.Source("group/block", "kit-1.0.0", "o/r", "0" * 40, "0" * 64, [sources.SourceFile("blocks/group/block/lib.tcl", "tools/lib.tcl", "0" * 64)]))
        sources.write(d + "/trx64.sources.toml", s)
        got, said, offered = items()
        self.assertEqual((got["repo/stage"]["added"], offered), (["blocks/repo/stage/tools/LIC-s"], []))

    def test_r17_still_named(self):
        d, _ = self.adopted(**{".github/workflows/own.yml": "run: python3 tools/old.py\n", "tools/own.py": "older.py  # tools/old.py\n", "README.md": "tools/old.py\n", "docs/a.md.in": "tools/old.py\n"})
        rc, r = cli_json("update", "--root", d, "--dry-run", "repo/tools", "repo/pipeline")
        said = [c["message"] for c in r["checks"] if c["id"] == "still-named"]
        self.assertEqual(len(said), 1)
        self.assertIn("but .github/workflows/own.yml still names it", said[0])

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
            self.assertEqual(c.licence_files, [head + n for n in d["licence_files"]])

    def test_the_licence_of_every_file(self):
        """Each component holds the licence text, and code says its licence itself; the one file without the line is in the bitstream key and keeps its bytes."""
        text, bare = Path(support.ROOT, "LICENSE").read_bytes(), []
        for d in repo_release.manifests(support.ROOT).values():
            files = repo_release.tree(support.ROOT, d)
            self.assertEqual([files[n][0] for n in d["licence_files"]], [text])
            bare += [n for n, (b, _) in files.items() if n not in d["licence_files"] and b"SPDX-License-Identifier: GPL-3.0-or-later" not in b[:400]]
        self.assertEqual(bare, ["tools/vivado_lib.tcl"])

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
