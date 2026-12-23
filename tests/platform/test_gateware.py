# SPDX-License-Identifier: GPL-3.0-or-later
import hashlib
import json
import tarfile
import tomllib
from pathlib import Path
import subprocess
import shutil
import unittest

import support
from trx64mc import gateware, kit_release, kitindex, sources
from trx64mc.report import InputError

CPU = "cpus/cpu-6502-skibo"


class Gateware(unittest.TestCase):
    def setUp(self):
        self.root = Path(support.tempdir(self))
        self.index = support.make_kit(self.root, "kit-1.0.0", {
            CPU: dict(files={"cpu.v": "module cpu; endmodule"}, needs=["clock:enable"],
                      provides=["cpu:6502"], notice=b"BSD"),
            "clk/a": dict(files={"a.v": "a"}, provides=["clock:enable"]),
            "clk/b": dict(files={"b.v": "b"}, provides=["clock:enable"])})
        self.path = "kit-1.0.0.kit-index.json"

    def cli(self, *args, code=0):
        rc, out, err = support.run_cli([*args, "--json"], cwd=self.root)
        self.assertEqual(rc, code, err + out)
        return json.loads(out)

    def test_s01_catalog(self):
        self.assertEqual(self.cli("list", "--index", self.path, "--provides", "cpu:6502")["checks"][0]["id"], CPU)
        c = self.cli("show", CPU, "--index", self.path)["data"]
        self.assertEqual(c["needs"], ["clock:enable"])
        self.assertIn(c["licence_files"][0], [f["path"] for f in c["files"]])
        out = self.root / "release"
        k = kit_release.produce(support.ROOT, "kit-0.1.0", out)
        newer = kit_release.produce(support.ROOT, "kit-0.2.0", out)
        for release in (k, newer):
            index = out / (release.release + "." + kitindex.NAME)
            self.assertEqual(kitindex.load(index), release)
            self.assertTrue((out / release.archive).is_file())
        self.assertFalse((out / kitindex.NAME).exists())
        # Every declared variant must be recoverable by 04 using its original ID, path and hash.
        blocks = Path(support.ROOT) / "blocks"
        with tarfile.open(out / k.archive) as tar:
            for manifest in blocks.glob("*/*/block.toml"):
                variants = tomllib.loads(manifest.read_text(encoding="utf-8")).get("variant", [])
                if not variants:
                    continue
                cid = manifest.parent.relative_to(blocks).as_posix()
                component = k.get(cid)
                self.assertEqual(component.extra["variant"], variants)
                files = {f.path: f.sha256 for f in component.files}
                for variant in variants:
                    name = "blocks/" + cid + "/" + variant["file"]
                    data = (manifest.parent / variant["file"]).read_bytes()
                    self.assertEqual(files[name], hashlib.sha256(data).hexdigest())
                    self.assertEqual(tar.extractfile(name).read(), data)
        self.assertIn("BSD", k.get(CPU).licence)
        gateware.resolve(k, [CPU], {"clock:enable": "local"})

    def test_s02_plan(self):
        r = self.cli("add", CPU, "--path", "rtl/cpu", "--bind", "clock:enable=local",
                     "--index", self.path, "--dry-run")
        self.assertEqual(set(r["data"]["paths"]), {"rtl/cpu/cpu.v", "rtl/cpu/NOTICE"})
        self.assertFalse((self.root / "rtl").exists())

    def seed(self):
        c = self.index.get(CPU)
        f = next(f for f in c.files if f.path.endswith("cpu.v"))
        dest = "rtl/cpu.v"
        support.write(self.root, dest, "module cpu; endmodule")
        s = sources.Source(CPU, self.index.release, self.index.repository, self.index.commit,
                           self.index.archive_sha256, [sources.SourceFile(f.path, dest, f.sha256)])
        sources.write(self.root / sources.NAME, sources.Sources([s]))
        return self.root / dest

    def test_s03_detach(self):
        p = self.seed()
        p.write_text("module edited; endmodule")
        self.cli("detach", CPU)
        self.assertFalse(sources.load(self.root / sources.NAME).sources)
        self.assertIn("edited", p.read_text())
        if shutil.which("iverilog"):
            subprocess.run(["iverilog", "-tnull", str(p)], check=True)

    def test_s04_removal(self):
        p = self.seed()
        args = ["remove", CPU, "--index", self.path, "--confirm-unreferenced"]
        p.write_text("edit")
        self.cli(*args, code=1)
        self.assertEqual(p.read_text(), "edit")
        p.write_text("module cpu; endmodule")
        self.cli(*args)
        self.assertFalse(p.exists())

    def test_s04_shared(self):
        p = self.seed()
        self.index.get("clk/a").needs = ["cpu:6502"]
        (self.root / self.path).write_text(kitindex.dumps(self.index))
        dep = sources.Source("clk/a", self.index.release, self.index.repository, self.index.commit,
                             self.index.archive_sha256)
        sources.write(self.root / "cores/a" / sources.NAME, sources.Sources([dep]))
        self.cli("remove", CPU, "--index", self.path, "--confirm-unreferenced", code=1)
        self.assertTrue(p.exists())

    def tracked(self, *ids):
        ix = self.index
        srcs = [sources.Source(i, ix.release, ix.repository, ix.commit, ix.archive_sha256) for i in ids]
        sources.write(self.root / sources.NAME, sources.Sources(srcs))

    def test_s04_replacement_provider(self):
        # T322 D5: removing one SD block while the other is held is no loss for the block that needs the capability
        self.seed()
        self.tracked(CPU, "clk/a")
        self.cli("remove", "clk/a", "--index", self.path, "--confirm-unreferenced", code=1)
        self.tracked(CPU, "clk/a", "clk/b")
        self.cli("remove", "clk/a", "--index", self.path, "--confirm-unreferenced")

    def test_s05_add_keeps_held_dependency(self):
        # T322 D5: adding the other SD block does not import again what the project holds already
        self.tracked("clk/a")
        c = self.index.get("clk/b"); c.needs = ["clock:enable"]          # clk/b needs what clk/a provides, which the project holds
        (self.root / self.path).write_text(kitindex.dumps(self.index))
        r = self.cli("add", "clk/b", "--index", self.path, "--dry-run", "--bind", "clock:enable=clk/a")
        self.assertNotIn("blocks/clk/a/a.v", r["data"]["paths"])
        self.assertTrue(any("already in this project" in n for n in r["data"]["notes"]))

    def test_s05_providers(self):
        self.assertEqual(len(gateware.resolve(self.index, [CPU]).ambiguities), 1)
        plan = gateware.resolve(self.index, [CPU], {"clock:enable": "clk/a"})
        self.assertEqual([(c.id, c.requested) for c in plan.components], [("clk/a", False), (CPU, True)])
        self.assertEqual(len(gateware.resolve(self.index, [CPU], {"clock:enable": "local"}).components), 1)

    def test_s05_default_provider(self):
        # T322 D5: a block that names itself the default for a capability gets chosen when the core says nothing; an explicit choice still wins
        a = self.index.get("clk/a")
        a.extra["default_for"] = ["clock:enable"]
        plan = gateware.resolve(self.index, [CPU])
        self.assertEqual(plan.ambiguities, [])
        self.assertEqual([c.id for c in plan.components], ["clk/a", CPU])
        plan = gateware.resolve(self.index, [CPU], {"clock:enable": "clk/b"})
        self.assertEqual([c.id for c in plan.components], ["clk/b", CPU])
        plan = gateware.resolve(self.index, [CPU, "clk/b"])
        self.assertEqual([c.id for c in plan.components], ["clk/b", CPU])
        self.index.get("clk/b").extra["default_for"] = ["clock:enable"]     # two defaults: no default
        self.assertEqual(len(gateware.resolve(self.index, [CPU]).ambiguities), 1)

    def test_s05_sd_block_choice_in_the_real_kit(self):
        # T322 D5: this checkout's kit: large-core-host alone gets sd-fast; the other block by a binding or by asking for it; both interchangeable by capability
        k = kit_release.produce(support.ROOT, "kit-0.3.0", self.root / "release")
        ids = lambda p: [c.id for c in p.components if c.id.startswith("host-platform/sd-")]
        provided = {p for c in k.components for p in c.provides} | {"block:" + c.id.split("/")[1] for c in k.components}
        need = {n: "local" for c in k.components for n in c.needs if n not in provided}      # what no block gives: the core's own wiring
        plan = gateware.resolve(k, ["host-platform/large-core-host"], need)
        self.assertEqual([a for a in plan.ambiguities if a["need"] == "sd-card:spi-port"], [])
        self.assertEqual(ids(plan), ["host-platform/sd-fast"])
        plan = gateware.resolve(k, ["host-platform/large-core-host"], {**need, "sd-card:spi-port": "host-platform/sd-slow"})
        self.assertEqual(ids(plan), ["host-platform/sd-slow"])
        plan = gateware.resolve(k, ["host-platform/large-core-host", "host-platform/sd-slow"], need)
        self.assertEqual(ids(plan), ["host-platform/sd-slow"])
        for cid in ("host-platform/sd-fast", "host-platform/sd-slow"):
            self.assertIn("sd-card:spi-port", k.get(cid).provides)

    def test_s06_invalid(self):
        c = self.index.get(CPU)
        c.files.append(c.files[0])
        with self.assertRaisesRegex(InputError, "duplicate"):
            gateware.resolve(self.index, [CPU])
        c.files.pop()
        self.index.get("clk/a").needs = ["cpu:6502"]
        with self.assertRaisesRegex(InputError, "cycle"):
            gateware.resolve(self.index, [CPU], {"clock:enable": "clk/a"})
        c.licence_files.append("missing")
        with self.assertRaisesRegex(InputError, "missing notice"):
            gateware.resolve(self.index, [CPU])
