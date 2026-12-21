# SPDX-License-Identifier: GPL-3.0-or-later
"""Review, apply or abandon updates of what a project took from the platform (T342.04). Owner: Claude (MultiCore docs/specs/T342-00-coordination.md).

Framework stub: the commands answer "not implemented" until the work package delivers them. The owner replaces the handlers
and may add arguments here; cli.py is not edited."""
from . import command

PACKAGE, OWNER = "04", "Claude"


def register(sub):
    command.add(sub, "outdated", "list newer releases of what the project tracks; writes nothing", command.not_implemented(PACKAGE, OWNER))
    command.add(sub, "diff", "show the incoming change of one selection", command.not_implemented(PACKAGE, OWNER))
    command.add(sub, "update", "apply selected updates (needs a clean git tree; never commits)", command.not_implemented(PACKAGE, OWNER))
    command.add(sub, "adopt", "take an existing pin-model repository under source history", command.not_implemented(PACKAGE, OWNER))


def apply_import(root, plan, store):
    """Write an ImportPlan (plans.py): verify every pristine file against the archive from the store, refuse occupied or escaping
    destinations, write the files, then each scope's trx64.sources.toml last. Returns a report.Report. Interface for T342.01 and
    T342.02 (add); owner T342.04."""
    raise NotImplementedError("T342.04")
