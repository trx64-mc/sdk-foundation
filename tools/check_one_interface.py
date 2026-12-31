#!/usr/bin/env python3
"""T389 D12: every function goes one way. Red when an action or intent of the host is neither navigation, nor an answer, nor names an operation that exists; when `web.` stands as
an operation name in the code or a page; when a network file names an address that is not in the list. The one list: tools/one_interface.txt. `--routes` prints the route lines of
the tree as it is (to write them into the list after a decided change)."""
import os, re, sys

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
NET = ["host/app/lib/webnet.cc", "host/app/lib/webui.cc", "coreapp/src/rest.cc", "coreapp/src/webcore.cc", "coreapp/src/webfile.cc", "coreapp/src/restx.cc", "coreapp/src/rpc.cc", "coreapp/src/dmasvc.cc"]
CODE = ["host/app/lib", "coreapp/src", "uicore", "host/web"]
WEB = re.compile(r"""["'`]web\.(?:menu|fs|sys|cfg|start|default|video|move)\b|["'`]web\.["'`]""")
ADDR = re.compile(r'"(/(?:v1[^"\\ ]*)?)"')


def text(rel):
    try:
        with open(os.path.join(ROOT, rel), encoding="utf-8", errors="replace") as f:
            return f.read()
    except FileNotFoundError:
        return None


def code_only(s):
    return re.sub(r"//[^\n]*|/\*.*?\*/", "", s, flags=re.S)


def routes():
    return sorted({(f, a) for f in NET for a in ADDR.findall(code_only(text(f) or "")) if a.startswith("/v1")})


def main():
    if "--routes" in sys.argv:
        print("\n".join("route %s %s" % r for r in routes()))
        return 0
    what, listed, bad = {}, set(), []
    for line in (text("tools/one_interface.txt") or "").splitlines():
        p = line.split()
        if not p or p[0].startswith("#"):
            continue
        if p[0] == "route":
            listed.add((p[1], p[2]))
        else:
            what[p[0]] = p[1]
    decl, core, ops = text("host/app/lib/hostdecl.cc"), text("host/app/lib/host_core.h"), text("host/app/lib/hostops.cc")
    if decl and core and ops:
        names = re.findall(r'^\s+(?:KEYS|KEYSF|FIELD|ACT)\("([a-z_.0-9]+)"', decl, re.M)
        block = core[core.index("#define HC_ACT_LIST"):core.index("enum HcAct")]
        names += [n for n in re.findall(r'X\(\w+, "([^"]+)"\)', block)]
        have = set(re.findall(r'\{ "([a-z_]+\.[a-z_]+)", (?:A_\w+|0), \d', ops))
        for n in sorted(set(names)):
            w = what.get(n)
            if w is None:
                bad.append("%s: an action or intent that tools/one_interface.txt does not name (nav, answer or the operation)" % n)
            elif w not in ("nav", "answer") and w not in have:
                bad.append("%s: names the operation %s, which the register does not have" % (n, w))
        bad += ["%s: in the list, but no action or intent of that name" % n for n in sorted(set(what) - set(names))]
    for top in CODE:
        for d, _, files in os.walk(os.path.join(ROOT, top)):
            for f in sorted(files):
                if f.endswith((".cc", ".c", ".h", ".js", ".html", ".toml")):
                    rel = os.path.relpath(os.path.join(d, f), ROOT)
                    if WEB.search(code_only(text(rel))):
                        bad.append("%s: an operation named web.*: the page calls the operations every client calls" % rel)
    found = set(routes())
    bad += ["%s: the address %s is not in tools/one_interface.txt" % r for r in sorted(found - listed)]
    for b in bad:
        print("check_one_interface: " + b)
    if not bad:
        print("check_one_interface: %d actions and intents, %d addresses" % (len(what), len(found)))
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
