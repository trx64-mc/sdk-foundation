# SPDX-License-Identifier: GPL-3.0-or-later
"""The shared framework of trx64mc-cli (MultiCore T342, F0): entry point, report, TOML, paths, the three file formats, the store."""
import json
import os
import unittest

import support
from trx64mc import answers, kitindex, paths, sources, tomlio
from trx64mc.report import InputError
from trx64mc.store import LocalStore, StoreError

COMMANDS = ["init", "doctor", "list", "show", "add", "detach", "remove", "restore", "outdated", "diff", "update", "adopt",
            "build", "lint", "test", "package", "setup", "register", "publish"]

SOURCES_TOML = """schema = 1

[[source]]
id = "cpus/cpu-6502-skibo"
release = "kit-1.0.0"
repository = "trx64-mc/sdk-foundation"
commit = "%s"
archive_sha256 = "%s"

[[source.file]]
from = "blocks/cpus/cpu-6502-skibo/cpu6502.v"
to = "rtl/cpu/cpu6502.v"
sha256 = "%s"
""" % ("a" * 40, "b" * 64, "c" * 64)


class TestEntryPoint(unittest.TestCase):
    def test_every_command_is_registered(self):
        rc, out, err = support.run_cli(["--help"])
        self.assertEqual(rc, 0, err)
        for c in COMMANDS:
            self.assertIn(c, out, c)

    def test_stub_answers_not_implemented_as_json(self):
        rc, out, err = support.run_cli(["doctor", "--json"])
        self.assertEqual(rc, 1)
        d = json.loads(out)
        self.assertEqual((d["schema"], d["command"], d["status"]), (1, "doctor", "failed"))
        self.assertEqual(d["checks"][0]["id"], "not-implemented")
        self.assertIn("T342.01", d["checks"][0]["message"])

    def test_no_command_is_invalid_input(self):
        rc, out, err = support.run_cli([])
        self.assertEqual((rc, out), (2, ""))
        self.assertIn("usage", err)


class TestToml(unittest.TestCase):
    def test_round_trip_of_nested_arrays_of_tables(self):
        d = tomlio.loads(SOURCES_TOML)
        self.assertEqual(tomlio.loads(tomlio.dumps(d)), d)
        self.assertEqual(tomlio.dumps(d), SOURCES_TOML)

    def test_quotes_and_unicode(self):
        d = {"name": 'Ä "q" \\ \n', "x y": [1, True]}
        self.assertEqual(tomlio.loads(tomlio.dumps(d)), d)

    def test_refuses_what_it_cannot_write(self):
        with self.assertRaises(TypeError):
            tomlio.dumps({"f": 1.5})


class TestPaths(unittest.TestCase):
    def test_relative_paths_only(self):
        for bad in ("", "/etc/x", "a/../b", "./a", "a//b", "a\\b", "C:/x"):
            with self.assertRaises(InputError, msg=bad):
                paths.check_rel(bad)
        self.assertEqual(paths.check_rel("rtl/cpu/a.v"), "rtl/cpu/a.v")

    def test_a_link_out_of_the_root_is_refused(self):
        root = support.tempdir(self)
        outside = support.tempdir(self)
        os.symlink(outside, os.path.join(root, "rtl"))
        with self.assertRaises(InputError):
            paths.contained(root, "rtl/a.v")
        os.makedirs(os.path.join(root, "ok"))
        self.assertTrue(paths.contained(root, "ok/a.v").endswith(os.path.join("ok", "a.v")))


class TestSources(unittest.TestCase):
    def test_reads_and_writes_the_example(self):
        root = support.tempdir(self)
        p = os.path.join(root, sources.NAME)
        support.write(root, sources.NAME, SOURCES_TOML)
        s = sources.load(p)
        self.assertEqual(s.sources[0].files[0].to, "rtl/cpu/cpu6502.v")
        sources.write(p, s)
        with open(p) as f:
            self.assertEqual(f.read(), SOURCES_TOML)

    def test_missing_file_means_no_history(self):
        self.assertIsNone(sources.load(os.path.join(support.tempdir(self), sources.NAME)))

    def test_one_owner_per_destination(self):
        twice = SOURCES_TOML + SOURCES_TOML.split("\n", 2)[2].replace("cpus/cpu-6502-skibo", "cpus/other")
        with self.assertRaises(InputError) as e:
            sources.from_dict(tomlio.loads(twice))
        self.assertEqual(e.exception.path, "rtl/cpu/cpu6502.v")

    def test_one_owner_across_scopes(self):
        root = support.tempdir(self)
        support.write(root, sources.NAME, SOURCES_TOML)
        support.write(root, "cores/a/" + sources.NAME, SOURCES_TOML)
        with self.assertRaises(InputError):
            sources.load_all(root)

    def test_traversal_is_refused(self):
        with self.assertRaises(InputError):
            sources.from_dict(tomlio.loads(SOURCES_TOML.replace('to = "rtl', 'to = "../rtl')))


class TestAnswers(unittest.TestCase):
    def test_round_trip(self):
        root = support.tempdir(self)
        a = answers.Answers(id="mycore", name="My Core", components=["cpus/cpu-6502-skibo"], kit="kit-1.0.0", sdk="sdk-0.7.3", tools="0.1.0")
        p = os.path.join(root, "answers.toml")
        answers.write(p, a)
        self.assertEqual(answers.load(p), a)

    def test_bad_id_names_the_field(self):
        for bad in ("My", "a", "1x", "x" * 25):
            with self.assertRaises(InputError) as e:
                answers.from_dict({"schema": 1, "id": bad, "name": "n"})
            self.assertEqual(e.exception.field, "id")

    def test_unknown_target(self):
        with self.assertRaises(InputError) as e:
            answers.from_dict({"schema": 1, "id": "abc", "name": "n", "target": "mister"})
        self.assertEqual(e.exception.field, "target")


class TestKitAndStore(unittest.TestCase):
    def test_made_up_kit_is_a_valid_index_and_its_archive_verifies(self):
        store = support.tempdir(self)
        k = support.make_kit(store, "kit-1.0.0", {
            "cpus/cpu-6502-skibo": {"files": {"cpu6502.v": "module cpu6502; endmodule\n"}, "provides": ["cpu:6502"],
                                     "needs": ["clock:enable"], "notice": b"BSD-2-clause\n"}})
        self.assertEqual(kitindex.load(os.path.join(store, "kit-1.0.0.kit-index.json")), k)
        c = k.get("cpus/cpu-6502-skibo")
        self.assertEqual([f.path for f in c.files], ["blocks/cpus/cpu-6502-skibo/cpu6502.v"])
        self.assertEqual(c.licence_files, ["blocks/cpus/cpu-6502-skibo/NOTICE"])
        self.assertTrue(LocalStore(store).fetch(k.archive, k.archive_sha256))
        # the same input gives the same archive bytes
        store2 = support.tempdir(self)
        k2 = support.make_kit(store2, "kit-1.0.0", {"cpus/cpu-6502-skibo": {"files": {"cpu6502.v": "module cpu6502; endmodule\n"},
                                                                          "provides": ["cpu:6502"], "needs": ["clock:enable"],
                                                                          "notice": b"BSD-2-clause\n"}})
        self.assertEqual(k2.archive_sha256, k.archive_sha256)

    def test_store_refuses_a_changed_byte(self):
        store = support.tempdir(self)
        k = support.make_kit(store, "kit-1.0.0", {"io/x": {"files": {"x.v": "x\n"}}})
        with open(os.path.join(store, k.archive), "ab") as f:
            f.write(b"\0")
        with self.assertRaises(StoreError) as e:
            LocalStore(store).fetch(k.archive, k.archive_sha256)
        self.assertEqual(e.exception.artifact, k.archive)


if __name__ == "__main__":
    unittest.main()
