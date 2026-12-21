# SPDX-License-Identifier: GPL-3.0-or-later
import json
import os
from pathlib import Path
import subprocess
import sys
import unittest

import support
from trx64mc.delivery import TEMPLATES


class Delivery(unittest.TestCase):
    def setUp(self):
        self.root = Path(support.tempdir(self))

    def run_json(self, *args, expected=0, env=None):
        rc, out, err = support.run_cli([*args, "--json"], cwd=self.root, env=env)
        self.assertEqual(rc, expected, out + err)
        return json.loads(out), err

    def render(self):
        for group, dest in TEMPLATES.items():
            src = Path(support.PLATFORM) / "trx64mc/templates" / group
            for file in src.rglob("*"):
                if file.is_file():
                    rel = dest + file.relative_to(src).as_posix()
                    support.write(self.root, rel, file.read_text().replace("@CORE_ID@", "demo"))

    def test_s01_project_scripts(self):
        self.render()
        ci = (self.root / ".github/workflows/checks.yml").read_text()
        self.assertIn("branches: [main]", ci)
        self.assertEqual(ci.count("paths-ignore: ['**.md']"), 2)
        self.assertIn("timeout-minutes:", ci)
        for stage in ("lint", "test"):
            self.assertIn("bash tools/" + stage + ".sh", ci)
            support.write(self.root, "tools/" + stage + ".sh", "echo project-output\n")
            d, err = self.run_json(stage)
            self.assertIn("project-output", err)
            self.assertEqual(d["data"]["exit_code"], 0)

    def test_s02_templates(self):
        self.render()
        support.write(self.root, "trx64.toml", '[vivado]\nhost="none"\n')
        support.write(self.root, "tests/test_smoke.py", "import unittest\nclass Smoke(unittest.TestCase):\n    def test_smoke(self): self.assertTrue(True)\n")
        support.write(self.root, "tools/build_local.sh", 'test "$1" = demo\n')
        for stage in ("lint", "test", "build"):
            self.run_json(stage)
        support.write(self.root, "tools/broken.sh", "if then fi")
        self.run_json("lint", expected=1)

    def test_s03_stage_failure(self):
        for stage in ("lint", "test", "package"):
            support.write(self.root, "tools/" + stage + ".sh", "exit 7\n")
            d, _ = self.run_json(stage, expected=1)
            self.assertEqual(d["data"]["exit_code"], 7)

    def test_s04_check(self):
        tools = Path(support.ROOT) / "tools"
        data = subprocess.check_output([sys.executable, "-c",
                                        "import sys,test_cor_pack as t; sys.stdout.buffer.write(t.make_large())"], cwd=tools)
        self.render()
        args = ["package", "--check", "test.cor"]
        digest = "a" * 64
        support.write(self.root, "sdk.pin", f"sdk_version=1.0.0\nsdk_tarball_sha256={digest}\n")
        sdk = self.root / ".sdk" / digest / "trx64-sdk-1.0.0"
        sdk.mkdir(parents=True)
        (sdk / "tools").symlink_to(tools, target_is_directory=True)
        support.write(self.root, "test.cor", data)
        self.run_json(*args)
        support.write(self.root, "test.cor", data[:-1])
        self.run_json(*args, expected=1)

    def test_s04_local_pipeline(self):
        self.render()
        support.write(self.root, "trx64.toml", '[vivado]\nimage="fixture"\n')
        support.write(self.root, "cores/demo/core.toml", 'name="Demo"\nversion="1.0.0"\n')
        for f in ("sdk.toml", "desc.toml"):
            support.write(self.root, "cores/demo/app/" + f, "")
        digest = "b" * 64
        support.write(self.root, "sdk.pin", f"sdk_version=1.0.0\nsdk_tarball_sha256={digest}\n")
        base = f".sdk/{digest}/trx64-sdk-1.0.0/"
        support.write(self.root, base + "VERSION", "sdk 1.0.0\n")
        support.write(self.root, base + "tools/descrec.py", "import pathlib,sys; pathlib.Path(sys.argv[3]).write_bytes(b'desc')")
        support.write(self.root, base + "tools/app_build.py", """import pathlib, sys
out = pathlib.Path(sys.argv[sys.argv.index('--out') + 1])
for name in ['app.bin', 'app.elf']:
    (out / name).write_bytes(b'app')
""")
        support.write(self.root, base + "tools/cor_pack.py", """import pathlib, sys
if sys.argv[1] == 'pack-large':
    assert pathlib.Path(sys.argv[sys.argv.index('--bit')+1]).read_bytes() == b'bit'
    pathlib.Path(sys.argv[3]).write_bytes(b'cor')
else:
    assert sys.argv[1] == 'check' and pathlib.Path(sys.argv[2]).read_bytes() == b'cor'
""")
        support.write(self.root, "bin/riscv32-unknown-elf-g++", "#!/bin/sh\nexit 1", 0o755)
        support.write(self.root, "tools/build_core.sh", "exit 1")
        support.write(self.root, "bin/docker", """#!/bin/sh
set -eu
mkdir -p build/demo/out
printf bit >build/demo/out/demo.bit
printf 'WNS(ns)\\n-----\\n%s\\n' "$WNS" >build/demo/out/timing.rpt
""", 0o755)
        env = dict(PATH=str(self.root / "bin") + os.pathsep + os.environ["PATH"], WNS="-0.1")
        support.write(self.root, "build/demo/demo.cor", "old")
        self.run_json("build", env=env, expected=1)
        self.assertFalse((self.root / "build/demo/out/demo.bit").exists())
        self.run_json("package", env=env, expected=1)
        self.assertFalse((self.root / "build/demo/demo.cor").exists())
        env["WNS"] = "0.024"
        self.run_json("build", env=env)
        self.run_json("package", env=env)
        self.assertEqual((self.root / "build/demo/demo.cor").read_bytes(), b"cor")

    def test_s05_preview(self):
        support.write(self.root, "trx64.toml", '[vivado]\nhost="ephemeral"\n[ephemeral]\ncap_minutes=90\n')
        before = (self.root / "trx64.toml").read_bytes()
        for host in ("none", "local", "ephemeral"):
            d, err = self.run_json("setup", "vivado", "--host", host, "--dry-run",
                                   env={"HCLOUD_TOKEN": "dummy-token", "EPH_APP_KEY": "dummy-key"})
            self.assertEqual(d["data"]["host"], host)
            self.assertNotIn("dummy-", str(d) + err)
        self.assertEqual(d["data"]["cap_minutes"], 90)
        self.run_json("setup", "vivado", expected=1)
        self.assertEqual(before, (self.root / "trx64.toml").read_bytes())
        self.assertEqual(len(list(self.root.iterdir())), 1)
