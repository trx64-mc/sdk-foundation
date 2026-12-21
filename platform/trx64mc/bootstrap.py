# SPDX-License-Identifier: GPL-3.0-or-later
"""Create an independent core (T342.01). Owner: Claude (MultiCore docs/specs/T342-00-coordination.md).

Framework stub: the commands answer "not implemented" until the work package delivers them. The owner replaces the handlers
and may add arguments here; cli.py is not edited."""
from . import command

PACKAGE, OWNER = "01", "Claude"


def register(sub):
    command.add(sub, "init", "create a project from the answers (interactive or --answers FILE --non-interactive)", command.not_implemented(PACKAGE, OWNER))
    command.add(sub, "doctor", "check tools, caches, unresolved requirements and paths; provisions nothing", command.not_implemented(PACKAGE, OWNER))
