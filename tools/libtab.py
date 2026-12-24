#!/usr/bin/env python3
"""The library table of an app (T239.3 D31, P3-1): reads the TOML B of a core's app, which names the libraries the app is linked with.

  libtab.py table TOML_B OUT_DIR     writes libtab_table.cc (the table libtab.cc walks, the export slots g_libslot), libslots.h (LIBSLOT_<name>) and libtab.mk (LIB_SRCS_CC, LIB_SRCS_C: the sources to compile),
                                     each only when its content changes
  libtab.py sources TOML_B           the source file names of every library, one per line
  libtab.py table TOML_B OUT_DIR --blocks BLOCKS_TOML [--take NAME,NAME]
                                     the same table with the blocks of coreapp/libs/blocks.toml in front of the libraries (T354 D5, D6): every block, or the ones --take names (tools/app_build.py
                                     chooses them from the application's record: libtab.choose). `sources` takes the same two options
  libtab.py lint TOML_B ROOT [--blocks BLOCKS_TOML]
                                     (S11, with --blocks: the kernel includes no header of a block and names no entry of one; a block includes no header of a library) no generic source (coreapp/src, uicore) includes a header of a library or names an entry symbol of one
  libtab.py symcheck TOML_B OBJDIR ROOT
                                     nm over the objects of a build: no generic object has an undefined symbol that a library object defines (only libtab_table's entries may)
  libtab.py samelib TOML_B_1 TOML_B_2 NAME [MAP ...]
                                     S12: the library NAME is the same (sources, headers, entries) in the two TOML B files, and every source of it is an input of each link map given
  libtab.py tests TOML_B [KIND]      T239.5 D4: the test units the TOML B's libraries name (`tests`), one per line in the file's order; KIND unit|service|ui|api
                                     gives the units of that step of the matrix only (2 unit tests, 8 mock bitstream -> service, 9 service -> UI, 10 service -> API)
  libtab.py mapcheck TOML_B MAP ROOT [REF_TOML_B]
                                     the link map of an app (T239.3 V-4, S11, S12): every source of the TOML B's libraries is an input of the link, no source of a library of REF_TOML_B
                                     (default ROOT/coreapp/libs/shared.toml) that this TOML B does not name is, and no source of the cores' code (coreapp/cores, cores/*/app/lib) is except
                                     the libraries' and the [app] base_sources of this TOML B. The link holds what the TOML B names and the base

A library: name, sources, headers (the headers that name its functions), and the entries it hands the generic application: bind, register_ops (with capability: a name, or a list of names: it runs for a core that names any of them), init, start,
freeze_request, core, register (base 4.0: a library from outside this repository, `int fn(const LibApi *, LibRecord *)`, the file interface of lib_register: the base calls it at
start where it loaded a library file and takes its record with the same checks, libload.h LibLoader::link). `exports` (base 4.0, libslot.h) lists the tables the library exports,
each { name, major, table }: `table` names `const void *fn(void)`; a library with `register` leaves it out and delivers the table in LibRecord::export_list at start. `table` writes
libslots.h (LIBSLOT_<name>, LIBSLOT_<name>_MAJOR, LIBSLOT_COUNT) beside libtab_table.cc (g_libtab, g_libslot); `lint` refuses a source that names LIBSLOT_<x> of a library its `needs` do not list.
`menu` (a library with `register`) is the path of its menu record (an app.toml-style TOML, relative to the TOML B), which tools/cor_pack.py packs into the .cor (record 7).
`needs` names other libraries of the file. `heap_keep` and `heap_peak` (bytes, optional) are the heap the linked library holds when idle and at most at once
(the figures of a .u2a budget, P4-1): tools/cor_pack.py sums the first against the core's heap and reports both; the base checks both for a library with `register`. `tests` (T239.5 D4, optional) is an inline table that
names the library's tests by the step of the matrix that runs them: unit, service, ui, api, each a list of units of tests/coreapp/run.sh (a unit is named once in the file).
See coreapp/src/libtab.h for what each entry is."""
import os
import re
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import descrec  # noqa: E402

ENTRIES = {  # key -> (return, parameters) of the function the entry names
    "bind": ("void", "CoreCtx *, LibLoader &"),
    "register_ops": ("void", "OpRegistry &"),
    "init": ("void", "const BoardProfile &"),
    "start": ("void", "CoreCtx *"),
    "freeze_request": ("bool", "void"),
    "core": ("void", "CoreCtx *, const CoreDesc *, const DescRecord *"),
    "register": ("int", "const LibApi *, LibRecord *"),
    "hold": ("void", "CoreCtx *"),                       # T354 D6: entries of the blocks (libtab.h)
    "frozen": ("bool", "void"),
    "release": ("void", "CoreCtx *, bool"),
    "base_ops": ("void", "OpRegistry &, int"),           # T354 step 2: a block's operations at the place of the base's own registration order (libtab.h BaseSlot)
    "extend": ("const char *", "int, CoreDesc *, Setting *"),   # the rows a block adds to the settings at their place (BaseSlot), in place; null or the reason
    "mute": ("void", "CoreCtx *, int"),                  # the sound the freeze took and gives back (libtab.h MuteMode)
    "muted": ("bool", "void"),
    "save_attach": ("void", "CoreCtx *"),                # T354 step 2, the saves (libtab.h): the service starts / its task / what is pending / a medium goes
    "save_task": ("void", "CoreCtx *, OsPort *, CoreLock *, bool"),
    "save_pending": ("bool", "void"),
    "save_flush": ("int", "CoreCtx *, int, char *, int"),
    "files": ("void", "CoreCtx *"),                      # the core's bundle is known (run.cc, before the application scan): the block installs what the bundle carries
}
BLOCK_ENTRIES = ("hold", "frozen", "release", "base_ops", "extend", "mute", "muted", "files", "save_attach", "save_task", "save_pending", "save_flush")   # the entries of a block: a LibBlock (libtab.h), not a column of the library table
KEYS = {"name", "sources", "headers", "needs", "capability", "heap_keep", "heap_peak", "tests", "exports", "menu"} | set(ENTRIES)
BLOCK_KEYS = KEYS | {"take", "owns"}       # a block (coreapp/libs/blocks.toml) is a library the build takes by what the application uses: `take` says when, `owns` the name prefixes of its operations and states
TAKE_KEYS = {"always": bool, "kinds": list, "tables": list, "ops": list, "caps": list, "start": list, "drivers": list, "settings": list, "flags": list, "unless_flags": list}   # drivers: blocks of the application's TOML A (DRV_HAS_<name>); settings: keys of the record's settings
KINDS = ("core", "host")                 # [app] kind
EXPORT_NAME = re.compile(r"^[a-z0-9_]{1,15}$")
TEST_KINDS = ("unit", "service", "ui", "api")   # T239.5 D4, D8: the steps 2, 8, 9 and 10 of a core lane
SRC_DIRS = ("coreapp/src", "coreapp/cores", "app/loaders", "app/lib/cbm1541")
GENERIC_DIRS = ("coreapp/src", "uicore", "app/lib/cbm1541", "app/loaders", "app/view", "app/edit", "app/video")   # every directory the build compiles generic code from; a source of TOML B or of the TRX64-Ultimate files is not generic
IDENT = re.compile(r"^[A-Za-z_][A-Za-z0-9_]*$")
FILE = re.compile(r"^[A-Za-z0-9_]+\.(cc|c|h|inc)$")


class LibTabError(Exception):
    pass


def load(path, kind="library"):
    """The libraries of a TOML B (kind "library") or the blocks of coreapp/libs/blocks.toml (kind "block", the same keys and `take`, `owns`)."""
    try:
        with open(path) as fh:
            doc = descrec.toml_loads(fh.read())
    except (descrec.DescError, OSError) as e:
        raise LibTabError("%s: %s" % (path, e))
    for k in doc:
        if k not in ("app", "library", "block", "sizes", "placement"):   # [sizes]: the maxima of the app (tools/app_build.py checks them); [placement]: the host's files that no library holds (tools/check_host_placement.py, T239.6 S1)
            raise LibTabError("%s: unknown table '%s'" % (path, k))
    libs = doc.get(kind, [])
    names, srcs = [], {}
    for lib in libs:
        for k in lib:
            if kind == "block" and k in ("take", "owns"):
                continue
            if k == "table":
                raise LibTabError("%s: library '%s': the key table is gone (base 4.0, libslot.h): name each table under exports = [{ name, major, table }]" % (path, lib.get("name", "?")))
            if k not in KEYS:
                raise LibTabError("%s: library '%s': unknown key '%s'" % (path, lib.get("name", "?"), k))
        n = lib.get("name")
        if not isinstance(n, str) or not re.match(r"^[a-z0-9_]{1,15}$", n):
            raise LibTabError("%s: a library needs a name of 1 to 15 characters of [a-z0-9_]" % path)
        if n in names:
            raise LibTabError("%s: library '%s' is listed twice" % (path, n))
        names.append(n)
        for key in ("sources", "headers", "needs"):
            v = lib.get(key, [])
            if not isinstance(v, list) or not all(isinstance(x, str) for x in v):
                raise LibTabError("%s: library '%s': %s is a list of strings" % (path, n, key))
        if not lib.get("sources"):
            raise LibTabError("%s: library '%s' has no sources" % (path, n))
        for f in lib["sources"] + lib.get("headers", []):
            if not FILE.match(f):
                raise LibTabError("%s: library '%s': '%s' is no file name" % (path, n, f))
        for f in lib["sources"]:
            if f in srcs:
                raise LibTabError("%s: source %s is in library '%s' and in '%s'" % (path, f, srcs[f], n))
            srcs[f] = n
        for key in ENTRIES:
            if key in lib and not (isinstance(lib[key], str) and IDENT.match(lib[key])):
                raise LibTabError("%s: library '%s': %s is a function name" % (path, n, key))
        for key in ("heap_keep", "heap_peak"):
            if key in lib and (isinstance(lib[key], bool) or not isinstance(lib[key], int) or lib[key] < 0):
                raise LibTabError("%s: library '%s': %s is a number of bytes" % (path, n, key))
        if "heap_keep" in lib and "heap_peak" in lib and lib["heap_keep"] > lib["heap_peak"]:
            raise LibTabError("%s: library '%s': heap_keep %d is above heap_peak %d" % (path, n, lib["heap_keep"], lib["heap_peak"]))
        if "capability" in lib and "register_ops" not in lib:
            raise LibTabError("%s: library '%s': a capability belongs to register_ops" % (path, n))
        if "capability" in lib:
            caps = lib["capability"] if isinstance(lib["capability"], list) else [lib["capability"]]
            if not caps or not all(isinstance(c, str) and re.match(r"^[a-z0-9_]+$", c) for c in caps) or len(set(caps)) != len(caps):
                raise LibTabError("%s: library '%s': capability is a name, or a list of different names" % (path, n))
        if "menu" in lib and not (isinstance(lib["menu"], str) and lib["menu"] and "register" in lib):
            raise LibTabError("%s: library '%s': menu is the path of a menu record, for a library with register" % (path, n))
        ex = lib.get("exports", [])
        if not isinstance(ex, list) or not all(isinstance(e, dict) for e in ex):
            raise LibTabError("%s: library '%s': exports is a list of inline tables { name, major, table }" % (path, n))
        for e in ex:
            for k in e:
                if k not in ("name", "major", "table"):
                    raise LibTabError("%s: library '%s': an export has no key '%s' (name, major, table)" % (path, n, k))
            if not isinstance(e.get("name"), str) or not EXPORT_NAME.match(e["name"]):
                raise LibTabError("%s: library '%s': an export needs a name of 1 to 15 characters of [a-z0-9_]" % (path, n))
            if isinstance(e.get("major"), bool) or not isinstance(e.get("major"), int) or e["major"] < 1:
                raise LibTabError("%s: library '%s': export %s needs a major from 1" % (path, n, e["name"]))
            if "table" in e and not (isinstance(e["table"], str) and IDENT.match(e["table"])):
                raise LibTabError("%s: library '%s': export %s: table is a function name" % (path, n, e["name"]))
            if "table" not in e and "register" not in lib:
                raise LibTabError("%s: library '%s': export %s names no table function (only a library with register delivers its tables at start)" % (path, n, e["name"]))
            if "table" in e and "register" in lib:
                raise LibTabError("%s: library '%s': export %s names a table function; a library with register delivers its tables at start (LibRecord::export_list), table is for a library without register" % (path, n, e["name"]))
    if kind == "block":
        for lib in libs:
            _check_take(path, lib)
    seen = {}
    for lib in libs:
        for e in lib.get("exports", []):
            if e["name"] in seen:
                raise LibTabError("%s: the export %s is in library '%s' and in '%s'" % (path, e["name"], seen[e["name"]], lib["name"]))
            seen[e["name"]] = lib["name"]
    units = {}
    for lib in libs:
        t = lib.get("tests")
        if t is None:
            continue
        if not isinstance(t, dict) or not t:
            raise LibTabError("%s: library '%s': tests is an inline table of %s" % (path, lib["name"], ", ".join(TEST_KINDS)))
        for kind, kind_units in t.items():
            if kind not in TEST_KINDS:
                raise LibTabError("%s: library '%s': tests has no kind '%s' (the kinds: %s)" % (path, lib["name"], kind, ", ".join(TEST_KINDS)))
            if not isinstance(kind_units, list) or not kind_units or not all(isinstance(x, str) and re.match(r"^[a-z0-9_]+$", x) for x in kind_units):
                raise LibTabError("%s: library '%s': tests.%s is a list of unit names" % (path, lib["name"], kind))
            for x in kind_units:
                if x in units:
                    raise LibTabError("%s: the test unit %s is named twice (library '%s' and '%s')" % (path, x, units[x], lib["name"]))
                units[x] = lib["name"]
    for lib in libs:
        for need in lib.get("needs", []):
            if need not in names:
                raise LibTabError("%s: library '%s' needs '%s', which the file does not list" % (path, lib["name"], need))
    try:
        link_order(libs)
    except LibTabError as e:
        raise LibTabError("%s: %s" % (path, e))
    return libs


def _check_take(path, lib):
    n = lib["name"]
    take = lib.get("take")
    if not isinstance(take, dict) or not take:
        raise LibTabError("%s: block '%s' has no `take`: when the build takes it (%s)" % (path, n, ", ".join(TAKE_KEYS)))
    for k, v in take.items():
        if k not in TAKE_KEYS:
            raise LibTabError("%s: block '%s': take has no key '%s' (%s)" % (path, n, k, ", ".join(TAKE_KEYS)))
        if not isinstance(v, TAKE_KEYS[k]) or (isinstance(v, list) and not (v and all(isinstance(x, str) and x for x in v))):
            raise LibTabError("%s: block '%s': take.%s is %s" % (path, n, k, "true" if k == "always" else "a list of strings"))
    for k in take.get("kinds", []):
        if k not in KINDS:
            raise LibTabError("%s: block '%s': take.kinds names '%s' (the kinds: %s)" % (path, n, k, ", ".join(KINDS)))
    if "owns" in lib and not (isinstance(lib["owns"], list) and lib["owns"] and all(isinstance(x, str) and re.match(r"^[a-z0-9_]+\.([a-z0-9_.]*[a-z0-9_])?$", x) for x in lib["owns"])):
        raise LibTabError("%s: block '%s': owns is a list of name prefixes ending in a dot ('freeze.') or of whole names ('media.persist_apply')" % (path, n))


def link_order(libs):
    """Base 4.0: the order in which the base links the libraries (LibLoader::link for those with `register`): every library after the libraries its `needs` name, a need may
    point to a library later in the file, ties keep the order of the file. A cycle is refused with two of its names. Returns the libraries in that order."""
    by = {lib["name"]: lib for lib in libs}
    state, out = {}, []

    def visit(lib, via):
        n = lib["name"]
        if state.get(n) == 2:
            return
        if state.get(n) == 1:
            raise LibTabError("library '%s' and library '%s' need each other (a cycle of needs)" % (via, n))
        state[n] = 1
        for need in lib.get("needs", []):
            visit(by[need], n)
        state[n] = 2
        out.append(lib)

    for lib in libs:
        visit(lib, lib["name"])
    return out


def find_file(root, name):
    for d in SRC_DIRS:
        p = os.path.join(root, d, name)
        if os.path.isfile(p):
            return p
    return None


def check_files(libs, root):
    for lib in libs:
        for f in lib["sources"] + lib.get("headers", []):
            if not find_file(root, f):
                raise LibTabError("library '%s': %s is in none of %s" % (lib["name"], f, ", ".join(SRC_DIRS)))


def slots(libs):
    """The exports of the file in its order (libslot.h): [(slot, library, export)]."""
    out = []
    for lib in libs:
        for e in lib.get("exports", []):
            out.append((len(out), lib, e))
    return out


def table_text(libs, source="TOML B"):
    decl = []
    rows = []
    caps = []
    blks, blkrows = [], []
    rowof = {}
    for lib in libs:
        if "take" in lib and not any(k in lib for k in ENTRIES):         # a block with no entry is only sources: it has no row in the table
            continue
        for key, (ret, par) in ENTRIES.items():
            if key in lib:
                decl.append('extern "C" %s %s(%s);' % (ret, lib[key], par) if key == "register" else "%s %s(%s);" % (ret, lib[key], par))   # a register library may be C (LIB_SRCS_C)
        if any(k in lib for k in BLOCK_ENTRIES):                         # the entries of a block are a LibBlock of their own in g_libblk (libtab.h); a library's row has none of those columns
            blks.append("static const LibBlock blk_%s = { %s };" % (lib["name"], ", ".join(lib.get(k, "0") for k in BLOCK_ENTRIES)))
            blkrows.append("&blk_%s" % lib["name"])
        if not any(k in lib for k in ENTRIES if k not in BLOCK_ENTRIES) and "take" in lib:   # a block that has only block entries is not a library: no row
            continue
        rowof[lib["name"]] = len(rows)
        cell = []
        for key in ("bind", "register_ops"):
            cell.append(lib[key] if key in lib else "0")
        if "capability" in lib:
            names = lib["capability"] if isinstance(lib["capability"], list) else [lib["capability"]]
            caps.append("static const char *const cap_%s[] = { %s, 0 };" % (lib["name"], ", ".join('"%s"' % c for c in names)))
            cell.append("cap_%s" % lib["name"])
        else:
            cell.append("0")
        for key in ("init", "start", "freeze_request", "core", "register"):
            cell.append(lib[key] if key in lib else "0")
        for key in ("heap_keep", "heap_peak"):
            cell.append("%du" % lib[key] if key in lib else "U2A3_BUDGET_NONE")
        rows.append('    { "%s", %s },' % (lib["name"], ", ".join(cell)))
    srows, sfn = [], []
    for i, lib, e in slots(libs):
        fn = e.get("table")
        if fn:
            decl.append("const void *%s(void);" % fn)
        else:                                          # a register library delivers the table at start (LibRecord::export_list); the base writes it into g_libslot_bound
            fn = "slot_bound_%d" % i
            sfn.append("static const void *%s(void) { return g_libslot_bound[%d]; }" % (fn, i))
        srows.append('    { "%s", "%s", %du, %s, %du },' % (lib["name"], e["name"], e["major"], fn, 0 if e.get("table") else 1))
    out = ["// Generated by tools/libtab.py from %s (T239.3 D31): the libraries the app is linked with and their exports (libslot.h). Do not edit." % source,
           '#include "libtab.h"', '#include "libslot.h"', ""]
    out += sorted(set(decl)) + [""] + caps + blks + ["", "const LibEntry g_libtab[] = {"] + rows
    if not rows:
        out.append("    { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 },")
    out += ["};", "const unsigned g_libtab_n = %d;" % len(rows), ""]
    out += ["const LibBlock *const g_libblk[] = { %s };" % (", ".join(blkrows) or "0"), "const unsigned g_libblk_n = %d;" % len(blkrows), ""]
    order = [str(rowof[l["name"]]) for l in link_order(libs) if "register" in l]   # the libraries with `register`, after what they need (libtab_link)
    out += ["const unsigned g_libtab_link_order[] = { %s };" % (", ".join(order) or "0"), "const unsigned g_libtab_link_n = %d;" % len(order), ""]
    out += ["const void *g_libslot_bound[%d];" % max(1, len(srows))] + sfn + ["", "const LibSlot g_libslot[] = {"] + srows
    if not srows:
        out.append("    { 0, 0, 0, 0, 0 },")
    out += ["};", "const unsigned g_libslot_n = %d;" % len(srows), ""]
    return "\n".join(out)


def slots_text(libs, source="TOML B"):
    """libslots.h: the slot of every export of the file, for the sources the app compiles (libslot.h)."""
    out = ["// Generated by tools/libtab.py from %s (T239.3 D31, base 4.0): the slots of the exports of the libraries the app is linked with (libslot.h). Do not edit." % source,
           "#ifndef LIBSLOTS_H", "#define LIBSLOTS_H", ""]
    n = 0
    for i, lib, e in slots(libs):
        out.append("#define LIBSLOT_%s %d                    /* library %s */" % (e["name"], i, lib["name"]))
        out.append("#define LIBSLOT_%s_MAJOR %d" % (e["name"], e["major"]))
        n = i + 1
    out += ["#define LIBSLOT_COUNT %d" % n, "", "#endif", ""]
    return "\n".join(out)


def mk_text(libs):
    """libtab.mk: the C++ sources (LIB_SRCS_CC) and the C sources (LIB_SRCS_C) of the libraries, for the two compile rules of the build."""
    srcs = [f for lib in libs for f in lib["sources"]]
    return "LIB_SRCS_CC = %s\nLIB_SRCS_C = %s\n" % (" ".join(f for f in srcs if not f.endswith(".c")), " ".join(f for f in srcs if f.endswith(".c")))


def write_if_changed(path, text):
    if not os.path.exists(path) or open(path).read() != text:
        open(path, "w").write(text)


def lint(libs, root):
    """The generic sources name no library: no include of a library header, no entry symbol. Returns the list of findings."""
    import check_d24                                       # D12_TRX64U: the files that go to TRX64-Ultimate; they are a core's code, not the generic application
    headers = {h: lib["name"] for lib in libs for h in lib.get("headers", []) if not h.endswith("_api.h")}   # a table's header (online_api.h) is the seam the generic code reads through
    entry_syms = {lib[k]: lib["name"] for lib in libs for k in ENTRIES if k in lib}
    entry_syms.update({e["table"]: lib["name"] for lib in libs for e in lib.get("exports", []) if "table" in e})
    lib_sources = {f for lib in libs for f in lib["sources"]}
    inc = re.compile(r'^\s*#\s*include\s*"([^"]+)"')
    found = []
    for d in GENERIC_DIRS:
        base = os.path.join(root, d)
        for fn in sorted(os.listdir(base) if os.path.isdir(base) else []):
            if not fn.endswith((".cc", ".c", ".h")) or fn in lib_sources or fn in headers:
                continue
            if any(re.fullmatch(rx, "%s/%s" % (d, fn)) for rx in check_d24.D12_TRX64U):
                continue
            with open(os.path.join(base, fn), errors="replace") as fh:
                lines = fh.readlines()
            for no, line in enumerate(lines, 1):
                m = inc.match(line)
                if m and os.path.basename(m.group(1)) in headers:
                    found.append("%s/%s:%d includes %s (library %s)" % (d, fn, no, m.group(1), headers[os.path.basename(m.group(1))]))
                for sym, ln in entry_syms.items():
                    if re.search(r"\b%s\s*\(" % re.escape(sym), line) and not line.lstrip().startswith("//"):
                        found.append("%s/%s:%d calls %s (library %s)" % (d, fn, no, sym, ln))
    return found


def slot_needs(libs, root):
    """Base 4.0 (libslot.h): a library whose source names the slot of an export (LIBSLOT_<name>) lists the library that exports it in `needs` (or is it).
    `root` is the repository (the sources are in SRC_DIRS) or a function name -> path or None (app_build.py: the package's tree and the --src folders). A file the library names
    and that is not found is a finding. Returns the findings."""
    resolve = root if callable(root) else (lambda f: find_file(root, f))
    exporter = {e["name"]: lib["name"] for lib in libs for e in lib.get("exports", [])}
    use = re.compile(r"\bLIBSLOT_([a-z0-9_]+?)(?:_MAJOR)?\b")
    found = []
    for lib in libs:
        own = set(lib.get("needs", [])) | {lib["name"]}
        for f in lib["sources"] + lib.get("headers", []):
            p = resolve(f)
            if not p:
                found.append("%s (library %s) is not found: the slot check cannot read it" % (f, lib["name"]))
                continue
            with open(p, errors="replace") as fh:
                for no, line in enumerate(fh, 1):
                    for x in use.findall(line):
                        if x == "COUNT":
                            continue
                        if x not in exporter:
                            found.append("%s:%d (library %s) names LIBSLOT_%s, which no library of the file exports" % (f, no, lib["name"], x))
                        elif exporter[x] not in own:
                            found.append("%s:%d (library %s) takes the export %s of library %s, which its needs do not list" % (f, no, lib["name"], x, exporter[x]))
    return found


def nm_symbols(obj):
    nm = os.environ.get("NM", "nm")                                      # the build passes the toolchain's riscv nm
    try:
        r = subprocess.run([nm, "-P", obj], capture_output=True, text=True)
    except OSError as e:
        raise LibTabError("%s: %s" % (nm, e))
    if r.returncode != 0:
        raise LibTabError("nm %s: %s" % (obj, r.stderr.strip()))
    defd, und = set(), set()
    for line in r.stdout.splitlines():
        f = line.split()
        if len(f) < 2:
            continue
        if f[1] == "U":
            und.add(f[0])
        elif f[1] not in ("w", "v", "-"):                                 # a weak undefined symbol needs no definition; everything else is defined here
            defd.add(f[0])
    return defd, und


def symcheck(libs, objdir, root):
    """nm over the objects: a generic object (a source of a GENERIC_DIRS directory that is no library's) must not use a symbol a library object defines."""
    import check_d24                                       # the files that go to TRX64-Ultimate are a core's code (they name their libraries in their own TOML B)
    lib_stems = {os.path.splitext(f)[0]: lib["name"] for lib in libs for f in lib["sources"]}
    generic_stems = set()
    for d in GENERIC_DIRS:
        for fn in (os.listdir(os.path.join(root, d)) if os.path.isdir(os.path.join(root, d)) else []):
            if fn.endswith((".cc", ".c")) and not any(re.fullmatch(rx, "%s/%s" % (d, fn)) for rx in check_d24.D12_TRX64U):
                generic_stems.add(os.path.splitext(fn)[0])
    objs = {}
    for fn in os.listdir(objdir):
        if fn.endswith(".o"):
            objs[os.path.splitext(fn)[0]] = os.path.join(objdir, fn)
    missing = [f for lib in libs for f in lib["sources"] if os.path.splitext(f)[0] not in objs]
    owner = {}
    for stem, name in lib_stems.items():
        if stem in objs:
            for s in nm_symbols(objs[stem])[0]:
                owner.setdefault(s, name)
    found = []
    for stem in sorted(generic_stems):
        if stem in lib_stems or stem not in objs or stem == "libtab_table":
            continue
        for s in sorted(nm_symbols(objs[stem])[1]):
            if s in owner:
                found.append("%s.o uses %s (library %s)" % (stem, s, owner[s]))
    return missing, found


def ledger_load(path):
    """blocks.ledger (T354 step 1): what the kernel still does that it must not (S11), one line each, shrinking as step 2 cuts the seams:
         include FILE HEADER      the kernel file FILE includes the header of a block        symbol OBJECT SYMBOL   the kernel object OBJECT (its stem) uses a symbol a block defines
         ctor SOURCE              the block source SOURCE still holds a global object with a constructor
    Returns {(kind, a, b): line number}; a line the checks do not need any more is an error (ledger_filter), so the file cannot hold a line that is no longer true."""
    out = {}
    if not path or not os.path.isfile(path):
        return out
    for no, line in enumerate(open(path), 1):
        line = line.split("#")[0].strip()
        if not line:
            continue
        f = line.split()
        if (f[0], len(f)) not in (("include", 3), ("symbol", 3), ("ctor", 2)):
            raise LibTabError("%s:%d: a ledger line is `include FILE HEADER`, `symbol OBJECT SYMBOL` or `ctor SOURCE`" % (path, no))
        out[(f[0], f[1], f[2] if len(f) > 2 else "")] = no
    return out


LEDGER_RX = (("include", re.compile(r"^(?:\S*/)?([^/:\s]+):\d+ (?:\(block \S+\) )?includes (\S+)(?: \(library \S+\)| of block \S+, which)")),
             ("symbol", re.compile(r"^(\S+)\.o uses (\S+) \(library")),
             ("ctor", re.compile(r"^block \S+: (\S+) has a global constructor")))


def ledger_filter(found, ledger, kinds):
    """The findings the ledger does not name, and the sentences for ledger lines of `kinds` that no finding needed."""
    used, rest = set(), []
    for f in found:
        key = None
        for kind, rx in LEDGER_RX:
            m = rx.match(f)
            if m and kind in kinds:
                key = (kind, m.group(1), m.group(2) if m.lastindex > 1 else "")
                break
        if key in ledger:
            used.add(key)
        else:
            rest.append(f)
    return rest, ["blocks.ledger:%d: `%s` is not needed any more: remove the line" % (no, " ".join(x for x in k if x)) for k, no in sorted(ledger.items(), key=lambda kv: kv[1]) if k[0] in kinds and k not in used]


def blocklint(blocks, root):
    """T354 S11: a block includes the headers of the blocks it `needs` (and what they need) and of no other block. Returns the findings."""
    by = {b["name"]: b for b in blocks}
    owner = {h: b["name"] for b in blocks for h in b.get("headers", [])}

    def reach(n, seen):
        for need in by[n].get("needs", []):
            if need not in seen:
                seen.add(need)
                reach(need, seen)
        return seen

    found = []
    for b in blocks:
        ok = reach(b["name"], {b["name"]})
        for f in b["sources"] + b.get("headers", []):
            p = find_file(root, f)
            for no, line in enumerate(open(p, errors="replace") if p else [], 1):
                m = re.match(r'\s*#\s*include\s*"([^"]+)"', line)
                if m and owner.get(os.path.basename(m.group(1))) not in (None,) + tuple(ok):
                    found.append("%s:%d (block %s) includes %s of block %s, which it does not need" % (f, no, b["name"], m.group(1), owner[os.path.basename(m.group(1))]))
    return found


def ctorcheck(blocks, objdir):
    """T354 S11: a block holds no global object with a constructor (the linker keeps constructors for ever, so the block's code would come with every application): no block object
    defines a _GLOBAL__sub_I_ function. Returns the findings."""
    found = []
    for b in blocks:
        for f in b["sources"]:
            o = os.path.join(objdir, os.path.splitext(f)[0] + ".o")
            if os.path.isfile(o) and any("_GLOBAL__sub_I_" in x for x in nm_symbols(o)[0]):
                found.append("block %s: %s has a global constructor" % (b["name"], f))
    return found


def map_stems(text):
    """The stems of the object files that are inputs of a link: every `name.o` the map names (a plain object, or a member of an archive, `lib.a(name.o)`)."""
    return set(re.findall(r"(?:^|[\s(/])([A-Za-z0-9_+\-]+)\.o\b", text))


def core_code_stems(root):
    """The stems of the sources that are a core's code: the files of coreapp/cores and of every cores/<id>/app/lib."""
    out = {}
    dirs = [os.path.join(root, "coreapp", "cores")]
    cores = os.path.join(root, "cores")
    if os.path.isdir(cores):
        dirs += [os.path.join(cores, c, "app", "lib") for c in sorted(os.listdir(cores))]
    for d in dirs:
        for fn in sorted(os.listdir(d)) if os.path.isdir(d) else []:
            if fn.endswith((".cc", ".c")):
                out.setdefault(os.path.splitext(fn)[0], os.path.relpath(os.path.join(d, fn), root))
    return out


def block_clashes(blocks, libs, own=()):
    """The sources of the libraries (and the application's own sources, as stems or file names) that have the file stem of a block's source: the objects are named by stem, so the two would shadow
    each other in the link. Returns the sentences."""
    by = {os.path.splitext(f)[0]: b["name"] for b in blocks for f in b["sources"]}
    found = []
    for who, files in [("library %s" % lib["name"], lib["sources"]) for lib in libs] + [("the application", list(own))]:
        for f in files:
            stem = os.path.splitext(os.path.basename(f))[0]
            if stem in by:
                found.append("the source %s of %s has the file stem of the source of block %s: the objects are named by stem and would shadow each other (rename it)" % (f, who, by[stem]))
    return found


def blocks_taken(text):
    """The names of the blocks a sdkblocks.txt (app_build.py, blocks_text) lists."""
    return [l.split(":")[0] for l in text.splitlines() if l.strip() and not l.startswith("#")]


def mapcheck(libs, ref_libs, map_text, root, base_sources=(), blocks=None, taken=None, own=()):
    """Returns the findings: sources of the TOML B's libraries that are no input of the link, inputs that are the sources of a library the TOML B does not name, and inputs
    that are a core's code no library and no base_sources entry of the TOML B names. With `blocks` (blocks.toml) and `taken` (the names the build chose, sdkblocks.txt; None: it is missing, a
    finding): every source of a block taken is an input, no source of a block not taken is one (the host above all), and a library or own source with the stem of a block's source is refused."""
    have = map_stems(map_text)
    own_libs = {os.path.splitext(f)[0]: lib["name"] for lib in libs for f in lib["sources"]}
    allowed = set(own_libs) | {os.path.splitext(f)[0] for f in base_sources}
    found = []
    if blocks:
        found += block_clashes(blocks, libs, own)
        if taken is None:
            found.append("no record of the blocks the build chose (sdkblocks.txt): the sources of the blocks cannot be checked against the link")
        else:
            for b in blocks:
                for f in b["sources"]:
                    stem = os.path.splitext(f)[0]
                    if b["name"] in taken and stem not in have:
                        found.append("the source %s of block %s (taken) is no input of the link" % (stem, b["name"]))
                    if b["name"] not in taken and stem in have:
                        found.append("%s.o (block %s, not taken) is in the link" % (stem, b["name"]))
    for stem, name in sorted(own_libs.items()):
        if stem not in have:
            found.append("the source %s of library %s is no input of the link" % (stem, name))
    ref = {os.path.splitext(f)[0]: lib["name"] for lib in ref_libs for f in lib["sources"]}
    for stem in sorted(set(ref) - allowed):
        if stem in have:
            found.append("%s.o (library %s) is in the link, the TOML B does not name it" % (stem, ref[stem]))
    blocks_stems = {os.path.splitext(f)[0] for b in blocks or [] for f in b["sources"]}
    for stem, where in sorted(core_code_stems(root).items()):
        if stem in have and stem not in allowed and stem not in ref and stem not in blocks_stems:
            found.append("%s.o (%s) is in the link, the TOML B names no library or base source for it" % (stem, where))
    return found


PRIVILEGED = ("flash", "esp32", "install")     # T239.6 D10: the host's libraries that write the flash, flash the ESP32 and load a core


def privcheck(host_libs, map_text, host=False):
    """S5 (T239.6 D10): the raw operations (the sources of the host's libraries flash, esp32 and install) are inputs of the host's link and of no other app's. Returns the findings."""
    have = map_stems(map_text)
    found = []
    names = {l["name"] for l in host_libs}
    for n in PRIVILEGED:
        if n not in names:
            found.append("the host's TOML B has no library %s" % n)
    for lib in host_libs:
        if lib["name"] not in PRIVILEGED:
            continue
        for f in lib["sources"]:
            stem = os.path.splitext(f)[0]
            if host and stem not in have:
                found.append("%s.o (library %s) is no input of the host's link" % (stem, lib["name"]))
            if not host and stem in have:
                found.append("%s.o (library %s of the host: a raw flash, ESP32 or core-load operation) is in this app's link" % (stem, lib["name"]))
    return found


def samelib(libs_a, libs_b, name, maps=(), text=lambda p: open(p, errors="replace").read()):
    """S12: the library `name` is the same in two TOML B files (the same source and header files, the same entries) and, for each link map given, every one of its sources is an input
    of that link. Returns the findings."""
    pick = lambda libs: next((l for l in libs if l["name"] == name), None)
    a, b = pick(libs_a), pick(libs_b)
    if a is None or b is None:
        return ["the library %s is not in both TOML B files" % name]
    found = []
    for key in ("sources", "headers") + tuple(ENTRIES) + ("capability", "needs", "exports", "menu"):
        if a.get(key) != b.get(key):
            found.append("library %s: %s is %s in one TOML B and %s in the other" % (name, key, a.get(key), b.get(key)))
    for m in maps:
        have = map_stems(text(m))
        for f in a["sources"]:
            if os.path.splitext(f)[0] not in have:
                found.append("the source %s of library %s is no input of the link %s" % (f, name, m))
    return found


# ---------------------------------------------------------------------------------------------------------------------------------------------------------------------
# T354 D5, D6: the blocks. The build takes a block when the application uses it; the kernel names none (it walks g_libtab). What makes the build take one, in this order of reading:
#   take.always   every application                       take.tables   the record has the table (the ability: freeze, rom, mount, media, hotkeys, video, pad, mouse, ...), a core only
#   take.ops      the record names an operation or a state that starts with the prefix (a core only)     take.caps  the core names the capability
#   take.flags    the record's [core] has one of these flags (own_volume, no_tone: the base registered the sound operations for those cores too)
#   take.unless_flags  with `always`: not taken when the record's [core] has one of these flags (no_ultimate_rest); an include or a need can still force it, and then the flag is refused (below)
#   an include    a source of the application (its libraries, its own files) includes a header of the block, found through the application's own headers: the linker's view without
#                 a link. Chosen over resolving undefined symbols against the block list, which needs every object compiled twice and says "undefined reference" instead of the
#                 reason; the include is read before the first compile and names the file and the header. It takes a block that is included and not called (the safe side)
#   needs         another chosen block needs it
# `take.kinds` limits a block to the kinds it may be in ("core"; the host has no core record, so it takes only what it includes or the always-blocks, and a block of the core kind
# that a host's source includes is an error). The result is written as blocks.txt: one line per block, the reasons after it.

INCLUDE_RX = re.compile(r'^[ \t]*#[ \t]*include[ \t]+[<"]([^">]+)[">]', re.M)
CALL_RX = re.compile(r'\b(add_op|add_state|add_event)\(\s*"([^"]+)"')
RECORD_TABLES = ("freeze", "rom", "romset", "hotkeys", "mount", "media", "video", "pad", "mouse", "rawkeys", "fbwin", "task", "node", "key", "place", "cset", "ftype", "window_media", "sector_media")


def _resolve(name, path, incdirs):
    """The file an #include of `name` in `path` finds, as the compiler does: next to the including file, then in incdirs. None: it is in no directory given (a system header)."""
    for d in [os.path.dirname(path)] + list(incdirs):
        q = os.path.realpath(os.path.join(d, name))
        if os.path.isfile(q):
            return q
    return None


def scan_includes(files, incdirs, stop, own_dirs=()):
    """{header file name: the first source that includes it}: the headers the files include (in quotes or in angle brackets), directly or through headers of their own, matched by the file the
    include resolves to: a header of the application's own directories (`own_dirs`) is the application's, not the block's of the same name (a core's ui.h, run.h, volume.h or tone.h). A header
    named in `stop` (the blocks' headers) is recorded and not entered, so a block's own includes are not the application's."""
    own_dirs = [os.path.realpath(d) + os.sep for d in own_dirs]
    seen, out = set(), {}
    todo = [(os.path.realpath(f), f) for f in files]
    while todo:
        path, via = todo.pop()
        if path in seen:
            continue
        seen.add(path)
        try:
            text = open(path, errors="replace").read()
        except OSError:
            continue
        for name in INCLUDE_RX.findall(text):
            base = os.path.basename(name)
            q = _resolve(name, path, incdirs)
            mine = q is not None and any(q.startswith(d) for d in own_dirs)
            if not mine:
                out.setdefault(base, os.path.basename(via))
                if base in stop:
                    continue
            if q:
                todo.append((q, via))
    return out


NAME_RX = re.compile(r"^[a-z][a-z0-9_]*(\.[a-z][a-z0-9_]*)+$")


def string_literals(text):
    """The string literals of a C or C++ source as they are in the code: not the ones in a comment, not the file name of an #include line. Raw strings are not handled."""
    out, i, n, bol = [], 0, len(text), True
    while i < n:
        c = text[i]
        if c == "/" and text[i:i + 2] == "//":
            j = text.find("\n", i)
            i = n if j < 0 else j
        elif c == "/" and text[i:i + 2] == "/*":
            j = text.find("*/", i + 2)
            i = n if j < 0 else j + 2
        elif c == "#" and bol:
            m = re.match(r"#[ \t]*include[^\n]*", text[i:])
            i += m.end() if m else 1
        elif c == '"' or c == "'":
            j = i + 1
            while j < n and text[j] != c and text[j] != "\n":
                j += 2 if text[j] == "\\" else 1
            if c == '"':
                out.append(text[i + 1:j])
            i = j + 1
        else:
            i += 1
        if i <= n and i > 0:
            k = text.rfind("\n", 0, i)
            bol = not text[k + 1:i].strip()
    return out


def scan_names(files):
    """{literal: the first source that has it}: the string literals of the files that look like the name of an operation or a state (`window.mount`: lower-case words with dots), the ones
    a core's C++ names without its record (a silent miss: the build passes and the row is dead at run time)."""
    out = {}
    for f in files:
        try:
            text = open(f, errors="replace").read()
        except OSError:
            continue
        for lit in string_literals(text):
            if NAME_RX.match(lit):
                out.setdefault(lit, os.path.basename(f))
    return out


def _off_by_flag(take, rec):
    """The first flag of take.unless_flags the record's [core] sets (the block is left out), else None."""
    return next((fl for fl in take.get("unless_flags", []) if rec and rec.get("core", {}).get(fl)), None)


def choose(blocks, kind, rec=None, names=(), included=None, always_names=(), start="sdk", drivers=(), literals=None):
    """The blocks the application takes: (chosen blocks in the file's order, {name: [reasons]}). `rec` is parse_desc's answer for a core (None: the host has none), `names` the
    operation and state names the record uses, `included` {header: source} (scan_includes). A host takes no block that is not allowed for its kind: that is refused with the
    source that includes it. `literals` {name: source} (scan_names): the operation and state names the application's own C++ spells out; one that starts with a prefix a block owns or takes
    by takes that block (a miss of that would pass the build and leave the row dead at run time)."""
    if kind not in KINDS:
        raise LibTabError("kind '%s' is not one of %s" % (kind, ", ".join(KINDS)))
    by = {b["name"]: b for b in blocks}
    why = {}

    def allowed(b):
        return kind in b["take"].get("kinds", KINDS) and start in b["take"].get("start", (start,))

    def add(b, reason, forced):
        if not allowed(b):
            if forced:
                raise LibTabError("block '%s' is not for an application of kind \"%s\" with [app] start = \"%s\" (take.kinds %s, take.start %s): %s" % (b["name"], kind, start, ", ".join(b["take"].get("kinds", KINDS)), ", ".join(b["take"].get("start", ("any",))), reason))
            return
        why.setdefault(b["name"], []).append(reason)

    for b in blocks:
        t = b["take"]
        if t.get("always"):
            if not _off_by_flag(t, rec):                                                       # a record that sets such a flag leaves the block out (T354 D16: no_ultimate_rest)
                add(b, "always", False)
        for tb in t.get("tables", []):
            if rec and rec.get(tb):
                add(b, "the record has [%s]" % tb, False)
        for pre in t.get("ops", []):
            hit = next((n for n in names if n.startswith(pre)), None)
            if hit and rec is not None:
                add(b, 'the record names "%s"' % hit, False)
        for lit, srcname in sorted((literals or {}).items()):
            if rec is not None and any(lit.startswith(pre) for pre in list(b.get("owns", [])) + list(t.get("ops", []))):
                add(b, '%s names "%s"' % (srcname, lit), False)
                break
        for c in t.get("caps", []):
            if rec and c in (rec.get("core", {}).get("caps") or []):
                add(b, "the core has the capability %s" % c, False)
        for dr in t.get("drivers", []):
            if dr in drivers:
                add(b, "the TOML A has the block %s" % dr, False)
        for sk in t.get("settings", []):
            if rec and any(cs.get("key") == sk for cs in rec.get("cset") or []):
                add(b, 'the record has the setting "%s"' % sk, False)
        for fl in t.get("flags", []):
            if rec and rec.get("core", {}).get(fl):
                add(b, "the record's [core] has %s" % fl, False)
        for h in b.get("headers", []):
            if included and h in included:
                off = _off_by_flag(t, rec)
                if off:
                    raise LibTabError("block '%s' is left out by the record's [core] %s, and %s includes %s: the flag and the source disagree" % (b["name"], off, included[h], h))
                add(b, "%s includes %s" % (included[h], h), True)
    again = True
    while again:                                              # the needs of what is taken, until nothing new is added
        again = False
        for n in list(why):
            for need in by[n].get("needs", []):
                if need not in why:
                    add(by[need], "needed by %s" % n, True)
                    again = again or need in why
    return [b for b in blocks if b["name"] in why], why


def record_names(rec):
    """Every operation and state name a record uses, as (kind, name, where): the names the application has to export (descrec.check_ops reads the same fields)."""
    out = []

    def op(where, n):
        if n and "$slot" not in n:
            out.append(("operation", n, where))

    def st(where, n):
        if n and "$slot" not in n:
            out.append(("state", n.lstrip("!").split()[0] if n.split() else n, where))

    for i, kr in enumerate(rec.get("key") or []):
        if kr.get("do") == "op":
            op("key row %d" % (i + 1), kr.get("op"))
        st("key row %d" % (i + 1), kr.get("when"))
    for i, pl in enumerate(rec.get("place") or []):
        op("place %d" % (i + 1), pl.get("op"))
    for tk in rec.get("task") or []:
        w = 'task "%s"' % tk["label"]
        op(w, tk["op"])
        st(w, tk.get("ask_state"))
        st(w, tk.get("show_state"))
    for m in rec.get("media") or []:
        w = 'media "%s"' % m["name"]
        st(w, m.get("state"))
        op(w, m.get("eject_op"))
    for ft in rec.get("ftype") or []:
        for a in list(ft["actions"]) + list(ft["inner"]):
            w = 'file action "%s" of %s' % (a["label"], ft["ext"])
            op(w, a["op"])
            op(w, a.get("repeat_op"))
    for cs in rec.get("cset") or []:
        op('setting "%s"' % cs["key"], cs.get("apply"))
    for n in rec.get("node") or []:
        w = 'row "%s"' % n["label"]
        op(w, n.get("op"))
        st(w, n.get("state"))
        st(w, n.get("when_state"))
        ui = descrec._ui_table(n.get("ui"), descrec.UI_NODE_KEYS)
        for k in ("open", "find", "more"):
            op(w, ui.get(k))
        if ui.get("pick", "").startswith("@"):
            st(w, ui["pick"][1:])
    for a in rec.get("action") or []:
        op('file action "%s"' % a["label"], a["op"])
    for s_ in rec.get("setting") or []:
        op('setting "%s"' % s_["key"], s_["apply"])
    if rec.get("poll"):
        op("poll", rec["poll"]["op"])
    return out


def provided_names(text):
    """The literal names a source registers: add_op("x"), add_state("x"), add_event("x")."""
    return {m.group(2) for m in CALL_RX.finditer(text)}


def name_check(names, absent, present_text):
    """S10: the names of the record that only an absent block or library provides. `names` is record_names; `absent` {provider: (its sources' text, its owns prefixes)}; `present_text`
    the text of the sources the application does have that may register names (blocks taken, libraries, its own files). A name is refused when an absent provider registers exactly
    that name (or owns its prefix) and nothing present does; a name nobody here knows is the application's own C++'s and is let through (it cannot be known: no false alarm).
    Returns the sentences."""
    have = set()
    for t in present_text:
        have |= provided_names(t)
    prefixes_here = {n.rsplit(".", 1)[0] + "." for n in have if "." in n}
    bad = []
    for kind, name, where in names:
        if name in have:
            continue
        for prov, (text, owns) in sorted(absent.items()):
            if name in provided_names(text) or any(name.startswith(o) and o not in prefixes_here for o in owns):
                bad.append('%s: the %s "%s" needs the block "%s", which this application does not have' % (where, kind, name, prov))
                break
    return bad


def blocks_text(chosen, why, blocks):
    out = ["# T354 D5: the blocks of this application, and what made the build take each (tools/libtab.py choose). Not taken: %s" % (", ".join(b["name"] for b in blocks if b["name"] not in why) or "none")]
    for b in chosen:
        out.append("%s: %s" % (b["name"], "; ".join(why[b["name"]])))
    return "\n".join(out) + "\n"


def blocks_ledger(argv):
    """The ledger beside the blocks file named by --blocks in argv."""
    i = argv.index("--blocks")
    return os.path.splitext(argv[i + 1])[0] + ".ledger"


def with_blocks(libs, argv):
    """libs with the blocks in front when `--blocks FILE [--take A,B]` is in argv (all of them without --take); argv without those options is returned in its second place."""
    argv = list(argv)
    if "--blocks" not in argv:
        return libs, argv
    i = argv.index("--blocks")
    blocks = load(argv[i + 1], "block")
    del argv[i:i + 2]
    if "--take" in argv:
        j = argv.index("--take")
        want = [x for x in argv[j + 1].split(",") if x]
        del argv[j:j + 2]
        unknown = [x for x in want if x not in {b["name"] for b in blocks}]
        if unknown:
            raise LibTabError("--take names %s, which blocks.toml does not list" % ", ".join(unknown))
        blocks = [b for b in blocks if b["name"] in want]
    return blocks + libs, argv


def main(argv):
    try:
        if len(argv) >= 3 and argv[0] == "table":
            libs, argv = with_blocks(load(argv[1]), argv)
            if len(argv) != 3:
                raise LibTabError("table TOML_B OUT_DIR [--blocks BLOCKS_TOML [--take A,B]]")
            os.makedirs(argv[2], exist_ok=True)
            write_if_changed(os.path.join(argv[2], "libtab_table.cc"), table_text(libs, os.path.basename(argv[1])))
            write_if_changed(os.path.join(argv[2], "libtab.mk"), mk_text(libs))
            write_if_changed(os.path.join(argv[2], "libslots.h"), slots_text(libs, os.path.basename(argv[1])))
            return 0
        if len(argv) in (2, 3) and argv[0] == "tests":
            if len(argv) == 3 and argv[2] not in TEST_KINDS:
                raise LibTabError("tests: the kind is one of %s, not %s" % (", ".join(TEST_KINDS), argv[2]))
            for lib in load(argv[1]):
                for kind in TEST_KINDS:
                    if len(argv) == 2 or kind == argv[2]:
                        for x in lib.get("tests", {}).get(kind, []):
                            print(x)
            return 0
        if len(argv) >= 2 and argv[0] == "sources":
            libs, argv = with_blocks(load(argv[1]), argv)
            for lib in libs:
                for f in lib["sources"]:
                    print(f)
            return 0
        if len(argv) >= 3 and argv[0] == "lint":
            argv0 = list(argv)
            libs, argv = with_blocks(load(argv[1]), argv)
            check_files(libs, argv[2])
            nblocks = len(libs) - len(load(argv[1]))
            found = lint(libs, argv[2]) + slot_needs(libs, argv[2]) + blocklint(libs[:nblocks], argv[2])
            if nblocks:
                found, stale = ledger_filter(found, ledger_load(blocks_ledger(argv0)), ("include",))
                found += stale
            for f in found:
                print("libtab lint: %s" % f)
            return 1 if found else 0
        if len(argv) >= 4 and argv[0] == "symcheck":
            argv0 = list(argv)
            libs, argv = with_blocks(load(argv[1]), argv)
            nblocks = len(libs) - len(load(argv[1]))
            missing, found = symcheck(libs, argv[2], argv[3])
            found += ctorcheck(libs[:nblocks], argv[2])
            if nblocks:
                found, stale = ledger_filter(found, ledger_load(blocks_ledger(argv0)), ("symbol", "ctor"))
                found += stale
            for f in missing:
                print("libtab symcheck: the source %s of TOML B has no object in %s" % (f, argv[2]))
            for f in found:
                print("libtab symcheck: %s" % f)
            return 1 if (missing or found) else 0
        if len(argv) >= 4 and argv[0] == "samelib":
            found = samelib(load(argv[1]), load(argv[2]), argv[3], argv[4:])
            for f in found:
                print("libtab samelib: %s" % f)
            return 1 if found else 0
        if len(argv) in (3, 4) and argv[0] == "privcheck":      # privcheck HOST_TOML_B APP.map [--host]
            with open(argv[2], errors="replace") as fh:
                found = privcheck(load(argv[1]), fh.read(), host=argv[3:] == ["--host"])
            for f in found:
                print("libtab privcheck: %s" % f)
            return 1 if found else 0
        if len(argv) in (4, 5) and argv[0] == "mapcheck":
            libs = load(argv[1])
            ref = load(argv[4] if len(argv) == 5 else os.path.join(argv[3], "coreapp", "libs", "shared.toml"))
            app = descrec.toml_loads(open(argv[1]).read()).get("app", {})
            bfile = os.path.join(argv[3], "coreapp", "libs", "blocks.toml")
            blocks = load(bfile, "block") if os.path.isfile(bfile) else None
            taken = None
            for cand in (os.path.join(os.path.dirname(argv[2]), "sdkblocks.txt"), os.path.splitext(argv[2])[0] + ".blocks"):    # the build's record: beside the map of the build, or sdk_core_app.sh's copy of it
                if os.path.isfile(cand):
                    taken = blocks_taken(open(cand).read())
                    break
            with open(argv[2], errors="replace") as fh:
                found = mapcheck(libs, ref, fh.read(), argv[3], app.get("base_sources", []), blocks, taken, app.get("sources", []) if isinstance(app.get("sources", []), list) else [])
            for f in found:
                print("libtab mapcheck: %s" % f)
            return 1 if found else 0
    except LibTabError as e:
        print("libtab: %s" % e, file=sys.stderr)
        return 1
    print(__doc__, file=sys.stderr)
    return 2


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
