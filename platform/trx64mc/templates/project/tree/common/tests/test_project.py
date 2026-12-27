# SPDX-License-Identifier: GPL-3.0-or-later
"""The project's own checks (made by trx64mc-cli init; yours to change). Offline, Python 3.11 or newer, no tool besides Python:

    python3 -m unittest discover -s tests -p 'test_*.py'          (trx64mc-cli test runs it)

Each core of trx64.toml [fork] cores: core.toml names it, its layer2 module, its RTL list, its stage map and its app descriptors agree with
the files that are there. Every file the source history (trx64.sources.toml) names exists.
"""
import os
import re
import tomllib
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def load(rel):
    with open(os.path.join(ROOT, rel), "rb") as f:
        return tomllib.load(f)


def exists(rel):
    return os.path.isfile(os.path.join(ROOT, *rel.split("/")))


class Project(unittest.TestCase):
    def cores(self):
        cores = load("trx64.toml").get("fork", {}).get("cores", [])
        self.assertTrue(cores, "trx64.toml [fork] cores is empty")
        return cores

    def test_core_descriptors(self):
        for cid in self.cores():
            with self.subTest(core=cid):
                core = load("cores/%s/core.toml" % cid)
                self.assertEqual(core.get("id"), cid)
                for rel in core.get("rtl", []):
                    self.assertTrue(exists("cores/%s/%s" % (cid, rel)), "core.toml rtl: cores/%s/%s is missing" % (cid, rel))
                if core.get("icon"):
                    self.assertTrue(exists("cores/%s/%s" % (cid, core["icon"])), "core.toml icon is missing")
                top = "cores/%s/layer2_%s.v" % (cid, cid)
                if exists(top):
                    with open(os.path.join(ROOT, top), encoding="utf-8") as f:
                        n = len(re.findall(r"^module layer2_%s\b" % re.escape(cid), f.read(), re.M))
                    self.assertEqual(n, 1, "%s must declare module layer2_%s once (the build renames it to layer2)" % (top, cid))

    def test_stage_map(self):
        for cid in self.cores():
            rel = "cores/%s/stage.toml" % cid
            if not exists(rel):
                continue
            with self.subTest(core=cid):
                m = load(rel)
                self.assertEqual(m.get("schema"), 1)
                for stage, local in m.get("files", {}).items():
                    for p in (stage, local):
                        self.assertFalse(p.startswith("/") or ".." in p.split("/"), "%s: %s leaves the tree" % (rel, p))
                    self.assertTrue(exists(local), "%s: %s (staged as %s) is missing" % (rel, local, stage))

    def test_app_descriptors(self):
        for cid in self.cores():
            app = "cores/%s/app" % cid
            if not os.path.isdir(os.path.join(ROOT, app)):
                continue
            with self.subTest(core=cid):
                desc, sdk = load(app + "/desc.toml"), load(app + "/sdk.toml")
                self.assertEqual(desc["core"]["name"], load("cores/%s/core.toml" % cid)["name"], "desc.toml [core] name differs from core.toml name")
                for lib in sdk.get("library", []):
                    for src in lib.get("sources", []) + lib.get("headers", []):
                        self.assertTrue(exists("%s/lib/%s" % (app, src)), "sdk.toml names %s/lib/%s" % (app, src))

    def test_source_history(self):
        scopes = ["trx64.sources.toml"] + ["cores/%s/trx64.sources.toml" % c for c in self.cores()]
        for rel in scopes:
            if not exists(rel):
                continue
            for src in load(rel).get("source", []):
                for f in src.get("file", []):
                    self.assertTrue(exists(f["to"]), "%s: %s of %s is missing (removed? `trx64mc-cli detach %s`)" % (rel, f["to"], src["id"], src["id"]))


if __name__ == "__main__":
    unittest.main()
