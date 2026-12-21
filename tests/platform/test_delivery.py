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

    def test_s01_stage_map_and_local_key(self):
        self.stage_project()
        def key():
            self.local("--stage-only")
            return json.loads((self.root / "build/demo/inputs.json").read_text())["key"]
        initial = key()
        stage = self.root / "build/demo/stage"
        self.assertEqual((stage / "host/top.v").read_text(), "mapped")
        self.assertEqual((stage / "host/other.v").read_text(), "mapped")
        self.assertEqual((stage / "host/init.mem").read_text(), "data")
        for path in ("app", "sim", "host/top.v", "stage.toml", "trx64.sources.toml"):
            self.assertFalse((stage / "cores/demo" / path).exists())
        (stage / "stale").touch()
        support.write(self.root, "sdk.pin", "new pin")
        support.write(self.root, "cores/demo/trx64.sources.toml", "not read")
        self.assertEqual(key(), initial)
        self.assertFalse((stage / "stale").exists())
        for path in ("cores/common/bus.v", "cores/demo/rtl/z.sv", "tools/build.sh"):
            with (self.root / path).open("a") as f:
                f.write("\n")
            changed = key()
            self.assertNotEqual(initial, changed)
            initial = changed
        for row in ('"host/init.mem"="sdk.pin"', '"../escape"="sdk.pin"', '"host/x"="absent"', '"host/top.v"="sdk.pin"'):
            with self.subTest(row=row):
                p = self.root / "cores/demo/stage.toml"
                old = p.read_text()
                p.write_text(old + row + "\n")
                self.local("--stage-only", expected=1)
                p.write_text(old)
                self.assertEqual((stage / "host/top.v").read_text(), "mapped")

    def test_s03_staged_build(self):
        self.stage_project()
        support.write(self.root, "tools/build_core.sh", "exit 99\n")
        support.write(self.root, "tools/pack_core.sh", 'test -s "$3" && touch packaged\n')
        support.write(self.root, "bin/docker", """#!/bin/bash
set -eu
if [[ $1 == image ]]; then
    [[ $5 == local:test ]] || exit 1
    printf 'sha256:%064d\\n' 0
    exit 0
fi
printf '%s\\n' "$@" >args
mkdir -p build/demo/out
echo bit >build/demo/out/demo.bit
printf 'WNS(ns)\\n-----\\n%s\\n' "$(cat slack)" >build/demo/out/timing.rpt
""")
        (self.root / "bin/docker").chmod(0o755)
        support.write(self.root, "slack", "-0.1")
        self.local(expected=1)
        self.assertFalse((self.root / "packaged").exists())
        self.assertFalse((self.root / "build/demo/out/demo.bit").exists())
        support.write(self.root, "slack", "0.12")
        self.local()
        self.assertTrue((self.root / "packaged").exists())
        args = (self.root / "args").read_text().splitlines()
        for value in ("--pull=never", "sha256:" + "0" * 64, "TRX_RTL=rtl/z.sv rtl/a.v"):
            self.assertIn(value, args)
        for option, path in (("-w", "build/demo/stage/host"), ("-log", "build/demo/out/vivado.log"), ("-source", "tools/large_core.tcl")):
            self.assertEqual(Path(args[args.index(option) + 1]), self.root.resolve() / path)

    def test_s02_cold_app_test_requires_sdk(self):
        self.render()
        support.write(self.root, "tests/test_smoke.py", "import unittest\nclass Smoke(unittest.TestCase):\n    def test_smoke(self): pass\n")
        support.write(self.root, "cores/demo/app/tests/test_demo.cc", "int main() { return 1; }")
        support.write(self.root, "sdk.pin", "sdk_version=1.2.3\nsdk_tarball_sha256=" + "a" * 64 + "\n")
        result = subprocess.run(["bash", "tools/test.sh", "--require-sdk"], cwd=self.root, text=True, capture_output=True,
                                env=dict(os.environ, PYTHON=sys.executable))
        self.assertEqual(result.returncode, 1)
        self.assertIn("missing SDK 1.2.3", result.stderr)
        self.assertIn("trx64mc-cli restore", result.stderr)

    def test_tools_version_from_outside_project(self):
        self.render()
        tools = self.root / "tools"
        cfg = tools / "tools.toml"
        cfg.write_text('[tools]\nversion = "1.2.3"\n')
        before = list(self.root.iterdir())
        for cmd in sorted(tools.iterdir()):
            if cmd.suffix not in (".sh", ".py"):
                continue
            with self.subTest(tool=cmd.name):
                result = subprocess.run(["bash" if cmd.suffix == ".sh" else sys.executable, cmd, "--version"],
                                        env=dict(os.environ, PYTHON=sys.executable), text=True, capture_output=True)
                self.assertEqual(result.returncode, 0, result.stderr)
                self.assertEqual(result.stdout, "TRX64 MultiCore Tools 1.2.3\n")
        self.assertEqual(list(self.root.iterdir()), before)
        cfg.write_text('[tools]\nversion = "invalid"\n')
        result = subprocess.run(["bash", tools / "build.sh", "--version"], env=dict(os.environ, PYTHON=sys.executable),
                                text=True, capture_output=True)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("tools.toml", result.stderr)

    def test_tools_comparison_is_informational(self):
        from trx64mc import delivery, report
        result = report.Report("outdated")
        delivery.check_tools(self.root, result)
        self.assertFalse(result.checks)
        self.render()
        delivery.check_tools(self.root, result)
        self.assertFalse(result.checks[-1]["newer"])
        cfg = self.root / "tools/tools.toml"
        for version, reference, newer in (("1.2.0", "1.10.0", True), ("2.0.0", "1.9.9", False)):
            data = f'[tools]\nversion="{version}"\n'
            cfg.write_text(data)
            delivery.check_tools(self.root, result, reference)
            self.assertEqual(result.checks[-1]["newer"], newer)
            self.assertEqual(result.checks[-1]["status"], report.NOTICE if newer else report.OK)
            self.assertEqual(cfg.read_text(), data)
        cfg.write_text("invalid")
        delivery.check_tools(self.root, result)
        self.assertEqual(result.checks[-1]["status"], report.NOTICE)
        self.assertEqual(result.exit_code(), 0)
