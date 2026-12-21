# SPDX-License-Identifier: GPL-3.0-or-later
"""Register as a maintainer and publish a release through the Registry (T342.06). Owner: Claude (MultiCore docs/specs/T342-00-coordination.md).

Framework stub: the commands answer "not implemented" until the work package delivers them. The owner replaces the handlers
and may add arguments here; cli.py is not edited."""
from . import command

PACKAGE, OWNER = "06", "Claude"


def register(sub):
    command.add(sub, "register", "register as a maintainer (--dry-run shows every remote write first)", command.not_implemented(PACKAGE, OWNER))
    command.add(sub, "publish", "submit a published release to the Registry", command.not_implemented(PACKAGE, OWNER))
