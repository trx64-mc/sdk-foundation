#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""The gateware a core builds from is in this repository: every file cores/<id>/stage.toml names is tracked, and so is every file the source history
(trx64.sources.toml, cores/<id>/trx64.sources.toml) records. A changed file is fine: the history holds the original's hash, not a rule."""
import glob
import os
import re
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import trx64cfg  # noqa: E402

os.chdir(ROOT)
tracked = set(subprocess.check_output(["git", "ls-files", "-z"]).decode().split("\0"))
bad, n = [], 0
for cid in trx64cfg.load(strict=True)[0]["fork"]["cores"]:
    for stage, f in trx64cfg.toml_load("cores/%s/stage.toml" % cid)["files"].items():
        n += 1
        if f not in tracked:
            bad.append("cores/%s/stage.toml: %s <- %s is not in git" % (cid, stage, f))
for p in ["trx64.sources.toml"] + glob.glob("cores/*/trx64.sources.toml"):
    if os.path.exists(p):
        for f in re.findall(r'^to = "([^"]+)"', open(p, encoding="utf-8").read(), re.M):
            n += 1
            if f not in tracked:
                bad.append("%s: %s is not in git" % (p, f))
print("\n".join(bad) or "test_sources: green, %d files" % n)
sys.exit(1 if bad or not n else 0)
