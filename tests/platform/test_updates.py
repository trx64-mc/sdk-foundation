# SPDX-License-Identifier: GPL-3.0-or-later
"""T342.04: review, apply or abandon independent updates from a clean git checkout (S1-S8), with apply_import and the adoption of a
legacy pin-model repository. Synthetic and local: temporary git repositories, made-up kit and SDK releases in a store folder.

sdk.requirements/sdk.check (T342.03) and gateware.resolve (T342.02) are the real ones: an SDK release's requirements are a
<release>.requirements.toml in the store, as 03 publishes them."""
import contextlib
import hashlib
import io
import json
import os
import shlex
import tomllib
import unittest
from unittest import mock

import support
from trx64mc import cli, paths, plans, registry, sources, updates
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
    """An sdk.pin with every field sdk.restore checks (T342.03)."""
    v = release.split("-", 1)[1]
    return ("sdk_version=%s\nsdk_release=%s\nsdk_repository=%s\nsdk_tarball=trx64-sdk-%s.tar.gz\nsdk_tarball_sha256=%s\n"
            "source_commit=%s\nbase_api=1\nabi_major=1\napi_headers_sha256=%s\nbase_archive_sha256=%s\n"
            % (v, release, REPO, v, sha(release), sha(release)[:40], sha("headers " + release), sha("base " + release))).encode()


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
    """A hand-made ImportPlan (02's resolve is not delivered): {component id: destination folder}."""
    comps = []
    for cid, dest in mapping.items():
        c = index.get(cid)
        base = "blocks/%s/" % cid
        files = [plans.PlannedFile(f.path, (dest + "/" if dest else "") + f.path[len(base):], f.sha256, f.mode) for f in c.files]
        comps.append(plans.PlannedComponent(cid, index.release, index.repository, index.commit, index.archive, index.archive_sha256,
                                            scope, files))
    return plans.ImportPlan(comps)


REQS = {"sdk-1.0.0": [{"id": "test:display", "major": 1, "min_minor": 1}],
        "sdk-1.1.0": [{"id": "test:display", "major": 1, "min_minor": 2}],
        "sdk-1.2.0": [{"id": "test:display", "major": 1, "min_minor": 2}]}


def requirements(store, reqs=None):
    """03's published requirements of each SDK release: <release>.requirements.toml in the store (T342.00 §6). A release without one is a
    legacy SDK (compatibility unknown)."""
    for release, items in (REQS if reqs is None else reqs).items():
        text = "schema = 1\n" + ("requires = []\n" if not items else "".join(
            '\n[[requires]]\nid = "%s"\nmajor = %d\nmin_minor = %d\n' % (q["id"], q["major"], q["min_minor"]) for q in items))
        with open(os.path.join(store, release + ".requirements.toml"), "w") as f:
            f.write(text)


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
    """A project with a core `demo` (CPU and video components) and sdk.pin, imported with
    apply_import from kit-1.0.0 and sdk-1.0.0 and committed."""

    def __init__(self, test, commit=True, files=None, kit=None):
        self.t = test
        d = support.tempdir(test)
        self.store, self.root = os.path.join(d, "store"), os.path.join(d, "proj")
        self.kit_a = support.make_kit(self.store, "kit-1.0.0", kit or kit_components())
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
        r = updates.apply_import(self.root, import_plan(self.kit_a, {"cpus/cpu-test": "cores/demo/rtl/cpu", "video/vid": "cores/demo/rtl/vid"}, "demo"), store)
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
        """The entry point in this process (mock.patch of updates applies)."""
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


class FakeChannel:
    """The release channel: advisory releases in one page; `down` makes every call fail as an unreachable GitHub does."""

    def __init__(self, advisories=(), down=False):
        self.rels = [{"tag_name": "advisory-" + a["id"], "draft": False, "html_url": "https://example.invalid/" + a["id"],
                      "body": "text\n```json\n%s\n```\n" % json.dumps(a)} for a in advisories]
        self.down, self.calls = down, []

    def call(self, method, path, body=None):
        self.calls.append((method, path))
        if self.down:
            raise registry.GitHubError("GET releases: could not resolve host")
        return self.rels


def advisory(aid, product, **affected):
    return {"schema": 1, "id": aid, "product": product, "title": "Title of %s" % aid, "affected": affected, "fixed_in": "9.9.9"}


class TestUpdates(unittest.TestCase):
    CPU = "cores/demo/rtl/cpu/cpu6502.v"
    OLD = "cores/demo/rtl/cpu/old.v"

    def test_s01_update_only_the_cpu(self):
        # the project's own copies of the scripts and the workflow, locally changed: no update touches them (the snapshots below)
        fx = Fixture(self, files={"tools/build.sh": "#!/bin/sh\necho my build\n", "tools/tools.toml": '[tools]\nversion = "0.0.1"\n',
                                  ".github/workflows/checks.yml": "name: mine\n"})
        fx.publish("kit-1.1.0", kit_components(cpu_bytes=cpu({LAST: "  wire w27 = 1'b1;"}), vid=b"module vid2; endmodule\n"))
        fx.sdk("sdk-1.1.0")
        before = fx.snapshot()
        rc, d = fx.run("outdated")
        self.assertEqual(rc, 0, d)
        newer = {i["id"] for i in d["data"]["items"] if i["latest"] != i["current"]}
        self.assertEqual(newer, {"cpus/cpu-test", "video/vid", "sdk"})
        rc, d = fx.run("update", "--non-interactive")                     # a bare update shows the choices
        self.assertEqual((rc, {c["id"] for c in d["data"]["choices"]}, check_ids(d, "notice")), (0, newer, ["choice"] * 3))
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

    def test_outdated_names_only_components_whose_files_changed(self):
        """A newer kit with the same files of a component is no update of it, and a file the project left out is not new upstream."""
        fx = Fixture(self)
        scope = fx.path("cores/demo/" + sources.NAME)
        s = sources.load(scope)
        for src in s.sources:                                    # the project never took old.v, as an adoption of selected files
            src.files = [f for f in src.files if f.to != self.OLD]
            for f in src.files:                                  # a hand-written scope file may leave the mode out: 100644
                f.mode = None if f.mode == "100644" else f.mode
        sources.write(scope, s)
        fx.publish("kit-1.1.0", kit_components(vid=b"module vid2; endmodule\n"))
        rc, d = fx.run("outdated")
        self.assertEqual(rc, 0, d)
        items = {i["id"]: i for i in d["data"]["items"]}
        self.assertEqual((items["cpus/cpu-test"]["changed"], items["cpus/cpu-test"]["added"]), ([], []))
        self.assertIn("cpus/cpu-test", check_ids(d, "ok"))
        self.assertEqual(items["video/vid"]["changed"], ["cores/demo/rtl/vid/vid.v"])
        self.assertIn("video/vid", check_ids(d, "notice"))
        fx.commit("scope without old.v")
        rc, d = fx.run("update", "--non-interactive")
        self.assertEqual([c["id"] for c in d["data"]["choices"]], ["video/vid"])

    def test_a_selection_named_twice_is_one_selection(self):
        runs = []
        for ids in (["cpus/cpu-test", "sdk"], ["cpus/cpu-test", "sdk", "cpus/cpu-test", "sdk"]):
            fx = Fixture(self)
            fx.publish("kit-1.1.0", kit_components(cpu_bytes=cpu({LAST: "  wire w27 = 1'b1;"})))
            fx.sdk("sdk-1.1.0")
            before = fx.snapshot()
            rc, d = fx.run("update", *ids, "--non-interactive")
            self.assertEqual(rc, 0, d)
            runs.append((d["data"]["plan"], changed(before, fx.snapshot())))
        self.assertEqual(runs[0], runs[1])

    def test_upstream_mode_change(self):
        fx = Fixture(self)
        fx.publish("kit-1.1.0", kit_components())
        set_mode(fx.store, "kit-1.1.0", "blocks/cpus/cpu-test/cpu6502.v", "100755")
        before = fx.snapshot()
        rc, d = fx.run("update", "cpus/cpu-test", "--non-interactive")
        self.assertEqual(rc, 0, d)
        self.assertEqual(paths_of(d)[self.CPU]["action"], "mode")
        after = fx.snapshot()
        self.assertEqual(changed(before, after), {self.CPU, "cores/demo/trx64.sources.toml"})
        self.assertEqual(after["files"][self.CPU], (before["files"][self.CPU][0], True))
        self.assertEqual([f.mode for f in fx.source("cores/demo", "cpus/cpu-test").files if f.to == self.CPU], ["100755"])

    def test_local_chmod_against_upstream_change(self):
        fx = Fixture(self)
        os.chmod(fx.path(self.CPU), 0o755)
        fx.commit("make the cpu executable")
        new = cpu({LAST: "  wire w27 = 1'b1;"})
        fx.publish("kit-1.1.0", kit_components(cpu_bytes=new))
        rc, d = fx.run("update", "cpus/cpu-test", "--non-interactive")
        self.assertEqual(rc, 0, d)
        self.assertEqual(fx.snapshot()["files"][self.CPU], (sha(new), True))                       # upstream bytes, local mode
        self.assertEqual([f.mode for f in fx.source("cores/demo", "cpus/cpu-test").files if f.to == self.CPU], ["100644"])

    def test_merge_tool_error_is_reported_apart(self):
        fx = Fixture(self)
        fx.write(self.CPU, cpu({FIRST: "  wire w02 = 1'b1;"}))
        fx.commit("local")
        fx.publish("kit-1.1.0", kit_components(cpu_bytes=cpu({LAST: "  wire w27 = 1'b1;"})))
        before = fx.snapshot()
        with mock.patch.object(updates, "_merge", return_value=(255, b"", "fatal: merge-file failed")):
            rc, d = fx.call("update", "cpus/cpu-test", "--non-interactive")
        self.assertEqual(rc, 1, d)
        p = paths_of(d)[self.CPU]
        self.assertEqual((p["action"], p["kind"]), ("conflict", "tool"))
        self.assertIn("fatal: merge-file failed", p["message"])
        self.assertEqual(fx.snapshot(), before)

    def test_s02_sdk_needs_a_new_provider(self):
        fx = Fixture(self)
        disp = {"display/disp2": {"files": {"disp2.v": b"module disp2; endmodule\n"}, "notice": b"disp licence\n",
                                  "provides": ["test:display@1.2"]}}
        fx.publish("kit-1.1.0", kit_components(more=disp))
        fx.sdk("sdk-1.1.0")
        before = fx.snapshot()
        requirements(fx.store)
        # the preview: the minimal combined plan is the SDK plus the one provider
        rc, d = fx.call("update", "sdk", "--dry-run")
        self.assertEqual(rc, 1, d)
        self.assertEqual([a["id"] for a in d["data"]["plan"]["required_additions"]], ["display/disp2"])
        self.assertEqual([s["id"] for s in d["data"]["plan"]["selections"]], ["sdk"])
        # rejected: interactively ("n" to the addition), by not naming it, and by declining the plan
        with mock.patch.object(updates, "_interactive", return_value=True), mock.patch.object(updates, "_ask", return_value="n") as ask:
            rc, d = fx.call("update", "sdk")
        self.assertEqual(rc, 1, d)
        self.assertIn("display/disp2", ask.call_args_list[0][0][0])
        rc, d = fx.call("update", "sdk", "--non-interactive")
        self.assertEqual(rc, 1, d)
        self.assertIn("requires", check_ids(d, "failed"))
        with mock.patch.object(updates, "_interactive", return_value=True), \
                mock.patch.object(updates, "_ask", side_effect=["y", "n"]) as ask, mock.patch.object(updates, "say"):
            rc, d = fx.call("update", "sdk")
        self.assertEqual((rc, check_ids(d, "notice")[-1]), (0, "declined"), d)
        self.assertIn("Apply this plan?", ask.call_args_list[1][0][0])
        self.assertEqual(fx.snapshot(), before)
        # accepted: interactively ("y" to the addition and to the plan)
        with mock.patch.object(updates, "_interactive", return_value=True), mock.patch.object(updates, "_ask", return_value="y"), \
                mock.patch.object(updates, "say"):
            rc, d = fx.call("update", "sdk")
        self.assertEqual(rc, 0, d)
        after = fx.snapshot()
        self.assertEqual(changed(before, after), {"sdk.pin", "blocks/display/disp2/disp2.v", "blocks/display/disp2/NOTICE",
                                                  "trx64.sources.toml"})
        self.assertEqual(fx.read("sdk.pin"), pin_text("sdk-1.1.0"))
        self.assertEqual(fx.source("", "display/disp2").release, "kit-1.1.0")
        fx.commit("sdk 1.1.0")
        # a repeated update is a no-op, by any spelling
        before = fx.snapshot()
        for args in (("update", "sdk", "--non-interactive"), ("update", "sdk", "display/disp2", "--non-interactive")):
            rc, d = fx.call(*args)
            self.assertEqual(rc, 0, d)
            self.assertEqual(fx.snapshot(), before)
        # two components now provide test:display (video/vid 1.1, display/disp2 1.2): the next SDK checks against the best one
        fx.sdk("sdk-1.2.0")
        rc, d = fx.call("update", "sdk", "--non-interactive")
        self.assertEqual(rc, 0, d)
        self.assertEqual(changed(before, fx.snapshot()), {"sdk.pin"})

    def test_s02_transitive_additions_need_acceptance(self):
        disp = {"display/disp2": {"files": {"disp2.v": b"module disp2; endmodule\n"}, "provides": ["test:display@1.2"],
                                  "needs": ["clock:pix"]},
                "clocks/pix": {"files": {"pix.v": b"module pix; endmodule\n"}, "provides": ["clock:pix"]}}
        fx = Fixture(self)
        requirements(fx.store)
        fx.publish("kit-1.1.0", kit_components(more=disp))
        fx.sdk("sdk-1.1.0")
        before = fx.snapshot()
        rc, d = fx.call("update", "sdk", "display/disp2", "--non-interactive")       # clocks/pix is needed but not named
        self.assertEqual(rc, 1, d)
        self.assertEqual([a["id"] for a in d["data"]["plan"]["required_additions"]], ["clocks/pix"])
        self.assertIn("update sdk display/disp2 clocks/pix", " ".join(d["next_steps"]))
        self.assertEqual(fx.snapshot(), before)
        rc, d = fx.call("update", "sdk", "display/disp2", "clocks/pix", "--non-interactive")
        self.assertEqual(rc, 0, d)
        self.assertEqual(changed(before, fx.snapshot()), {"sdk.pin", "blocks/display/disp2/disp2.v", "blocks/clocks/pix/pix.v",
                                                          "trx64.sources.toml"})
        sel = {s["id"]: s for s in d["data"]["plan"]["selections"]}
        self.assertEqual((sel["display/disp2"]["requested"], sel["clocks/pix"]["requested"]), (True, False))
        # two providers of what the addition needs: ambiguous until the selection names one
        fx = Fixture(self)
        requirements(fx.store)
        disp["clocks/pix2"] = {"files": {"pix2.v": b"module pix2; endmodule\n"}, "provides": ["clock:pix"]}
        fx.publish("kit-1.1.0", kit_components(more=disp))
        fx.sdk("sdk-1.1.0")
        before = fx.snapshot()
        rc, d = fx.call("update", "sdk", "display/disp2", "--non-interactive")
        self.assertEqual(rc, 1, d)
        self.assertIn("ambiguous", check_ids(d, "failed"))
        self.assertEqual(fx.snapshot(), before)
        rc, d = fx.call("update", "sdk", "display/disp2", "clocks/pix2", "--non-interactive")
        self.assertEqual(rc, 0, d)
        self.assertEqual(changed(before, fx.snapshot()), {"sdk.pin", "blocks/display/disp2/disp2.v", "blocks/clocks/pix2/pix2.v",
                                                          "trx64.sources.toml"})

    def test_s02_sdk_needs_a_newer_tracked_provider(self):
        fx = Fixture(self)
        fx.publish("kit-1.1.0", kit_components(more={"video/vid": {"files": {"vid.v": b"module vid; endmodule\n", "logo.bin": LOGO},
                                                                   "provides": ["test:display@1.2"]}}))
        fx.sdk("sdk-1.1.0")
        before = fx.snapshot()
        requirements(fx.store)
        rc, d = fx.call("update", "sdk", "--non-interactive")
        self.assertEqual(rc, 1, d)
        self.assertEqual([a["id"] for a in d["data"]["plan"]["required_additions"]], ["video/vid"])
        self.assertNotIn("gap", check_ids(d, "failed"))
        self.assertEqual(fx.snapshot(), before)
        rc, d = fx.call("update", "sdk", "video/vid", "--non-interactive")
        self.assertEqual(rc, 0, d)
        self.assertEqual(changed(before, fx.snapshot()), {"sdk.pin", "cores/demo/trx64.sources.toml"})
        self.assertEqual(fx.source("cores/demo", "video/vid").release, "kit-1.1.0")

    def test_unknown_provider_is_a_notice(self):
        fx = Fixture(self)
        os.remove(os.path.join(fx.store, "kit-1.0.0.kit-index.json"))        # what video/vid provides is unknown
        fx.sdk("sdk-1.1.0")
        requirements(fx.store, {"sdk-1.1.0": [{"id": "test:display", "major": 1, "min_minor": 1}]})
        rc, d = fx.call("update", "sdk", "--non-interactive")
        self.assertEqual(rc, 0, d)
        self.assertIn("provider-unknown", check_ids(d, "notice"))
        self.assertEqual(fx.read("sdk.pin"), pin_text("sdk-1.1.0"))

    def test_legacy_sdk_without_metadata_is_a_notice(self):
        fx = Fixture(self)
        fx.sdk("sdk-1.1.0")
        rc, d = fx.call("update", "sdk", "--non-interactive")
        self.assertEqual(rc, 0, d)
        self.assertIn("sdk-requirements", check_ids(d, "notice"))
        self.assertEqual(fx.read("sdk.pin"), pin_text("sdk-1.1.0"))

    def test_malformed_requirements_are_invalid_input(self):
        fx = Fixture(self)
        fx.sdk("sdk-1.1.0")
        with open(os.path.join(fx.store, "sdk-1.1.0.requirements.toml"), "w") as f:
            f.write("schema = 1\nrequires = 1\n")
        before = fx.snapshot()
        for args in (("update", "sdk", "--non-interactive"), ("update", "sdk", "--dry-run")):
            rc, d = fx.run(*args)
            self.assertEqual((rc, check_ids(d)), (2, ["input"]), d)
            self.assertEqual(fx.snapshot(), before)

    def test_outdated_checks_the_pinned_sdk_requirements(self):
        """outdated reports the installed SDK's requirements per core (pinned_requirements, also 01's doctor): legacy, met, a gap, invalid."""
        fx = Fixture(self)
        before = fx.snapshot()
        cases = ((None, 0, "notice", "compatibility unknown"),
                 ([{"id": "test:display", "major": 1, "min_minor": 1}], 0, "ok", "1 requirement met for core demo"),
                 ([{"id": "test:display", "major": 1, "min_minor": 2}], 1, "failed", "core demo provides no match"),
                 ("schema = 1\nrequires = 1\n", 1, "failed", "is invalid"))
        for reqs, code, status, text in cases:
            with self.subTest(status=status, text=text):
                p = os.path.join(fx.store, "sdk-1.0.0.requirements.toml")
                if reqs is None:
                    pass
                elif isinstance(reqs, str):
                    with open(p, "w") as f:
                        f.write(reqs)
                else:
                    requirements(fx.store, {"sdk-1.0.0": reqs})
                rc, d = fx.run("outdated")
                found = [c for c in d["checks"] if c["id"] == "sdk-requirements"]
                self.assertEqual((rc, [c["status"] for c in found]), (code, [status]), d)
                self.assertIn(text, found[0]["message"])
        self.assertEqual(fx.snapshot(), before)

    def test_malformed_config_provides(self):
        """A malformed trx64.toml provides is a structured error naming file and field in outdated and doctor, never a traceback."""
        fx = Fixture(self)
        requirements(fx.store, {"sdk-1.0.0": [{"id": "test:display", "major": 1, "min_minor": 1}]})
        fork = '[fork]\ncores = ["demo"]\n'
        cases = (("provides = 1\n" + fork, "provides"), ("provides = [1]\n" + fork, "provides[0]"),
                 (fork + "[[provides]]\nmajor = 1\n", "provides[0]"),
                 (fork + '[[provides]]\nid = "a:b"\n[[provides]]\nid = "test:display"\nmajor = "1"\nminor = 1\n', "provides[1]"))
        for text, field in cases:
            support.write(fx.root, "trx64.toml", text)
            for command, code, status in (("outdated", 2, "invalid"), ("doctor", 1, "failed")):
                with self.subTest(command=command, text=text):
                    rc, out, err = support.run_cli([command, "--json", "--root", fx.root, "--store", fx.store])
                    self.assertNotIn("Traceback", err)
                    self.assertEqual(rc, code, out + err)
                    self.assertIn((status, "trx64.toml", field),
                                  [(c["status"], c.get("path"), c.get("field")) for c in json.loads(out)["checks"]], out)

    def test_candidate_pin_passes_sdk_restore_checks(self):
        fx = Fixture(self)
        self.assertEqual(updates.pin_problem(pin_text("sdk-1.0.0")), None)
        requirements(fx.store, {"sdk-1.1.0": []})
        with open(os.path.join(fx.store, "sdk-1.1.0.sdk.pin"), "wb") as f:
            f.write(b"\n".join(l for l in pin_text("sdk-1.1.0").split(b"\n") if not l.startswith(b"abi_major=")))
        before = fx.snapshot()
        rc, d = fx.run("update", "sdk", "--non-interactive")
        self.assertEqual((rc, check_ids(d, "failed")), (1, ["sdk"]), d)
        self.assertIn("abi_major", [c for c in d["checks"] if c["id"] == "sdk"][0]["message"])
        self.assertEqual(fx.snapshot(), before)

    def test_outdated_reports_the_tools_version_and_changes_no_file(self):
        fx = Fixture(self)
        before = fx.snapshot()
        rc, d = fx.run("outdated")                                   # a project without tools/tools.toml: usable, nothing said
        self.assertEqual((rc, [c for c in d["checks"] if c["id"] == "tools-version"]), (0, []), d)
        self.assertEqual(fx.snapshot(), before)
        fx.write("tools/tools.toml", '[tools]\nversion = "0.0.1"\n')   # older than the CLI's bundled tools
        before = fx.snapshot()
        rc, d = fx.run("outdated")
        c = [c for c in d["checks"] if c["id"] == "tools-version"]
        self.assertEqual((rc, [x["status"] for x in c]), (0, ["notice"]), d)
        self.assertIn("installed CLI templates", c[0]["message"])
        self.assertEqual(fx.snapshot(), before)

    def test_sdk_requirements_per_core(self):
        two = {"cores/second/core.toml": 'id = "second"\nrtl = ["rtl/s.v"]\n', "cores/second/rtl/s.v": "module s; endmodule\n",
               "cores/common/x.v": "module x; endmodule\n"}                     # cores/common: a folder, no core
        fx = Fixture(self, files=two)
        fx.sdk("sdk-1.1.0")
        requirements(fx.store, {"sdk-1.1.0": [{"id": "test:display", "major": 1, "min_minor": 1}]})
        before = fx.snapshot()
        rc, d = fx.run("outdated")
        self.assertEqual([i["consumers"] for i in d["data"]["items"] if i["id"] == "sdk"], [["demo", "second"]])
        rc, d = fx.run("update", "sdk", "--non-interactive")          # only demo's video/vid provides it; second cannot use it
        self.assertEqual((rc, check_ids(d, "failed")), (1, ["gap"]), d)
        self.assertIn("core second", d["checks"][0]["message"])
        self.assertNotIn("core demo", d["checks"][0]["message"])
        self.assertEqual(fx.snapshot(), before)
        # a shared provider (root scope) serves both
        fx.publish("kit-1.1.0", kit_components(more={"display/disp2": {"files": {"disp2.v": b"module disp2; endmodule\n"},
                                                                         "provides": ["test:display@1.1"]}}))
        rc, d = fx.run("update", "sdk", "display/disp2", "--non-interactive")
        self.assertEqual(rc, 0, d)
        self.assertEqual([s["consumers"] for s in d["data"]["plan"]["selections"] if s["id"] == "sdk"], [["demo", "second"]])
        self.assertEqual(changed(before, fx.snapshot()), {"sdk.pin", "blocks/display/disp2/disp2.v", "trx64.sources.toml"})

    def test_s02_accept_by_naming_the_provider(self):
        fx = Fixture(self)
        fx.publish("kit-1.1.0", kit_components(more={"display/disp2": {"files": {"disp2.v": b"module disp2; endmodule\n"},
                                                                         "provides": ["test:display@1.2"]}}))
        fx.sdk("sdk-1.1.0")
        before = fx.snapshot()
        requirements(fx.store)
        rc, d = fx.call("update", "sdk", "display/disp2", "--non-interactive")
        self.assertEqual(rc, 0, d)
        self.assertEqual(changed(before, fx.snapshot()), {"sdk.pin", "blocks/display/disp2/disp2.v", "trx64.sources.toml"})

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
        requirements(fx.store, {"sdk-1.0.0": [], "sdk-1.1.0": []})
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

    def blocked(self, fx, kind, path=None, block=None, ids=("cpus/cpu-test", "video/vid")):
        before = fx.snapshot()
        rc, d = fx.run("update", *ids, "--non-interactive")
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
            d = self.blocked(fx, None, block="base", ids=("cpus/cpu-test", "video/vid"))
            self.assertTrue(any("detach" in c["message"] for c in d["checks"] if c["id"] == "base"))

    def test_s05_new_path_occupied_by_ignored_file(self):
        extra = "cores/demo/rtl/cpu/extra.v"
        fx = Fixture(self, files={".gitignore": "build/\ncores/demo/rtl/cpu/extra.v\n"})
        fx.write(extra, b"my scratch\n")
        fx.publish("kit-1.1.0", kit_components(cpu_bytes=cpu({LAST: "x"}), extra={"extra.v": b"module extra; endmodule\n"}))
        self.blocked(fx, "occupied", extra)
        self.assertEqual(fx.read(extra), b"my scratch\n")

    def test_s05_new_path_git_ignores(self):
        extra = "cores/demo/rtl/cpu/extra.v"
        fx = Fixture(self, files={".gitignore": "build/\ncores/demo/rtl/cpu/extra.v\n"})
        fx.publish("kit-1.1.0", kit_components(cpu_bytes=cpu({LAST: "x"}), extra={"extra.v": b"module extra; endmodule\n"}))
        self.blocked(fx, "ignored", extra)
        self.assertFalse(os.path.exists(fx.path(extra)))

    def test_s05_link_on_the_path(self):
        fx = Fixture(self)
        os.rename(fx.path("cores/demo/rtl/vid"), fx.path("cores/demo/rtl/vid.real"))
        os.symlink("vid.real", fx.path("cores/demo/rtl/vid"))
        fx.commit("vid through a link")
        fx.publish("kit-1.1.0", kit_components(vid=b"module vid2; endmodule\n"))
        self.blocked(fx, "link", "cores/demo/rtl/vid/vid.v")

    def test_scope_file_git_does_not_track(self):
        fx = Fixture(self, files={".gitignore": "build/\ntrx64.sources.toml\n"})
        fx.publish("kit-1.1.0", kit_components(cpu_bytes=cpu({LAST: "x"})))
        self.blocked(fx, None, block="scope", ids=("cpus/cpu-test",))

    def test_reserved_destinations(self):
        fx = Fixture(self)
        plan = updates.Plan(fx.root, updates.Releases(fx.store))
        for p in ("sdk.pin", "trx64.sources.toml", "cores/demo/trx64.sources.toml"):
            c = plan.change(p, "x/y", None, None, b"x\n", "100644")
            self.assertEqual((c.action, c.kind), ("conflict", "reserved"))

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
            yield "sequencer", lambda fx: os.makedirs(fx.path(".git/sequencer"))
            yield "skip-worktree", lambda fx: support.git(fx.root, "update-index", "--skip-worktree", self.CPU)
            yield "assume-unchanged", lambda fx: support.git(fx.root, "update-index", "--assume-unchanged", self.CPU)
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
                    if os.path.exists(fx.path(p)):                # checked against the plan: only what the update created
                        os.remove(fx.path(p))

    def test_without_a_terminal_update_needs_non_interactive(self):
        fx = Fixture(self)
        fx.publish("kit-1.1.0", kit_components(cpu_bytes=cpu({LAST: "x"})))
        before = fx.snapshot()
        with mock.patch.object(updates, "_interactive", return_value=False):
            rc, d = fx.call("update", "cpus/cpu-test")
        self.assertEqual((rc, check_ids(d, "notice")), (0, ["confirm"]), d)
        self.assertEqual(paths_of(d)[self.CPU]["action"], "update")
        self.assertEqual(fx.snapshot(), before)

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
        for fail_at, path in ((1, "cores/demo/rtl/cpu/alu.v"), (2, self.CPU)):          # writes go in path order: alu.v, cpu6502.v
            with self.subTest(fail_at=fail_at):
                fx = Fixture(self)
                fx.publish("kit-1.1.0", kit_components(cpu_bytes=cpu({MIDDLE: "y"}), drop=("old.v",),
                                                       extra={"alu.v": b"module alu; endmodule\n"}))
                before = fx.snapshot()
                real, calls = updates._write_file, []

                def failing(full, data, mode):
                    calls.append(full)
                    if len(calls) == fail_at:
                        raise OSError(28, "No space left on device")
                    return real(full, data, mode)

                with mock.patch.object(updates, "_write_file", side_effect=failing):
                    rc, d = fx.call("update", "cpus/cpu-test", "--non-interactive")
                self.assertEqual(rc, 1, d)
                w = [c for c in d["checks"] if c["id"] == "write"][0]
                self.assertEqual((w["path"], d["data"]["written"]), (path, [] if fail_at == 1 else ["cores/demo/rtl/cpu/alu.v"]))
                self.assertEqual(len(d["data"]["plan"]["paths"]), 3)            # the plan is still in the output
                self.recover(fx, d)
                self.assertEqual(support.git(fx.root, "status", "--porcelain=v1", "--untracked-files=all"), "")
                self.assertEqual(fx.snapshot(), before)


# ------------------------------------------------------------------------------------------------------------ adoption (S7, S8)

BUS = b"module bus;\n  wire a;\n  wire b;\n  wire c;\n  wire d;\n  wire e;\nendmodule\n"
BUS_OVR = BUS.replace(b"wire a;", b"wire a; // core a's override")
SHARED = b"module shared; endmodule\n"
TOP = b"module top; endmodule\n"
TOP_B = b"module top; // core b's host variant\nendmodule\n"
TCL = b"read_verilog top.v\n"
EXTRA = b"module extra_a; endmodule\n"
UC = b"\x01\x02microcode"
PIN_COMMIT = "c0ffee" + "0" * 34


def lock_text(rows):
    """blocks.lock of rows (stage path, foundation file, bytes)."""
    return "# The foundation files this core is built from (T334 D6, tools/blocks_pin.py).\n" + "".join(
        "%s  %s  %s\n" % (st, ff, sha(b)) for st, ff, b in rows)


class Legacy:
    """A two-core pin-model repository as core-example has it: blocks.pin, cores/<id>/blocks.lock, core a with overrides and a data file,
    a workflow changed after it was copied, one sdk.pin. b_variant: core b stages its own variant of host/top.v (a collision);
    kit_variant False: the kit release does not carry that variant, only the legacy cache does; kit False: no kit release at all."""

    def __init__(self, test, b_variant=False, kit_variant=True, kit=True):
        self.t = test
        d = support.tempdir(test)
        self.store, self.root, self.cache = os.path.join(d, "store"), os.path.join(d, "legacy"), os.path.join(d, "cache")
        self.files = {"svc/bus/bus.v": BUS, "svc/bus/shared.v": SHARED, "host/top/top.v": TOP, "host/top/run.tcl": TCL,
                      "host/top/variants/b/top.v": TOP_B}
        in_kit = dict(self.files)
        if not (b_variant and kit_variant):
            del in_kit["host/top/variants/b/top.v"]
        comps = {}
        for ff, b in in_kit.items():
            g, n, rest = ff.split("/", 2)
            comps.setdefault(g + "/" + n, {"files": {}})["files"][rest] = b
        if kit:
            support.make_kit(self.store, "kit-1.0.0", comps)
        for ff, b in self.files.items():
            if ff not in in_kit or not kit:
                support.write(self.cache, PIN_COMMIT + "/blocks/" + ff, b)
        os.makedirs(self.store, exist_ok=True)
        with open(os.path.join(self.store, "sdk-1.0.0.sdk.pin"), "wb") as f:
            f.write(pin_text("sdk-1.0.0"))
        b_top = ("host/top.v", "host/top/variants/b/top.v", TOP_B) if b_variant else ("host/top.v", "host/top/top.v", TOP)
        files = {
            "blocks.pin": 'repository = "%s"\ncommit = "%s"\n\n[override_alias]\ncommon = "cores/common"\nhost = "host"\n' % (REPO, PIN_COMMIT),
            "sdk.pin": pin_text("sdk-1.0.0"), ".gitignore": "build/\n", "README.md": "legacy\n",
            "cores/a/core.toml": 'id = "a"\nrtl = ["rtl/a2.v", "rtl/a1.v"]\ndata_files = ["rtl/a.uc"]\n',
            "cores/a/layer2_a.v": "module layer2_a; endmodule\n", "cores/a/rtl/a.uc": UC,
            "cores/a/rtl/a1.v": "module a1; endmodule\n", "cores/a/rtl/a2.v": "module a2; endmodule\n",
            "cores/a/blocks.lock": lock_text([("cores/common/bus.v", "svc/bus/bus.v", BUS), ("cores/common/shared.v", "svc/bus/shared.v", SHARED),
                                              ("host/top.v", "host/top/top.v", TOP), ("host/run.tcl", "host/top/run.tcl", TCL)]),
            "cores/a/override/common/bus.v": BUS_OVR, "cores/a/override/common/sub/extra.v": EXTRA,
            "cores/b/core.toml": 'id = "b"\nrtl = ["rtl/b1.v"]\n', "cores/b/layer2_b.v": "module layer2_b; endmodule\n",
            "cores/b/rtl/b1.v": "module b1; endmodule\n",
            "cores/b/blocks.lock": lock_text([("cores/common/shared.v", "svc/bus/shared.v", SHARED), b_top]),
            ".github/workflows/build.yml": WORKFLOW,
        }
        support.git_repo(self.root, files)
        support.write(self.root, ".github/workflows/build.yml", WORKFLOW + b"  # my own step\n")
        support.git(self.root, "commit", "-qam", "customise the workflow")

    def stage(self, core):
        """The legacy stage of a core, as tools/build_core.sh makes it from the lock, the core folder, the overrides and data_files:
        {stage path: sha256}."""
        root = self.root
        with open(os.path.join(root, "blocks.pin"), "rb") as f:
            alias = tomllib.load(f)["override_alias"]
        out = {}
        with open(os.path.join(root, "cores", core, "blocks.lock")) as f:
            for row in f.read().splitlines():
                if row and not row.startswith("#"):
                    st, ff, h = row.split()
                    assert sha(self.files[ff]) == h
                    out[st] = h
        cdir = os.path.join(root, "cores", core)
        for dp, dns, fns in os.walk(cdir):
            rel = os.path.relpath(dp, cdir).replace(os.sep, "/")
            if rel == ".":
                dns[:] = [x for x in dns if x not in ("app", "override", "sim")]
            for fn in fns:
                r = fn if rel == "." else rel + "/" + fn
                if r == "blocks.lock":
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
        with open(os.path.join(cdir, "core.toml"), "rb") as f:
            for df in tomllib.load(f).get("data_files", []):
                with open(os.path.join(cdir, df), "rb") as g:
                    out["host/" + os.path.basename(df)] = sha(g.read())
        return out

    def adopted_stage(self, core):
        """The adopted core's build stage, from disk only (no command report, no trx64.sources.toml): each row of cores/<core>/stage.toml
        at its stage path, each core.toml data_files entry as host/<basename>, the core's own files (without app/, sim/, the scope file,
        the stage map and the files a row names)."""
        with open(os.path.join(self.root, "cores", core, "stage.toml"), "rb") as f:
            m = tomllib.load(f)
        self.t.assertEqual(m["schema"], 1)
        out = {st: sha(self.read(local)) for st, local in m["files"].items()}
        cdir = os.path.join(self.root, "cores", core)
        with open(os.path.join(cdir, "core.toml"), "rb") as f:
            for df in tomllib.load(f).get("data_files", []):
                out["host/" + os.path.basename(df)] = sha(self.read("cores/%s/%s" % (core, df)))
        for dp, dns, fns in os.walk(cdir):
            if dp == cdir:
                dns[:] = [x for x in dns if x not in ("app", "sim")]
            for fn in fns:
                rel = os.path.relpath(os.path.join(dp, fn), cdir).replace(os.sep, "/")
                r = "cores/%s/%s" % (core, rel)
                if rel not in (sources.NAME, "stage.toml") and r not in m["files"].values():
                    out[r] = sha(self.read(r))
        return out

    def read(self, rel):
        with open(os.path.join(self.root, *rel.split("/")), "rb") as f:
            return f.read()

    def exists(self, rel):
        return os.path.lexists(os.path.join(self.root, *rel.split("/")))

    def rtl(self, core):
        with open(os.path.join(self.root, "cores", core, "core.toml"), "rb") as f:
            return tomllib.load(f)["rtl"]

    def scope(self, core=None):
        p = os.path.join(self.root, "cores", core, sources.NAME) if core else os.path.join(self.root, sources.NAME)
        return {s.id: s for s in sources.load(p).sources}

    def adopt(self, core, *extra):
        rc, out, err = support.run_cli(["adopt", "--core", core, "--root", self.root, "--store", self.store, "--json", "--non-interactive"]
                                       + list(extra), env={"TRX_FOUNDATION_CACHE": self.cache})
        return rc, json.loads(out)

    def commit(self, msg):
        support.git(self.root, "add", "-A")
        support.git(self.root, "commit", "-qm", msg)
        return support.git(self.root, "rev-parse", "HEAD").strip()


def unmanaged_paths(d):
    return [u["path"] for u in d["data"]["unmanaged"] if u["path"]]


def shared_of(d):
    return {s["path"]: (s["consumers"], s["scope"]) for s in d["data"]["shared"]}


class TestAdoption(unittest.TestCase):
    def test_s07_adopt_one_core_of_two(self):
        lg = Legacy(self)
        before_a, before_b = lg.stage("a"), lg.stage("b")
        rtl_a, rtl_b = lg.rtl("a"), lg.rtl("b")
        head = support.git(lg.root, "rev-parse", "HEAD")
        rc, d = lg.adopt("a")
        self.assertEqual(rc, 0, d)
        self.assertEqual(lg.adopted_stage("a"), before_a)                             # the real legacy stage, data_files included
        self.assertEqual(d["data"]["data_files"], [{"path": "cores/a/rtl/a.uc", "stage": "host/a.uc", "sha256": sha(UC)}])
        self.assertEqual(lg.stage("b"), before_b)                                        # the other core: same inputs, same build path
        self.assertEqual((lg.rtl("a"), lg.rtl("b")), (rtl_a, rtl_b))                     # compile order
        self.assertEqual(support.git(lg.root, "rev-parse", "HEAD"), head)
        self.assertEqual(support.git(lg.root, "diff", "--cached", "--name-only"), "")    # nothing staged
        src = lg.scope("a")
        self.assertEqual([(f.to, f.sha256) for f in src["svc/bus"].files], [("cores/common/bus.v", sha(BUS))])   # pristine hash
        self.assertEqual(lg.read("cores/common/bus.v"), BUS_OVR)                         # the override's bytes in the file
        self.assertEqual([f.to for f in src["host/top"].files], ["host/run.tcl"])
        self.assertIn("cores/common/sub/extra.v", unmanaged_paths(d))
        self.assertEqual(shared_of(d), {"cores/common/shared.v": (["a", "b"], sources.NAME), "host/top.v": (["a", "b"], sources.NAME)})
        root_src = lg.scope()
        self.assertEqual({k: [f.to for f in s.files] for k, s in root_src.items()},
                         {"host/top": ["host/top.v"], "svc/bus": ["cores/common/shared.v"]})
        self.assertEqual(d["data"]["sdk"], {"release": "sdk-1.0.0", "consumers": ["a", "b"]})
        self.assertEqual(lg.read(".github/workflows/build.yml"), WORKFLOW + b"  # my own step\n")
        self.assertFalse(lg.exists("cores/a/blocks.lock") or lg.exists("cores/a/override"))
        self.assertTrue(lg.exists("cores/b/blocks.lock") and lg.exists("blocks.pin"))   # b still builds from them
        self.assertEqual(d["data"]["recovery"]["restore"], ["cores/a/blocks.lock", "cores/a/override/common/bus.v",
                                                            "cores/a/override/common/sub/extra.v"])
        self.assertEqual(sorted(d["data"]["recovery"]["remove"]),
                         sorted(d["data"]["writes"] + ["cores/a/" + sources.NAME, "cores/a/stage.toml", sources.NAME]))
        self.assertFalse(any(s.endswith(" -- .") for s in d["next_steps"]))
        self.assertTrue(any("stage_core.py" in s and "cores/a/stage.toml" in s for s in d["next_steps"]), d["next_steps"])
        # the adopted core takes a managed update against the pristine base: upstream's distant edit merges with the override
        lg.commit("adopt core a")
        support.make_kit(lg.store, "kit-1.1.0", {"svc/bus": {"files": {"bus.v": BUS.replace(b"wire e;", b"wire e; // fix"), "shared.v": SHARED}},
                                                 "host/top": {"files": {"top.v": TOP, "run.tcl": TCL}}})
        rc, out, err = support.run_cli(["update", "svc/bus", "--root", lg.root, "--store", lg.store, "--json", "--non-interactive"])
        self.assertEqual(rc, 0, out)
        self.assertEqual(lg.read("cores/common/bus.v"), BUS_OVR.replace(b"wire e;", b"wire e; // fix"))

    def test_s08_unmanaged_repeat_and_rollback(self):
        lg = Legacy(self)
        before_a, before_b = lg.stage("a"), lg.stage("b")
        rc, d = lg.adopt("a")
        self.assertEqual(rc, 0, d)
        c1 = lg.commit("adopt a")
        rc, d = lg.adopt("b")                                                             # its files are a's shared ones, in the root scope
        self.assertEqual(rc, 0, d)
        self.assertEqual(shared_of(d), {"cores/common/shared.v": (["b"], sources.NAME), "host/top.v": (["b"], sources.NAME)})
        self.assertEqual(d["data"]["under_history"], 2)
        self.assertEqual(d["data"]["writes"], [])
        self.assertEqual(lg.adopted_stage("b"), before_b)
        self.assertFalse(lg.exists("blocks.pin"))                                         # the last locked core: the pin goes too
        c2 = lg.commit("adopt b")
        snap = snapshot(lg.root)
        for core in ("a", "b"):                                                           # repeating adoption copies nothing
            rc, d = lg.adopt(core)
            self.assertEqual(rc, 0, d)
            self.assertIn("adopted", check_ids(d, "notice"))
            self.assertEqual(snapshot(lg.root), snap)
        for c in (c2, c1):                                                                # rollback: revert the reviewed migration commits
            support.git(lg.root, "revert", "--no-edit", c)
        self.assertEqual((lg.stage("a"), lg.stage("b")), (before_a, before_b))
        self.assertFalse(lg.exists("cores/common") or lg.exists("host") or lg.exists(sources.NAME))

    def test_collision_blocks_then_maps(self):
        lg = Legacy(self, b_variant=True)
        snap = snapshot(lg.root)
        rc, d = lg.adopt("a")                                                             # b stages other bytes at host/top.v
        self.assertEqual(rc, 1, d)
        self.assertEqual([(c["path"], c["with"], c["suggest"]) for c in d["data"]["collisions"]], [("host/top.v", ["b"], "cores/a/host/top.v")])
        self.assertEqual(snapshot(lg.root), snap)
        rc, d = lg.adopt("a", "--map", "host/top.v=cores/a/host/top.v")
        self.assertEqual(rc, 0, d)
        self.assertEqual(lg.read("cores/a/host/top.v"), TOP)
        self.assertFalse(lg.exists("host/top.v"))
        self.assertIn("cores/a/host/top.v", [f.to for f in lg.scope("a")["host/top"].files])
        self.assertIn("map", check_ids(d, "notice"))
        lg.commit("adopt a")
        rc, d = lg.adopt("b")                                                             # no other core stages host/top.v now
        self.assertEqual(rc, 0, d)
        self.assertEqual(lg.read("host/top.v"), TOP_B)
        self.assertEqual([(f.to, f.from_) for f in lg.scope("b")["host/top"].files], [("host/top.v", "blocks/host/top/variants/b/top.v")])

    def test_adopted_stage_from_disk_only(self):
        lg = Legacy(self, b_variant=True)
        before_a, before_b = lg.stage("a"), lg.stage("b")
        rc, d = lg.adopt("a", "--map", "host/top.v=cores/a/host/top.v")
        self.assertEqual(rc, 0, d)
        with open(os.path.join(lg.root, "cores/a/stage.toml"), "rb") as f:
            files = tomllib.load(f)["files"]
        self.assertEqual(files, {"cores/common/bus.v": "cores/common/bus.v", "cores/common/shared.v": "cores/common/shared.v",
                                 "cores/common/sub/extra.v": "cores/common/sub/extra.v", "host/run.tcl": "host/run.tcl",
                                 "host/top.v": "cores/a/host/top.v"})
        lg.commit("adopt a")
        rc, d = lg.adopt("b")
        self.assertEqual(rc, 0, d)
        del d                                                                             # no command report
        lg.commit("adopt b")
        for p in (sources.NAME, "cores/a/" + sources.NAME, "cores/b/" + sources.NAME):    # no update history
            os.remove(os.path.join(lg.root, *p.split("/")))
        self.assertEqual((lg.adopted_stage("a"), lg.adopted_stage("b")), (before_a, before_b))

    def test_collision_asks_on_a_terminal(self):
        lg = Legacy(self, b_variant=True)
        out = io.StringIO()
        with mock.patch.object(updates, "_interactive", return_value=True), mock.patch.object(updates, "say"), \
                mock.patch.object(updates, "_ask", return_value="") as ask, contextlib.redirect_stdout(out):
            rc = cli.main(["adopt", "--core", "a", "--root", lg.root, "--store", lg.store, "--json"])
        self.assertEqual((rc, ask.call_count), (0, 1), out.getvalue())                   # empty answer: the suggested destination
        self.assertEqual(json.loads(out.getvalue())["data"]["mappings"], {"host/top.v": "cores/a/host/top.v"})
        self.assertEqual(lg.read("cores/a/host/top.v"), TOP)

    def test_refusals_write_nothing(self):
        cases = []
        lg = Legacy(self)                                                                 # a folder blocks.pin does not name
        support.write(lg.root, "cores/a/override/nope/x.v", "x")
        lg.commit("unknown override folder")
        cases.append((lg, "a", (), 1, "override"))
        lg = Legacy(self)                                                                 # a link under override/
        os.symlink("../../rtl", os.path.join(lg.root, "cores/a/override/common/link"))
        lg.commit("a link")
        cases.append((lg, "a", (), 1, "override"))
        lg = Legacy(self)                                                                 # the base is missing
        os.unlink(os.path.join(lg.store, "trx64-kit-1.0.0.tar.gz"))
        cases.append((lg, "a", (), 1, "base"))
        lg = Legacy(self)                                                                 # a dirty tree
        support.write(lg.root, "README.md", "edited\n")
        cases.append((lg, "a", (), 1, "git"))
        lg = Legacy(self)                                                                 # a stage path leaving the repository
        with open(os.path.join(lg.root, "cores/a/blocks.lock"), "a") as f:
            f.write("../escape.v  svc/bus/bus.v  %s\n" % sha(BUS))
        lg.commit("escape")
        cases.append((lg, "a", (), 2, "input"))
        lg = Legacy(self)                                                                 # a mapping leaving the repository
        cases.append((lg, "a", ("--map", "host/top.v=../top.v"), 2, "input"))
        lg = Legacy(self)                                                                 # a mapping onto another stage path
        cases.append((lg, "a", ("--map", "host/top.v=host/run.tcl"), 1, "map"))
        lg = Legacy(self)                                                                 # a mapping of a path the core does not stage
        cases.append((lg, "a", ("--map", "host/none.v=cores/a/none.v"), 2, "input"))
        lg = Legacy(self)                                                                 # an ignored override: git cannot restore it
        support.write(lg.root, ".gitignore", "build/\ncores/a/override/common/local.v\n")
        lg.commit("ignore a local override")
        support.write(lg.root, "cores/a/override/common/local.v", "module local; endmodule\n")
        cases.append((lg, "a", (), 1, "untracked"))
        lg = Legacy(self)                                                                 # a flagged lock: git restore may not bring it back
        support.git(lg.root, "update-index", "--skip-worktree", "cores/a/blocks.lock")
        cases.append((lg, "a", (), 1, "flagged"))
        for flag in ("--assume-unchanged", "--skip-worktree"):                            # a flagged root scope adoption rewrites, with
            lg = Legacy(self)                                                             # local bytes git restore would not bring back
            sources.write(os.path.join(lg.root, sources.NAME), sources.Sources())
            lg.commit("root scope")
            support.git(lg.root, "update-index", flag, sources.NAME)
            with open(os.path.join(lg.root, sources.NAME), "a") as f:
                f.write("# local notes\n")
            cases.append((lg, "a", (), 1, "flagged"))
        lg = Legacy(self)                                                                 # a new destination git ignores
        support.write(lg.root, ".gitignore", "build/\ncores/common/sub/\n")
        lg.commit("ignore cores/common/sub")
        cases.append((lg, "a", (), 1, "ignored"))
        lg = Legacy(self)                                                                 # a stage map that is there already
        support.write(lg.root, "cores/a/stage.toml", "schema = 1\n")
        lg.commit("a stage map")
        cases.append((lg, "a", (), 1, "stage-map"))
        for lg, core, extra, want, cid in cases:
            snap = snapshot(lg.root)
            rc, d = lg.adopt(core, *extra)
            self.assertEqual((rc, cid in check_ids(d)), (want, True), d)
            self.assertEqual(snapshot(lg.root), snap)

    def test_legacy_cache_and_variant_rows(self):
        lg = Legacy(self, b_variant=True, kit_variant=False)                              # the kit lacks b's variant; the cache has it
        rc, d = lg.adopt("a", "--map", "host/top.v=cores/a/host/top.v")
        self.assertEqual(rc, 0, d)
        lg.commit("adopt a")
        snap = snapshot(lg.root)
        rc, d = lg.adopt("b")
        self.assertEqual(rc, 1, d)                                                        # a gap, not a notice
        gap = [c for c in d["checks"] if c["id"] == "gap"]
        self.assertEqual([c["path"] for c in gap], ["host/top.v"])
        self.assertIn("variant", gap[0]["message"])
        self.assertEqual(snapshot(lg.root), snap)
        rc, d = lg.adopt("b", "--allow-unmanaged")
        self.assertEqual(rc, 0, d)
        self.assertEqual(lg.read("host/top.v"), TOP_B)
        self.assertIn("host/top.v", unmanaged_paths(d))
        self.assertNotIn("host/top", lg.scope("b"))

    def test_cache_only_never_adopts_without_history(self):
        lg = Legacy(self, kit=False)                                                      # no kit release: the legacy cache holds everything
        snap = snapshot(lg.root)
        rc, d = lg.adopt("b")
        self.assertEqual((rc, sorted(set(check_ids(d, "failed")))), (1, ["gap", "history"]))
        rc, d = lg.adopt("b", "--allow-unmanaged")
        self.assertEqual((rc, check_ids(d, "failed")), (1, ["history"]))
        self.assertEqual(snapshot(lg.root), snap)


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

    def import_project(self):
        d = support.tempdir(self)
        store, root = os.path.join(d, "store"), os.path.join(d, "p")
        kit = support.make_kit(store, "kit-1.0.0", {"cpus/c": {"files": {"cpu.v": b"x\n"}}, "clocks/k": {"files": {"clk.v": b"k\n"}}})
        support.git_repo(root, {"README.md": "p\n"})
        return root, kit, LocalStore(store)

    def refused(self, root, plan, store, cid):
        before = snapshot(root)
        r = updates.apply_import(root, plan, store)
        self.assertEqual([c["id"] for c in r.checks if c["status"] == "failed"], [cid], r.to_dict())
        self.assertEqual((r.data["written"], snapshot(root)), ([], before))

    def test_apply_import_refusals(self):
        root, kit, store = self.import_project()
        plan = import_plan(kit, {"cpus/c": "rtl", "clocks/k": "rtl"})
        plan.components[1].files[0].to = "rtl/cpu.v"
        self.refused(root, plan, store, "overlap")
        for to, cid in (("sdk.pin", "reserved"), ("trx64.sources.toml", "reserved"), ("cores/x/trx64.sources.toml", "reserved")):
            plan = import_plan(kit, {"cpus/c": "rtl"})
            plan.components[0].files[0].to = to
            self.refused(root, plan, store, cid)
        plan = import_plan(kit, {"cpus/c": "rtl"})
        plan.components[0].files[0].sha256 = "0" * 64
        self.refused(root, plan, store, "verify")
        plan = import_plan(kit, {"cpus/c": "rtl"})
        plan.components[0].archive_sha256 = "0" * 64
        self.refused(root, plan, store, "store")
        os.makedirs(os.path.join(root, "real"))
        os.symlink("real", os.path.join(root, "lnk"))
        self.refused(root, import_plan(kit, {"cpus/c": "lnk/rtl"}), store, "link")
        plan = import_plan(kit, {"cpus/c": "rtl"})
        plan.components[0].files[0].mode = "100664"                      # provenance is validated before the first write
        self.refused(root, plan, store, "provenance")
        self.assertEqual(updates.apply_import(root, import_plan(kit, {"cpus/c": "rtl"}), store).status, "ok")
        plan = import_plan(kit, {"clocks/k": "rtl"})
        plan.components[0].files[0].to = "rtl/cpu.v"
        self.refused(root, plan, store, "owned")

    def test_apply_import_refuses_a_git_folder(self):
        try:
            paths.check_rel(".git/x")
        except InputError:
            pass
        else:
            self.skipTest("paths.check_rel does not refuse .git yet (foundation #10)")
        root, kit, store = self.import_project()
        for to in (".git/hooks/pre-commit", "rtl/.GIT/x"):
            plan = import_plan(kit, {"cpus/c": "rtl"})
            plan.components[0].files[0].to = to
            self.refused(root, plan, store, "path")

    def test_apply_import_writes_transitive_components_as_planned(self):
        root, kit, store = self.import_project()
        plan = import_plan(kit, {"cpus/c": "rtl/cpu", "clocks/k": "rtl/clk"})
        plan.components[1].requested = False                               # added because cpus/c needs it; accepted with the plan
        r = updates.apply_import(root, plan, store)
        self.assertEqual(r.status, "ok", r.to_dict())
        self.assertEqual([(c["id"], c["requested"]) for c in r.data["plan"]], [("cpus/c", True), ("clocks/k", False)])
        self.assertEqual(r.data["written"], ["rtl/clk/clk.v", "rtl/cpu/cpu.v", sources.NAME])
        self.assertEqual([s.id for s in sources.load(os.path.join(root, sources.NAME)).sources], ["cpus/c", "clocks/k"])

    def test_mode_conflict_without_a_recorded_base_mode(self):
        c = updates.Change("x", "s", b"a\n", None, b"b\n", "100755")
        c.local, c.local_mode = b"a\n", "100644"
        c.decide()
        self.assertEqual((c.action, c.kind), ("conflict", "mode"))

    # -- advisories in outdated (T342.06 S7)

    def test_outdated_advisories_are_opt_in_and_show_only_the_relevant_ones(self):
        fx = Fixture(self)
        advs = [advisory("sdk-1", "sdk", max="1.0.0"), advisory("sdk-2", "sdk", min="1.1.0"), advisory("kit-1", "kit", min="1.0.0", max="1.0.5"),
                advisory("tools-1", "tools", min="2.0.0")]
        gh = FakeChannel(advs)
        before = fx.snapshot()
        with mock.patch.object(registry, "GitHub", return_value=gh):
            rc, d = fx.call("outdated")
            self.assertEqual((rc, gh.calls, "advisories" in d["data"]), (0, [], False))          # a plain outdated asks nobody
            rc, d = fx.call("outdated", "--advisories")
        self.assertEqual(rc, 0, d)
        self.assertEqual([a["id"] for a in d["data"]["advisories"]], ["sdk-1", "kit-1"])
        notes = {c["id"]: c["message"] for c in d["checks"] if c["id"].startswith("advisory-")}
        self.assertEqual(sorted(notes), ["advisory-kit-1", "advisory-sdk-1"])
        for text in ("Title of sdk-1", "9.9.9", "https://example.invalid/sdk-1", "..1.0.0"):
            self.assertIn(text, notes["advisory-sdk-1"])
        self.assertEqual(fx.snapshot(), before)

    def test_outdated_advisories_give_no_all_clear_for_a_version_they_cannot_compare(self):
        fx = Fixture(self)
        with open(os.path.join(fx.root, "sdk.pin"), "wb") as f:
            f.write(pin_text("sdk-1.0.0").replace(b"sdk_version=1.0.0", b"sdk_version=bogus"))
        with mock.patch.object(registry, "GitHub", return_value=FakeChannel([advisory("sdk-1", "sdk", max="1.0.0")])):
            rc, d = fx.call("outdated", "--advisories")
        self.assertEqual((rc, d["data"]["advisories"]), (0, []), d)
        self.assertIn("advisories-unknown", check_ids(d, "notice"))
        self.assertNotIn("advisories", check_ids(d, "ok"))

    def test_outdated_advisories_unreachable_is_a_notice(self):
        fx = Fixture(self)
        with mock.patch.object(registry, "GitHub", return_value=FakeChannel(down=True)):
            rc, d = fx.call("outdated", "--advisories")
        self.assertEqual((rc, d["status"]), (0, "notice"), d)
        self.assertIn("advisories-unreachable", check_ids(d, "notice"))


if __name__ == "__main__":
    unittest.main()
