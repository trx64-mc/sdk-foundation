# SPDX-License-Identifier: GPL-3.0-or-later
"""Build, lint, test and package a core; optional Vivado automation (T342.05). Owner: Codex (MultiCore docs/specs/T342-00-coordination.md).

Framework stub: the commands answer "not implemented" until the work package delivers them. The owner replaces the handlers
and may add arguments here; cli.py is not edited."""
from . import command

PACKAGE, OWNER = "05", "Codex"


def register(sub):
    command.add(sub, "build", "run the project's own build entry point", command.not_implemented(PACKAGE, OWNER))
    command.add(sub, "lint", "run the project's own lint", command.not_implemented(PACKAGE, OWNER))
    command.add(sub, "test", "run the project's own tests", command.not_implemented(PACKAGE, OWNER))
    command.add(sub, "package", "pack and check the .cor", command.not_implemented(PACKAGE, OWNER))
    command.add(sub, "setup", "set up an optional Vivado host (setup vivado --dry-run)", command.not_implemented(PACKAGE, OWNER))
