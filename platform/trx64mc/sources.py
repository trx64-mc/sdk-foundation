# SPDX-License-Identifier: GPL-3.0-or-later
"""Source history of a project, trx64.sources.toml (framework; schema changes: owner T342.04).

One file per scope: the root's trx64.sources.toml (shared kit components) and cores/<id>/trx64.sources.toml (a core's
components). It records, for each imported selection, where the files came from and the sha256 of their PRISTINE upstream bytes, never
of a merged result (T342.04 §3, plan step 5). The build never reads it; a missing file only disables managed updates.

    schema = 1
    [[source]]
    id = "cpus/cpu-6502-skibo"          # a kit component (group/name)
    release = "kit-1.0.0"
    repository = "trx64-mc/sdk-foundation"
    commit = "<40 hex>"
    archive_sha256 = "<64 hex>"
    [[source.file]]
    from = "blocks/cpus/cpu-6502-skibo/cpu6502.v"     # path inside the release archive
    to = "rtl/cpu/cpu6502.v"                           # repository-relative, also in a core's file
    sha256 = "<64 hex, pristine upstream bytes>"
    mode = "100644"                                    # optional: 100644 or 100755

Rules: one owner per destination across all scope files of the project; paths relative, no traversal.
"""
import os
import re
from dataclasses import dataclass, field

from . import tomlio
from .paths import COMMIT, SHA256, check_rel
from .report import InputError

SCHEMA = 1
NAME = "trx64.sources.toml"
ID = re.compile(r"^[a-z0-9][a-z0-9_-]*/[a-z0-9][a-z0-9_.-]*$")
MODES = ("100644", "100755")


@dataclass
class SourceFile:
    from_: str
    to: str
    sha256: str
    mode: str = None


@dataclass
class Source:
    id: str
    release: str
    repository: str
    commit: str
    archive_sha256: str
    files: list = field(default_factory=list)


@dataclass
class Sources:
    sources: list = field(default_factory=list)
    schema: int = SCHEMA


def _req(d, k, where, typ=str):
    v = d.get(k)
    if not isinstance(v, typ) or (typ is str and not v):
        raise InputError("%s: %s missing or not a %s" % (where, k, typ.__name__), field=k)
    return v


def _tables(v, k, where):
    """A list of tables (TOML array of tables); anything else is invalid input."""
    if v is None:
        return []
    if not isinstance(v, list) or not all(isinstance(x, dict) for x in v):
        raise InputError("%s: %s must be an array of tables" % (where, k), field=k)
    return v


def from_dict(d, where=NAME):
    if not isinstance(d, dict):
        raise InputError("%s: not a table" % where)
    if d.get("schema") != SCHEMA:
        raise InputError("%s: schema must be %d" % (where, SCHEMA), field="schema")
    out = Sources()
    seen = {}
    for i, s in enumerate(_tables(d.get("source"), "source", where)):
        w = "%s source[%d]" % (where, i)
        sid = _req(s, "id", w)
        if not ID.match(sid):
            raise InputError("%s: id %r is not group/name" % (w, sid), field="id")
        commit = _req(s, "commit", w)
        if not COMMIT.match(commit):
            raise InputError("%s: commit must be 40 hex digits" % w, field="commit")
        ash = _req(s, "archive_sha256", w)
        if not SHA256.match(ash):
            raise InputError("%s: archive_sha256 must be 64 hex digits" % w, field="archive_sha256")
        src = Source(sid, _req(s, "release", w), _req(s, "repository", w), commit, ash)
        for j, f in enumerate(_tables(s.get("file"), "file", w)):
            wf = "%s file[%d]" % (w, j)
            frm = check_rel(_req(f, "from", wf), "from")
            to = check_rel(_req(f, "to", wf), "to")
            sh = _req(f, "sha256", wf)
            if not SHA256.match(sh):
                raise InputError("%s: sha256 must be 64 hex digits" % wf, field="sha256", path=to)
            mode = f.get("mode")
            if mode is not None and mode not in MODES:
                raise InputError("%s: mode must be one of %s" % (wf, ", ".join(MODES)), field="mode", path=to)
            if to in seen:
                raise InputError("%s: %s already belongs to %s (one owner per destination)" % (wf, to, seen[to]), field="to", path=to)
            seen[to] = sid
            src.files.append(SourceFile(frm, to, sh, mode))
        out.sources.append(src)
    return out


def to_dict(s):
    d = {"schema": s.schema, "source": []}
    for src in s.sources:
        e = {"id": src.id, "release": src.release, "repository": src.repository, "commit": src.commit,
             "archive_sha256": src.archive_sha256, "file": []}
        for f in src.files:
            fe = {"from": f.from_, "to": f.to, "sha256": f.sha256}
            if f.mode:
                fe["mode"] = f.mode
            e["file"].append(fe)
        if not e["file"]:
            del e["file"]
        d["source"].append(e)
    if not d["source"]:
        del d["source"]
    return d


def load(path):
    """The Sources of one file, or None when the file does not exist (no history: managed updates off)."""
    if not os.path.exists(path):
        return None
    return from_dict(tomlio.load(path), where=path)


def write(path, s):
    from_dict(to_dict(s), where=path)          # never write what we would not read back
    tomlio.write(path, to_dict(s))


def scope_files(root):
    """Every scope file of a project: the root's, then each core's (cores/<id>/trx64.sources.toml), sorted."""
    out = []
    p = os.path.join(root, NAME)
    if os.path.exists(p):
        out.append(p)
    cores = os.path.join(root, "cores")
    if os.path.isdir(cores):
        for cid in sorted(os.listdir(cores)):
            p = os.path.join(cores, cid, NAME)
            if os.path.exists(p):
                out.append(p)
    return out


def _twice(root, res, a, b, path):
    """What to say when the scope files a and b both claim path: which one can go without losing history, else the two owners."""
    def claims(p):
        return {f.to: (s.id, s.archive_sha256, f.sha256) for s in res[p].sources for f in s.files}
    ca, cb = claims(a), claims(b)
    rel = {p: os.path.relpath(p, root).replace(os.sep, "/") for p in (a, b)}
    for small, big, cs, cbig in ((b, a, cb, ca), (a, b, ca, cb)):
        if all(cbig.get(k) == v for k, v in cs.items()):
            return ("%s and %s both record %s; every file of the first is in the second with the same history, so the first is not needed: "
                    "git rm %s && git commit, then run this again" % (rel[small], rel[big], path, rel[small]))
    ids = [next(s.id for s in res[p].sources if any(f.to == path for f in s.files)) for p in (a, b)]
    return ("%s is claimed by %s in %s and %s in %s: one file has one owner. Take the [[source]] table that is not right out of its file, commit, "
            "then run this again" % (path, ids[0], rel[a], ids[1], rel[b]))


def load_all(root):
    """{scope file: Sources} for the project; refused when two scopes claim one destination."""
    res, owner = {}, {}
    for p in scope_files(root):
        s = load(p)
        res[p] = s
        for src in s.sources:
            for f in src.files:
                if f.to in owner:
                    raise InputError(_twice(root, res, owner[f.to], p, f.to), field="to", path=f.to)
                owner[f.to] = p
    return res
