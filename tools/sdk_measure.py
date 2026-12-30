#!/usr/bin/env python3
"""T354 baseline: measure the application images built from one SDK package, so that the same measurement runs again after the cut and the two results compare.
The three apps of T354 D10: host (TRX64U MultiCore host/app), vc20 (trx64-mc VIC-20), trx64u (TRX64 Ultimate). One run per SDK state:

  1. tools/sdk_measure.py build APP --sdk-tgz trx64-sdk-X.tar.gz --repo CHECKOUT [--blobs recovery_slot.app]
        links APP from that package on the builder (ssh $SDK_MEASURE_HOST, the build image, objects kept); CHECKOUT is the repository of the app (host: this one)
  2. tools/sdk_measure.py measure-remote APP --repo-tree THIS_CHECKOUT --out DIR
        size, bytes per source file and per group, the symbol graph (needs the RISC-V binutils, so it runs in the build image); writes DIR/<app>.json, <app>.graph.json, <app>.txt,
        and copies <app>.app.elf / .map / .bin
  3. tools/sdk_measure.py cor APP --sdk SDKDIR --bin app.bin --repo CHECKOUT --out X.cor        a .cor of the link with a stand-in bitstream (for step 4; vc20, trx64u)
  4. tools/sdk_measure.py emu APP --elf app.elf [--cor X.cor --core-id ID --core-repo CHECKOUT --sdk SDKDIR] --roms KIT/roms [--flash KIT/flash.bin] --out DIR
        starts it in ue2emu (the Mac's), notes the heap at the start and when the menu is up (read through the emulator's gdb stub), the time to the first menu, ten fixed keys, and a
        picture after each; adds "emu" to DIR/<app>.json. The times are the emulator's emulated milliseconds, never the board's (a run varies by about 10 percent).
  5. tools/sdk_measure.py table DIR/<app>.json...                the readable table
     tools/sdk_measure.py compare BEFORE.json AFTER.json        per figure and group, files that left the link
     tools/sdk_measure.py pics APP BEFORE_DIR AFTER_DIR         the key-walk pictures of two emu runs are the same, pixel for pixel (exit 1 when not)
The host's own key walks (tools/menusim/same_host.sh --before TREE --after TREE) and the emulator pictures here are the two proofs of "no difference"; menusim knows no VIC-20 and no
TRX64U (its core table is the cores of this tree), so the core apps are compared by the emulator pictures.

Everything about the host name, the images and the checkouts comes from arguments or the environment (SDK_MEASURE_HOST, default "builder"; SDK_MEASURE_IMAGE). "bytes" are bytes of the
linked image unless a column says bss (RAM only, not in the flash image).

Groups (by source stem; coreapp/src and uicore unless noted; the table is GROUPS below). A stem in no group is listed as "unclassified" and counted there, so the sum is always the image.
The symbol graph: node = one input section of the link (-ffunction-sections / -fdata-sections: a function or an object), edge = a relocation in it to another kept section. Roots: the entry
point (_start) and every init_array / fini_array entry. Per node it records how it is reached (see `reach` in the result):
  app     reachable from the app's own code and libraries (the stems of its TOML B and [app] sources) without passing through the middle (start+loop, service, loader, menu)
  middle  reachable from the entry through the middle, but not from the app's own code: carried because the middle names it
  ctor    kept only by a global constructor (init_array)
  none    in no walk (kept by the linker script, or a gap of the graph: listed with the coverage)
"""
import argparse
import collections
import json
import os
import re
import subprocess
import sys

# ---------------------------------------------------------------- groups
GROUPS = collections.OrderedDict([
    ("start+loop", "coreapp start run ctx table board uiapp uiapp_board"),
    ("service", "ops ops_glue exec service svc regset bindcheck libsvc uic*"),
    ("loader", "libload libscan libguard libboard libmenu libtab libtab_blocks libexports appsvc apphost appindex appdlg hookhost hooklib"),
    ("record", "desc_check descrec bundle menubuild contrib"),
    ("menu", "menuctl menutree menukeytab menuflows menuvlist"),
    ("screens", "ui screens picklist fbwin overlay screensvc coach coretour tour wizpanel textcopy"),   # and every source of app/view
    ("settings", "settings settings_ops cfgfile baseset configlist hostcfg hostcfg_io"),
    ("media", "home mediamounts mediumwait mediaui mediasniff sectors winslot media_block mediax configstart"),
    ("browser", "filemgr fm_fs fm_medium fm_setio libfiles fileops"),
    ("keys", "hotkeys rawkeys hotkeys_block keysin"),
    ("picture", "picture picmodes video hostvideo"),
    ("sound", "volume tone sound_block"),
    ("roms", "boot romfind romset roms_block romsx"),
    ("saves", "writeback writeback_crt save_block save_hw"),
    ("network", "netops netsvc nettransport httpreq hostwifi wifinet netfs"),
    ("remote", "rest restsrv restinput rpc rpccontract wsproto svcjson svc opdesc svclists"),
    ("freeze", "freeze freeze_block"),
    ("install", "instcore instfiles corefolder install_block"),
    ("bootpage", "bootcfg handover cor"),
    ("access", "hw memops engines corereport ledload iectrace"),
    ("diag", "diag bugreport power"),
])
# the tables of a desc.toml / menu.toml that name an ability, and the group that carries it (T354 D11: the build derives the blocks from these)
ABILITY = {"freeze": "freeze", "rom": "roms", "romset": "roms", "mount": "media", "media": "media", "hotkeys": "keys", "video": "picture", "pad": "lib:pad", "mouse": "lib:mouse"}
MIDDLE = ("start+loop", "service", "loader", "menu")        # T354 §1 P6: what names every block
STEM_GROUP = {}
for _g, _s in GROUPS.items():
    for _w in _s.split():
        STEM_GROUP[_w] = _g
EXTRA_STEM = {"heapcfg": "start+loop", "gitinfo": "start+loop", "libtab_table": "loader", "edid": "picture", "videomode": "picture", "lineedit": "screens", "d1541_fs": "media",
              "nano_minimal": "third party", "ovtext": "picture"}     # stems of no group of the brief, placed by the tool by where the source lives (app/video, app/edit, the drive library)
STEM_GROUP.update(EXTRA_STEM)
THIRD = "third party"
OWN = "app's own"
UNCL = "unclassified"
LIB_ARCHIVES = ("liblwip.a", "liblvgl.a", "libc.a", "libgcc.a")


def group_of(stem, archive, paths, own_stems, lib_of):
    """(group, detail) of one linked object"""
    if archive in LIB_ARCHIVES:
        return THIRD, archive[:-2]
    if stem in own_stems or stem.startswith("recovery_slot"):      # the host's blob (the recovery program's slot image) is the app's own
        return OWN, ""
    if stem in lib_of:
        return "lib:" + lib_of[stem], ""
    if stem in STEM_GROUP:
        return STEM_GROUP[stem], ""
    if stem.startswith("uic"):
        return "service", ""
    for p in paths.get(stem, ()):
        if "/app/view/" in "/" + p:
            return "screens", ""
        if p.startswith("vendor/"):
            return THIRD, "gideon"
    if stem in ("crt0", "port_asm"):
        return "start+loop", ""
    return UNCL, ""


# ---------------------------------------------------------------- the link map
SEC_RE1 = re.compile(r"^ (\S+)\s+0x([0-9a-f]+)\s+0x([0-9a-f]+)\s+(\S.*)$")
SEC_RE2 = re.compile(r"^\s+0x([0-9a-f]+)\s+0x([0-9a-f]+)\s+(\S.*)$")
NONALLOC = (".debug", ".comment", ".riscv.attributes", ".stab", ".gnu", ".line", ".symtab", ".strtab", ".shstrtab", ".note")
OUT_RE = re.compile(r"^(\.\S+|COMMON)\s+0x([0-9a-f]+)\s+0x([0-9a-f]+)")
FILL_RE = re.compile(r"^ \*fill\*\s+0x([0-9a-f]+)\s+0x([0-9a-f]+)")


def objkey(path):
    """('obj/foo.o' | 'libtrxbase.a(x.o)') -> (key, archive, member stem)"""
    m = re.match(r"^(.*?)([^/()]+\.a)\(([^)]+)\)$", path)
    if m:
        member = m.group(3)
        return os.path.basename(m.group(2)) + "(" + member + ")", os.path.basename(m.group(2)), re.sub(r"\.o$", "", member)
    return path, "", re.sub(r"\.o$", "", os.path.basename(path))


def parse_map(path):
    secs = []            # (objpath, input section name, size, output section, address)
    fill = 0
    out = None
    started = False
    pend = None
    for line in open(path, errors="replace"):
        line = line.rstrip("\n")
        if not started:
            started = line.startswith("Linker script and memory map")
            continue
        m = OUT_RE.match(line)
        if m:
            out = m.group(1)
            pend = None
            continue
        if out is None or out.startswith(NONALLOC):
            continue
        m = FILL_RE.match(line)
        if m:
            fill += int(m.group(2), 16)
            continue
        m = SEC_RE1.match(line)
        if m and not m.group(1).startswith("*"):
            if int(m.group(3), 16):
                secs.append((m.group(4).strip(), m.group(1), int(m.group(3), 16), out, int(m.group(2), 16)))
            pend = None
            continue
        if re.match(r"^ \S+$", line) and not line.strip().startswith("*"):
            pend = line.strip()
            continue
        m = SEC_RE2.match(line)
        if m and pend:
            if int(m.group(2), 16):
                secs.append((m.group(3).strip(), pend, int(m.group(2), 16), out, int(m.group(1), 16)))
            pend = None
            continue
        pend = None
    return secs, fill


def kind_of(secname):
    n = secname
    if n.startswith((".text", ".init", ".fini")):
        return "text"
    if n.startswith((".rodata", ".srodata", ".eh_frame", ".sdata2", ".gcc_except", ".rela", ".note")):
        return "rodata"
    if n.startswith((".bss", ".sbss", "COMMON", ".tbss")):
        return "bss"
    if n.startswith((".data", ".sdata", ".init_array", ".fini_array", ".preinit_array", ".tdata")):
        return "data"
    return "other"


# ---------------------------------------------------------------- binutils
def rv(tool):
    return os.environ.get("RV_PREFIX", "riscv32-unknown-elf-") + tool


def run(cmd, **kw):
    r = subprocess.run(cmd, capture_output=True, text=True, errors="replace", **kw)
    if r.returncode:
        raise SystemExit("%s: %s" % (" ".join(cmd[:3]), r.stderr.strip()[:400]))
    return r.stdout


SEC_H = re.compile(r"^\s*\[\s*(\d+)\]\s+(\S+)\s+(\S+)\s+([0-9a-f]+)\s+([0-9a-f]+)\s+([0-9a-f]+)\s+")
SYM_L = re.compile(r"^\s*\d+:\s+([0-9a-f]+)\s+(\d+)\s+(\S+)\s+(\S+)\s+(\S+)\s+(\S+)\s*(.*)$")
REL_H = re.compile(r"^Relocation section '([^']+)'")
REL_L = re.compile(r"^[0-9a-f]+\s+[0-9a-f]+\s+(\S+)\s+([0-9a-f]+)\s+(.*?)(?:\s+\+\s+[0-9a-f]+)?\s*$")


def readelf_blocks(path, flag):
    """{member key: [lines]} of `readelf -W <flag> path`; one object has the key ''"""
    txt = run([rv("readelf"), "-W", flag, path])
    blocks, cur = {}, ""
    for line in txt.splitlines():
        if line.startswith("File: "):
            cur = line[6:].strip()
            blocks.setdefault(cur, [])
            continue
        blocks.setdefault(cur, []).append(line)
    return blocks


def load_object(path, key_prefix):
    """{key: (sections{idx: (name,size)}, symbols[(name,value,size,type,bind,ndx)], relocs[(target section name, symbol name)])} of an object or an archive"""
    S, Y, R = readelf_blocks(path, "-S"), readelf_blocks(path, "-s"), readelf_blocks(path, "-r")
    out = {}
    for blk, lines in S.items():
        secs = {}
        for line in lines:
            m = SEC_H.match(line)
            if m:
                secs[int(m.group(1))] = (m.group(2), int(m.group(6), 16))
        k = key_of(blk, path, key_prefix)
        out[k] = [secs, [], []]
    for blk, lines in Y.items():
        k = key_of(blk, path, key_prefix)
        syms = []
        for line in lines:
            m = SYM_L.match(line)
            if m:
                ndx = m.group(6)
                syms.append((m.group(7).strip(), int(m.group(1), 16), int(m.group(2)), m.group(3), m.group(4), ndx))
        if k in out:
            out[k][1] = syms
    for blk, lines in R.items():
        k = key_of(blk, path, key_prefix)
        rels, tgt = [], None
        for line in lines:
            h = REL_H.match(line)
            if h:
                tgt = re.sub(r"^\.rela?", "", h.group(1)) or None
                continue
            m = REL_L.match(line)
            if m and tgt is not None and m.group(1) not in ("R_RISCV_RELAX", "R_RISCV_ALIGN"):
                name = m.group(3).strip()
                if name and name != "*ABS*":
                    rels.append((tgt, name))
        if k in out:
            out[k][2] = rels
    return out


def key_of(blk, path, prefix):
    if not blk:
        return prefix
    m = re.match(r"^.*?([^/()]+\.a)\(([^)]+)\)$", blk)
    return (os.path.basename(m.group(1)) + "(" + m.group(2) + ")") if m else blk


# ---------------------------------------------------------------- the measurement
def toml_b_libs(sdk, tomlb):
    sys.path.insert(0, os.path.join(sdk, "tools"))
    import descrec
    doc = descrec.toml_loads(open(tomlb).read())
    lib_of, own_files = {}, set()
    for lib in doc.get("library", []):
        for s in lib.get("sources", []):
            lib_of[re.sub(r"\.(cc|c)$", "", s)] = lib["name"]
    for s in doc.get("app", {}).get("sources", []):
        own_files.add(re.sub(r"\.(cc|c)$", "", s))
    return lib_of, own_files


def stem_paths(repo):
    d = collections.defaultdict(list)
    for top in ("coreapp/src", "uicore", "app", "host/app/lib", "host-app", "vendor/gideon/software", "apps"):
        for root, _, files in os.walk(os.path.join(repo, top)):
            for f in files:
                if f.endswith((".cc", ".c")):
                    d[re.sub(r"\.(cc|c)$", "", f)].append(os.path.relpath(os.path.join(root, f), repo))
    return d


def cmd_measure(a):
    app, appdir, sdk, repo = a.app, os.path.abspath(a.app_dir), os.path.abspath(a.sdk), os.path.abspath(a.repo)
    os.makedirs(a.out, exist_ok=True)
    elf, mapf, binf = [os.path.join(appdir, n) for n in ("app.elf", "app.map", "app.bin")]
    secs, fill = parse_map(mapf)
    size_out = run([rv("size"), elf]).splitlines()[-1].split()
    text, data, bss = int(size_out[0]), int(size_out[1]), int(size_out[2])
    image = os.path.getsize(binf)
    paths = stem_paths(repo)
    lib_of, own_files = toml_b_libs(sdk, a.toml_b)
    own_stems = set()
    for d in a.own_src:
        for f in os.listdir(d):
            if f.endswith((".cc", ".c")):
                own_stems.add(re.sub(r"\.(cc|c)$", "", f))
    own_stems |= own_files
    declared = set()
    for dfile in a.desc:
        for line in open(dfile):
            m = re.match(r"^\[\[?([a-z_]+)[\].]", line)
            if m and m.group(1) in ABILITY:
                declared.add(ABILITY[m.group(1)])
    # nodes: one per (object key, input section name)
    nodes, index = [], {}
    for path, name, size, out, addr in secs:
        key, arch, stem = objkey(path)
        k = (key, name)
        if k in index:
            nodes[index[k]]["size"] += size
            continue
        g, det = group_of(stem, arch, paths, own_stems, lib_of)
        index[k] = len(nodes)
        nodes.append(dict(id=len(nodes), obj=key, stem=stem, archive=arch, sec=name, out=out, size=size, kind=kind_of(name), group=g, detail=det, addr=addr,
                          src=(paths.get(stem) or [""])[0] if not arch or arch == "libtrxbase.a" else "", sym=""))
    # the relocations of every linked object
    seen, defs, per_obj = set(), {}, {}
    files = collections.OrderedDict()
    for path, name, size, out, addr in secs:
        m = re.match(r"^(.*\.a)\(", path)
        files[m.group(1) if m else path] = 1
    for f in files:
        fp = f if os.path.isabs(f) else os.path.join(appdir, f)
        if not os.path.exists(fp):
            continue
        for k, v in load_object(fp, f if not f.endswith(".a") else "").items():
            per_obj[k if f.endswith(".a") else objkey(f)[0]] = v
    # the first symbol with value 0 or the largest sized one names a node
    secsyms = {}
    for okey, (osecs, syms, rels) in per_obj.items():
        for (name, val, sz, typ, bind, ndx) in syms:
            if not ndx.isdigit() or not name:
                continue
            sname = osecs.get(int(ndx), ("", 0))[0]
            nid = index.get((okey, sname))
            if nid is None:
                continue
            if typ in ("FUNC", "OBJECT", "NOTYPE") and not name.startswith((".L", "$")):
                if bind in ("GLOBAL", "WEAK") or name not in defs:
                    defs.setdefault(name, nid) if bind == "LOCAL" else defs.__setitem__(name, defs.get(name, nid))
                if not nodes[nid]["sym"] or (sz and val == 0):
                    nodes[nid]["sym"] = name
    gdef = {}
    for okey, (osecs, syms, rels) in per_obj.items():
        for (name, val, sz, typ, bind, ndx) in syms:
            if bind in ("GLOBAL", "WEAK") and ndx.isdigit() and name:
                nid = index.get((okey, osecs.get(int(ndx), ("", 0))[0]))
                if nid is not None and name not in gdef:
                    gdef[name] = nid
    edges = set()
    unresolved = collections.Counter()
    for okey, (osecs, syms, rels) in per_obj.items():
        local = {}
        for (name, val, sz, typ, bind, ndx) in syms:
            if ndx.isdigit() and name:
                nid = index.get((okey, osecs.get(int(ndx), ("", 0))[0]))
                if nid is not None:
                    local.setdefault(name, nid)
        bysec = {}
        for i, (n, s) in osecs.items():
            if (okey, n) in index:
                bysec.setdefault(n, index[(okey, n)])
        for (tsec, name) in rels:
            src = index.get((okey, tsec))
            if src is None:
                continue
            dst = local.get(name)
            if dst is None:
                dst = bysec.get(name)
            if dst is None:
                dst = gdef.get(name)
            if dst is None:
                dst = gdef.get("__wrap_" + name)          # the linker's --wrap of malloc, free, ...
            if dst is None:
                if not name.startswith(".L"):
                    unresolved[name] += 1
                continue
            if dst != src:
                edges.add((src, dst))
    adj = collections.defaultdict(list)
    for s, d in edges:
        adj[s].append(d)
    # roots
    entry = [n["id"] for n in nodes if n["sec"] == ".text.crt0"] or [n["id"] for n in nodes if n["stem"] == "crt0"]
    ctors = [n["id"] for n in nodes if n["sec"].startswith((".init_array", ".fini_array", ".preinit_array"))]
    ctor_ids = {d for s_, d in edges if s_ in set(ctors)} | {n["id"] for n in nodes if n["sec"].startswith(".text.startup._GLOBAL__sub_I_")}
    for n in nodes:
        n["ctor"] = n["id"] in ctor_ids

    def walk(roots, stop=lambda i: False, skip=()):
        got, todo = set(), list(roots)
        while todo:
            i = todo.pop()
            if i in got or i in skip:
                continue
            got.add(i)
            if stop(i) and i not in roots:
                continue
            todo.extend(adj.get(i, ()))
        return got

    full = walk(entry + ctors)
    app_roots = [n["id"] for n in nodes if n["group"] == OWN or n["group"].startswith("lib:")]
    mid = lambda i: nodes[i]["group"] in MIDDLE
    by_app = walk(app_roots, stop=mid)
    by_entry = walk(entry)
    for n in nodes:
        i = n["id"]
        n["reach"] = "app" if i in by_app else "middle" if i in by_entry else "ctor" if i in full else "none"
    # the constructors: what each keeps that nothing else reaches
    ctor_report = []
    for cid in sorted(ctor_ids):
        c = nodes[cid]
        rest = walk(entry + [x for x in ctor_ids if x != cid])
        mine = walk([cid])
        excl = mine - rest
        ctor_report.append(dict(ctor=c["sym"] or c["sec"], obj=c["obj"], group=c["group"], size=c["size"],
                                reaches_bytes=sum(nodes[i]["size"] for i in mine if nodes[i]["kind"] != "bss"),
                                exclusive_bytes=sum(nodes[i]["size"] for i in excl if nodes[i]["kind"] != "bss"),
                                exclusive_bss=sum(nodes[i]["size"] for i in excl if nodes[i]["kind"] == "bss"),
                                exclusive_by_group={g: sum(nodes[i]["size"] for i in excl if nodes[i]["group"] == g and nodes[i]["kind"] != "bss") for g in sorted({nodes[i]["group"] for i in excl})}))
    # figures
    flash = lambda n: n["kind"] != "bss"
    per_group = collections.OrderedDict()
    per_file = collections.OrderedDict()
    for n in nodes:
        g = per_group.setdefault(n["group"], dict(files=set(), text=0, rodata=0, data=0, bss=0, other=0, reach=collections.Counter(), reach_bss=collections.Counter()))
        g["files"].add(n["obj"])
        g[n["kind"]] += n["size"]
        (g["reach_bss"] if n["kind"] == "bss" else g["reach"])[n["reach"]] += n["size"]
        f = per_file.setdefault(n["obj"], dict(group=n["group"], detail=n["detail"], text=0, rodata=0, data=0, bss=0, other=0, src=n["src"]))
        f[n["kind"]] += n["size"]
    flash_sum = sum(n["size"] for n in nodes if flash(n))
    reach_flash = sum(n["size"] for n in nodes if flash(n) and n["id"] in full)
    gaps = sorted((n for n in nodes if flash(n) and n["id"] not in full), key=lambda n: -n["size"])[:25]
    cover = dict(image_bytes=image, attributed_flash_bytes=flash_sum, fill_bytes=fill, merged_strings_overcount=flash_sum + fill - image,
                 reached_flash_bytes=reach_flash, reached_pct_of_attributed=round(100.0 * reach_flash / max(1, flash_sum), 2),
                 reached_pct_of_image=round(100.0 * reach_flash / max(1, image), 2), nodes=len(nodes), edges=len(edges),
                 unresolved_reference_names=len(unresolved), unresolved_top=unresolved.most_common(15),
                 unreached=[dict(obj=n["obj"], sec=n["sec"], sym=n["sym"], size=n["size"], group=n["group"]) for n in gaps],
                 unreached_flash_bytes=sum(n["size"] for n in nodes if flash(n) and n["id"] not in full))
    for g in per_group.values():
        g["files"] = len(g["files"])
        g["flash"] = g["text"] + g["rodata"] + g["data"] + g["other"]
        g["reach"] = {k: g["reach"].get(k, 0) for k in ("app", "middle", "ctor", "none")}
        g["reach_bss"] = {k: g["reach_bss"].get(k, 0) for k in ("app", "middle", "ctor", "none")}
    res = dict(app=app, sdk=open(os.path.join(sdk, "VERSION")).read().split("\n")[0], sdk_commit=next((l.split()[1] for l in open(os.path.join(sdk, "VERSION")) if l.startswith("commit")), ""),
               size=dict(text=text, data=data, bss=bss, image_bytes=image, elf_bytes=os.path.getsize(elf)),
               groups=per_group, files=per_file, coverage=cover, constructors=ctor_report,
               middle_groups=list(MIDDLE), declared_abilities=sorted(declared), desc_files=[os.path.basename(x) for x in a.desc], unclassified=sorted({n["stem"] for n in nodes if n["group"] == UNCL}))
    json.dump(res, open(os.path.join(a.out, app + ".json"), "w"), indent=1, default=list)
    json.dump(dict(app=app, nodes=[{k: n[k] for k in ("id", "sym", "size", "kind", "group", "obj", "src", "sec", "reach", "ctor")} for n in nodes],
                   edges=sorted(edges), roots=dict(entry=entry, init_array=ctors)), open(os.path.join(a.out, app + ".graph.json"), "w"))
    open(os.path.join(a.out, app + ".txt"), "w").write(render(res))
    print(render(res))


# ---------------------------------------------------------------- table, compare
def k(n):
    return "{:,}".format(n)


# T354 D5 (a proposal, not binding): where a group belongs. kernel: in every app; shared: host and cores, when used; core: only a core uses it
ROLE = {"start+loop": "kernel", "service": "kernel", "keys": "core", "screens": "kernel", "menu": "kernel", "record": "kernel", "loader": "shared", "settings": "shared", "browser": "shared",
        "picture": "shared", "network": "shared", "remote": "shared", "media": "core", "roms": "core", "saves": "core", "freeze": "core", "sound": "core", "install": "core",
        "bootpage": "core", "access": "core", "diag": "kernel", THIRD: "kernel", OWN: "app", UNCL: "?"}


def render(r):
    out = ["== %s on SDK %s (commit %s)" % (r["app"], r["sdk"], r["sdk_commit"]),
           "image in the flash %s bytes; text %s, data %s, bss %s (bss is RAM only)" % (k(r["size"]["image_bytes"]), k(r["size"]["text"]), k(r["size"]["data"]), k(r["size"]["bss"])),
           "", "%-14s %5s %10s %10s %10s %10s | %10s %10s %10s %10s" % ("group", "files", "flash", "text", "rodata", "data+", "via app", "via middle", "ctor only", "no walk")]
    for g, v in sorted(r["groups"].items(), key=lambda kv: -kv[1]["flash"]):
        out.append("%-14s %5d %10s %10s %10s %10s | %10s %10s %10s %10s" % (g, v["files"], k(v["flash"]), k(v["text"]), k(v["rodata"]), k(v["data"] + v["other"]),
                                                                          k(v["reach"]["app"]), k(v["reach"]["middle"]), k(v["reach"]["ctor"]), k(v["reach"]["none"])))
    tot = sum(v["flash"] for v in r["groups"].values())
    out.append("%-14s %5s %10s" % ("sum", "", k(tot)))
    c = r["coverage"]
    out += ["", "coverage: %s of %s attributed flash bytes (%s%%) are reached from _start and the init_array; fill %s, string constants counted before the linker merged equal ones %s; %s nodes, %s edges, %s names unresolved" % (
        k(c["reached_flash_bytes"]), k(c["attributed_flash_bytes"]), c["reached_pct_of_attributed"], k(c["fill_bytes"]), k(c["merged_strings_overcount"]), k(c["nodes"]), k(c["edges"]), k(c["unresolved_reference_names"]))]
    out.append("constructors (init_array): %d; bytes only they keep: %s" % (len(r["constructors"]), k(sum(x["exclusive_bytes"] for x in r["constructors"]))))
    e = r.get("emu")
    if e:
        ks = [int(x.get("key_to_screen_ms") or (int(x["update_ms"]) + int(x["render_flush_ms"]))) for x in e["keys"]]
        out.append("emulator (emulated ms, not board time): first menu %s, heap free at start %s, at the menu %s; 10 keys, update+render+flush ms: %s" % (
            e.get("first_menu_ms"), k(e["heap_free_start"]) if e.get("heap_free_start") else "(host: %s at UI start)" % k(e.get("heap_free_ui", 0)), k(e["heap_free_menu_up"]) if e.get("heap_free_menu_up") else "-", " ".join(str(x) for x in ks)))
    # carried and not needed: the groups of D5's core-only role in an app that is no core (the host), and the abilities a core's TOML does not declare
    g = r["groups"]
    if r["app"] == "host":
        core_only = {n: v for n, v in g.items() if ROLE.get(n) == "core"}
        out.append("D5 core-only groups in this app (flash bytes, of them used by its own code): " + ", ".join("%s %s (%s)" % (n, k(v["flash"]), k(v["reach"]["app"])) for n, v in sorted(core_only.items(), key=lambda kv: -kv[1]["flash"])))
        out.append("  sum %s bytes; the init_array of uiapp, restsrv and others keeps: %s" % (k(sum(v["flash"] for v in core_only.values())), ", ".join("%s %s" % (c["obj"], k(c["exclusive_bytes"])) for c in sorted(r["constructors"], key=lambda c: -c["exclusive_bytes"])[:3])))
    else:
        undecl = {n: g[n] for n in ("freeze", "roms", "media", "keys", "picture") if n in g and n not in r.get("declared_abilities", [])}
        out.append("abilities the TOML declares (%s): %s; carried without one: %s" % (", ".join(r.get("desc_files", [])), ", ".join(r.get("declared_abilities", [])) or "none",
                   ", ".join("%s %s" % (n, k(v["flash"])) for n, v in undecl.items()) or "none"))
        opt = {n: g[n] for n in ("sound", "saves", "install", "remote", "network", "browser", "access", "diag", "bootpage") if n in g}
        out.append("groups a TOML does not name (the cut decides): " + ", ".join("%s %s" % (n, k(v["flash"])) for n, v in sorted(opt.items(), key=lambda kv: -kv[1]["flash"])))
    return "\n".join(out) + "\n"


def cmd_table(a):
    for f in a.files:
        print(render(json.load(open(f))))


def cmd_compare(a):
    b, c = json.load(open(a.before)), json.load(open(a.after))
    print("== %s: %s -> %s" % (b["app"], b["sdk_commit"], c["sdk_commit"]))
    for key in ("image_bytes", "text", "data", "bss"):
        print("  %-12s %12s -> %12s  %+d" % (key, k(b["size"][key]), k(c["size"][key]), c["size"][key] - b["size"][key]))
    names = sorted(set(b["groups"]) | set(c["groups"]), key=lambda g: -(b["groups"].get(g, {}).get("flash", 0)))
    print("  %-14s %10s %10s %9s | via app / middle / ctor after" % ("group", "before", "after", "diff"))
    for g in names:
        x, y = b["groups"].get(g, {}).get("flash", 0), c["groups"].get(g, {}).get("flash", 0)
        ry = c["groups"].get(g, {}).get("reach", {})
        print("  %-14s %10s %10s %+9d | %s / %s / %s" % (g, k(x), k(y), y - x, k(ry.get("app", 0)), k(ry.get("middle", 0)), k(ry.get("ctor", 0))))
    fb, fc = b["files"], c["files"]
    gone = sorted(set(fb) - set(fc), key=lambda f: -sum(fb[f][t] for t in ("text", "rodata", "data")))
    new = sorted(set(fc) - set(fb))
    print("  files left the link: %d (%s bytes), new: %d" % (len(gone), k(sum(fb[f][t] for f in gone for t in ("text", "rodata", "data"))), len(new)))
    for f in gone[:15]:
        print("    - %-34s %-12s %s" % (f, fb[f]["group"], k(sum(fb[f][t] for t in ("text", "rodata", "data")))))
    print("  constructors: %d -> %d" % (len(b["constructors"]), len(c["constructors"])))
    if "emu" in b and "emu" in c:
        for key in ("first_menu_ms", "heap_free_start", "heap_free_ui", "heap_free_menu_up"):
            print("  emu %-18s %s -> %s" % (key, b["emu"].get(key), c["emu"].get(key)))
        kb, kc = [x for x in b["emu"]["keys"]], [x for x in c["emu"]["keys"]]
        print("  emu key ms (update+render+flush): %s -> %s" % ([int(x["update_ms"]) + int(x["render_flush_ms"]) for x in kb], [int(x["update_ms"]) + int(x["render_flush_ms"]) for x in kc]))


# ---------------------------------------------------------------- the emulator (Mac, ue2emu)
KEYS10 = ["down", "down", "down", "f3", "down", "f5", "down", "f8", "down", "f1"]     # the fixed list of the key times
PHASE = re.compile(r"^\[t\+(\d+) ms\] (.*)")
HOSTKEY = re.compile(r"\[host\] key (\w+) \((\d+) queued\): update (\d+) ms, render\+flush (\d+) ms, key to screen (\d+) ms, area (\d+) px")
COREKEY = re.compile(r"\[core\] menu: (\d+) key\(s\), update (\d+) ms, render\+flush (\d+) ms")


def elf_symbol(path, name):
    import struct
    d = open(path, "rb").read()
    shoff, = struct.unpack_from("<I", d, 0x20)
    shentsize, shnum, _ = struct.unpack_from("<HHH", d, 0x2e)
    secs = [struct.unpack_from("<IIIIIIIIII", d, shoff + i * shentsize) for i in range(shnum)]
    for s in secs:
        if s[1] == 2:
            st = secs[s[6]]
            for i in range(s[5] // 16):
                n, v, sz, info, oth, sh = struct.unpack_from("<IIIBBH", d, s[4] + i * 16)
                e = d.index(b"\0", st[4] + n)
                if d[st[4] + n:e].decode() == name:
                    return v
    return None


class Gdb:
    """just enough of the remote protocol to read a word while the emulated machine stands"""
    def __init__(self, port):
        import socket, time
        for _ in range(100):
            try:
                self.s = socket.create_connection(("127.0.0.1", port), timeout=5)
                break
            except OSError:
                time.sleep(0.1)
        else:
            raise SystemExit("no gdb stub on port %d" % port)
        self.s.settimeout(30)

    def pkt(self, data):
        self.s.sendall(("$%s#%02x" % (data, sum(data.encode()) & 255)).encode())

    def read(self):
        buf = b""
        while True:
            c = self.s.recv(1)
            if not c:
                return buf.decode(errors="replace")
            buf += c
            m = re.search(rb"\$([^#]*)#..$", buf)
            if m:
                self.s.sendall(b"+")
                return m.group(1).decode(errors="replace")

    def cont(self):
        self.pkt("c")

    def word(self, addr):
        self.s.sendall(b"\x03")
        self.read()                       # the stop reply
        self.pkt("m%x,4" % addr)
        r = self.read()
        while r.startswith("T") or r.startswith("S"):
            r = self.read()
        return int.from_bytes(bytes.fromhex(r), "little")


def free_port():
    import socket
    s = socket.socket()
    s.bind(("127.0.0.1", 0))
    p = s.getsockname()[1]
    s.close()
    return p


OPS_KEY = "trx_MadeUpKeyForTheTestsNotARealOne01234"      # the access key of the emulated board, made up


def put_key(flash, key):
    """The board's access key in the emulated flash, where the host stores it (/Flash/trx/ui.token, T360 D17); a flash that is not there yet is made, erased."""
    import subprocess, sys
    if not os.path.exists(flash):
        open(flash, "wb").write(b"\xFF" * (16 << 20))
    src = flash + ".key"
    open(src, "w").write(key + "\n")
    tool = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "tests", "updater", "fatwrite.py")
    subprocess.run([sys.executable, "-I", tool, "put", flash, "trx/ui.token", src], stdout=subprocess.DEVNULL, check=True)


def rest_export(port, deadline, key):
    """The operations and states the running application registers, read through its REST service (GET /v1/ops, /v1/state, paged by "next") on the forwarded TCP 80, as the lines
    tools of the TRX64U repository (software/trx64u/tools/emu_ops.py, base/ops_trx64u.txt) write them: `op<TAB>name<TAB>arg:type:lo:hi:maxlen:label|label...`, then `state<TAB>name`, in the server's order.
    No connection yet and 503 "starting" are waited out; `key` is the board's access key (T360 D17), put into the flash before the run."""
    import time, urllib.request, urllib.error, http.client
    base = "http://127.0.0.1:%d" % port
    opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))

    def call(method, path):
        url = base + path + ("&" if "?" in path else "?") + "t=" + key
        while True:
            try:
                with opener.open(urllib.request.Request(url, data=b"" if method == "POST" else None, method=method), timeout=20) as r:
                    st, body = r.status, r.read()
            except urllib.error.HTTPError as e:
                st, body = e.code, e.read()
            except (OSError, http.client.HTTPException):
                st, body = None, b""
            if st == 503 or st is None:
                if time.time() > deadline:
                    raise SystemExit("rest: %s %s: %s after the deadline" % (method, path, st))
                time.sleep(0.5)
                continue
            if st != 200:
                raise SystemExit("rest: %s %s: %s %s" % (method, path, st, body[:200]))
            return body

    def paged(path, key):
        out, frm = [], 0
        while frm is not None:
            d = json.loads(call("GET", "%s?from=%d" % (path, frm)))
            out += d[key]
            frm = d["next"]
        return out

    def argtext(a):
        t, lo, hi, ml, lab = a["type"], 0, 0, 0, ""
        if t == "int":
            lo, hi = a["min"], a["max"]
        elif t == "bool":
            hi = 1
        elif t == "enum":
            hi, lab = len(a["labels"]) - 1, "|".join(a["labels"])
        elif t in ("string", "path", "slot"):
            ml = a["maxlen"]
        return "%s:%s:%d:%d:%d:%s" % (a["name"], t, lo, hi, ml, lab)
    ops, states = paged("/v1/ops", "ops"), paged("/v1/state", "state")
    return ["\t".join(["op", o["name"]] + [argtext(a) for a in o["args"]]) for o in ops] + ["state\t%s" % x["name"] for x in states]


def cmd_opsdiff(a):
    """the list of operations and states of two emu runs (`emu --ops FILE`) is the same line for line, in the same order; exit 1 when not. Prints the counts and every line that differs"""
    b, c = open(a.before).read().splitlines(), open(a.after).read().splitlines()
    cnt = lambda l: "%d ops, %d states" % (sum(1 for x in l if x.startswith("op\t")), sum(1 for x in l if x.startswith("state\t")))
    if b == c:
        print("%s: the same list, %s (%d lines)" % (a.app, cnt(b), len(b)))
        return
    print("%s: DIFFERENT: before %s, after %s" % (a.app, cnt(b), cnt(c)))
    for x in b:
        if x not in c:
            print("  - " + x)
    for x in c:
        if x not in b:
            print("  + " + x)
    if sorted(b) == sorted(c):
        print("  (the same lines in another order)")
    raise SystemExit(1)


def cmd_emu(a):
    """start APP in ue2emu, press the fixed keys, write OUT/<app>.emu.json: times are the emulator's (emulated milliseconds), never the board's"""
    import glob, shutil, subprocess, threading, time, tempfile
    app, out = a.app, os.path.abspath(a.out)
    w = tempfile.mkdtemp(prefix="sdkmeasure_")
    if a.ops:                                                # the list of operations runs on a network of its own: its pictures and log are not the key walk's (they stay in the work directory)
        out = os.path.join(w, "out")
    os.makedirs(out, exist_ok=True)
    ue = a.ue2emu or os.path.expanduser("~/Development/u64-emulator/target/release/ue2emu")
    ctl = []
    base = [ue, "run", "--headless", "--speed", "max"]
    rport = free_port() if a.ops else None
    if rport:
        base += ["--net", "user", "--hostfwd", "tcp:127.0.0.1:%d:80" % rport]
    if app == "host":
        if a.ops:                                            # the key goes into a copy, not into the kit's flash
            shutil.copyfile(a.flash, os.path.join(w, "flash.bin"))
            a.flash = os.path.join(w, "flash.bin")
        base += ["--board", "c64u", "--caps", "24E40226", "--trx-io=on", "--icap", "--firmware", a.elf, "--roms", a.roms, "--flash", a.flash]
        ctl += ["wait 15000", "png %s/%s-first.png" % (out, app)]
        opened = "[host]"
    else:
        stick = os.path.join(w, "stick")
        cid = a.core_id
        if a.stick_in:                                       # the stick of an earlier run (a restart, a power cycle: the files the first run left, the .cor and the ROMs put again below)
            shutil.copytree(a.stick_in, stick)
        os.makedirs(os.path.join(stick, "cores", cid, "roms"), exist_ok=True)
        shutil.copy(a.cor, os.path.join(stick, "cores", cid + ".cor"))
        for pair in (a.put or "").split(","):                # an image made up for the walk (no ROM or disk image is in a repository): SRC=PATH on the stick
            if pair:
                src, dst = pair.split("=")
                os.makedirs(os.path.dirname(os.path.join(stick, dst)) or stick, exist_ok=True)
                shutil.copyfile(src, os.path.join(stick, dst))
        sys.path.insert(0, os.path.join(a.sdk, "tools"))
        if app != "trx64u":                                  # a core of trx64-mc (the VIC-20 and every other): the repository's tools/ue2emu_core.py knows the machine
            env = dict(os.environ, SDK_TOOLS=os.path.join(a.sdk, "tools"))
            facts = subprocess.run([sys.executable, "-I", os.path.join(a.core_repo, "tools/ue2emu_core.py"), "direct", cid, a.cor], capture_output=True, text=True, env=env)
            if facts.returncode:
                raise SystemExit(facts.stderr[-500:])
            import shlex
            f = dict(x.split("=", 1) for x in shlex.split(facts.stdout) if "=" in x)
            subprocess.run([sys.executable, "-I", os.path.join(a.core_repo, "tools/ue2emu_core.py"), "roms", cid, os.path.join(stick, f["rom_dir"])], capture_output=True, env=env, check=True)
            prof = os.path.join(w, "ue2emu.toml")
            open(prof, "w").write("".join(l for l in re.split(r"(?m)^(?=\[)", open(f["prof"]).read()) if not l.startswith("[round]")))
            fw = os.path.join(w, "app.elf")
            subprocess.run([sys.executable, "-I", os.path.join(a.core_repo, "tools/ue2emu_core.py"), "firmware", a.cor, a.elf, fw], capture_output=True, env=env, check=True)
            base += ["--board", "c64u", "--trx-io=on", "--c64", "none", "--core", prof, "--firmware", fw, "--roms", a.roms, "--flash", os.path.join(w, "flash.bin"), "--usb-dir", stick, "--usb-dir-work", os.path.join(w, "usbwork")]
            menu = ["hold %s" % f["hold"], "wait 300", "restore", "wait 300", "release %s" % f["hold"]] if f.get("hold") else ["button"]
            stick_fw = fw
        else:   # trx64u: the harness of its repository (tools/emu_ops.py) knows the machine
            sys.path.insert(0, os.path.join(a.core_repo, "tools"))
            import emu_ops
            man, recs, cor = emu_ops.read_cor(a.cor)
            emu_ops.run_image(a.elf, man, recs[3], w)            # writes w/app.elf: the link's ELF with the .cor's heap word
            fw = os.path.join(w, "app.elf")
            roms = os.path.join(w, "roms")
            shutil.copytree(a.roms, roms)
            for src, dst in emu_ops.CORE_ROMS:
                shutil.copyfile(os.path.join(roms, src), os.path.join(stick, "cores", cid, "roms", dst))
            base += list(emu_ops.BOARD) + ["--firmware", fw, "--roms", roms, "--c64-roms", roms, "--flash", os.path.join(w, "flash.bin"),
                                          "--usb-dir", stick, "--usb-dir-work", os.path.join(w, "usbwork"), "--handover", "path=/Usb0/cores/%s.cor,core=%s,id=%s,version=%s" % (cid, man["name"], cid, man["version"])]
            menu = ["button"]
        for pair in (a.dup or "").split(","):                # a second file of the same size in the core's roms folder, so that a ROM role has a file to choose besides Auto
            if pair:
                src, dst = pair.split("=")
                shutil.copyfile(os.path.join(stick, "cores", cid, "roms", src), os.path.join(stick, "cores", cid, "roms", dst))
        for nm in (a.drop or "").split(","):                 # a start with a ROM missing: the core's own roms folder lacks these files (the block `roms`: the wait screen)
            for fn in (glob.glob(os.path.join(stick, "cores", cid, "roms", nm))) if nm else []:
                os.remove(fn)
        if a.walk and a.early:                               # the walk is the whole script, from the power on (no wait for the start or the menu): a start that does not come up
            menu = []
        else:
            ctl += ["expect-console \"phase boot_start returned\" 120000", "wait 3000", "png %s/%s-start.png" % (out, app)] + menu + ["expect-console \"[core] menu open\" 30000", "wait 2500", "png %s/%s-menu.png" % (out, app)]
        opened = "[core]"
    if a.ops:                                                # the list of operations: no keys, the run waits for the export and is stopped by it
        ctl += ["wait 3000000"]
        put_key(os.path.join(w, "flash.bin"), OPS_KEY)
    elif a.walk:                                             # a walk of its own (one script line per line of the file; `png NAME` writes OUT/<app>-NAME.png): the hotkey walk of the block `hotkeys` is one
        for ln in open(a.walk).read().splitlines():
            ln = ln.strip()
            if ln and not ln.startswith("#"):
                ctl.append("png %s/%s-%s.png" % (out, app, ln[4:].strip()) if ln.startswith("png ") else ln)
    else:
        for i, key in enumerate(KEYS10):
            ctl += ["key %s" % key, "wait 1500", "png %s/%s-key%02d-%s.png" % (out, app, i + 1, key)]
        ctl += ["png %s/%s-after-keys.png" % (out, app), "wait 500", "quit"]
    cf = os.path.join(w, "run.ctl")
    open(cf, "w").write("\n".join(ctl) + "\n")
    gp = free_port()
    cmd = base + ["--script", cf, "--max-seconds", "400", "--gdb", "127.0.0.1:%d" % gp]
    # the stop for the heap: when the log shows the menu is up (the core) or the keys are done (the host); the emulator waits at reset until the debugger lets it go
    log = open(os.path.join(out, app + ".emu.log"), "w")
    pr = subprocess.Popen(["nice", "-n", "15"] + cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, cwd=w)
    g = Gdb(gp)
    g.cont()
    lines, heap_menu, heap_end = [], None, None
    exp = {}
    if rport:
        import threading as _th

        def _export():
            try:
                exp["lines"] = rest_export(rport, time.time() + 400, OPS_KEY)
            except BaseException as e:
                exp["err"] = str(e)
            pr.kill()
        started = [False]
    sym = elf_symbol(a.elf, "xFreeBytesRemaining")
    t0 = time.time()
    for raw in pr.stdout:
        line = raw.decode(errors="replace").replace("\0", "").rstrip()
        lines.append(line)
        log.write(line + "\n")
        if heap_menu is None and ((opened == "[core]" and "[core] menu open" in line) or (opened == "[host]" and "first menu frame shown" in line)):
            time.sleep(0.2)
            heap_menu = g.word(sym) if sym else None
            g.cont()
        if rport and not started[0] and ((opened == "[core]" and "[core] menu open" in line) or (opened == "[host]" and "first menu frame shown" in line)):
            started[0] = True
            _th.Thread(target=_export, daemon=True).start()
        if time.time() - t0 > 420:
            pr.kill()
            break
    pr.wait()
    log.close()
    if app != "host":                                        # the files the run left on the stick (the image after the guest wrote to it, the .cfg), compared byte for byte by the caller
        for pat in (a.keep or "").split(","):
            for fn in glob.glob(os.path.join(stick, pat)) if pat else []:
                if os.path.isfile(fn):
                    shutil.copyfile(fn, os.path.join(out, "kept-" + os.path.relpath(fn, stick).replace("/", "_")))
        if a.stick_out:
            shutil.rmtree(a.stick_out, ignore_errors=True)
            shutil.copytree(stick, a.stick_out)
    if rport:
        if "lines" not in exp:
            raise SystemExit("ops: no list (%s); log %s" % (exp.get("err", "the menu did not open"), os.path.join(out, app + ".emu.log")))
        open(a.ops, "w").write("\n".join(exp["lines"]) + "\n")
        print("%s: %d ops, %d states -> %s" % (app, sum(1 for x in exp["lines"] if x.startswith("op\t")), sum(1 for x in exp["lines"] if x.startswith("state\t")), a.ops))
        shutil.rmtree(w, ignore_errors=True)
        return
    res = dict(app=app, emulated_times=True, note="times are the emulator's emulated milliseconds (--clocks-per-insn 4), not the board's", heap_free_menu_up=heap_menu)
    ph = {}
    for l in lines:
        m = PHASE.match(l)
        if m:
            ph[re.sub(r"^phase ", "", m.group(2))[:60]] = int(m.group(1))
        m = re.search(r"heap 0x[0-9A-F]+ \+ 0x[0-9A-F]+ = 0x[0-9A-F]+ .*?, (\d+) free", l)
        if m:
            res["heap_free_start"] = int(m.group(1))
        m = re.search(r"heap free (\d+)$", l)
        if m and "heap_free_ui" not in res:
            res["heap_free_ui"] = int(m.group(1))
        m = re.search(r"\[core\] menu open (\d+) ms after the request", l)
        if m:
            res["menu_open_ms_after_request"] = int(m.group(1))
    res["phases_ms"] = ph
    if app == "host":
        res["first_menu_ms"] = next((v for k2, v in ph.items() if k2.startswith("first menu frame shown")), None)
        res["keys"] = [dict(zip(("key", "queued", "update_ms", "render_flush_ms", "key_to_screen_ms", "area_px"), m.groups())) for m in map(HOSTKEY.search, lines) if m]
    else:
        res["boot_start_ms"] = next((v for k2, v in ph.items() if k2.startswith("boot_start returned")), None)
        res["keys"] = [dict(zip(("keys", "update_ms", "render_flush_ms"), m.groups())) for m in map(COREKEY.search, lines) if m]
    if app != "host" and res.get("boot_start_ms") is not None and res.get("menu_open_ms_after_request") is not None:
        res["first_menu_ms"] = res["boot_start_ms"] + 3000 + (300 if len(menu) > 1 else 0) + res["menu_open_ms_after_request"]    # the script waits 3000 ms after boot_start, then the hotkey (300 ms) or the button
    json.dump(res, open(os.path.join(out, app + ".emu.json"), "w"), indent=1)
    rj = os.path.join(out, app + ".json")
    if os.path.exists(rj):                                  # the figures of `measure` carry the emulator's too, so one file compares
        full = json.load(open(rj))
        full["emu"] = {k2: v for k2, v in res.items() if k2 != "phases_ms"}
        json.dump(full, open(rj, "w"), indent=1)
    print(json.dumps({k2: v for k2, v in res.items() if k2 not in ("phases_ms",)}, indent=1))
    shutil.rmtree(w, ignore_errors=True)



def png_rows(path):
    import zlib, struct
    b = open(path, "rb").read()
    pos, idat, w, h, ct = 8, b"", 0, 0, 2
    while pos < len(b):
        n, t = struct.unpack(">I4s", b[pos:pos + 8])
        d = b[pos + 8:pos + 8 + n]
        if t == b"IHDR":
            w, h = struct.unpack(">II", d[:8])
            ct = d[9]
        if t == b"IDAT":
            idat += d
        pos += 12 + n
    bpp = {2: 3, 6: 4, 0: 1}.get(ct, 3)
    raw = zlib.decompress(idat)
    st = w * bpp + 1
    rows, prev = [], bytearray(w * bpp)
    for y in range(h):
        f, line = raw[y * st], bytearray(raw[y * st + 1:(y + 1) * st])
        for x in range(len(line)):
            a = line[x - bpp] if x >= bpp else 0
            up = prev[x]
            c = prev[x - bpp] if x >= bpp else 0
            if f == 1:
                line[x] = (line[x] + a) & 255
            elif f == 2:
                line[x] = (line[x] + up) & 255
            elif f == 3:
                line[x] = (line[x] + ((a + up) >> 1)) & 255
            elif f == 4:
                p_ = a + up - c
                pa, pb, pc = abs(p_ - a), abs(p_ - up), abs(p_ - c)
                line[x] = (line[x] + (a if pa <= pb and pa <= pc else up if pb <= pc else c)) & 255
        rows.append(bytes(line))
        prev = line
    return w, h, rows


def cmd_pics(a):
    """the key-walk pictures of two emu runs (OUT/<app>-key*.png of each) are the same, pixel for pixel; exit 1 when one differs"""
    names = sorted(f for f in os.listdir(a.before) if f.endswith(".png") and f.startswith(a.app))
    other = sorted(f for f in os.listdir(a.after) if f.endswith(".png") and f.startswith(a.app))
    if names != other:
        print("DIFF: the pictures are not the same set: %d / %d" % (len(names), len(other)))
        sys.exit(1)
    bad = 0
    for n in names:
        wa, ha, ra = png_rows(os.path.join(a.before, n))
        wb, hb, rb = png_rows(os.path.join(a.after, n))
        if (wa, ha) != (wb, hb):
            print("DIFF %s: size %dx%d / %dx%d" % (n, wa, ha, wb, hb))
            bad += 1
            continue
        diff = sum(1 for y in range(ha) if ra[y] != rb[y])
        if diff:
            bad += 1
            print("DIFF %s: %d rows differ" % (n, diff))
    print("%s %s: %d pictures, %d differ" % ("SAME" if not bad else "DIFF", a.app, len(names), bad))
    sys.exit(1 if bad else 0)


def cmd_cor(a):
    """a .cor of the link with a stand-in bitstream (the emulator reads neither): the packer's own checks run, the bitstream's IDCODE is the XC7A50T's"""
    import struct
    bit = os.path.join(os.path.dirname(os.path.abspath(a.out)), "standin.bit")
    open(bit, "wb").write(b"\xff" * 32 + bytes.fromhex("aa995566") + struct.pack(">II", 0x30018001, 0x0362C093) + struct.pack(">II", 0x30008001, 0x0000000D) + b"\0" * 4096)
    py = [sys.executable, "-I", os.path.join(a.sdk, "tools", "cor_pack.py"), "pack-large", "-o", a.out, "--bit", bit, "--app", a.bin, "--heap", "0", "--bit-commit", "00000000", "--app-commit", "measure"]
    if a.app == "vc20":
        d = os.path.join(a.repo, "cores/vc20/app")
        py += ["--id", "vc20", "--name", "VIC-20", "--version", "0.0.0", "--sizes", d + "/sdk.toml", "--desc", d + "/desc.toml", "--icon", os.path.join(a.repo, "cores/vc20/logo/icon.rgb565")]
    else:
        h = os.path.join(a.repo, "software/trx64u")
        py += ["--id", "trx64u", "--name", "TRX64U", "--version", "0.0.0", "--sizes", h + "/app/toml_b.toml", "--icon", h + "/base/icon.rgb565", "--desc", h + "/base/menu.toml", "--desc", h + "/base/desc.toml"]
    sh(py)
    sh([sys.executable, "-I", os.path.join(a.sdk, "tools", "cor_pack.py"), "check", a.out], stdout=subprocess.DEVNULL)

# ---------------------------------------------------------------- build (the builder)
HOST = os.environ.get("SDK_MEASURE_HOST", "builder")
IMAGE = os.environ.get("SDK_MEASURE_IMAGE", "u64-build-env:ci")

RECIPES = {
    "vc20": """
A=/w/src/cores/vc20/app; B=/w/out/vc20; mkdir -p $B/app
amaps=(); [ -z "$(ls $A/*.map.toml 2>/dev/null)" ] || amaps=(--maps $A)
python3 -I $S/tools/descrec.py compile $A/desc.toml $B/desc.bin --maps $S/maps "${amaps[@]}" --sizes $A/sdk.toml >/dev/null
python3 -I $S/tools/app_build.py build --sdk $S --toml-b $A/sdk.toml --out $B/app --src $A/lib --record $B/desc.bin "${amaps[@]}"
""",
    "trx64u": """
H=/w/src/software/trx64u; A=/w/out/trx64u/app; TB=$H/app/toml_b.toml; mkdir -p $A
python3 -I - $S/tools $TB $A/desc.bin $H/base/menu.toml $H/base/desc.toml <<'PY'
import sys
sys.path.insert(0, sys.argv[1])
import descrec
descrec.apply_sizes(descrec.toml_loads(open(sys.argv[2]).read()).get("sizes", {}))
open(sys.argv[3], "wb").write(descrec.compile_files([(f, open(f).read()) for f in sys.argv[4:]]))
PY
python3 -I $H/base/setlists.py $S/tools $H/base/menu.toml $A/setlists.h
python3 -I $H/ring/twfont.py /w/src/designs/c64_basic/mem/ovl_font8.mem $A/twfont.h
printf '#define TRX64U_CORE_VERSION "%s"\\n' measure > $A/corever.h
python3 -I $S/tools/app_build.py build --sdk $S --toml-a $H/gateware/c64_basic.toml --toml-b $TB --out $A --record $A/desc.bin \\
    --src $H/base --src $H/ring --src $H/monitor --src $H/trxmon --src $H/apps/online --src $H/uci
""",
    # the host: the repository is the one the SDK package was made from; its recovery slot image (the blob) is in $BLOBS (dev.sh riscv / ci/trxapps.sh leave it)
    "host": """
H=/w/src/host/app; B=/w/out/host/app; mkdir -p $B
python3 -I $S/tools/app_build.py build --sdk $S --toml-b $H/sdk.toml --out $B --src $H/lib --src /w/blobs
""",
}
OWN_SRC = {"vc20": ["cores/vc20/app/lib"], "trx64u": ["software/trx64u/base", "software/trx64u/ring", "software/trx64u/monitor", "software/trx64u/trxmon", "software/trx64u/apps/online", "software/trx64u/uci"],
           "host": ["host/app/lib"]}
DESC = {"vc20": ["cores/vc20/app/desc.toml"], "trx64u": ["software/trx64u/base/desc.toml", "software/trx64u/base/menu.toml"]}
TOMLB = {"vc20": "cores/vc20/app/sdk.toml", "trx64u": "software/trx64u/app/toml_b.toml", "host": "host/app/sdk.toml"}
SHIP = {"vc20": ["cores/vc20/app"], "trx64u": ["software/trx64u", "designs/c64_basic/mem"], "host": ["host/app", "host-app/version.toml", "coreapp/gateware"]}


def sh(cmd, **kw):
    r = subprocess.run(cmd, shell=isinstance(cmd, str), **kw)
    if r.returncode:
        raise SystemExit("failed (%d): %s" % (r.returncode, cmd if isinstance(cmd, str) else " ".join(cmd)))


def cmd_build(a):
    """link APP on the builder from the package a.sdk_tgz, keeping obj/; copies app.elf, app.map, app.bin to a.out/<app>/ (the objects stay on the builder: `measure` runs there)"""
    app = a.app
    w = "agent-scratch/sdk_measure_" + app
    sh(["ssh", HOST, "rm -rf %s && mkdir -p %s/src %s/out %s/blobs" % (w, w, w, w)])
    sh("COPYFILE_DISABLE=1 tar -C %s -cf - %s --exclude=build --exclude=.sdk 2>/dev/null | ssh %s 'tar -C %s/src -xf -'" % (a.repo, " ".join(SHIP[app]), HOST, w))
    sh(["scp", "-q", a.sdk_tgz, "%s:%s/sdk.tgz" % (HOST, w)])
    if app == "host" and a.blobs:
        sh(["scp", "-q", a.blobs, "%s:%s/blobs/" % (HOST, w)])
    script = "set -eu\ncd /w && tar xzf sdk.tgz && S=$(echo /w/trx64-sdk-*)\n" + RECIPES[app]
    open("/tmp/sdk_measure_%s.sh" % app, "w").write(script)
    sh(["scp", "-q", "/tmp/sdk_measure_%s.sh" % app, "%s:%s/in.sh" % (HOST, w)])
    slot = "[ -x ~/scratch/appslot.sh ] && ~/scratch/appslot.sh"
    sh(["ssh", HOST, "cd %s && %s docker run --rm -u $(id -u):$(id -g) -v $PWD:/w -w /w %s bash /w/in.sh 2>&1 | grep -v 'warning\\|^ *[0-9|]\\|~\\|\\^\\|note:\\|In file\\|from ' | tail -15"
                % (w, slot, IMAGE)])


def cmd_measure_remote(a):
    """run `measure` for APP in the build image on the builder (the objects and the binutils are there), fetch the result"""
    app = a.app
    w = "agent-scratch/sdk_measure_" + app
    sh(["scp", "-q", os.path.abspath(__file__), "%s:%s/sdk_measure.py" % (HOST, w)])
    appdir = {"host": "out/host/app", "vc20": "out/vc20/app", "trx64u": "out/trx64u/app"}[app]
    own = " ".join("--own-src /w/src/%s" % d for d in OWN_SRC[app]) + "".join(" --desc /w/src/%s" % d for d in DESC.get(app, []))
    # the repository for the stem table: the tree this tool lives in, shipped as a list of paths only
    sh("(cd %s && find coreapp/src uicore app host/app/lib host-app vendor/gideon/software apps -type f \\( -name '*.cc' -o -name '*.c' \\) 2>/dev/null) | ssh %s 'cat > %s/stems.txt'" % (a.repo_tree, HOST, w))
    inner = ("set -eu; cd /w; S=$(echo /w/trx64-sdk-*); mkdir -p /w/stems && (cd /w/stems && while read f; do mkdir -p $(dirname $f) && : > $f; done < /w/stems.txt); "
             "python3 -I /w/sdk_measure.py measure %s --app-dir /w/%s --sdk $S --repo /w/stems --toml-b /w/src/%s %s --out /w/result" % (app, appdir, TOMLB[app], own))
    open("/tmp/sdk_measure_m_%s.sh" % app, "w").write(inner + "\n")
    sh(["scp", "-q", "/tmp/sdk_measure_m_%s.sh" % app, "%s:%s/m.sh" % (HOST, w)])
    sh(["ssh", HOST, "cd %s && docker run --rm -u $(id -u):$(id -g) -v $PWD:/w -w /w %s bash /w/m.sh | tail -40" % (w, IMAGE)])
    os.makedirs(a.out, exist_ok=True)
    sh(["scp", "-q", "-r", "%s:%s/result/." % (HOST, w), a.out])
    for f in ("app.elf", "app.map", "app.bin"):
        sh(["scp", "-q", "%s:%s/%s/%s" % (HOST, w, appdir, f), os.path.join(a.out, app + "." + f)])


def main(argv):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    b = sub.add_parser("build"); b.add_argument("app", choices=sorted(RECIPES)); b.add_argument("--sdk-tgz", required=True); b.add_argument("--repo", required=True)
    b.add_argument("--blobs", help="host: recovery_slot.app")
    b.set_defaults(f=cmd_build)
    r = sub.add_parser("measure-remote"); r.add_argument("app", choices=sorted(RECIPES)); r.add_argument("--repo-tree", required=True, help="a MultiCore checkout (source stems)"); r.add_argument("--out", required=True)
    r.set_defaults(f=cmd_measure_remote)
    m = sub.add_parser("measure"); m.add_argument("app"); m.add_argument("--app-dir", required=True); m.add_argument("--sdk", required=True); m.add_argument("--repo", required=True)
    m.add_argument("--toml-b", required=True); m.add_argument("--own-src", action="append", default=[]); m.add_argument("--desc", action="append", default=[], help="desc.toml / menu.toml of the core (none for the host)"); m.add_argument("--out", required=True)
    m.set_defaults(f=cmd_measure)
    e = sub.add_parser("emu"); e.add_argument("app", help="host, trx64u, or the id of a core whose repository has tools/ue2emu_core.py (the VIC-20 way)"); e.add_argument("--elf", required=True); e.add_argument("--cor"); e.add_argument("--core-id"); e.add_argument("--core-repo")
    e.add_argument("--sdk"); e.add_argument("--roms", required=True, help="the ROM folder of ci/emu_kit.sh"); e.add_argument("--flash", help="host: the kit's flash.bin"); e.add_argument("--ue2emu"); e.add_argument("--out", required=True)
    e.add_argument("--drop", help="core: delete these files (a glob, comma separated) from the core's roms folder before the start")
    e.add_argument("--dup", help="core: copy SRC to DST (SRC=DST, comma separated) in the core's roms folder before the start")
    e.add_argument("--put", help="core: copy SRC to PATH on the stick (SRC=PATH, comma separated) before the start: an image made up for the walk")
    e.add_argument("--keep", help="core: after the run copy these files of the stick (globs from its root, comma separated) to OUT as kept-<path with _>")
    e.add_argument("--stick-in", help="core: start from a copy of this stick (the --stick-out of an earlier run): a restart, a power cycle")
    e.add_argument("--stick-out", help="core: keep a copy of the whole stick here after the run")
    e.add_argument("--early", action="store_true", help="with --walk: the script runs from the power on, without waiting for the start or the menu")
    e.add_argument("--walk", help="a script of ue2emu control lines in place of the ten keys (after the first menu is open; `png NAME` writes OUT/<app>-NAME.png); the pictures of two runs compare with `pics`")
    e.add_argument("--ops", help="no key walk: write the operations and states the application registers (GET /v1/ops, /v1/state) to this file")
    e.set_defaults(f=cmd_emu)
    co = sub.add_parser("cor"); co.add_argument("app", choices=("vc20", "trx64u")); co.add_argument("--sdk", required=True); co.add_argument("--bin", required=True); co.add_argument("--repo", required=True)
    co.add_argument("--out", required=True); co.set_defaults(f=cmd_cor)
    od = sub.add_parser("ops-diff"); od.add_argument("app"); od.add_argument("before"); od.add_argument("after"); od.set_defaults(f=cmd_opsdiff)
    pc = sub.add_parser("pics"); pc.add_argument("app"); pc.add_argument("before"); pc.add_argument("after"); pc.set_defaults(f=cmd_pics)
    t = sub.add_parser("table"); t.add_argument("files", nargs="+"); t.set_defaults(f=cmd_table)
    c = sub.add_parser("compare"); c.add_argument("before"); c.add_argument("after"); c.set_defaults(f=cmd_compare)
    a = ap.parse_args(argv)
    a.f(a)


if __name__ == "__main__":
    main(sys.argv[1:])
