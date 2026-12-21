# SPDX-License-Identifier: GPL-3.0-or-later
"""The gateware kit: find, import, detach and remove components (T342.02). Owner: Codex (MultiCore docs/specs/T342-00-coordination.md).

Framework stub: the commands answer "not implemented" until the work package delivers them. The owner replaces the handlers
and may add arguments here; cli.py is not edited."""
from . import command

PACKAGE, OWNER = "02", "Codex"


def register(sub):
    command.add(sub, "list", "list kit components, by what they provide", command.not_implemented(PACKAGE, OWNER))
    command.add(sub, "show", "show one component: interface, licence, files", command.not_implemented(PACKAGE, OWNER))
    command.add(sub, "add", "import a component as editable sources", command.not_implemented(PACKAGE, OWNER))
    command.add(sub, "detach", "stop update tracking of a component, keep its files", command.not_implemented(PACKAGE, OWNER))
    command.add(sub, "remove", "remove an imported component (preview with --dry-run)", command.not_implemented(PACKAGE, OWNER))


def resolve(index, ids, bindings=None, scope=""):
    """An ImportPlan (plans.py) for the requested component ids of a kit index, with every transitive addition marked requested=False,
    ambiguities listed (never guessed) and the destinations each file gets. Interface for T342.01 and T342.04; owner T342.02."""
    raise NotImplementedError("T342.02")
