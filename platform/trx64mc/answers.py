# SPDX-License-Identifier: GPL-3.0-or-later
"""The starter's answers, answers.toml (framework; schema changes: owner T342.01).

Replays project creation only (T342.01 §3); later changes go through the project's own files and T342.04. No credentials, ever.

    schema = 1
    id = "mycore"                  # ^[a-z][a-z0-9_]{1,23}$, as core-example tools/new_core.py and tools/trx64cfg.py
    name = "My Core"
    target = "c64u"                # see TARGETS
    profile = "standard"           # standard | custom
    components = ["cpus/cpu-6502-skibo"]   # kit catalog ids
    app = "standard"               # standard | custom | none
    ci = "none"                    # none | github
    git = true                     # git init of the new tree only: no commit, no remote, no push (the first commit is the developer's, T342.01 §3)
    kit = "kit-1.0.0"              # exact releases; sdk = "" when the project uses no TRX64 SDK
    sdk = "sdk-0.7.3"
    tools = "0.1.0"
"""
import re
from dataclasses import dataclass, field

from . import tomlio
from .report import InputError

SCHEMA = 1
ID = re.compile(r"^[a-z][a-z0-9_]{1,23}$")
# the board a project builds for and its FPGA part (core-example tools/build_core.tcl: xc7a50tfgg484-1). C64U and U64 Elite II are the
# same mainboard.
TARGETS = {"c64u": "xc7a50tfgg484-1"}
PROFILES = ("standard", "custom")
APPS = ("standard", "custom", "none")
CIS = ("none", "github")
COMPONENT = re.compile(r"^[a-z0-9][a-z0-9_-]*/[a-z0-9][a-z0-9_.-]*$")


@dataclass
class Answers:
    id: str
    name: str
    target: str = "c64u"
    profile: str = "standard"
    components: list = field(default_factory=list)
    app: str = "standard"
    ci: str = "none"
    git: bool = True
    kit: str = ""
    sdk: str = ""
    tools: str = ""
    schema: int = SCHEMA


def _one_of(d, k, allowed, default):
    v = d.get(k, default)
    if v not in allowed:
        raise InputError("%s must be one of %s" % (k, ", ".join(allowed)), field=k)
    return v


def from_dict(d):
    if not isinstance(d, dict):
        raise InputError("answers: not a table")
    if d.get("schema") != SCHEMA:
        raise InputError("schema must be %d" % SCHEMA, field="schema")
    cid = d.get("id")
    if not isinstance(cid, str) or not ID.match(cid):
        raise InputError("id must match %s" % ID.pattern, field="id")
    name = d.get("name")
    if not isinstance(name, str) or not name.strip():
        raise InputError("name must be a non-empty string", field="name")
    comps = d.get("components", [])
    if not isinstance(comps, list) or not all(isinstance(c, str) and COMPONENT.match(c) for c in comps):
        raise InputError("components must be a list of catalog ids (group/name)", field="components")
    if len(set(comps)) != len(comps):
        raise InputError("components lists an id twice", field="components")
    git = d.get("git", True)
    if not isinstance(git, bool):
        raise InputError("git must be true or false", field="git")
    vals = {}
    for k in ("kit", "sdk", "tools"):
        v = d.get(k, "")
        if not isinstance(v, str):
            raise InputError("%s must be a release name" % k, field=k)
        vals[k] = v
    return Answers(id=cid, name=name, target=_one_of(d, "target", tuple(TARGETS), "c64u"),
                   profile=_one_of(d, "profile", PROFILES, "standard"), components=list(comps),
                   app=_one_of(d, "app", APPS, "standard"), ci=_one_of(d, "ci", CIS, "none"), git=git, **vals)


def to_dict(a):
    return {"schema": a.schema, "id": a.id, "name": a.name, "target": a.target, "profile": a.profile, "components": list(a.components),
            "app": a.app, "ci": a.ci, "git": a.git, "kit": a.kit, "sdk": a.sdk, "tools": a.tools}


def load(path):
    return from_dict(tomlio.load(path))


def write(path, a):
    from_dict(to_dict(a))
    tomlio.write(path, to_dict(a))
