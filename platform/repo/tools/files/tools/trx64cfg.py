#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""The reader of trx64.toml, the one file that holds every per-fork value (T279.1 P-2).

    python3 tools/trx64cfg.py get <section.key>        print one value (a list: one item per line; a bool: true/false)
    python3 tools/trx64cfg.py json                     print the whole configuration, defaults filled in, as JSON
    python3 tools/trx64cfg.py targets [<id>]           print the bitstreams of trx64.toml's cores (or of one core), one per line: <id>, <id>_100t
    python3 tools/trx64cfg.py part-of FILE.bit         print t50 or t100, the part a bitstream is for (its IDCODE); empty when it writes neither
    python3 tools/trx64cfg.py same-app A.cor B.cor     exit 1 when the 50T and the 100T .cor of a core differ in id, name, version or app, or are not for these parts
    python3 tools/trx64cfg.py check                    exit 1 when trx64.toml holds an unknown key or a value of the wrong type

Every key has a default here, so upstream never has to change trx64.toml (a fork path) to add a key: a fork that has
not written a key gets the default. TRX64_TOML names another file (tests).
Also imported by the other tools: load(), core(<id>), toml_load(<path>), template_hash(<id>), template_unchanged(<id>).
"""
import hashlib
import json
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

DEFAULTS = {
    "fork": {
        "name": "",                       # shown in release texts; empty = the repository's name
        "cores": ["example"],             # the cores the pipeline builds: cores/<id>/core.toml each
    },
    "releases": {
        "repository": "",                 # empty = this repository (D9); else owner/name of a builds repository
        "tag_prefix": "",                 # every release tag of this fork starts with it
        "keep_prereleases": 10,           # pre-releases kept per core; older ones are deleted by the cleanup job
        "publish_refs": ["main"],         # branches whose pushes publish a pre-release (v* tags always do)
    },
    "vivado": {
        "host": "none",                   # none | local | ephemeral (D8) | builder (D17: the maintainer's builder, by its row of this repository)
        "runner_label": "trx64-vivado",   # local: the one label of the self-hosted runner
        "image": "vivado-env:2024.1",     # local and ephemeral: the image that holds Vivado
        "approvers": [],                  # GitHub numeric user ids whose own pushes start Vivado without the approval
        "timeout_minutes": 180,
    },
    "ephemeral": {
        "types": ["ccx23", "ccx33"],
        "locations": ["nbg1", "fsn1"],
        "cap_minutes": 360,
        "snapshot_selector": "purpose=gh-ephemeral,role=vivado",
    },
    "sdk": {
        "release": "",                    # empty = sdk.pin; else an SDK release that overrides the pin (testing a newer SDK)
    },
    "registry": {
        "publish": False,                 # T239.4.5: on after `trx64mc-cli setup-publish` (docs/upstream/registry.md)
        "repository": "trx64-mc/registry",
        "maintainer": "",                 # GitHub login of the maintainer
        "state": "experimental",          # maintained | experimental | orphaned (T239.4 D14)
        "listed": "stable",               # hidden | test | stable: whether the board lists the core's entry (T239.4.6)
    },
}


# The FPGA parts of the board (MultiCore T53). core.toml `parts` names those a core is built for, ["t50"] when it has no such line. A bitstream is named by its
# target: <id> for the XC7A50T, <id>_100t for the XC7A100T (the entry <target>-<key>, the folder build/<target>, the lane bits:<target>). In a release the .cor
# files are <id>.cor and <id>_100T.cor; on the card a core is always <id>.cor.
PARTS = {
    "t50": {"part": "xc7a50tfgg484-1", "idcode": 0x0362C093, "type": 2, "suffix": "", "file": ""},
    "t100": {"part": "xc7a100tfgg484-1", "idcode": 0x03631093, "type": 3, "suffix": "_100t", "file": "_100T"},
}


# Repositories that moved: trx64.toml is a seed (ci/upstream.toml), written once and never changed by upstream, so a fork and the example
# itself may still name the old place. load() reads such a name as the new one (MultiCore T239.4 D19: the registry moved into trx64-mc).
MOVED = {"Jondalar/TRX64U-MC-CoreRegistry": "trx64-mc/registry"}


# --- a TOML reader: tomllib where Python has it (3.11), else the subset the repository's files use
def _value(s, where):
    s = s.strip()
    if s.startswith('"'):
        m = re.match(r'"((?:[^"\\]|\\.)*)"\s*$', s)
        if not m:
            raise ValueError("%s: bad string %s" % (where, s))
        return bytes(m.group(1), "utf-8").decode("unicode_escape")
    if s in ("true", "false"):
        return s == "true"
    if s.startswith("["):
        inner = s[1:-1].strip() if s.endswith("]") else None
        if inner is None:
            raise ValueError("%s: an array must end on its line: %s" % (where, s))
        items, cur, q = [], "", False
        for ch in inner:
            if ch == '"':
                q = not q
            if ch == "," and not q:
                if cur.strip():
                    items.append(_value(cur, where))
                cur = ""
            else:
                cur += ch
        if cur.strip():
            items.append(_value(cur, where))
        return items
    if re.match(r"^[+-]?(0x[0-9a-fA-F_]+|[0-9_]+)$", s):
        return int(s.replace("_", ""), 0)
    raise ValueError("%s: unsupported value %s" % (where, s))


def _strip_comment(line):
    out, q = "", False
    for ch in line:
        if ch == '"':
            q = not q
        if ch == "#" and not q:
            break
        out += ch
    return out


def toml_loads(text, name="toml"):
    try:
        import tomllib
        return tomllib.loads(text)
    except ImportError:
        pass
    data = {}
    cur = data
    lines = text.splitlines()
    n = 0
    while n < len(lines):
        raw = lines[n]
        n += 1
        line = _strip_comment(raw).strip()
        if not line:
            continue
        where = "%s:%d" % (name, n)
        # a multi-line array: the lines up to the one that closes it
        if re.match(r"^[A-Za-z0-9_-]+\s*=\s*\[", line) and line.count("[") > line.count("]"):
            while n < len(lines) and line.count("[") > line.count("]"):
                line += " " + _strip_comment(lines[n]).strip()
                n += 1
            line = re.sub(r",\s*\]$", "]", line)
        m = re.match(r"^\[([A-Za-z0-9_.-]+)\]$", line)
        if m:
            cur = data
            for part in m.group(1).split("."):
                cur = cur.setdefault(part, {})
            continue
        m = re.match(r'^([A-Za-z0-9_-]+|"[^"\\]*")\s*=\s*(.+)$', line)
        if not m:
            raise ValueError("%s: not a key = value line: %s" % (where, raw))
        cur[m.group(1).strip('"')] = _value(m.group(2), where)
    return data


def toml_load(path):
    with open(path, encoding="utf-8") as f:
        return toml_loads(f.read(), os.path.relpath(path, ROOT))


def path():
    return os.environ.get("TRX64_TOML") or os.path.join(ROOT, "trx64.toml")


def load(strict=False):
    have = toml_load(path()) if os.path.exists(path()) else {}
    out, errs = {}, []
    for sec, keys in DEFAULTS.items():
        got = have.get(sec, {})
        if not isinstance(got, dict):
            errs.append("[%s] is not a table" % sec)
            got = {}
        out[sec] = {}
        for k, d in keys.items():
            v = got.get(k, d)
            if type(v) is not type(d) or (isinstance(d, list) and d and not all(type(x) is type(d[0]) for x in v)):
                errs.append("%s.%s: %r is not of the type of its default %r" % (sec, k, v, d))
                v = d
            out[sec][k] = v
        for k in got:
            if k not in keys:
                errs.append("%s.%s: unknown key" % (sec, k))
    for sec in have:
        if sec not in DEFAULTS:
            errs.append("[%s]: unknown section" % sec)
    out["registry"]["repository"] = MOVED.get(out["registry"]["repository"], out["registry"]["repository"])
    if out["vivado"]["host"] not in ("none", "local", "ephemeral", "builder"):
        errs.append("vivado.host: %r is none of none, local, ephemeral, builder" % out["vivado"]["host"])
    if out["registry"]["state"] not in ("maintained", "experimental", "orphaned"):
        errs.append("registry.state: %r is none of maintained, experimental, orphaned" % out["registry"]["state"])
    if out["registry"]["listed"] not in ("hidden", "test", "stable"):
        errs.append("registry.listed: %r is none of hidden, test, stable" % out["registry"]["listed"])
    for c in out["fork"]["cores"]:
        if not re.match(r"^[a-z][a-z0-9_]{1,23}$", c):
            errs.append("fork.cores: %r is no core id (a-z, 0-9, _, 2-24 characters, a letter first)" % c)
        elif c.endswith(PARTS["t100"]["suffix"]):
            errs.append("fork.cores: %r ends like the 100T bitstream of another core (%s)" % (c, PARTS["t100"]["suffix"]))
    if strict and errs:
        raise SystemExit("trx64.toml: " + "; ".join(errs))
    return out, errs


def core(cid):
    """cores/<id>/core.toml, checked for the keys the build and the pack read."""
    p = os.path.join(ROOT, "cores", cid, "core.toml")
    if not os.path.exists(p):
        raise SystemExit("no %s" % os.path.relpath(p, ROOT))
    c = toml_load(p)
    for k in ("id", "name", "version"):
        if k not in c:
            raise SystemExit("%s: no key %s" % (os.path.relpath(p, ROOT), k))
    if c["id"] != cid:
        raise SystemExit("%s: id %r is not the folder's name %r" % (os.path.relpath(p, ROOT), c["id"], cid))
    parts(c, os.path.relpath(p, ROOT))
    _build_keys(c, cid, os.path.relpath(p, ROOT))
    _install_keys(c, cid, os.path.relpath(p, ROOT))
    return c


def parts(c, where="core.toml"):
    """The FPGA parts of a core.toml table: `parts`, or t50 alone."""
    v = c.get("parts", ["t50"])
    if v not in (["t50"], ["t50", "t100"]):
        raise SystemExit('%s: parts %r is neither ["t50"] nor ["t50", "t100"]' % (where, v))
    return v


def targets(cid, c=None):
    """The bitstreams of a core, the 50T first: ["<id>"] or ["<id>", "<id>_100t"]."""
    return [cid + PARTS[p]["suffix"] for p in parts(core(cid) if c is None else c)]


def split_target(t):
    """(core id, part) of a target name."""
    s = PARTS["t100"]["suffix"]
    return (t[:-len(s)], "t100") if t.endswith(s) else (t, "t50")


def part_of_bit(data):
    """'t50' or 't100' by the IDCODE a bitstream writes in its first 64 KiB (a type 1 write of one word to register 12), None when it writes neither."""
    at = data.find(b"\xaa\x99\x55\x66")
    i = data.find(b"\x30\x01\x80\x01", at, at + 65536) if at >= 0 else -1
    v = int.from_bytes(data[i + 4:i + 8], "big") if i >= 0 else 0
    for k, p in PARTS.items():
        if (v ^ p["idcode"]) & 0x0FFFFFFF == 0:
            return k
    return None


def cor_manifest(path):
    """The manifest of a .cor: record 1 (JSON) of its container."""
    b = open(path, "rb").read()
    if b[:8] != b"TRXCOR01" or int.from_bytes(b[12:16], "little") != 1:
        raise SystemExit("%s: not a .cor" % path)
    return json.loads(b[20:20 + int.from_bytes(b[16:20], "little")])


def same_app(cor50, cor100):
    """Why the two .cor files of one core differ in more than the part, [] when they do not."""
    a, b = cor_manifest(cor50), cor_manifest(cor100)
    why = ["%s: %r and %r" % (k, a.get(k), b.get(k)) for k in ("id", "name", "version", "app_sha256") if a.get(k) != b.get(k)]
    for m, p in ((a, "t50"), (b, "t100")):
        if m.get("fpga") != PARTS[p]["part"][:-len("fgg484-1")] or (int(m.get("idcode", "0"), 16) ^ PARTS[p]["idcode"]) & 0x0FFFFFFF:
            why.append("%s: fpga %s, IDCODE %s is not the part %s" % (m.get("id"), m.get("fpga"), m.get("idcode"), p))
    return why


def _core_path(where, key, x, cid, base, kind, why):
    """One path x of core.toml key `key`, relative to cores/<id>/ (base: its real path): only A-Z a-z 0-9 . _ + / -, no leading / and no ..,
    inside cores/<id>/ with links resolved, not under app/, sim/, override/ or logo/ (`why` says why not), an existing `kind` (directory or file).
    Returns its real path; a wrong path stops with the file and the key."""
    if not re.match(r"^[A-Za-z0-9._+/-]+$", x):
        raise SystemExit("%s: %s %r: only A-Z a-z 0-9 . _ + / - are allowed in a path" % (where, key, x))
    if x.startswith("/") or ".." in x.split("/"):
        raise SystemExit("%s: %s %r must be a path inside cores/%s/ (no leading / and no ..)" % (where, key, x, cid))
    f = os.path.realpath(os.path.join(base, x))
    rel = os.path.relpath(f, base)
    if rel == ".." or rel.startswith(".." + os.sep) or os.path.isabs(rel):
        raise SystemExit("%s: %s %r leaves cores/%s/" % (where, key, x, cid))
    top = rel.split(os.sep)[0]
    if top in ("app", "sim", "override", "logo"):
        raise SystemExit("%s: %s %r lies in %s/, %s" % (where, key, x, top, why))
    if not (os.path.isdir(f) if kind == "directory" else os.path.isfile(f)):
        raise SystemExit("%s: %s %r is not an existing %s of cores/%s/" % (where, key, x, kind, cid))
    return f


def _build_keys(c, cid, where):
    """The optional build keys (MultiCore T329 D4; sv later): vhdl2008 and sv (bool), include_dirs (directories) and data_files (files), the paths relative to
    cores/<id>/. A wrong value stops with the file and the key. tools/build_core.sh stages only what is outside app/, sim/ and override/; logo/ is staged but moves no key.
    include_dirs = ['.'] is the core folder itself and is accepted."""
    if "vhdl2008" in c and not isinstance(c["vhdl2008"], bool):
        raise SystemExit("%s: vhdl2008 %r is not true or false" % (where, c["vhdl2008"]))
    if "sv" in c and not isinstance(c["sv"], bool):
        raise SystemExit("%s: sv %r is not true or false" % (where, c["sv"]))
    base = os.path.realpath(os.path.join(ROOT, "cores", cid))
    for key, kind in (("include_dirs", "directory"), ("data_files", "file")):
        if key not in c:
            continue
        v = c[key]
        if not isinstance(v, list) or not all(isinstance(x, str) and x for x in v):
            raise SystemExit("%s: %s %r is not a list of paths" % (where, key, v))
        for x in v:
            _core_path(where, key, x, cid, base, kind, "which is not staged or moves no key")
        if key == "data_files":
            names = [os.path.basename(x) for x in v]
            for n in set(names):
                if names.count(n) > 1:
                    raise SystemExit("%s: data_files has two files named %r (they land in one folder)" % (where, n))


def _install_keys(c, cid, where):
    """The two optional install keys: record 8 of the .cor, the files the core writes into its folder on the stick (tools/pack_core.sh gives them
    to the SDK's cor_pack.py pack-large --files). install_dir is a committed folder, packed as it is (MultiCore's key of that name); install_stage
    is a script, run from the repository's root as `python3 -I <script> <id> build/<id>/files`, that writes the files into that folder. Both are
    relative to cores/<id>/ and checked like the build keys' paths. They exclude each other: cor_pack.py packs one folder, and the script owns the
    folder it writes (a script that ships committed files too copies them). Record 8 is packaging, not gateware: ci/keys.py leaves both out of
    the bitstream key, so install_dir is not the core folder itself and neither holds a path of rtl, include_dirs or data_files."""
    have = [k for k in ("install_dir", "install_stage") if k in c]
    if len(have) == 2:
        raise SystemExit("%s: install_dir and install_stage exclude each other (one folder goes into the .cor; a script that ships committed files "
                         "too copies them)" % where)
    if not have:
        return
    key = have[0]
    x = c[key]
    if not isinstance(x, str) or not x:
        raise SystemExit("%s: %s %r is not a path" % (where, key, x))
    base = os.path.realpath(os.path.join(ROOT, "cores", cid))
    f = _core_path(where, key, x, cid, base, "directory" if key == "install_dir" else "file",
                   "which holds the core's app, bench, overrides or icon")
    if f == base:
        raise SystemExit("%s: install_dir %r is the core folder itself: its gateware would leave the bitstream key" % (where, x))
    for k in ("rtl", "include_dirs", "data_files"):
        v = c.get(k) or []
        for g in v if isinstance(v, list) else [v]:
            if isinstance(g, str) and g:
                gf = os.path.realpath(os.path.join(base, g))
                if gf == f or gf.startswith(f + os.sep):
                    raise SystemExit("%s: %s %r holds %s %r, which the gateware reads: record 8 moves no bitstream key" % (where, key, x, k, g))


def template_hash(cid):
    """SHA-256 over the files of cores/<id>/ but core.toml: each path and its bytes, sorted, hidden names and __pycache__ left out. tools/new_core.py
    writes it as core.toml `template` when it makes the core from the example (T321 S8, audit A30)."""
    d = os.path.join(ROOT, "cores", cid)
    rels = []
    for dp, dns, fns in os.walk(d):
        dns[:] = [n for n in dns if not n.startswith(".") and n != "__pycache__"]
        rels += [os.path.relpath(os.path.join(dp, f), d) for f in fns if not f.startswith(".") and not f.endswith(".pyc")]
    h = hashlib.sha256()
    for rel in sorted(r.replace(os.sep, "/") for r in rels):
        if rel == "core.toml":
            continue
        data = open(os.path.join(d, rel), "rb").read()
        h.update(b"%d:%s\0%d\0" % (len(rel.encode()), rel.encode(), len(data)) + data)
    return h.hexdigest()


def template_unchanged(cid):
    """True while cores/<id>/ is still the example's content under a new name: core.toml `template` (written by tools/new_core.py) equals
    template_hash(<id>). Lint warns then, and the pipeline's releases of the core say so (ci/release.py)."""
    t = core(cid).get("template")
    return isinstance(t, str) and t == template_hash(cid)


def main(argv):
    if not argv:
        raise SystemExit(__doc__)
    if argv[0] == "check":
        _, errs = load()
        for e in errs:
            print("trx64.toml: " + e)
        return 1 if errs else 0
    if argv[0] == "part-of" and len(argv) == 2:
        print(part_of_bit(open(argv[1], "rb").read()) or "")
        return 0
    if argv[0] == "same-app" and len(argv) == 3:
        why = same_app(argv[1], argv[2])
        print("\n".join("same-app: " + w for w in why) or "same-app: the two parts' .cor files hold the same core and app")
        return 1 if why else 0
    cfg, _ = load(strict=True)
    if argv[0] == "targets" and len(argv) <= 2:
        print("\n".join(t for c in (argv[1:] or cfg["fork"]["cores"]) for t in targets(c)))
        return 0
    if argv[0] == "json":
        print(json.dumps(cfg, indent=2, sort_keys=True))
        return 0
    if argv[0] == "get" and len(argv) == 2:
        sec, _, key = argv[1].partition(".")
        if sec not in cfg or key not in cfg[sec]:
            raise SystemExit("no key %s" % argv[1])
        v = cfg[sec][key]
        if isinstance(v, list):
            for x in v:
                print(x)
        elif isinstance(v, bool):
            print("true" if v else "false")
        else:
            print(v)
        return 0
    raise SystemExit(__doc__)


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
