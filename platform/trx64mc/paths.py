# SPDX-License-Identifier: GPL-3.0-or-later
"""Paths and hashes (framework). Every write of the CLI goes through contained(): a repository-relative path that stays inside the root,
also through symlinks (T342.02 §3, T342.04 §3: no traversal, no link escaping the root)."""
import hashlib
import os
import re
import stat

from .report import InputError

SHA256 = re.compile(r"^[0-9a-f]{64}$")
COMMIT = re.compile(r"^[0-9a-f]{40}$")


def check_rel(rel, field=None):
    """A repository- or archive-relative path: not empty, no absolute path, no backslash, no '.' or '..' part, no empty part, and no
    part '.git' in any letter case (a write there would change the repository itself, e.g. a hook, and git status would not show it)."""
    if not isinstance(rel, str) or not rel:
        raise InputError("empty path", field=field)
    if rel.startswith("/") or "\\" in rel or re.match(r"^[A-Za-z]:", rel):
        raise InputError("not a relative path: %s" % rel, field=field, path=rel)
    parts = rel.split("/")
    if any(p in ("", ".", "..") for p in parts):
        raise InputError("path leaves its root or has an empty part: %s" % rel, field=field, path=rel)
    if any(p.lower() == ".git" for p in parts):
        raise InputError("path inside a .git folder: %s" % rel, field=field, path=rel)
    return rel


def contained(root, rel, field=None):
    """The absolute path of rel under root; refused when it, or a symlink on its way, leads outside root."""
    check_rel(rel, field)
    real_root = os.path.realpath(root)
    full = os.path.join(real_root, *rel.split("/"))
    # every existing prefix, the path itself included, must resolve inside the root
    cur = real_root
    for p in rel.split("/"):
        cur = os.path.join(cur, p)
        if os.path.lexists(cur):
            r = os.path.realpath(cur)
            if r != real_root and not r.startswith(real_root + os.sep):
                raise InputError("path leads outside the repository through a link: %s" % rel, field=field, path=rel)
    return full


def sha256_bytes(b):
    return hashlib.sha256(b).hexdigest()


def sha256_file(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def git_mode(path):
    """The mode git records for a regular file: 100755 when executable, else 100644."""
    return "100755" if os.stat(path).st_mode & stat.S_IXUSR else "100644"
