# SPDX-License-Identifier: GPL-3.0-or-later
"""The App SDK: restore the pinned SDK, check its hardware requirements (T342.03). Owner: Codex (MultiCore docs/specs/T342-00-coordination.md).

Framework stub: the commands answer "not implemented" until the work package delivers them. The owner replaces the handlers
and may add arguments here; cli.py is not edited."""
from . import command

PACKAGE, OWNER = "03", "Codex"


def register(sub):
    command.add(sub, "restore", "restore the SDK of sdk.pin into the cache (--offline, --archive PATH)", command.not_implemented(PACKAGE, OWNER))


def requirements(release):
    """The versioned service requirements published with an SDK release (T342.03 §3), as a list of dicts {id, major, min_minor}.
    Interface for T342.04's update plan; owner T342.03."""
    raise NotImplementedError("T342.03")


def check(required, provided):
    """The gaps between requirements and the project's providers: a list of dicts {id, need, have}. Empty = compatible. Owner T342.03."""
    raise NotImplementedError("T342.03")
