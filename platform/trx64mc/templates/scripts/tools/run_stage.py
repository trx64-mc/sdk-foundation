#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Run the same project-owned stage as the CLI, including [commands] overrides."""
import argparse
import os
import sys
import tomllib

parser = argparse.ArgumentParser()
parser.add_argument("stage", choices=("lint", "test", "build", "package"))
stage = parser.parse_args().stage
with open("trx64.toml", "rb") as config:
    commands = tomllib.load(config).get("commands", {})
if not isinstance(commands, dict):
    parser.error("expected a commands table")
argv = commands.get(stage, ["bash", "tools/" + stage + ".sh"])
if not isinstance(argv, list) or not argv or not all(isinstance(s, str) and s and "\0" not in s for s in argv):
    parser.error("expected a nonempty argument list")
os.environ.setdefault("PYTHON", sys.executable)
os.execvp(argv[0], argv)
