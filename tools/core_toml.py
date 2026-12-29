#!/usr/bin/env python3
"""Read the cores' descriptors, cores/<name>/core.toml (T94 D1).

A descriptor says what a core is (id, version, which
application it runs, whether it is experimental) and which files are its layer: its `sources`
are the pathspecs that were the `core:<name>` section of host/layers.txt before, and they are
what ci/lib.sh hashes into that core's keys.

  tools/core_toml.py list                 core names, in build order
  tools/core_toml.py list [cor|cfw]       (with cor or cfw: only the cores of that delivery; cfw also names the large cores that
                                          have only cores/<name>/mono/core.toml)
  tools/core_toml.py list-cor             the cores whose delivery is not cfw (a descriptor at cores/<name>/core.toml)
  (a core with `pipeline = false` is left out of all three lists: T92 D-17e)
  tools/core_toml.py sources <name>       the core's pathspecs, one per line
  tools/core_toml.py env <name>           the core's mono_env, one NAME=value per line (a value may hold spaces)
  tools/core_toml.py list-own-app         the cores in the pipeline whose TOML B names a descriptor symbol ([app] desc): their app is linked from the SDK package (T239.3 V-5);
                                          the stages of the old pipeline read this list (ci/trxapps.sh, ci/package.sh), so a large core is not in it (T213.3 P6)
  tools/core_toml.py lanes                every core whose TOML B names a descriptor symbol, "<name> large" (a large core, cores/<name>/mono/core.toml;
                                          every core is large since T284): the core lanes of the matrix (ci/dispatch.py, ci/lane.sh; T239.5, T213.3 P5)
  tools/core_toml.py parts <t50|t100>     the large cores in the pipeline whose flat bitstream is built for that FPGA (field `parts`; without it a core is t50 only): T53 D6
  tools/core_toml.py render              the cores whose TOML B says [app] render = true: a render build of their own (tests/coreapp/render/run.sh RENDER_CORE=<id>,
                                          step 9 of the core's lane), T239 D17
  tools/core_toml.py pre-release-only     the cores whose TOML B says [app] release = false (T239.5 D21): in every package and pre-release, left out of the release bundle
                                          (tools/make_release_mc.sh --release drops their .cor and their SD/cores/<id>/ folder)
  tools/core_toml.py sdk <name> <key>     one value of the [app] table of cores/<name>/app/sdk.toml (T239.3 D25, V-4)
  tools/core_toml.py get <name> <key>     one value ("true"/"false" for a flag)
  tools/core_toml.py --check              every descriptor against the schema below

A core may also carry cores/<name>/mono/core.toml, the descriptor of a LARGE core (delivery = "cfw", flat build): `list` and the DFX
stages do not see it, `list cfw`, `sources`, `get` and `env` do (T100 D9: ci/plan.py, ci/bitstream_mono.sh), --check validates it, and
TRX_CORE_DESC may name another file for `get`/`env` (cores/amiga1200/mono/build.sh).

Only the TOML this format needs is read (one flat table, strings, integers, flags and arrays
of strings), so no toml library is required on any runner.
"""
import os, re, sys

# the tree whose descriptors are read: this file's own, or the checkout CI_DATA_ROOT names (ci/lib.sh core_toml_of, ci/plan.py, ci/keys.sh --data:
# this file of the trusted tree over another tree's cores/, which is only read; T239.1 D14)
ROOT = os.environ.get("CI_DATA_ROOT") or os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CORES = os.path.join(ROOT, "cores")
# name: (type, required)
SCHEMA = {
    "id":           ("str",  True),
    "name":         ("str",  True),
    # T209 D15: the boot menu's text tile for a core without a logo, 1 to 4 of A-Z a-z 0-9 + / . (cor_pack.py --short); the app falls back to
    # the first 4 letters of the name when a core says none; "name" is at most 30 characters (D17)
    "short":        ("str",  False),
    "version":      ("str",  True),
    "app":          ("str",  True),     # "blueprint" | "ultimate" | "none"
    "order":        ("int",  True),     # build order
    "experimental": ("bool", True),
    "sources":      ("list", True),
    "roms":         ("list", False),    # names only, never files (clean room)
    # How the core reaches a board (T113 Q12, T115). "cfw" (a large core, T284: the only kind from 0.4.x) is a full bitstream - host and core flat in one design, built
    # by cores/<id>/mono/build_mono.tcl (ci/bitstream_mono.sh); its .cor is packed by tools/pack_large_cor.sh. "cor" (the default of a descriptor that says nothing) is
    # a plain descriptor with no flat build.
    "delivery":     ("str",  False),
    # The environment of that flat build, "NAME=value" each (the variant: TRX_DEFS, TRX_Z80, TRX_REU, ... of build_mono.tcl).
    "mono_env":     ("list", False),
    # T53 D6: the FPGAs the flat bitstream is built for: t50 (XC7A50T, C64 Ultimate) and/or t100 (XC7A100T). Absent = ["t50"]. The 100T build is an entry of its own
    # (mono-<id>_100t-<key>, ci/keys.sh); the field is in no 50T key.
    "parts":        ("list", False),
    # Files the core installs on the SD (record 8 of its .cor, tools/cor_pack.py): every file below cores/<id>/<install_dir>/ is written to the core's
    # folder at the same relative path when it is missing; cores/<id>/<install_old>/<name>.v<N>.<ext> are earlier shipped texts of <name>.<ext>, which
    # the application replaces when the file on the card is byte for byte one of them. Only the core that names the folder carries the files.
    "install_dir":  ("str",  False),
    "install_old":  ("str",  False),
    # T92 D-17e: false = the core's code stays in the tree and no pipeline stage builds its gateware, packs, ships or benches it (list, list cfw, list-cor,
    # ci/plan.py, ci/sims.sh without a bench named, ci/orchestrate.py check, tools/gen_roms_txt.py leave it out). Default true. --check, get, sources and env
    # still read it; the core application keeps its code (table.cc) and its unit tests (tests/coreapp/run.sh) still run.
    "pipeline":     ("bool", False),
    # T239.3 D15 (D11, D13): the core's heap in bytes. The packer writes it into the heap word of the core's copy of the application image
    # (tools/cor_pack.py --heap, coreapp/src/heapcfg.c) and the application defines its FreeRTOS heap_5 region of that size at start; the board
    # parses no TOML. Absent = HEAP_DEFAULT, the heap every core had before. 0 = the region left behind the linked image and the stack reserve (P4-1). Otherwise at
    # least HEAP_MIN, a multiple of 16, at most HEAP_MAX; whether the image fits with it is the packer's check.
    "heap":         ("int",  False),
}
# T239.3 D25, V-4: cores/<id>/app/sdk.toml, the TOML B of a core's app (tools/libtab.py, tools/app_build.py read the tables [[library]] and [sizes]) and, in its [app] table, the switches of
# a core on its way onto the SDK. It lies in the core's app part (cores/*/app/** is no part of a bitstream key), not in
# core.toml (the gateware's descriptor: the fields its build reads are in the bitstream key, T302 D2). In [app]: desc_record = true: the packers put cores/<id>/app/desc.toml into the .cor as record 6 and the application takes the core's data from it
# (coreapp/src/bundle.cc). Absent file, absent key or false: the file rests in the tree (test_descgen keeps it equal to the C tables), the .cor carries no record and the core runs on
# its compiled-in descriptor. True needs the file.
SDK_SCHEMA = {"release": "bool", "sd": "str", "desc_record": "bool", "name": "str", "desc": "str", "toml_a": "str", "base_toml_a": "str", "base_blocks": "list", "base_sources": "list", "sources": "list", "render": "bool"}   # [app] of a TOML B (tools/app_build.py)
SDK_TABLES = ("app", "library", "sizes")
HEAP_DEFAULT = 0x7A0000
HEAP_MIN = 0x10000
HEAP_MAX = 0xE60000                           # the application region's length (host-app/target/u64ii/riscv/coreapp/linker.x)
APPS = ("blueprint", "ultimate", "none")
DELIVERIES = ("cor", "cfw")
PARTS = ("t50", "t100")


def parse(path):
    """The flat table of a core.toml as a dict of str/int/bool/list values."""
    out, lines = {}, open(path, encoding="utf-8").read().split("\n")
    i = 0
    while i < len(lines):
        line = re.sub(r"\s+#.*$", "", lines[i]).strip()
        i += 1
        if not line or line.startswith("#"):
            continue
        if line.startswith("["):
            raise SystemExit("%s: tables are not part of the format (%s)" % (path, line))
        m = re.match(r"^(\w+)\s*=\s*(.*)$", line)
        if not m:
            raise SystemExit("%s: cannot read %r" % (path, line))
        key, val = m.group(1), m.group(2)
        while val.count("[") > val.count("]"):      # an array over several lines
            val += " " + re.sub(r"\s+#.*$", "", lines[i]).strip()
            i += 1
        if val.startswith("["):
            out[key] = [v.strip().strip('"') for v in val[1:val.rindex("]")].split(",") if v.strip()]
        elif val in ("true", "false"):
            out[key] = val == "true"
        elif re.match(r"^(-?\d+|0x[0-9a-fA-F]+)$", val):     # T239.3 D15: a size may be written 0x7A0000
            out[key] = int(val, 16) if val.startswith("0x") else int(val)
        elif val.startswith('"'):
            out[key] = val[1:val.rindex('"')]
        else:
            raise SystemExit("%s: %s has no value this format knows (%r)" % (path, key, val))
    return out


def in_pipeline(table):
    """T92 D-17e: a core with `pipeline = false` is out of the gateware build, packing and benches; the default is in."""
    return table.get("pipeline", True) is not False


def own_app_cores():
    """T239.3 V-5 (D25): the cores in the pipeline whose TOML B names a descriptor ([app] desc); their app is linked from the SDK package."""
    return [n for n, _, t in descriptors() if in_pipeline(t) and sdk_table(n).get("desc")]


def own_app_lanes():
    """T239.5, T213.3 P5: (name, "large") of every core in the pipeline whose TOML B names a descriptor (cores/<name>/mono/core.toml, the flat build;
    T284: every core is large, there is no DFX lane)."""
    return [(n, "large") for n, _, t in large_descriptors() if in_pipeline(t) and sdk_table(n).get("desc")]


def parts_of(table):
    """T53 D6: the FPGAs a large core is built for."""
    return table.get("parts", ["t50"])


def delivery_of(table):
    return table.get("delivery", "cor")


def descriptors():
    """(name, path, table) of every core, in build order."""
    out = []
    for name in sorted(os.listdir(CORES)):
        p = os.path.join(CORES, name, "core.toml")
        if os.path.exists(p):
            out.append((name, p, parse(p)))
    return sorted(out, key=lambda e: (e[2].get("order", 99), e[0]))


def large_descriptors():
    """(name, path, table) of the cores that carry a LARGE-core descriptor cores/<name>/mono/core.toml next to (or instead of) the core.toml.
    The flat build reads them through TRX_CORE_DESC (below); the matrix reads them for a large core with an app of its own (lanes, ci/lib.sh mono_specs)."""
    out = []
    for name in sorted(os.listdir(CORES)):
        p = os.path.join(CORES, name, "mono", "core.toml")
        if os.path.exists(p):
            out.append((name, p, parse(p)))
    return out


def external():
    """[(id, name, repository)] of the cores whose code left this tree for a repository of their own (T336 S9, T337): release/external_cores.txt, one line `id | name | repository`.
    They have no descriptor here; what the generators of ROMS.txt, the issue form and INSTALL.md need to know of them is this file (and host/app/lib/romreq_table.inc, tools/release_notes_mc.py)."""
    out = []
    p = os.path.join(ROOT, "release", "external_cores.txt")
    if not os.path.exists(p):
        return out
    for line in open(p, encoding="utf-8"):
        line = line.strip()
        if not line or line.startswith("#"):
            continue
        f = [x.strip() for x in line.split("|")]
        if len(f) != 3 or not all(f):
            raise SystemExit("%s: a line is not `id | name | repository`: %r" % (p, line))
        out.append(tuple(f))
    return out


def user_cores():
    """[(id, name)] of every core a user starts from a .cor, sorted by id: the cores of this tree (also one `pipeline = false`) and the external ones."""
    out = dict((n, t.get("name", n)) for n, _, t in descriptors() + large_descriptors())
    for cid, name, _ in external():
        if cid in out and out[cid] != name:
            raise SystemExit("release/external_cores.txt: %s is named %r here and %r by its descriptor" % (cid, name, out[cid]))
        out[cid] = name
    return sorted(out.items())


def table_of(name):
    """The table `get` and `env` read: the file TRX_CORE_DESC names (cores/amiga1200/mono/build.sh names its descriptor so), else
    cores/<name>/core.toml."""
    f = os.environ.get("TRX_CORE_DESC", "")
    if f:
        t = parse(f if os.path.isabs(f) else os.path.join(ROOT, f))
        if t.get("id") == name:
            return t
    t = dict((n, t) for n, _, t in descriptors())
    if name in t:
        return t[name]
    # T100 D9: a LARGE core has only cores/<name>/mono/core.toml; the pipeline (ci/plan.py, ci/bitstream_mono.sh, ci/lib.sh mono_key) reads it from there
    return dict((n, t) for n, _, t in large_descriptors())[name]


def _sdk_doc(p):
    sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
    import descrec
    try:
        return descrec.toml_loads(open(p, encoding="utf-8").read())
    except descrec.DescError as e:
        raise SystemExit("%s: %s" % (p, e))


def sdk_table(name):
    """The [app] table of cores/<name>/app/sdk.toml ({} when there is no file or no table)."""
    p = os.path.join(CORES, name, "app", "sdk.toml")
    return dict(_sdk_doc(p).get("app", {})) if os.path.isfile(p) else {}


def check_sdk():
    bad = 0
    for name in sorted(os.listdir(CORES)):
        p = os.path.join(CORES, name, "app", "sdk.toml")
        if not os.path.isfile(p):
            continue
        rel = p.replace(ROOT + "/", "")
        doc = _sdk_doc(p)
        for key in doc:
            if key not in SDK_TABLES:
                print("%s: %s is not a table of the format (the tables are %s)" % (rel, key, ", ".join(SDK_TABLES)))
                bad += 1
        for key, v in doc.get("app", {}).items():
            kind = SDK_SCHEMA.get(key)
            if kind is None:
                print("%s: %s is not a field of [app]" % (rel, key))
                bad += 1
            elif {"bool": bool, "str": str, "list": list}[kind] is not type(v):
                print("%s: %s is not a %s" % (rel, key, kind))
                bad += 1
        if doc.get("app", {}).get("desc_record") is True and not os.path.isfile(os.path.join(CORES, name, "app", "desc.toml")):
            print("%s: desc_record = true, but cores/%s/app/desc.toml does not exist" % (rel, name))
            bad += 1
    return bad


def check():
    bad = check_sdk()
    seen = {}
    large = large_descriptors()
    for name, path, t in descriptors() + large:
        is_large = (name, path, t) in large
        def err(msg):
            print("%s: %s" % (path.replace(ROOT + "/", ""), msg))
            return 1
        for key, (typ, required) in SCHEMA.items():
            if key not in t:
                if required:
                    bad += err("%s is missing" % key)
                continue
            v = t[key]
            ok = {"str": isinstance(v, str), "int": isinstance(v, int) and not isinstance(v, bool),
                  "bool": isinstance(v, bool), "list": isinstance(v, list)}[typ]
            if not ok:
                bad += err("%s is not a %s" % (key, typ))
        for key in t:
            if key not in SCHEMA:
                bad += err("%s is not a field of the format" % key)
        if isinstance(t.get("name"), str) and len(t["name"]) > 30:
            bad += err("name %r is %d characters, at most 30 (T209 D17: it is the row's text in the boot menu)" % (t["name"], len(t["name"])))
        if "short" in t and not re.fullmatch(r"[A-Za-z0-9+/.]{1,4}", str(t["short"])):
            bad += err("short %r is not 1 to 4 of A-Z a-z 0-9 + / ." % (t["short"],))
        if isinstance(t.get("heap"), int) and not isinstance(t.get("heap"), bool) and not (t["heap"] == 0 or (HEAP_MIN <= t["heap"] <= HEAP_MAX and t["heap"] % 16 == 0)):
            bad += err("heap 0x%x is not 0 (the region left) or a multiple of 16 between 0x%x and 0x%x" % (t["heap"], HEAP_MIN, HEAP_MAX))
        ps = t.get("parts", ["t50"])
        if isinstance(ps, list) and ("t50" not in ps or len(set(ps)) != len(ps) or any(p not in PARTS for p in ps)):
            bad += err("parts %r: t50, and t100 beside it for a core that is built for the XC7A100T too" % (ps,))
        if name == "host" or name.endswith("_100t"):      # the entry names mono-host_100t-<key> and mono-<id>_100t-<key> (ci/keys.sh)
            bad += err("the id %r is taken by the entry names of the XC7A100T bitstreams" % name)
        if t.get("id") != name:
            bad += err("id %r is not the directory name %r" % (t.get("id"), name))
        if t.get("app") not in APPS and "app" in t:
            bad += err("app %r is none of %s" % (t.get("app"), ", ".join(APPS)))
        if "delivery" in t and t["delivery"] not in DELIVERIES:
            bad += err("delivery %r is none of %s" % (t["delivery"], ", ".join(DELIVERIES)))
        if is_large and t.get("delivery") != "cfw":
            bad += err("a large-core descriptor (mono/core.toml) says delivery = \"cfw\"")
        if t.get("delivery") == "cfw":
            if not os.path.exists(os.path.join(CORES, name, "mono", "build_mono.tcl")):
                bad += err("delivery = \"cfw\" needs cores/%s/mono/build_mono.tcl" % name)
            # T255 D6: a large core that is not a machine (cores/ddt_mandel: the demo and its HDMI, no CPU in the bitstream) runs no application: app = "none", the .cor
            # carries a placeholder record (ci/package.sh)
            if t.get("app") not in ("blueprint", "none"):
                bad += err("delivery = \"cfw\" runs the generic application (app = \"blueprint\") or none (app = \"none\")")
        elif "parts" in t:
            bad += err("parts belongs to delivery = \"cfw\"")
        elif "mono_env" in t:
            bad += err("mono_env belongs to delivery = \"cfw\"")
        for e in t.get("mono_env", []):
            if not re.match(r"^[A-Z][A-Z0-9_]*=", e):
                bad += err("mono_env entry %r is not NAME=value" % e)
        if not re.match(r"^\d+\.\d+\.\d+$", str(t.get("version", ""))):
            bad += err("version %r is not <major>.<minor>.<patch>" % t.get("version"))
        if not is_large and t.get("order") in seen:
            bad += err("order %s is also %s's" % (t.get("order"), seen[t["order"]]))
        if not is_large:
            seen[t.get("order")] = name
        for s in t.get("sources", []):
            spec = s[len(":(exclude)"):] if s.startswith(":(exclude)") else s
            # Its own directory, a vendored tree, or ANOTHER CORE - the last one deliberately: two
            # cores can be one gateware with two power-up configurations (amiga and amiga1200), and
            # then the second one must have the first in its key, or it would serve a stale cache
            # entry after a change. It still may not edit it (T94 D12); a shared file that belongs
            # to no core goes to cores/common, which is in the host key, not here.
            other = spec.split("/")[1] if spec.startswith("cores/") and "/" in spec[6:] else spec[6:]
            if spec.startswith("cores/%s" % name) or spec.startswith("vendor/"):
                continue
            if spec.startswith("cores/") and os.path.isdir(os.path.join(CORES, other)):
                continue
            bad += err("sources holds %s, which is neither under cores/%s, another core nor vendor/" % (s, name))
    print("core.toml: %s" % ("ok (%d cores, %d large-core descriptors)" % (len(descriptors()), len(large)) if not bad else "%d problem(s)" % bad))
    return 1 if bad else 0


def main():
    a = sys.argv[1:]
    if a[:1] == ["--check"]:
        sys.exit(check())
    if a[:1] == ["list"] and len(a) in (1, 2):
        if len(a) == 2 and a[1] not in DELIVERIES:
            raise SystemExit("list: %r is none of %s" % (a[1], ", ".join(DELIVERIES)))
        names = [n for n, _, t in descriptors() if in_pipeline(t) and (len(a) == 1 or delivery_of(t) == a[1])]
        if a[1:] == ["cfw"]:        # T100 D9: the large cores (mono/core.toml only) are cores with delivery = "cfw" too
            names += [n for n, _, t in large_descriptors() if n not in names and in_pipeline(t)]
        print("\n".join(names))
    elif a[:1] == ["list-cor"]:
        print("\n".join(n for n, _, t in descriptors() if in_pipeline(t) and delivery_of(t) != "cfw"))
    elif a[:1] == ["list-own-app"]:
        print("\n".join(own_app_cores()))
    elif a[:1] == ["pre-release-only"]:
        print("\n".join(n for n in sorted(os.listdir(CORES)) if sdk_table(n).get("release") is False))
    elif a[:1] == ["render"]:              # T239 D17: the cores whose TOML B says [app] render = true (tests/coreapp/render/run.sh: a render build of its own)
        print(" ".join(n for n in sorted(os.listdir(CORES)) if sdk_table(n).get("render") is True))
    elif a[:1] == ["lanes"]:
        print("\n".join("%s %s" % e for e in own_app_lanes()))
    elif a[:1] == ["parts"] and len(a) == 2 and a[1] in PARTS:
        print("\n".join(n for n, _, t in large_descriptors() if in_pipeline(t) and a[1] in parts_of(t)))
    elif a[:1] == ["sources"] and len(a) == 2:
        print("\n".join(table_of(a[1]).get("sources", [])))
    elif a[:1] == ["env"] and len(a) == 2:
        t = table_of(a[1])
        print("\n".join(t.get("mono_env", [])))
    elif a[:1] == ["sdk"] and len(a) == 3:          # one value of cores/<name>/app/sdk.toml ("" when there is none)
        v = sdk_table(a[1]).get(a[2], "")
        print("true" if v is True else "false" if v is False else " ".join(v) if isinstance(v, list) else v)
    elif a[:1] == ["get"] and len(a) == 3:
        t = table_of(a[1])
        v = t.get(a[2], "")
        print("true" if v is True else "false" if v is False else
              " ".join(v) if isinstance(v, list) else v)
    else:
        raise SystemExit(__doc__)


if __name__ == "__main__":        # importable
    main()
