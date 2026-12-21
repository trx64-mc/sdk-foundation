# SPDX-License-Identifier: GPL-3.0-or-later
"""T342.04: review, apply or abandon independent updates from a clean git checkout (S1-S8), with apply_import and the adoption of a
legacy pin-model repository. Synthetic and local: temporary git repositories, made-up kit, template and SDK releases in a store folder.

The SDK's requirements (T342.03) and gateware.resolve (T342.02) are stand-ins here (unittest.mock) until those packages land."""
import contextlib
import hashlib
import io
import json
import os
import shlex
import tarfile
import tomllib
import unittest
from unittest import mock

import support
from trx64mc import cli, plans, sources, updates
from trx64mc.report import InputError
from trx64mc.store import LocalStore

REPO = "trx64-mc/sdk-foundation"
FIRST, MIDDLE, LAST = 2, 15, 27
CPU_LINES = ["module cpu6502 (input clk);"] + ["  wire w%02d = 1'b0;" % i for i in range(1, 30)] + ["endmodule"]


def cpu(changes=None):
    lines = list(CPU_LINES)
    for k, v in (changes or {}).items():
        lines[k] = v
    return ("\n".join(lines) + "\n").encode()


def sha(b):
    return hashlib.sha256(b if isinstance(b, bytes) else b.encode()).hexdigest()


def pin_text(release):
    v = release.split("-", 1)[1]
    return ("sdk_version=%s\nsdk_release=%s\nsdk_repository=%s\nsdk_tarball=trx64-sdk-%s.tar.gz\nsdk_tarball_sha256=%s\n"
            % (v, release, REPO, v, sha(release))).encode()


SCRIPT = b"#!/bin/sh\necho build\n"
WORKFLOW = b"name: build\non: push\njobs:\n  build:\n    runs-on: ubuntu-latest\n"
LOGO = b"\x00\x01\x02\x03logo"


def kit_components(cpu_bytes=None, extra=None, vid=b"module vid; endmodule\n", logo=LOGO, drop=(), more=None):
    cpu_files = {"cpu6502.v": cpu_bytes or cpu(), "old.v": b"module old; endmodule\n"}
    cpu_files.update(extra or {})
    for d in drop:
        cpu_files.pop(d)
    comps = {"cpus/cpu-test": {"files": cpu_files, "notice": b"CPU licence\n", "provides": ["cpu:6502"]},
             "video/vid": {"files": {"vid.v": vid, "logo.bin": logo}, "provides": ["test:display@1.1"]}}
    comps.update(more or {})
    return comps


def tools_components(script=SCRIPT, workflow=WORKFLOW):
    return {"templates/tools": {"files": {"scripts/build.sh": script}}, "templates/ci": {"files": {".github/workflows/build.yml": workflow}}}


def set_mode(store, release, path, mode):
    p = os.path.join(store, release + ".kit-index.json")
    with open(p) as f:
        d = json.load(f)
    for c in d["components"]:
        for fl in c["files"]:
            if fl["path"] == path:
                fl["mode"] = mode
    with open(p, "w") as f:
        json.dump(d, f, indent=2, sort_keys=True)


def import_plan(index, mapping, scope=""):
    """A hand-made ImportPlan (02's resolve is not delivered): {component id: destination folder}; templates/<g> becomes template:<g>."""
    comps = []
    for cid, dest in mapping.items():
        c = index.get(cid)
        base = "blocks/%s/" % cid
        files = [plans.PlannedFile(f.path, (dest + "/" if dest else "") + f.path[len(base):], f.sha256, f.mode) for f in c.files]
        sid = "template:" + cid.split("/", 1)[1] if cid.startswith("templates/") else cid
        comps.append(plans.PlannedComponent(sid, index.release, index.repository, index.commit, index.archive, index.archive_sha256,
                                            scope, files))
    return plans.ImportPlan(comps)


def fake_resolve(index, ids, bindings=None, scope=""):
    comps = []
    for cid in ids:
        c = index.get(cid)
        files = [plans.PlannedFile(f.path, "rtl/%s/%s" % (cid.split("/")[1], f.path.split("/")[-1]), f.sha256, f.mode) for f in c.files]
        comps.append(plans.PlannedComponent(cid, index.release, index.repository, index.commit, index.archive, index.archive_sha256,
                                            scope, files))
    return plans.ImportPlan(comps)


REQS = {"sdk-1.0.0": [{"id": "test:display", "major": 1, "min_minor": 1}],
        "sdk-1.1.0": [{"id": "test:display", "major": 1, "min_minor": 2}]}


def fake_check(required, provided):
    gaps = []
    for r in required:
        have = [p for p in provided if p["id"] == r["id"]]
        ok = any(p["major"] == r["major"] and p["minor"] is not None and p["minor"] >= r["min_minor"] for p in have)
        if not ok:
            gaps.append({"id": r["id"], "need": "%d.%d" % (r["major"], r["min_minor"]),
                         "have": ["%s.%s" % (p["major"], p["minor"]) for p in have]})
    return gaps


def sdk_mocks(reqs=None):
    """Stand-ins of 03 (foundation #8): requirements(path of <release>.requirements.toml) raises InputError without metadata."""
    reqs = REQS if reqs is None else reqs

    def requirements(path):
        release = os.path.basename(path)[:-len(".requirements.toml")]
        if release not in reqs:
            raise InputError("%s: no requirements metadata (legacy SDK)" % path)
        return reqs[release]

    return [mock.patch("trx64mc.sdk.requirements", side_effect=requirements),
            mock.patch("trx64mc.sdk.check", side_effect=fake_check),
            mock.patch("trx64mc.gateware.resolve", side_effect=fake_resolve)]


def snapshot(root):
    files = {}
    for dp, dns, fns in os.walk(root):
        if ".git" in dns:
            dns.remove(".git")
        for fn in fns:
            p = os.path.join(dp, fn)
            with open(p, "rb") as f:
                files[os.path.relpath(p, root).replace(os.sep, "/")] = (sha(f.read()), bool(os.stat(p).st_mode & 0o100))
    try:
        head = support.git(root, "rev-parse", "HEAD").strip()
    except RuntimeError:
        head = None
    return {"files": files, "index": support.git(root, "ls-files", "-s"), "head": head,
            "status": support.git(root, "status", "--porcelain=v1", "--untracked-files=all")}


def changed(a, b):
    fa, fb = a["files"], b["files"]
    return {p for p in set(fa) | set(fb) if fa.get(p) != fb.get(p)}


class Fixture:
    """A project with a core `demo` (CPU and video components), the template groups scripts and ci, and sdk.pin, imported with
    apply_import from kit-1.0.0, tools-1.0.0 and sdk-1.0.0 and committed."""

    def __init__(self, test, commit=True, files=None, kit=None):
        self.t = test
        d = support.tempdir(test)
        self.store, self.root = os.path.join(d, "store"), os.path.join(d, "proj")
        self.kit_a = support.make_kit(self.store, "kit-1.0.0", kit or kit_components())
        self.tools_a = support.make_kit(self.store, "tools-1.0.0", tools_components())
        set_mode(self.store, "tools-1.0.0", "blocks/templates/tools/scripts/build.sh", "100755")
        self.tools_a = updates.Releases(self.store).find("tools-1.0.0", REPO)
        self.sdk("sdk-1.0.0")
        base = {"README.md": "demo\n", "sdk.pin": pin_text("sdk-1.0.0"), ".gitignore": "build/\n",
                "cores/demo/core.toml": 'id = "demo"\nrtl = ["rtl/cpu/cpu6502.v", "rtl/vid/vid.v"]\n'}
        base.update(files or {})
        if commit:
            support.git_repo(self.root, base)
        else:
            os.makedirs(self.root)
            support.git(self.root, "init", "-q", "-b", "main")
            for k, v in base.items():
                support.write(self.root, k, v)
        store = LocalStore(self.store)
        for plan in (import_plan(self.kit_a, {"cpus/cpu-test": "cores/demo/rtl/cpu", "video/vid": "cores/demo/rtl/vid"}, "demo"),
                     import_plan(self.tools_a, {"templates/tools": "", "templates/ci": ""}, "")):
            r = updates.apply_import(self.root, plan, store)
            test.assertEqual(r.status, "ok", r.to_dict())
        if commit:
            self.commit("import")

    def sdk(self, release):
        with open(os.path.join(self.store, release + ".sdk.pin"), "wb") as f:
            f.write(pin_text(release))

    def publish(self, release, components):
        return support.make_kit(self.store, release, components)

    def commit(self, msg):
        support.git(self.root, "add", "-A")
        support.git(self.root, "commit", "-q", "-m", msg)
        return support.git(self.root, "rev-parse", "HEAD").strip()

    def path(self, rel):
        return os.path.join(self.root, *rel.split("/"))

    def read(self, rel):
        with open(self.path(rel), "rb") as f:
            return f.read()

    def write(self, rel, data):
        support.write(self.root, rel, data)

    def run(self, *args):
        """The real entry point in a child process."""
        rc, out, err = support.run_cli(list(args) + ["--root", self.root, "--store", self.store, "--json"])
        return rc, json.loads(out)

    def call(self, *args):
        """The entry point in this process, so the stand-ins of 02 and 03 apply."""
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            rc = cli.main(list(args) + ["--root", self.root, "--store", self.store, "--json"])
        return rc, json.loads(out.getvalue())

    def source(self, scope, sid):
        p = self.path(scope + "/" + sources.NAME if scope else sources.NAME)
        for s in sources.load(p).sources:
            if s.id == sid:
                return s
        return None

    def snapshot(self):
        return snapshot(self.root)


def paths_of(d):
    return {p["path"]: p for p in d["data"]["plan"]["paths"]}


def check_ids(d, status=None):
    return [c["id"] for c in d["checks"] if status is None or c["status"] == status]


class TestUpdates(unittest.TestCase):
    CPU = "cores/demo/rtl/cpu/cpu6502.v"
    OLD = "cores/demo/rtl/cpu/old.v"

    def test_s01_update_only_the_cpu(self):
        fx = Fixture(self)
        fx.publish("kit-1.1.0", kit_components(cpu_bytes=cpu({LAST: "  wire w27 = 1'b1;"}), vid=b"module vid2; endmodule\n"))
        fx.publish("tools-1.1.0", tools_components(script=SCRIPT + b"echo more\n", workflow=WORKFLOW + b"# v2\n"))
        fx.sdk("sdk-1.1.0")
        before = fx.snapshot()
        rc, d = fx.run("outdated")
        self.assertEqual(rc, 0, d)
        newer = {i["id"] for i in d["data"]["items"] if i["latest"] != i["current"]}
        self.assertEqual(newer, {"cpus/cpu-test", "video/vid", "template:tools", "template:ci", "sdk"})
        rc, d = fx.run("update", "--non-interactive")                     # a bare update shows the choices
        self.assertEqual((rc, {c["id"] for c in d["data"]["choices"]}, check_ids(d, "notice")), (0, newer, ["choice"] * 5))
        rc, d = fx.run("diff", "ci")
        self.assertEqual((rc, paths_of(d)[".github/workflows/build.yml"]["action"]), (0, "update"))
        rc, d = fx.run("diff", "cpus/cpu-test")
        self.assertEqual(rc, 0, d)
        self.assertEqual(paths_of(d)[self.CPU]["action"], "update")
        self.assertIn("+  wire w27 = 1'b1;", paths_of(d)[self.CPU]["diff"])
        self.assertEqual(fx.snapshot(), before)
        rc, d = fx.run("update", "cpus/cpu-test", "--non-interactive")
        self.assertEqual(rc, 0, d)
        after = fx.snapshot()
        self.assertEqual(changed(before, after), {self.CPU, "cores/demo/trx64.sources.toml"})
        self.assertEqual((after["head"], after["index"]), (before["head"], before["index"]))        # nothing staged or committed
        self.assertEqual(fx.read(self.CPU), cpu({LAST: "  wire w27 = 1'b1;"}))
        self.assertEqual(fx.source("cores/demo", "cpus/cpu-test").release, "kit-1.1.0")
        self.assertEqual(fx.source("cores/demo", "video/vid").release, "kit-1.0.0")
        self.assertTrue(after["files"]["scripts/build.sh"][1])                                      # the executable bit stays

    def test_tools_update_keeps_the_executable_bit(self):
        fx = Fixture(self)
        fx.publish("tools-1.1.0", tools_components(script=SCRIPT + b"echo more\n"))
        set_mode(fx.store, "tools-1.1.0", "blocks/templates/tools/scripts/build.sh", "100755")
        before = fx.snapshot()
        rc, d = fx.run("update", "tools", "--non-interactive")
        self.assertEqual(rc, 0, d)
        after = fx.snapshot()
        self.assertEqual(changed(before, after), {"scripts/build.sh", "trx64.sources.toml"})
        self.assertTrue(after["files"]["scripts/build.sh"][1])
        self.assertEqual(fx.source("", "template:ci").release, "tools-1.0.0")

    def test_s02_sdk_needs_a_new_provider(self):
        fx = Fixture(self)
        disp = {"display/disp2": {"files": {"disp2.v": b"module disp2; endmodule\n"}, "notice": b"disp licence\n",
                                  "provides": ["test:display@1.2"]}}
        fx.publish("kit-1.1.0", kit_components(more=disp))
        fx.sdk("sdk-1.1.0")
        before = fx.snapshot()
        with contextlib.ExitStack() as st:
            for m in sdk_mocks():
                st.enter_context(m)
            # the preview: the minimal combined plan is the SDK plus the one provider
            rc, d = fx.call("update", "sdk", "--dry-run")
            self.assertEqual(rc, 1, d)
            self.assertEqual([a["id"] for a in d["data"]["plan"]["required_additions"]], ["display/disp2"])
            self.assertEqual([s["id"] for s in d["data"]["plan"]["selections"]], ["sdk"])
            # rejected: interactively, and by not naming it
            with mock.patch.object(updates, "_interactive", return_value=True), mock.patch.object(updates, "_ask", return_value="n"):
                rc, d = fx.call("update", "sdk")
            self.assertEqual(rc, 1, d)
            rc, d = fx.call("update", "sdk", "--non-interactive")
            self.assertEqual(rc, 1, d)
            self.assertIn("requires", check_ids(d, "failed"))
            self.assertEqual(fx.snapshot(), before)
            # accepted: interactively ("y" to the addition and to the plan)
            with mock.patch.object(updates, "_interactive", return_value=True), mock.patch.object(updates, "_ask", return_value="y"), \
                    mock.patch.object(updates, "say"):
                rc, d = fx.call("update", "sdk")
            self.assertEqual(rc, 0, d)
            after = fx.snapshot()
            self.assertEqual(changed(before, after), {"sdk.pin", "rtl/disp2/disp2.v", "rtl/disp2/NOTICE", "trx64.sources.toml"})
            self.assertEqual(fx.read("sdk.pin"), pin_text("sdk-1.1.0"))
            self.assertEqual(fx.source("", "display/disp2").release, "kit-1.1.0")
            fx.commit("sdk 1.1.0")
            # a repeated update is a no-op, by any spelling
            before = fx.snapshot()
            for args in (("update", "sdk", "--non-interactive"), ("update", "sdk", "display/disp2", "--non-interactive")):
                rc, d = fx.call(*args)
                self.assertEqual(rc, 0, d)
                self.assertEqual(fx.snapshot(), before)

    def test_legacy_sdk_without_metadata_is_a_notice(self):
        fx = Fixture(self)
        fx.sdk("sdk-1.1.0")
        with contextlib.ExitStack() as st:
            for m in sdk_mocks({}):
                st.enter_context(m)
            rc, d = fx.call("update", "sdk", "--non-interactive")
        self.assertEqual(rc, 0, d)
        self.assertIn("sdk-requirements", check_ids(d, "notice"))
        self.assertEqual(fx.read("sdk.pin"), pin_text("sdk-1.1.0"))

    def test_s02_accept_by_naming_the_provider(self):
        fx = Fixture(self)
        fx.publish("kit-1.1.0", kit_components(more={"display/disp2": {"files": {"disp2.v": b"module disp2; endmodule\n"},
                                                                         "provides": ["test:display@1.2"]}}))
        fx.sdk("sdk-1.1.0")
        before = fx.snapshot()
        with contextlib.ExitStack() as st:
            for m in sdk_mocks():
                st.enter_context(m)
            rc, d = fx.call("update", "sdk", "display/disp2", "--non-interactive")
        self.assertEqual(rc, 0, d)
        self.assertEqual(changed(before, fx.snapshot()), {"sdk.pin", "rtl/disp2/disp2.v", "trx64.sources.toml"})

    def test_s03_local_and_upstream_edits_merge(self):
        fx = Fixture(self)
        local = "  wire w02 = 1'b1; // local optimisation"
        fx.write(self.CPU, cpu({FIRST: local}))
        fx.commit("optimise")
        up1 = "  wire w27 = 1'b1; // upstream fix"
        fx.publish("kit-1.1.0", kit_components(cpu_bytes=cpu({LAST: up1})))
        rc, d = fx.run("update", "cpus/cpu-test", "--non-interactive")
        self.assertEqual(rc, 0, d)
        self.assertEqual(paths_of(d)[self.CPU]["action"], "merge")
        self.assertEqual(fx.read(self.CPU), cpu({FIRST: local, LAST: up1}))
        f = [f for f in fx.source("cores/demo", "cpus/cpu-test").files if f.to == self.CPU][0]
        self.assertEqual(f.sha256, sha(cpu({LAST: up1})))               # the pristine upstream bytes, never the merged ones
        fx.commit("take kit-1.1.0")
        # the next release changes the line kit-1.1.0 changed: clean only against kit-1.1.0's bytes (against kit-1.0.0 it would conflict)
        up2 = "  wire w27 = 1'b1; // upstream fix, second take"
        fx.publish("kit-1.2.0", kit_components(cpu_bytes=cpu({LAST: up2})))
        rc, d = fx.run("update", "cpus/cpu-test", "--non-interactive")
        self.assertEqual(rc, 0, d)
        self.assertEqual(fx.read(self.CPU), cpu({FIRST: local, LAST: up2}))

    def test_s04_conflict_blocks_everything_until_reconciled(self):
        fx = Fixture(self)
        fx.write(self.CPU, cpu({FIRST: "  wire w02 = 1'b1; // local"}))
        fx.commit("local line")
        incoming = cpu({FIRST: "  wire w02 = 1'bz; // upstream"})
        fx.publish("kit-1.1.0", kit_components(cpu_bytes=incoming))
        fx.sdk("sdk-1.1.0")
        before = fx.snapshot()
        with contextlib.ExitStack() as st:
            for m in sdk_mocks({"sdk-1.0.0": [], "sdk-1.1.0": []}):
                st.enter_context(m)
            rc, d = fx.call("update", "cpus/cpu-test", "sdk", "--non-interactive")
            self.assertEqual(rc, 1, d)
            p = paths_of(d)[self.CPU]
            self.assertEqual((p["action"], p["kind"]), ("conflict", "text"))
            for s in ("<<<<<<< local", "1'b1; // local", "1'bz; // upstream", ">>>>>>> incoming"):
                self.assertIn(s, p["preview"])
            self.assertEqual(p["incoming"], incoming.decode())
            self.assertEqual(fx.snapshot(), before)                      # sdk.pin and every other path untouched
            fx.write(self.CPU, incoming)                                  # the developer reconciles the line and commits
            fx.commit("reconcile")
            rc, d = fx.call("update", "cpus/cpu-test", "sdk", "--non-interactive")
            self.assertEqual(rc, 0, d)
        self.assertEqual(fx.read("sdk.pin"), pin_text("sdk-1.1.0"))
        src = fx.source("cores/demo", "cpus/cpu-test")
        self.assertEqual(src.release, "kit-1.1.0")
        self.assertEqual([f.sha256 for f in src.files if f.to == self.CPU], [sha(incoming)])

    def blocked(self, fx, kind, path=None, block=None):
        before = fx.snapshot()
        rc, d = fx.run("update", "cpus/cpu-test", "video/vid", "--non-interactive")
        self.assertEqual(rc, 1, d)
        if path:
            self.assertEqual((paths_of(d)[path]["action"], paths_of(d)[path]["kind"]), ("conflict", kind))
        if block:
            self.assertIn(block, check_ids(d, "failed"))
        self.assertEqual(fx.snapshot(), before)
        return d

    def test_s05_delete_edit_both_ways(self):
        fx = Fixture(self)
        support.git(fx.root, "rm", "-q", self.OLD)
        fx.commit("drop old.v")
        fx.publish("kit-1.1.0", kit_components(cpu_bytes=cpu({LAST: "x"}), extra={"old.v": b"module old2; endmodule\n"}))
        self.blocked(fx, "delete-edit", self.OLD)
        fx = Fixture(self)
        fx.write(self.OLD, b"module old_local; endmodule\n")
        fx.commit("edit old.v")
        fx.publish("kit-1.1.0", kit_components(cpu_bytes=cpu({LAST: "x"}), drop=("old.v",)))
        self.blocked(fx, "edit-delete", self.OLD)

    def test_s05_diverged_binary(self):
        fx = Fixture(self)
        fx.write("cores/demo/rtl/vid/logo.bin", LOGO + b"\x00local")
        fx.commit("local logo")
        fx.publish("kit-1.1.0", kit_components(cpu_bytes=cpu({LAST: "x"}), logo=LOGO + b"\x00upstream"))
        self.blocked(fx, "binary", "cores/demo/rtl/vid/logo.bin")

    def test_s05_missing_or_corrupt_base(self):
        for corrupt in (False, True):
            fx = Fixture(self)
            fx.publish("kit-1.1.0", kit_components(cpu_bytes=cpu({LAST: "x"})))
            a = os.path.join(fx.store, "trx64-kit-1.0.0.tar.gz")
            if corrupt:
                with open(a, "ab") as f:
                    f.write(b"garbage")
            else:
                os.remove(a)
            d = self.blocked(fx, None, block="base")
            self.assertTrue(any("detach" in c["message"] for c in d["checks"] if c["id"] == "base"))

    def test_s05_new_path_occupied_by_ignored_file(self):
        extra = "cores/demo/rtl/cpu/extra.v"
        fx = Fixture(self, files={".gitignore": "build/\ncores/demo/rtl/cpu/extra.v\n"})
        fx.write(extra, b"my scratch\n")
        fx.publish("kit-1.1.0", kit_components(cpu_bytes=cpu({LAST: "x"}), extra={"extra.v": b"module extra; endmodule\n"}))
        d = self.blocked(fx, None)
        self.assertEqual(paths_of(d)[extra]["action"], "conflict")
        self.assertEqual(fx.read(extra), b"my scratch\n")

    def test_s05_moved_file_is_delete_and_add(self):
        fx = Fixture(self)
        comps = kit_components(drop=("cpu6502.v",), extra={"core/cpu6502.v": cpu()})
        fx.publish("kit-1.1.0", comps)
        rc, d = fx.run("update", "cpus/cpu-test", "--dry-run")
        self.assertEqual(rc, 0, d)
        p = paths_of(d)
        self.assertEqual(p[self.CPU]["action"], "delete")
        self.assertEqual(p["cores/demo/rtl/cpu/core/cpu6502.v"]["action"], "add")

    def test_s06_git_precondition(self):
        def dirty_cases():
            yield "staged", lambda fx: (fx.write("README.md", "changed\n"), support.git(fx.root, "add", "README.md"))
            yield "unstaged", lambda fx: fx.write("README.md", "changed\n")
            yield "untracked", lambda fx: fx.write("notes.txt", "mine\n")
            yield "merge", lambda fx: fx.write(".git/MERGE_HEAD", support.git(fx.root, "rev-parse", "HEAD"))
        for name, dirty in dirty_cases():
            with self.subTest(name):
                fx = Fixture(self)
                fx.publish("kit-1.1.0", kit_components(cpu_bytes=cpu({LAST: "x"})))
                dirty(fx)
                before = fx.snapshot()
                rc, d = fx.run("update", "cpus/cpu-test", "--non-interactive")
                self.assertEqual((rc, check_ids(d, "failed")), (1, ["git"]), d)
                self.assertEqual(fx.snapshot(), before)
                rc, d = fx.run("update", "cpus/cpu-test", "--dry-run")              # the preview stays available
                self.assertEqual(rc, 0, d)
                self.assertEqual(paths_of(d)[self.CPU]["action"], "update")
                self.assertEqual(fx.snapshot(), before)
        fx = Fixture(self, commit=False)
        fx.publish("kit-1.1.0", kit_components(cpu_bytes=cpu({LAST: "x"})))
        before = fx.snapshot()
        rc, d = fx.run("update", "cpus/cpu-test", "--non-interactive")
        self.assertEqual(rc, 1, d)
        self.assertTrue(any("no HEAD" in c["message"] for c in d["checks"]))
        self.assertEqual(fx.snapshot(), before)
        rc, d = fx.run("update", "cpus/cpu-test", "--dry-run")
        self.assertIn(self.CPU, paths_of(d))

    def recover(self, fx, d):
        """Follow the printed recovery steps, as the developer would."""
        for step in d["next_steps"]:
            if step.startswith("to abandon"):
                support.git(fx.root, "restore", "--source=HEAD", "--worktree", "--", *shlex.split(step.split(" -- ", 1)[1]))
            elif step.startswith("then remove"):
                for p in shlex.split(step.split(": ", 1)[1]):
                    os.remove(fx.path(p))

    def test_s06_apply_then_recover(self):
        fx = Fixture(self)
        new_cpu = cpu({MIDDLE: "  wire w15 = 1'b1;"})
        fx.publish("kit-1.1.0", kit_components(cpu_bytes=new_cpu, drop=("old.v",), extra={"alu.v": b"module alu; endmodule\n"}))
        before = fx.snapshot()
        rc, d = fx.run("update", "cpus/cpu-test", "--non-interactive")
        self.assertEqual(rc, 0, d)
        p = paths_of(d)
        self.assertEqual((p[self.CPU]["action"], p[self.OLD]["action"], p["cores/demo/rtl/cpu/alu.v"]["action"]), ("update", "delete", "add"))
        self.assertEqual(fx.read(self.CPU), new_cpu)
        self.assertFalse(os.path.exists(fx.path(self.OLD)))
        self.recover(fx, d)
        self.assertEqual(support.git(fx.root, "status", "--porcelain=v1", "--untracked-files=all"), "")
        self.assertEqual(fx.snapshot(), before)

    def test_s06_interrupted_write_then_recover(self):
        fx = Fixture(self)
        fx.publish("kit-1.1.0", kit_components(cpu_bytes=cpu({MIDDLE: "y"}), drop=("old.v",), extra={"alu.v": b"module alu; endmodule\n"}))
        before = fx.snapshot()
        real, calls = updates._write_file, []

        def failing(full, data, mode):
            calls.append(full)
            if len(calls) == 2:
                raise OSError(28, "No space left on device")
            return real(full, data, mode)

        with mock.patch.object(updates, "_write_file", side_effect=failing):
            rc, d = fx.call("update", "cpus/cpu-test", "--non-interactive")
        self.assertEqual(rc, 1, d)
        w = [c for c in d["checks"] if c["id"] == "write"][0]
        self.assertEqual(w["path"], self.CPU)
        self.assertEqual(len(d["data"]["plan"]["paths"]), 3)            # the plan is still in the output
        self.assertNotEqual(fx.snapshot(), before)
        self.recover(fx, d)
        self.assertEqual(support.git(fx.root, "status", "--porcelain=v1", "--untracked-files=all"), "")
        self.assertEqual(fx.snapshot(), before)


# ------------------------------------------------------------------------------------------------------------ adoption (S7, S8)

BUS = b"module bus;\n  wire a;\n  wire b;\n  wire c;\n  wire d;\n  wire e;\nendmodule\n"
BUS_OVR = BUS.replace(b"wire a;", b"wire a; // core a's override")
SHARED = b"module shared; endmodule\n"
TOP = b"module top; endmodule\n"
TCL = b"read_verilog top.v\n"
EXTRA = b"module extra_a; endmodule\n"


def lock_text(kit, rows):
    lines = ["# The foundation files this core is built from (T334 D6, tools/blocks_pin.py).\n"]
    for stage, ff in rows:
        c = kit.get("/".join(ff.split("/")[:2]))
        h = [f.sha256 for f in c.files if f.path == "blocks/" + ff][0]
        lines.append("%s  %s  %s\n" % (stage, ff, h))
    return "".join(lines)


class Legacy:
    """A two-core pin-model repository as core-example has it: blocks.pin, cores/<id>/blocks.lock, core a with overrides, a
    workflow changed after it was copied, one sdk.pin."""

    def __init__(self, test, original_workflow=True):
        d = support.tempdir(test)
        self.store, self.root = os.path.join(d, "store"), os.path.join(d, "legacy")
        self.kit = support.make_kit(self.store, "kit-1.0.0", {"svc/bus": {"files": {"bus.v": BUS, "shared.v": SHARED}},
                                                              "host/top": {"files": {"top.v": TOP, "run.tcl": TCL}}})
        support.make_kit(self.store, "tools-1.0.0", tools_components())
        with open(os.path.join(self.store, "sdk-1.0.0.sdk.pin"), "wb") as f:
            f.write(pin_text("sdk-1.0.0"))
        files = {
            "blocks.pin": 'repository = "%s"\ncommit = "%s"\n\n[override_alias]\ncommon = "cores/common"\nhost = "host"\n' % (REPO, self.kit.commit),
            "sdk.pin": pin_text("sdk-1.0.0"), ".gitignore": "build/\n", "README.md": "legacy\n",
            "cores/a/core.toml": 'id = "a"\nrtl = ["rtl/a2.v", "rtl/a1.v"]\n', "cores/a/layer2_a.v": "module layer2_a; endmodule\n",
            "cores/a/rtl/a1.v": "module a1; endmodule\n", "cores/a/rtl/a2.v": "module a2; endmodule\n",
            "cores/a/blocks.lock": lock_text(self.kit, [("cores/common/bus.v", "svc/bus/bus.v"), ("cores/common/shared.v", "svc/bus/shared.v"),
                                                        ("host/top.v", "host/top/top.v"), ("host/run.tcl", "host/top/run.tcl")]),
            "cores/a/override/common/bus.v": BUS_OVR, "cores/a/override/common/extra.v": EXTRA,
            "cores/b/core.toml": 'id = "b"\nrtl = ["rtl/b1.v"]\n', "cores/b/layer2_b.v": "module layer2_b; endmodule\n",
            "cores/b/rtl/b1.v": "module b1; endmodule\n",
            "cores/b/blocks.lock": lock_text(self.kit, [("cores/common/shared.v", "svc/bus/shared.v"), ("host/top.v", "host/top/top.v")]),
            ".github/workflows/build.yml": WORKFLOW if original_workflow else WORKFLOW + b"# custom from the start\n",
        }
        support.git_repo(self.root, files)
        support.write(self.root, ".github/workflows/build.yml", WORKFLOW + b"  # my own step\n")
        support.git(self.root, "commit", "-qam", "customise the workflow")

    def stage(self, core):
        """The legacy stage of a core, as tools/build_core.sh makes it: {stage path: sha256}."""
        root = self.root
        with open(os.path.join(root, "blocks.pin"), "rb") as f:
            alias = tomllib.load(f)["override_alias"]
        out = {}
        with tarfile.open(os.path.join(self.store, self.kit.archive)) as t:
            with open(os.path.join(root, "cores", core, "blocks.lock")) as f:
                rows = f.read().splitlines()
            for row in rows:
                if row and not row.startswith("#"):
                    st, ff, h = row.split()
                    with t.extractfile("blocks/" + ff) as f:
                        b = f.read()
                    assert sha(b) == h
                    out[st] = h
        cdir = os.path.join(root, "cores", core)
        for dp, dns, fns in os.walk(cdir):
            rel = os.path.relpath(dp, cdir).replace(os.sep, "/")
            if rel == ".":
                dns[:] = [x for x in dns if x not in ("app", "override", "sim")]
            for fn in fns:
                r = fn if rel == "." else rel + "/" + fn
                if r in ("blocks.lock", sources.NAME):
                    continue
                with open(os.path.join(dp, fn), "rb") as f:
                    out["cores/%s/%s" % (core, r)] = sha(f.read())
        odir = os.path.join(cdir, "override")
        for dp, _, fns in os.walk(odir):
            for fn in fns:
                r = os.path.relpath(os.path.join(dp, fn), odir).replace(os.sep, "/")
                folder, rest = r.split("/", 1)
                with open(os.path.join(dp, fn), "rb") as f:
                    out[alias[folder] + "/" + rest] = sha(f.read())
        return out

    def adopted_stage(self, core, unmanaged):
        """The stage of an adopted core: its tracked files and its unmanaged inputs at their paths, and its own folder."""
        s = sources.load(os.path.join(self.root, "cores", core, sources.NAME))
        paths = [f.to for src in s.sources for f in src.files] + unmanaged
        out = {}
        for p in paths:
            with open(os.path.join(self.root, *p.split("/")), "rb") as f:
                out[p] = sha(f.read())
        cdir = os.path.join(self.root, "cores", core)
        for dp, dns, fns in os.walk(cdir):
            for fn in fns:
                r = os.path.relpath(os.path.join(dp, fn), cdir).replace(os.sep, "/")
                if r != sources.NAME:
                    with open(os.path.join(dp, fn), "rb") as f:
                        out["cores/%s/%s" % (core, r)] = sha(f.read())
        return out

    def rtl(self, core):
        with open(os.path.join(self.root, "cores", core, "core.toml"), "rb") as f:
            return tomllib.load(f)["rtl"]

    def adopt(self, core, *extra):
        rc, out, err = support.run_cli(["adopt", "--core", core, "--root", self.root, "--store", self.store, "--json", "--non-interactive"]
                                       + list(extra))
        return rc, json.loads(out)


def unmanaged_paths(d):
    return [u["path"] for u in d["data"]["unmanaged"] if u["path"]]


class TestAdoption(unittest.TestCase):
    def test_s07_adopt_one_core_of_two(self):
        lg = Legacy(self)
        before_a, before_b = lg.stage("a"), lg.stage("b")
        rtl_a, rtl_b = lg.rtl("a"), lg.rtl("b")
        head = support.git(lg.root, "rev-parse", "HEAD")
        rc, d = lg.adopt("a")
        self.assertEqual(rc, 0, d)
        self.assertEqual(d["data"]["effective_before"], d["data"]["effective_after"])
        self.assertEqual(lg.adopted_stage("a", unmanaged_paths(d)), before_a)            # staged source hashes unchanged
        self.assertEqual(lg.stage("b"), before_b)                                        # the other core: same inputs, same build path
        self.assertEqual((lg.rtl("a"), lg.rtl("b")), (rtl_a, rtl_b))                     # compile order
        self.assertEqual(support.git(lg.root, "rev-parse", "HEAD"), head)
        self.assertEqual(support.git(lg.root, "diff", "--cached", "--name-only"), "")    # nothing staged
        src = {s.id: s for s in sources.load(os.path.join(lg.root, "cores/a", sources.NAME)).sources}
        bus = [f for f in src["svc/bus"].files if f.to == "cores/common/bus.v"][0]
        self.assertEqual(bus.sha256, sha(BUS))                                           # the pristine hash, the override's bytes in the file
        with open(os.path.join(lg.root, "cores/common/bus.v"), "rb") as f:
            self.assertEqual(f.read(), BUS_OVR)
        self.assertEqual(sorted(f.to for f in src["host/top"].files), ["host/run.tcl", "host/top.v"])
        self.assertIn("cores/common/extra.v", unmanaged_paths(d))
        self.assertEqual(sorted(s["path"] for s in d["data"]["shared"]), ["cores/common/shared.v", "host/top.v"])
        self.assertEqual(d["data"]["sdk"], {"release": "sdk-1.0.0", "consumers": ["a", "b"]})
        root_src = sources.load(os.path.join(lg.root, sources.NAME)).sources
        self.assertEqual([(s.id, [f.sha256 for f in s.files]) for s in root_src], [("template:ci", [sha(WORKFLOW)])])
        with open(os.path.join(lg.root, ".github/workflows/build.yml"), "rb") as f:
            self.assertEqual(f.read(), WORKFLOW + b"  # my own step\n")
        self.assertFalse(os.path.exists(os.path.join(lg.root, "cores/a/blocks.lock")))
        self.assertTrue(os.path.exists(os.path.join(lg.root, "cores/b/blocks.lock")))
        # the adopted core takes a managed update against the pristine base: upstream's distant edit merges with the override
        support.git(lg.root, "add", "-A")
        support.git(lg.root, "commit", "-qm", "adopt core a")
        support.make_kit(lg.store, "kit-1.1.0", {"svc/bus": {"files": {"bus.v": BUS.replace(b"wire e;", b"wire e; // fix"), "shared.v": SHARED}},
                                                 "host/top": {"files": {"top.v": TOP, "run.tcl": TCL}}})
        rc, out, err = support.run_cli(["update", "svc/bus", "--root", lg.root, "--store", lg.store, "--json", "--non-interactive"])
        self.assertEqual(rc, 0, out)
        with open(os.path.join(lg.root, "cores/common/bus.v"), "rb") as f:
            self.assertEqual(f.read(), BUS_OVR.replace(b"wire e;", b"wire e; // fix"))

    def test_s08_unmanaged_repeat_and_rollback(self):
        lg = Legacy(self, original_workflow=False)
        before_a, before_b = lg.stage("a"), lg.stage("b")
        rc, d = lg.adopt("a")
        self.assertEqual(rc, 0, d)
        self.assertIn(".github/workflows/build.yml", unmanaged_paths(d))                  # missing original template: listed, not mapped
        self.assertFalse(os.path.exists(os.path.join(lg.root, sources.NAME)))
        support.git(lg.root, "add", "-A")
        support.git(lg.root, "commit", "-qm", "adopt a")
        c1 = support.git(lg.root, "rev-parse", "HEAD").strip()
        rc, d = lg.adopt("b")                                                             # ambiguous ownership: the shared files are a's
        self.assertEqual(rc, 0, d)
        self.assertEqual(sorted(p for p in unmanaged_paths(d) if p != ".github/workflows/build.yml"), ["cores/common/shared.v", "host/top.v"])
        self.assertEqual(d["data"]["writes"], [])
        self.assertEqual(sources.load(os.path.join(lg.root, "cores/b", sources.NAME)).sources, [])
        self.assertEqual(lg.adopted_stage("b", ["cores/common/shared.v", "host/top.v"]), before_b)
        support.git(lg.root, "add", "-A")
        support.git(lg.root, "commit", "-qm", "adopt b")
        c2 = support.git(lg.root, "rev-parse", "HEAD").strip()
        snap = snapshot(lg.root)
        for core in ("a", "b"):                                                           # repeating adoption copies nothing
            rc, d = lg.adopt(core)
            self.assertEqual(rc, 0, d)
            self.assertIn("adopted", check_ids(d, "notice"))
            self.assertEqual(snapshot(lg.root), snap)
        for c in (c2, c1):                                                                # rollback: revert the reviewed migration commits
            support.git(lg.root, "revert", "--no-edit", c)
        self.assertEqual((lg.stage("a"), lg.stage("b")), (before_a, before_b))
        self.assertFalse(os.path.exists(os.path.join(lg.root, "cores/common")))


class TestUnits(unittest.TestCase):
    def test_place_new_upstream_files(self):
        files = [sources.SourceFile("blocks/cpus/c/cpu.v", "rtl/cpu/cpu.v", "0" * 64),
                 sources.SourceFile("blocks/cpus/c/NOTICE", "rtl/cpu/NOTICE", "0" * 64)]
        pairs = updates._prefix_pairs(files)
        self.assertEqual(updates._place(pairs, "blocks/cpus/c/sub/alu.v"), "rtl/cpu/sub/alu.v")
        self.assertIsNone(updates._place(pairs, "blocks/other/x.v"))

    def test_apply_import_refuses_before_writing(self):
        d = support.tempdir(self)
        store, root = os.path.join(d, "store"), os.path.join(d, "p")
        kit = support.make_kit(store, "kit-1.0.0", {"cpus/c": {"files": {"cpu.v": b"x\n"}}})
        os.makedirs(root)
        support.write(root, "rtl/cpu.v", b"mine\n")
        plan = import_plan(kit, {"cpus/c": "rtl"})
        r = updates.apply_import(root, plan, LocalStore(store))
        self.assertEqual((r.status, [c["id"] for c in r.checks]), ("failed", ["occupied"]))
        plan.components[0].files[0].to = "../escape.v"
        r = updates.apply_import(root, plan, LocalStore(store))
        self.assertEqual([c["id"] for c in r.checks], ["path"])
        plan = import_plan(kit, {"cpus/c": "lib"})
        plan.ambiguities.append("clock: two providers")
        r = updates.apply_import(root, plan, LocalStore(store))
        self.assertEqual(r.status, "failed")
        self.assertFalse(os.path.exists(os.path.join(root, "lib")))
        plan.ambiguities.clear()
        r = updates.apply_import(root, plan, LocalStore(store))
        self.assertEqual(r.status, "ok", r.to_dict())
        self.assertEqual(sources.load(os.path.join(root, sources.NAME)).sources[0].files[0].to, "lib/cpu.v")

    def test_mode_conflict_without_a_recorded_base_mode(self):
        c = updates.Change("x", "s", b"a\n", None, b"b\n", "100755")
        c.local, c.local_mode = b"a\n", "100644"
        c.decide()
        self.assertEqual((c.action, c.kind), ("conflict", "mode"))


if __name__ == "__main__":
    unittest.main()
