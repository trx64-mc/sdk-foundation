# SPDX-License-Identifier: GPL-3.0-or-later
import json
import os
from pathlib import Path
import subprocess
import sys
import unittest

import support
from trx64mc import report


class Delivery(unittest.TestCase):
    def setUp(self):
        self.root = Path(support.tempdir(self))

    def run_json(self, *args, expected=0, env=None):
        rc, out, err = support.run_cli([*args, "--json"], cwd=self.root, env=env)
        self.assertEqual(rc, expected, out + err)
        return json.loads(out), err

    def render(self):
        """The scripts of a project's own that the commands start first (a project of trx64mc-cli 0.2 has them)."""
        for name in ("build", "lint", "test", "package", "check_cor"):
            support.write(self.root, "tools/%s.sh" % name, 'cd "$(dirname "$0")/.."\nexec "${PYTHON:-python3}" .sdk/*/trx64-sdk-*/tools/cor_pack.py check "$1"\n'
                          if name == "check_cor" else "exit 0\n")

    def test_s01_project_scripts(self):
        self.render()
        for stage in ("lint", "test"):
            support.write(self.root, "tools/" + stage + ".sh", "echo project-output\n")
            d, err = self.run_json(stage)
            self.assertIn("project-output", err)
            self.assertEqual(d["data"]["exit_code"], 0)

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

    def stage_project(self):
        self.render()
        for path, text in {
            "trx64.toml": '[vivado]\nimage="local:test"\n',
            "cores/demo/core.toml": 'rtl=["rtl/z.sv","rtl/a.v"]\ndata_files=["rtl/init.mem"]\n',
            "cores/demo/stage.toml": 'schema=1\n[files]\n"host/top.v"="cores/demo/host/top.v"\n"host/other.v"="cores/demo/host/top.v"\n"cores/common/bus.v"="cores/common/bus.v"\n',
            "cores/demo/host/top.v": "mapped",
            "cores/common/bus.v": "shared",
            "cores/demo/rtl/init.mem": "data",
            "cores/demo/rtl/z.sv": "module z; endmodule",
            "cores/demo/rtl/a.v": "module a; endmodule",
            "cores/demo/app/main.cc": "app",
            "cores/demo/sim/bench.v": "bench",
            "sdk.pin": "sdk",
        }.items():
            support.write(self.root, path, text)

    def local(self, *args, expected=0):
        proc = subprocess.run(["bash", "tools/build.sh", *args], cwd=self.root, capture_output=True, text=True,
                              env=dict(os.environ, PYTHON=sys.executable, PATH=str(self.root / "bin") + os.pathsep + os.environ["PATH"],
                                       PYTHONPATH=""))
        self.assertEqual(proc.returncode, expected, proc.stdout + proc.stderr)

    def calls(self, command, *args, **files):
        """What `trx64mc-cli <command>` starts in a project with repo/tools and repo/pipeline."""
        from trx64mc import delivery
        for name, text in {"trx64.toml": '[fork]\ncores = ["one", "two"]\n', "ci/lint.sh": "", "tools/build_local.sh": "", "tools/pack_core.sh": "", **files}.items():
            support.write(self.root, name, text)
        here = os.getcwd()
        os.chdir(self.root)
        try:
            return [c[1:] for c in delivery._commands(command, *(args or (None,)))]
        finally:
            os.chdir(here)

    def test_scripts_of_the_components(self):
        self.assertEqual(self.calls("build"), [["tools/build_local.sh", "one"], ["tools/build_local.sh", "two"]])
        self.assertEqual(self.calls("lint"), [["ci/lint.sh", "tree"]])
        self.assertEqual(self.calls("test")[-2:], [["ci/lint.sh", "core:one"], ["ci/lint.sh", "core:two"]])
        with self.assertRaises(report.InputError):
            self.calls("package")
        self.assertEqual(self.calls("package", **{"build/two_100t/out/two_100t.bit": "x"}), [["tools/pack_core.sh", "two", "--bit", "build/two_100t/out/two_100t.bit"]])
        support.write(self.root, "tools/sdk_pin.py", "print(%r)\n" % str(self.root / "sdk"))
        support.write(self.root, "sdk/tools/cor_pack.py", "")
        pack = str(self.root / "sdk/tools/cor_pack.py")
        self.assertEqual(self.calls("package", "a.cor"), [["-I", pack, "check", "a.cor"]])
        self.assertEqual(self.calls("package", "a_100T.cor"), [["-I", "tools/cor_part.py", pack, "check", "a_100T.cor"]])
        # a project of an older CLI: its own scripts go first
        self.assertEqual(self.calls("build", **{"tools/build.sh": ""}), [["tools/build.sh"]])


if __name__ == "__main__":
    unittest.main()
