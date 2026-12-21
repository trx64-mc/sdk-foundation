# SPDX-License-Identifier: GPL-3.0-or-later
"""The index of an immutable kit release, kit-index.json (framework; schema changes and the producer: owner T342.02).

A kit release is an asset pair of the foundation: the archive (tar.gz, its files under blocks/<group>/<name>/) and this index. The index
names the archive by sha256, so a project can verify any pristine base it needs later (T342.04 plan step 1).

    {"schema": 1, "release": "kit-1.0.0", "repository": "trx64-mc/sdk-foundation", "commit": "<40 hex>",
     "archive": "trx64-kit-1.0.0.tar.gz", "archive_sha256": "<64 hex>",
     "components": [{"id": "cpus/cpu-6502-skibo", "summary": "...", "licence": "...", "licence_files": ["blocks/.../NOTICE"],
                     "provides": ["cpu:6502"], "needs": ["clock:enable"],
                     "files": [{"path": "blocks/cpus/cpu-6502-skibo/cpu6502.v", "sha256": "<64 hex>", "mode": "100644"}],
                     ... further fields of T342.02 §3 (targets, interfaces, clocks, resets, examples) are kept as they come}]}

Every notice is a file like any other: listed once in files with its sha256 and mode, so it can be verified and imported with the code;
licence_files names the subset of files that are notices (the invariant is checked by T342.02). This module checks the shape only. Catalog
rules (missing notice, cycles, duplicate destinations, ambiguity) are T342.02's.
"""
import json
from dataclasses import dataclass, field

from .paths import COMMIT, SHA256, check_rel
from .report import InputError
from .sources import ID as SOURCE_ID, MODES

SCHEMA = 1
NAME = "kit-index.json"


@dataclass
class ComponentFile:
    path: str
    sha256: str
    mode: str = "100644"


@dataclass
class Component:
    id: str
    summary: str
    licence: str
    licence_files: list
    provides: list
    needs: list
    files: list
    extra: dict = field(default_factory=dict)


@dataclass
class KitIndex:
    release: str
    repository: str
    commit: str
    archive: str
    archive_sha256: str
    components: list
    schema: int = SCHEMA

    def get(self, cid):
        for c in self.components:
            if c.id == cid:
                return c
        return None


def _str(d, k, where):
    v = d.get(k)
    if not isinstance(v, str) or not v:
        raise InputError("%s: %s missing" % (where, k), field=k)
    return v


def _list(v, k, where, typ):
    if v is None:
        return []
    if not isinstance(v, list) or not all(isinstance(x, typ) for x in v):
        raise InputError("%s: %s must be a list of %s" % (where, k, "objects" if typ is dict else typ.__name__ + "s"), field=k)
    return v


def _strs(d, k, where):
    v = d.get(k, [])
    if not isinstance(v, list) or not all(isinstance(x, str) for x in v):
        raise InputError("%s: %s must be a list of strings" % (where, k), field=k)
    return list(v)


BASE_KEYS = {"id", "summary", "licence", "licence_files", "provides", "needs", "files"}


def from_dict(d):
    if not isinstance(d, dict):
        raise InputError("kit index: not an object")
    if d.get("schema") != SCHEMA:
        raise InputError("kit index: schema must be %d" % SCHEMA, field="schema")
    commit = _str(d, "commit", "kit index")
    if not COMMIT.match(commit):
        raise InputError("kit index: commit must be 40 hex digits", field="commit")
    ash = _str(d, "archive_sha256", "kit index")
    if not SHA256.match(ash):
        raise InputError("kit index: archive_sha256 must be 64 hex digits", field="archive_sha256")
    comps, ids = [], set()
    for i, c in enumerate(_list(d.get("components"), "components", "kit index", dict)):
        w = "kit index component[%d]" % i
        cid = _str(c, "id", w)
        if not SOURCE_ID.match(cid) or cid.startswith("template:"):
            raise InputError("%s: id %r is not group/name" % (w, cid), field="id")
        if cid in ids:
            raise InputError("%s: id %s twice" % (w, cid), field="id")
        ids.add(cid)
        files = []
        for j, f in enumerate(_list(c.get("files"), "files", w, dict)):
            p = check_rel(_str(f, "path", "%s file[%d]" % (w, j)), "path")
            sh = _str(f, "sha256", "%s file[%d]" % (w, j))
            if not SHA256.match(sh):
                raise InputError("%s: sha256 of %s must be 64 hex digits" % (w, p), field="sha256", path=p)
            mode = f.get("mode", "100644")
            if mode not in MODES:
                raise InputError("%s: mode of %s" % (w, p), field="mode", path=p)
            files.append(ComponentFile(p, sh, mode))
        lic = _strs(c, "licence_files", w)
        for p in lic:
            check_rel(p, "licence_files")
        comps.append(Component(cid, c.get("summary", ""), _str(c, "licence", w), lic, _strs(c, "provides", w), _strs(c, "needs", w),
                               files, {k: v for k, v in c.items() if k not in BASE_KEYS}))
    return KitIndex(_str(d, "release", "kit index"), _str(d, "repository", "kit index"), commit, _str(d, "archive", "kit index"),
                    ash, comps)


def to_dict(k):
    return {"schema": k.schema, "release": k.release, "repository": k.repository, "commit": k.commit, "archive": k.archive,
            "archive_sha256": k.archive_sha256,
            "components": [dict({"id": c.id, "summary": c.summary, "licence": c.licence, "licence_files": c.licence_files,
                                 "provides": c.provides, "needs": c.needs,
                                 "files": [{"path": f.path, "sha256": f.sha256, "mode": f.mode} for f in c.files]}, **c.extra)
                           for c in k.components]}


def load(path):
    """The index of a file; malformed JSON is invalid input (report.InputError naming the path), not a traceback."""
    with open(path, encoding="utf-8") as f:
        try:
            d = json.load(f)
        except json.JSONDecodeError as e:
            raise InputError("%s is not valid JSON: %s" % (path, e), path=path)
    return from_dict(d)


def dumps(k):
    return json.dumps(to_dict(k), indent=2, sort_keys=True) + "\n"
