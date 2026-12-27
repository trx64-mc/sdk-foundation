#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""The ports of a core's module layer2_<id> against the host top's contract (contract/layer2_ports.txt).

    python3 tools/layer2_ports.py decl                     print the port declarations (paste them into a new layer2_<id>.v)
    python3 tools/layer2_ports.py check <core id>          exit 1 when cores/<id>/layer2_<id>.v declares a port the contract has not, lacks
                                                           one, or has another direction, width or signedness (core.toml `layer2_extra`
                                                           names the ports a core's own version of host/top.v adds)

The host top instantiates the module `layer2` with exactly these ports (tools/build_core.sh renames layer2_<id> to layer2), so a core that
drifts fails here instead of in Vivado.
"""
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
sys.path.insert(0, HERE)
import trx64cfg  # noqa: E402


PORTS = (("contract", "layer2_ports.txt"), ("blocks", "host-platform", "large-core-host", "contract", "layer2_ports.txt"))


def ports_file():
    places = [os.path.join(ROOT, *p) for p in PORTS]
    path = next((p for p in places if os.path.isfile(p)), None)
    if not path:
        raise SystemExit("no port list: " + " or ".join(os.path.relpath(p, ROOT) for p in places))
    return path


def contract():
    """The host's port list: contract/layer2_ports.txt, or the one of the imported block (a project made with trx64mc-cli init)."""
    res = {}
    for line in open(ports_file()).read().splitlines():
        if line.startswith("#") or not line.strip():
            continue
        f = line.split()
        signed = f[1] == "signed"
        rng, name = (f[2], f[3]) if signed else (f[1], f[2])
        res[name] = (f[0], rng, signed)
    return res


def decl():
    rows = []
    for name, (d, rng, s) in contract().items():
        w = "" if rng == "[0:0]" else rng + " "
        rows.append("    %-6s wire %s%s%s" % (d, "signed " if s else "", w, name))
    return ",\n".join(rows)


def module_ports(path, module):
    txt = open(path).read()
    txt = re.sub(r"//[^\n]*", "", txt)
    txt = re.sub(r"/\*.*?\*/", "", txt, flags=re.S)
    m = re.search(r"\bmodule\s+%s\b\s*" % re.escape(module), txt)
    if not m:
        raise SystemExit("%s: no module %s" % (os.path.relpath(path, ROOT), module))
    pos = m.end()
    if txt.startswith("#", pos):                       # a parameter list `#( ... )` before the ports: skipped, its parentheses balanced
        depth, pos = 0, txt.index("(", pos)
        while True:
            depth += {"(": 1, ")": -1}.get(txt[pos], 0)
            pos += 1
            if depth == 0:
                break
        while txt[pos].isspace():
            pos += 1
    m = re.match(r"\((.*?)\)\s*;", txt[pos:], re.S)
    if not m:
        raise SystemExit("%s: module %s has no port list" % (os.path.relpath(path, ROOT), module))
    res = {}
    for item in m.group(1).split(","):
        item = " ".join(item.split())
        mm = re.match(r"^(input|output|inout)\s+(?:wire\s+|reg\s+)?(signed\s+)?(\[[^\]]+\]\s*)?([A-Za-z_][A-Za-z0-9_]*)$", item)
        if not mm:
            raise SystemExit("%s: cannot read the port declaration %r" % (os.path.relpath(path, ROOT), item))
        rng = (mm.group(3) or "[0:0]").replace(" ", "")
        res[mm.group(4)] = (mm.group(1), rng, bool(mm.group(2)))
    return res


def check(cid):
    c = trx64cfg.core(cid)
    path = os.path.join(ROOT, "cores", cid, "layer2_%s.v" % cid)
    have = module_ports(path, "layer2_" + cid)
    want = contract()
    extra = set(c.get("layer2_extra", []))
    bad = []
    for n, v in want.items():
        if n not in have:
            bad.append("missing port %s" % n)
        elif have[n] != v:
            bad.append("port %s is %s, the contract says %s" % (n, have[n], v))
    for n in have:
        if n not in want and n not in extra:
            bad.append("port %s is not in the contract (nor in core.toml layer2_extra)" % n)
    for b in bad:
        print("layer2_%s: %s" % (cid, b))
    if not bad:
        print("layer2_%s: the %d ports of the contract (version %s)%s" % (cid, len(want), open(os.path.join(os.path.dirname(ports_file()), "VERSION")).read().strip(),
                                                                       ", plus %s" % ", ".join(sorted(extra)) if extra else ""))
    return 1 if bad else 0


def main(argv):
    if argv == ["decl"]:
        print(decl())
        return 0
    if len(argv) == 2 and argv[0] == "check":
        return check(argv[1])
    raise SystemExit(__doc__)


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
