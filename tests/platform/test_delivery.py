# SPDX-License-Identifier: GPL-3.0-or-later
import json
from pathlib import Path
import subprocess
import sys
import unittest

import support


class Delivery(unittest.TestCase):
    def setUp(self):
        self.root = Path(support.tempdir(self))

    def run_json(self, *args, expected=0, env=None):
        rc, out, err = support.run_cli([*args, "--json"], cwd=self.root, env=env)
        self.assertEqual(rc, expected, out + err)
        return json.loads(out), err

    def test_s01_custom_commands(self):
        support.write(self.root, "trx64.toml", '[commands]\nbuild=["sh","own.sh"]\n')
        support.write(self.root, "own.sh", "echo project-output\n")
        d, err = self.run_json("build")
        self.assertIn("project-output", err)
        runner = Path(support.PLATFORM) / "trx64mc/templates/scripts/tools/run_stage.py"
        self.assertEqual(subprocess.check_output([sys.executable, runner, "build"], cwd=self.root), b"project-output\n")
        self.assertEqual(d["data"]["exit_code"], 0)

    def test_s02_templates(self):
        templates = Path(support.PLATFORM) / "trx64mc/templates/scripts/tools"
        for script in templates.glob("*.sh"):
            support.write(self.root, "tools/" + script.name, script.read_text().replace("@CORE_ID@", "demo"))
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
        args = ["package", "--check", "test.cor", "--checker", str(tools / "cor_pack.py")]
        support.write(self.root, "test.cor", data)
        self.run_json(*args)
        support.write(self.root, "test.cor", data[:-1])
        self.run_json(*args, expected=1)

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
