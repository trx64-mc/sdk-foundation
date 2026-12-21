# SPDX-License-Identifier: GPL-3.0-or-later
"""TOML in and out for the project files (framework): read with tomllib, write the subset our schemas use.

dumps() writes: str, int, bool, lists of those, tables (dict) and arrays of tables (list of dict), nested, e.g. [[source]] with its
[[source.file]]. Keys keep their order. Anything else (float, datetime, a list mixing tables and values) is refused: a schema that needs
it extends this writer first.
"""
import json
import os
import re
import tempfile
import tomllib

from .report import InputError

_BARE = re.compile(r"^[A-Za-z0-9_-]+$")


def load(path):
    """The TOML of a file; malformed TOML is invalid input (report.InputError naming the path), not a traceback."""
    with open(path, "rb") as f:
        try:
            return tomllib.load(f)
        except tomllib.TOMLDecodeError as e:
            raise InputError("%s is not valid TOML: %s" % (path, e), path=path)


def loads(text):
    return tomllib.loads(text)


def _key(k):
    return k if _BARE.match(k) else json.dumps(k, ensure_ascii=False)


def _value(v, where):
    if isinstance(v, bool):
        return "true" if v else "false"
    if isinstance(v, int):
        return str(v)
    if isinstance(v, str):
        return json.dumps(v, ensure_ascii=False)
    if isinstance(v, list) and not any(isinstance(x, dict) for x in v):
        return "[" + ", ".join(_value(x, where) for x in v) + "]"
    raise TypeError("tomlio cannot write %s at %s" % (type(v).__name__, where))


def _is_aot(v):
    return isinstance(v, list) and v and all(isinstance(x, dict) for x in v)


def _body(d, prefix, out):
    for k, v in d.items():
        if not isinstance(v, dict) and not _is_aot(v):
            out.append("%s = %s" % (_key(k), _value(v, prefix + [k])))
    for k, v in d.items():
        path = prefix + [_key(k)]
        if isinstance(v, dict):
            out.append("")
            out.append("[%s]" % ".".join(path))
            _body(v, path, out)
        elif _is_aot(v):
            for item in v:
                out.append("")
                out.append("[[%s]]" % ".".join(path))
                _body(item, path, out)


def dumps(data):
    out = []
    _body(data, [], out)
    return "\n".join(out).lstrip("\n") + "\n"


def write(path, data):
    """Write atomically: a temporary file in the same folder, then a rename, so a reader never sees half a file."""
    text = dumps(data)
    d = os.path.dirname(os.path.abspath(path))
    os.makedirs(d, exist_ok=True)
    fd, tmp = tempfile.mkstemp(prefix=".tmp-", dir=d)
    try:
        with os.fdopen(fd, "w", encoding="utf-8") as f:
            f.write(text)
        os.replace(tmp, path)
    except BaseException:
        if os.path.exists(tmp):
            os.unlink(tmp)
        raise
