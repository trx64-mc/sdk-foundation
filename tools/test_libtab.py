#!/usr/bin/env python3
"""Host test for tools/libtab.py (T239.3 P3-1): the TOML B of the shared app loads and every file it names exists, its library table has one row per library with the entries
the TOML names, the build image's TOML reader (the subset) reads it as tomllib does, and the two checks (the generic sources name no library, the objects of a build use no
library symbol outside the table) pass a clean tree.

  python3 tools/test_libtab.py        (also collected by python3 -m pytest tools/test_libtab.py)
"""
import os
import shutil
import subprocess
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import descrec as D  # noqa: E402
import libtab as L  # noqa: E402
import sdk_api  # noqa: E402

ROOT = os.path.abspath(os.path.join(HERE, ".."))


def needs_tree(*rel):
    """a test that reads a file of TRX64U MultiCore's tree (a core of its own, the host's TOML B, its packers): skipped where this repository does not hold it"""
    missing = [r for r in rel if not os.path.exists(os.path.join(ROOT, r))]
    return unittest.skipIf(bool(missing), "needs %s of the TRX64U MultiCore tree, which this repository does not hold" % ", ".join(missing))
SHARED = os.path.join(ROOT, "coreapp", "libs", "shared.toml")
HAVE_CC = shutil.which("cc") is not None and shutil.which("nm") is not None


def write(path, text):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    open(path, "w").write(text)


def toml_b(body):
    d = tempfile.mkdtemp()
    p = os.path.join(d, "b.toml")
    write(p, '[app]\nname = "t"\n' + body)
    return p


class Tests(unittest.TestCase):
    """T239.5 D4: a library names its tests by the step of the matrix; `libtab.py tests` lists them per step, and the VIC-20's TOML B names its."""

    def test_the_tests_of_a_library_are_listed_by_step(self):
        p = toml_b('[[library]]\nname = "a"\nsources = ["a.cc"]\ntests = { unit = ["a1"], ui = ["a2", "a3"] }\n'
                   '[[library]]\nname = "b"\nsources = ["b.cc"]\ntests = { unit = ["b1"], api = ["b2"] }\n')
        out = lambda *k: subprocess.run([sys.executable, "-I", os.path.join(HERE, "libtab.py"), "tests", p] + list(k), capture_output=True, text=True, check=True).stdout.split()
        self.assertEqual(out(), ["a1", "a2", "a3", "b1", "b2"])
        self.assertEqual(out("unit"), ["a1", "b1"])
        self.assertEqual(out("ui"), ["a2", "a3"])
        self.assertEqual(out("service"), [])

    def test_a_wrong_kind_or_a_unit_named_twice_is_refused(self):
        for body, why in (('tests = { smoke = ["x"] }', "no kind 'smoke'"), ('tests = { unit = [] }', "list of unit names"),
                          ('tests = { unit = ["x"], ui = ["x"] }', "named twice")):
            p = toml_b('[[library]]\nname = "a"\nsources = ["a.cc"]\n' + body + "\n")
            with self.assertRaises(L.LibTabError) as e:
                L.load(p)
            self.assertIn(why, str(e.exception))

    @needs_tree('cores/diag/app/sdk.toml')
    def test_diag_names_a_test_for_each_step(self):       # T336 S9: the VIC-20's TOML B left the tree; diag's names a test for every step too
        libs = L.load(os.path.join(ROOT, "cores", "diag", "app", "sdk.toml"))
        kinds = {k for lib in libs for k in lib.get("tests", {})}
        self.assertEqual(kinds, set(L.TEST_KINDS))


class SharedApp(unittest.TestCase):
    def test_loads_and_files_exist(self):
        libs = L.load(SHARED)
        L.check_files(libs, ROOT)
        names = [x["name"] for x in libs]
        for need in ("c64cart", "cbm1541", "sid", "tempdisk", "cbmprg", "cbmrun", "dma", "t64", "mouse", "pad", "padkeys", "resample",
                     "newfile", "newdisk", "folderhd", "fastseek", "ftp"):
            self.assertIn(need, names)
        run = [x for x in libs if x["name"] == "cbmrun"][0]
        self.assertIn("c64_go.cc", run["sources"])                   # c64_go is part of cbmrun (P1-8)

    def test_the_new_file_and_folder_libraries_are_whole(self):
        libs = {x["name"]: x for x in L.load(SHARED)}
        self.assertEqual(libs["newdisk"]["needs"], ["newfile"])                  # the image builders place their file by newfile
        self.assertIn("newfile", libs["cbm1541"]["needs"])                       # so does the 1541's Create and Save
        self.assertEqual(sorted(libs["folderhd"]["sources"]), ["amiga_ffs.cc", "folderhd.cc", "folderhd_exports.cc", "folderhd_fold.cc"])
        self.assertEqual(libs["ftp"]["sources"], ["ftp_client.cc", "ftp_exports.cc"])
        srcs = [f for x in libs.values() for f in x["sources"]]
        for generic in ("textcopy.cc", "sectors.cc", "winslot.cc", "netfs.cc", "fm_fs.cc"):   # the files that generic code needs stay out of every library
            self.assertNotIn(generic, srcs)

    def test_table_has_a_row_per_library_with_its_entries(self):
        # the columns of a LibEntry row (libtab.h): name, bind, register_ops, capability, init, start, freeze_request, core, reg, heap_keep, heap_peak; no `table` column any more
        libs = L.load(SHARED)
        t = L.table_text(libs)
        N = "U2A3_BUDGET_NONE, U2A3_BUDGET_NONE"
        self.assertEqual(t.count('\n    { "'), len(libs) + len(L.slots(libs)))                  # one row per library, then one LibSlot row per export
        self.assertIn('{ "cbm1541", cbm1541_bind, cbm1541_register, cap_cbm1541, 0, 0, 0, 0, 0, %s },' % N, t)
        self.assertIn('static const char *const cap_cbm1541[] = { "drive_a", 0 };', t)
        self.assertNotIn('"uci"', t)                                                   # the command interface is TRX64-Ultimate's library (D49)
        self.assertIn('{ "dma", 0, 0, 0, 0, dmasvc_start, 0, 0, 0, %s },' % N, t)
        self.assertIn('{ "newfile", 0, 0, 0, 0, 0, 0, 0, 0, %s },' % N, t)              # a library without an entry: its code is called by the libraries that need it
        self.assertIn('{ "newdisk", 0, newdisk_register, cap_newdisk, 0, 0, 0, 0, 0, %s },' % N, t)
        self.assertIn('static const char *const cap_newdisk[] = { "floppy", "sio", 0 };', t)       # L-1b: an entry names several capabilities (a record-described atari800 names "sio")
        self.assertIn('{ "folderhd", folderhd_bind, 0, 0, 0, 0, 0, 0, 0, %s },' % N, t)
        self.assertIn('{ "fastseek", fastseek_bind, 0, 0, 0, 0, 0, 0, 0, %s },' % N, t)
        self.assertIn('{ "ftp", ftp_bind, 0, 0, 0, 0, 0, 0, 0, %s },' % N, t)
        self.assertIn('{ "mouse", 0, 0, 0, mouse_lib_init, 0, 0, 0, 0, %s },' % N, t)           # the gamepad, mouse and pad-key libraries (L-1): the USB hook at init, the XInput claim at the core
        self.assertIn('{ "pad", 0, 0, 0, pad_lib_init, 0, 0, pad_lib_core, 0, %s },' % N, t)
        self.assertIn('{ "padkeys", 0, 0, 0, 0, 0, 0, 0, 0, %s },' % N, t)
        self.assertIn('{ "resample", 0, 0, 0, 0, 0, 0, 0, 0, %s },' % N, t)
        self.assertIn("const void *mouse_table(void);", t)                              # the table function of an export is declared once
        self.assertIn("void pad_lib_core(CoreCtx *, const CoreDesc *, const DescRecord *);", t)
        self.assertIn("void tempdisk_lib_init(const BoardProfile &);", t)
        self.assertIn("const unsigned g_libtab_n = %d;" % len(libs), t)
        self.assertEqual(L.mk_text(libs).split()[0:2], ["LIB_SRCS_CC", "="])

    def test_an_entry_names_one_capability_or_several(self):
        p = toml_b('[[library]]\nname = "a"\nsources = ["newdisk.cc"]\nregister_ops = "newdisk_register"\ncapability = ["floppy", "sio"]\n'
                   '[[library]]\nname = "b"\nsources = ["newfile.cc"]\nregister_ops = "newfile_register"\ncapability = "iec"\n')
        t = L.table_text(L.load(p))
        self.assertIn('static const char *const cap_a[] = { "floppy", "sio", 0 };', t)
        self.assertIn('static const char *const cap_b[] = { "iec", 0 };', t)
        self.assertIn('{ "a", 0, newdisk_register, cap_a, 0, 0, 0, 0, 0, U2A3_BUDGET_NONE, U2A3_BUDGET_NONE },', t)

    def test_the_old_table_key_is_refused_for_exports(self):
        # base 4.0 (libslot.h): `table = "x_table"` of a library is gone; the table is named under exports
        p = toml_b('[[library]]\nname = "a"\nsources = ["a.cc"]\ntable = "a_table"\n')
        with self.assertRaises(L.LibTabError) as e:
            L.load(p)
        self.assertIn("the key table is gone", str(e.exception))
        self.assertIn("exports", str(e.exception))

    def test_exports_are_written_into_g_libslot_and_libslots_h(self):
        p = toml_b('[[library]]\nname = "a"\nsources = ["a.cc"]\nexports = [{ name = "alpha", major = 1, table = "alpha_table" }, { name = "beta", major = 2, table = "beta_table" }]\n'
                   '[[library]]\nname = "b"\nsources = ["b.cc"]\nexports = [{ name = "gamma", major = 3, table = "gamma_table" }]\n')
        libs = L.load(p)
        t = L.table_text(libs)
        self.assertIn("const LibSlot g_libslot[] = {", t)
        self.assertIn('{ "a", "alpha", 1u, alpha_table, 0u },', t)
        self.assertIn('{ "a", "beta", 2u, beta_table, 0u },', t)
        self.assertIn('{ "b", "gamma", 3u, gamma_table, 0u },', t)
        self.assertIn("const unsigned g_libslot_n = 3;", t)
        self.assertIn("const void *g_libslot_bound[3];", t)
        self.assertIn("const void *alpha_table(void);", t)
        self.assertLess(t.index('"alpha"'), t.index('"beta"'))                          # the order of the file is the order of the slots
        h = L.slots_text(libs)
        for line in ("#define LIBSLOT_alpha 0", "#define LIBSLOT_alpha_MAJOR 1", "#define LIBSLOT_beta 1", "#define LIBSLOT_beta_MAJOR 2", "#define LIBSLOT_gamma 2",
                     "#define LIBSLOT_gamma_MAJOR 3", "#define LIBSLOT_COUNT 3"):
            self.assertIn(line, h)
        # no library exports anything: one placeholder row, so the table is not an empty array
        t0 = L.table_text(L.load(toml_b('[[library]]\nname = "a"\nsources = ["a.cc"]\n')))
        self.assertIn("const unsigned g_libslot_n = 0;", t0)
        self.assertIn("{ 0, 0, 0, 0, 0 },", t0)

    def test_a_register_librarys_export_needs_no_table(self):
        # a library with `register` delivers its table at start (LibRecord::export_list): the slot is at_start 1 and its function reads g_libslot_bound
        p = toml_b('[[library]]\nname = "a"\nsources = ["a.cc"]\nexports = [{ name = "alpha", major = 1, table = "alpha_table" }]\n'
                   '[[library]]\nname = "r"\nsources = ["r.cc"]\nregister = "r_register"\nexports = [{ name = "rho", major = 1 }]\n')
        libs = L.load(p)
        t = L.table_text(libs)
        self.assertIn("static const void *slot_bound_1(void) { return g_libslot_bound[1]; }", t)
        self.assertIn('{ "r", "rho", 1u, slot_bound_1, 1u },', t)
        self.assertIn('{ "a", "alpha", 1u, alpha_table, 0u },', t)                      # a library without register keeps at_start 0
        self.assertIn('{ "r", 0, 0, 0, 0, 0, 0, 0, r_register, U2A3_BUDGET_NONE, U2A3_BUDGET_NONE },', t)
        self.assertIn("const unsigned g_libtab_link_order[] = { 1 };", t)
        self.assertIn('extern "C" int r_register(const LibApi *, LibRecord *);', t)                  # a register library may be C: the table is C++
        self.assertNotIn('extern "C" void', t)
        # without register an export has to name its table
        with self.assertRaises(L.LibTabError) as e:
            L.load(toml_b('[[library]]\nname = "a"\nsources = ["a.cc"]\nexports = [{ name = "alpha", major = 1 }]\n'))
        self.assertIn("names no table function", str(e.exception))
        # with register an export may not name one
        with self.assertRaises(L.LibTabError):
            L.load(toml_b('[[library]]\nname = "r"\nsources = ["r.cc"]\nregister = "r_register"\nexports = [{ name = "rho", major = 1, table = "rho_table" }]\n'))

    def test_slot_needs_reads_the_files_it_is_given_and_a_missing_file_is_a_finding(self):
        import tempfile
        d = tempfile.mkdtemp()
        write(os.path.join(d, "a.cc"), "int x = LIBSLOT_rho;\n")
        libs = L.load(toml_b('[[library]]\nname = "a"\nsources = ["a.cc"]\n[[library]]\nname = "r"\nsources = ["r.cc"]\nregister = "r_register"\nexports = [{ name = "rho", major = 1 }]\n'))
        found = L.slot_needs(libs, lambda f: os.path.join(d, f) if os.path.isfile(os.path.join(d, f)) else None)
        self.assertTrue(any("a.cc:1" in f and "needs do not list" in f for f in found), found)
        self.assertTrue(any(f.startswith("r.cc") and "not found" in f for f in found), found)

    def test_libtab_mk_splits_c_and_cc_sources(self):
        p = toml_b('[[library]]\nname = "a"\nsources = ["a.cc", "a1.c"]\n[[library]]\nname = "b"\nsources = ["b.c", "b.cc"]\n')
        mk = L.mk_text(L.load(p)).split("\n")
        self.assertEqual(mk[0], "LIB_SRCS_CC = a.cc b.cc")
        self.assertEqual(mk[1], "LIB_SRCS_C = a1.c b.c")
        shared = dict((l.split("=", 1)[0].strip(), l.split("=", 1)[1]) for l in L.mk_text(L.load(SHARED)).strip().split("\n"))
        self.assertEqual(shared["LIB_SRCS_C"].split(), [])                              # D60: the zip code is the sub-app unzip's; the shared app has no C source
        self.assertNotIn(".c ", shared["LIB_SRCS_CC"] + " ")

    def test_the_four_libraries_of_l_1_are_listed_with_their_headers(self):
        libs = {x["name"]: x for x in L.load(SHARED)}
        for name in ("mouse", "pad", "padkeys", "resample"):
            self.assertIn(name, libs)
            self.assertTrue(libs[name]["sources"], name)
        for name, api in (("mouse", "mouse_api.h"), ("pad", "pad_api.h"), ("padkeys", "padkeys_api.h")):
            self.assertIn(api, libs[name]["headers"])
            self.assertIn(api, [os.path.basename(h) for h in sdk_api.headers(ROOT)], "%s is a public header of the SDK" % api)    # the package's include/ carries it (tools/sdk_pack.sh copies this list)

    def test_every_entry_is_defined_in_a_source_of_its_library(self):
        import re
        for lib in L.load(SHARED):
            text = ""
            for f in lib["sources"]:
                text += open(L.find_file(ROOT, f)).read()
            for key in L.ENTRIES:
                if key in lib:
                    self.assertRegex(text, r"(^|\n)[A-Za-z_][^\n;]*\b%s\(" % re.escape(lib[key]), "%s: %s = %s is defined in none of its sources" % (lib["name"], key, lib[key]))

    def test_the_mouse_pad_and_padkeys_libraries_give_the_generic_code_a_table(self):
        libs = {x["name"]: x for x in L.load(SHARED)}
        for name, table in (("mouse", "mouse_table"), ("pad", "pad_table"), ("padkeys", "padkeys_table")):
            self.assertNotIn("table", libs[name])                                                   # the old library key is gone: the table is an export
            self.assertEqual(libs[name]["exports"], [{"name": name, "major": 1, "table": table}])
            self.assertTrue(any(h.endswith("_api.h") for h in libs[name]["headers"]), name)          # the table's header: the seam the generic code reads through
        self.assertEqual(libs["pad"]["core"], "pad_lib_core")
        self.assertIn("u64_resample.cc", libs["resample"]["sources"])
        for gen in ("coreapp/src/engines.cc", "coreapp/src/baseset.cc", "coreapp/src/hotkeys.cc", "coreapp/src/ops_glue.cc", "coreapp/src/run.cc"):    # the generic users name the tables, no function of the libraries
            text = open(os.path.join(ROOT, gen)).read()
            self.assertNotRegex(text, r"\b(mouse_sink_\w+|pad_(pace|reset|register)|padkey_row|usb_xinput_set_sink)\(", gen)

    def test_heap_figures_of_a_library(self):
        ok = toml_b('[[library]]\nname = "a"\nsources = ["x.cc"]\nheap_keep = 100\nheap_peak = 200\n')
        self.assertEqual(L.load(ok)[0]["heap_keep"], 100)

    def test_subset_reader_agrees_with_tomllib(self):
        text = open(SHARED).read()
        try:
            import tomllib
        except ImportError:
            self.skipTest("no tomllib")
        self.assertEqual(D._Toml(text).parse(), tomllib.loads(text))

    def test_the_generic_sources_name_no_library(self):
        self.assertEqual(L.lint(L.load(SHARED), ROOT), [])


class Planted(unittest.TestCase):
    def tree(self):
        d = tempfile.mkdtemp()
        write(os.path.join(d, "coreapp/src/libfoo.cc"), "int foo_value(void) { return 7; }\nvoid foo_bind(void) {}\n")
        write(os.path.join(d, "coreapp/src/libfoo.h"), "int foo_value(void);\n")
        write(os.path.join(d, "uicore/ui.c"), "int ui_x(void) { return 1; }\n")
        return d

    def libs(self, d):
        p = os.path.join(d, "b.toml")
        write(p, '[app]\nname = "t"\n[[library]]\nname = "foo"\nsources = ["libfoo.cc"]\nheaders = ["libfoo.h"]\nbind = "foo_bind"\n')
        return L.load(p)

    def test_lint(self):
        d = self.tree()
        libs = self.libs(d)
        write(os.path.join(d, "coreapp/src/clean.cc"), '#include "other.h"\nint c(void) { return 1; }\n')
        self.assertEqual(L.lint(libs, d), [])

    @unittest.skipUnless(HAVE_CC, "needs cc and nm")
    def test_symcheck(self):
        d = self.tree()
        libs = self.libs(d)
        o = os.path.join(d, "obj")
        os.makedirs(o)
        write(os.path.join(d, "coreapp/src/plain.c"), "int p(void) { return 2; }\n")
        write(os.path.join(d, "libfoo.c"), "int foo_value(void) { return 7; }\nvoid foo_bind(void) {}\n")
        for src, obj in (("libfoo.c", "libfoo.o"), ("coreapp/src/plain.c", "plain.o")):
            subprocess.check_call(["cc", "-c", "-o", os.path.join(o, obj), os.path.join(d, src)])
        self.assertEqual(L.symcheck(libs, o, d), ([], []))


DIAG_B = os.path.join(ROOT, "cores", "diag", "app", "sdk.toml")


@needs_tree('cores/diag/app/sdk.toml')
class DiagApp(unittest.TestCase):
    """T239.3 V-4 (S11, S12): the TOML B of a core's own app. T336 S9: diag's, the only one of this tree (the VIC-20's was)."""

    def test_the_toml_b_loads_and_its_files_exist(self):
        libs = L.load(DIAG_B)
        self.assertEqual([lib["name"] for lib in libs], ["diag", "pad"])
        own = os.path.join(ROOT, "cores", "diag", "app", "lib")
        for lib in libs:
            for f in lib["sources"] + lib.get("headers", []):
                self.assertTrue(os.path.isfile(os.path.join(own, f)) or L.find_file(ROOT, f), "%s of library %s is in none of the source directories" % (f, lib["name"]))
        app = D.toml_loads(open(DIAG_B).read())["app"]
        self.assertEqual(app["desc"], "portdiag_desc")
        self.assertIn("const CoreDesc portdiag_desc", open(os.path.join(own, "portdiag.cc")).read())
        self.assertTrue(os.path.isfile(os.path.join(ROOT, "cores", "diag", "app", app["toml_a"])))
        for f in app.get("base_sources", []):
            self.assertTrue(os.path.isfile(os.path.join(ROOT, "coreapp", "cores", f)))

    def test_it_names_no_library_the_core_does_not_use(self):
        # S11: the shared app links every library; diag has its own code and the gamepads, nothing of the drive, the cartridge, UCI, SID, DMA, the temp disk, T64 or online search
        names = {lib["name"] for lib in L.load(DIAG_B)}
        self.assertEqual(names & {"cbm1541", "c64cart", "uci", "sid", "dma", "tempdisk", "t64", "online"}, set())

    def test_the_gamepad_library_is_the_shared_one(self):
        # S12: the same sources and entries as the shared app's gamepad library
        self.assertEqual(L.samelib(L.load(SHARED), L.load(DIAG_B), "pad"), [])

    def test_no_own_app_links_the_zip_library(self):
        # T239.3 D60: Unzip is a sub-app that carries miniz; no TOML B (shared or a core's own) lists a library "miniz"
        own = sorted(d for d in os.listdir(os.path.join(ROOT, "cores")) if os.path.isfile(os.path.join(ROOT, "cores", d, "app", "sdk.toml")))
        self.assertIn("diag", own)         # T336 S9: diag is the only core of this tree with an app of its own (twelve were)
        for toml in [SHARED] + [os.path.join(ROOT, "cores", core, "app", "sdk.toml") for core in own]:
            self.assertNotIn("miniz", [lib["name"] for lib in L.load(toml)], toml)

    def test_a_link_map_with_what_the_toml_b_names_passes(self):
        libs = L.load(DIAG_B)
        objs = ["obj/%s.o" % os.path.splitext(f)[0] for lib in libs for f in lib["sources"]] + ["obj/table.o", "lib/libtrxbase.a(ops.o)", "lib/libtrxbase.a(settings.o)"]
        text = "Linker script and memory map\n" + "".join(" .text 0x1000 0x20 %s\n" % o for o in objs)
        self.assertEqual(L.mapcheck(libs, L.load(SHARED), text, ROOT, []), [])
        self.assertEqual(L.samelib(L.load(SHARED), libs, "pad", [], text=lambda p: text), [])


@needs_tree('host/app/sdk.toml')
class PrivilegeTests(unittest.TestCase):
    """T239.6 S5 (D10): the host's flash, esp32 and install libraries are inputs of the host's link and of no other app's."""

    def host_libs(self):
        return L.load(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "host", "app", "sdk.toml"))

    def test_the_host_toml_b_has_the_three_privileged_libraries(self):
        self.assertEqual(sorted(set(L.PRIVILEGED) - {l["name"] for l in self.host_libs()}), [])

    def test_a_core_link_with_a_raw_flash_source_is_refused_and_the_hosts_needs_them(self):
        libs = self.host_libs()
        flash = next(l for l in libs if l["name"] == "flash")["sources"][0][:-3]
        self.assertEqual(L.privcheck(libs, "obj/diag.o obj/hw.o"), [])
        self.assertIn("is in this app's link", L.privcheck(libs, "obj/diag.o obj/%s.o" % flash)[0])
        self.assertIn("is no input of the host's link", L.privcheck(libs, "obj/hostui.o", host=True)[0])


class LinkOrderTests(unittest.TestCase):
    """Base 4.0 (P2-6): the base links the libraries with `register` after the libraries their needs name; a cycle is refused with both names."""

    @staticmethod
    def lib(name, needs=(), register=True):
        d = {"name": name, "sources": [name + ".cc"], "needs": list(needs)}
        if register:
            d["register"] = name + "_register"
        return d

    def test_trx64u_toml_b_links_in_the_order_of_its_needs(self):
        base = [self.lib(n, register=False) for n in ("c64cart", "cbm1541", "uci", "tempdisk", "cbmprg")]
        theirs = [self.lib("trx64u", ["c64cart", "cbm1541", "uci", "tempdisk", "cbmprg", "ring"]), self.lib("monitor", ["ring"]),
                  self.lib("ring", ["c64cart", "cbm1541", "uci"]), self.lib("online")]
        order = [l["name"] for l in L.link_order(base + theirs)]
        self.assertLess(order.index("ring"), order.index("trx64u"))         # a need later in the file comes first
        self.assertLess(order.index("ring"), order.index("monitor"))
        self.assertLess(order.index("trx64u"), order.index("monitor"))        # ties keep the order of the file
        self.assertLess(order.index("monitor"), order.index("online"))
        t = L.table_text(base + theirs)
        regs = [i for i, l in enumerate(base + theirs) if "register" in l]
        self.assertIn("const unsigned g_libtab_link_order[] = { 7, 5, 6, 8 };", t)
        self.assertEqual(len(regs), 4)

    def test_a_cycle_of_needs_is_refused_with_both_names(self):
        with self.assertRaises(L.LibTabError) as e:
            L.link_order([self.lib("a", ["b"]), self.lib("b", ["a"])])
        self.assertIn("'a'", str(e.exception))
        self.assertIn("'b'", str(e.exception))


BLOCKS = os.path.join(ROOT, "coreapp", "libs", "blocks.toml")


def blocks_file(body):
    d = tempfile.mkdtemp()
    p = os.path.join(d, "blocks.toml")
    write(p, body)
    return p


TWO = """
[[block]]
name = "alpha"
sources = ["alpha.cc"]
headers = ["alpha.h"]
hold = "alpha_hold"
owns = ["alpha."]
take = { kinds = ["core"], tables = ["freeze"] }

[[block]]
name = "beta"
sources = ["beta.cc"]
headers = ["beta.h"]
needs = ["gamma"]
take = { kinds = ["core"], ops = ["beta."], caps = ["drive_a"] }

[[block]]
name = "gamma"
sources = ["gamma.cc"]
headers = ["gamma.h"]
take = { kinds = ["core"] }

[[block]]
name = "kern"
sources = ["kern.cc"]
take = { always = true }
"""


class Blocks(unittest.TestCase):
    """T354 D5, D6: the blocks of coreapp/libs/blocks.toml, what makes the build take one, and the check of the record's names (S10)."""

    def blocks(self):
        return L.load(blocks_file(TWO), "block")

    def test_the_blocks_file_of_the_sdk_loads_and_its_files_exist(self):
        blocks = L.load(BLOCKS, "block")
        L.check_files(blocks, ROOT)
        self.assertIn("freeze", [b["name"] for b in blocks])

    def test_a_block_needs_a_take_and_only_known_keys(self):
        for body, word in (('[[block]]\nname = "a"\nsources = ["a.cc"]\n', "no `take`"),
                           ('[[block]]\nname = "a"\nsources = ["a.cc"]\ntake = { tables = ["x"], when = ["y"] }\n', "no key 'when'"),
                           ('[[block]]\nname = "a"\nsources = ["a.cc"]\ntake = { kinds = ["moon"] }\n', "moon"),
                           ('[[block]]\nname = "a"\nsources = ["a.cc"]\nowns = ["a"]\ntake = { always = true }\n', "ending in a dot")):
            with self.assertRaises(L.LibTabError) as e:
                L.load(blocks_file(body), "block")
            self.assertIn(word, str(e.exception))

    def test_every_trigger_takes_its_block_and_names_the_reason(self):
        b = self.blocks()
        got, why = L.choose(b, "core", {"freeze": {"mask": 2}}, [])
        self.assertEqual([x["name"] for x in got], ["alpha", "kern"])
        self.assertEqual(why["alpha"], ["the record has [freeze]"])
        got, why = L.choose(b, "core", {}, ["beta.run"])                      # an operation of the record: beta, and gamma because beta needs it
        self.assertEqual([x["name"] for x in got], ["beta", "gamma", "kern"])
        self.assertEqual(why["beta"], ['the record names "beta.run"'])
        self.assertEqual(why["gamma"], ["needed by beta"])
        got, why = L.choose(b, "core", {"core": {"caps": ["drive_a"]}}, [])
        self.assertIn("the core has the capability drive_a", why["beta"])
        got, why = L.choose(b, "core", {}, [], {"gamma.h": "lib.cc"})         # a source includes the header
        self.assertEqual(why["gamma"], ["lib.cc includes gamma.h"])
        got, why = L.choose(b, "core", {}, [])                                # nothing used: only what is always there
        self.assertEqual([x["name"] for x in got], ["kern"])

    def test_a_literal_of_the_cores_own_code_that_names_a_blocks_operation_takes_the_block(self):
        d = tempfile.mkdtemp()
        write(os.path.join(d, "core.cc"), 'static const char *OP = "beta.run";   // "alpha.go" in a comment\n/* "alpha.go" */\n#include "alpha.go"\nconst char *x = "not a name";\nconst char *y = "File.Name";\n')
        lits = L.scan_names([os.path.join(d, "core.cc")])
        self.assertEqual(lits, {"beta.run": "core.cc"})                       # found; not the comments, not the include line, not what is no name
        got, why = L.choose(self.blocks(), "core", {}, [], None, literals=lits)
        self.assertEqual(why["beta"], ['core.cc names "beta.run"'])
        self.assertEqual(why["gamma"], ["needed by beta"])
        got, why = L.choose(self.blocks(), "core", {}, [], None, literals=L.scan_names([]))
        self.assertEqual([x["name"] for x in got], ["kern"])                  # nothing named: no block
        got, why = L.choose(self.blocks(), "host", None, [], None, literals=lits)
        self.assertEqual([x["name"] for x in got], ["kern"])                  # a host has none of them

    def test_the_names_a_literal_may_have_and_the_scan_of_strings(self):
        self.assertEqual(L.string_literals('a("x.y"); // "c.d"\n/* "e.f" */ b("g\\"h.i", \'"\');\n#include "j.k"\n  # include "l.m"\nc("n.o");'), ['x.y', 'g\\"h.i', 'n.o'])
        self.assertEqual(L.load(blocks_file('[[block]]\nname = "a"\nsources = ["a.cc"]\nowns = ["a.b_c", "d."]\ntake = { always = true }\n'), "block")[0]["owns"], ["a.b_c", "d."])

    @needs_tree('cores/diag/app/sdk.toml')
    def test_the_link_map_holds_the_sources_of_the_blocks_taken_and_none_of_the_others(self):
        b = self.blocks()
        libs = L.load(DIAG_B)
        base = ["obj/%s.o" % os.path.splitext(f)[0] for lib in libs for f in lib["sources"]]
        text = lambda objs: "Linker script and memory map\n" + "".join(" .text 0x1000 0x20 %s\n" % o for o in objs)
        kern, alpha = ["obj/kern.o"], ["obj/alpha.o"]
        self.assertEqual(L.mapcheck(libs, [], text(base + kern + alpha), ROOT, [], b, ["kern", "alpha"]), [])
        got = L.mapcheck(libs, [], text(base + kern), ROOT, [], b, ["kern", "alpha"])               # a source of a block taken is missing
        self.assertEqual(got, ["the source alpha of block alpha (taken) is no input of the link"])
        got = L.mapcheck(libs, [], text(base + kern + alpha), ROOT, [], b, ["kern"])                # a source of a block not taken is in (the host above all)
        self.assertEqual(got, ["alpha.o (block alpha, not taken) is in the link"])
        got = L.mapcheck(libs, [], text(base + kern), ROOT, [], b, None)                           # no record of the choice: not checked silently
        self.assertEqual(len(got), 1)
        self.assertIn("sdkblocks.txt", got[0])
        self.assertEqual(L.blocks_taken("# T354 D5: the blocks. Not taken: alpha\nkern: always\nbeta: the record names \"beta.run\"\n"), ["kern", "beta"])

    def test_a_source_with_the_stem_of_a_block_source_is_refused(self):
        b = self.blocks()
        lib = [{"name": "mine", "sources": ["beta.cc", "own.cc"]}]
        got = L.block_clashes(b, lib, ["sub/kern.c"])
        self.assertEqual(len(got), 2)
        self.assertIn("the source beta.cc of library mine has the file stem of the source of block beta", got[0])
        self.assertIn("the source sub/kern.c of the application has the file stem of the source of block kern", got[1])
        self.assertIn("shadow", got[0])
        self.assertEqual(L.block_clashes(b, [{"name": "mine", "sources": ["other.cc"]}], []), [])
        got = L.mapcheck(lib, [], "obj/beta.o obj/own.o", ROOT, [], b, [])
        self.assertTrue(any("shadow" in x for x in got))                                          # mapcheck says it as well

    def test_the_host_takes_none_of_the_core_blocks_and_refuses_one_a_source_includes(self):
        b = self.blocks()
        got, why = L.choose(b, "host", None, [])
        self.assertEqual([x["name"] for x in got], ["kern"])
        with self.assertRaises(L.LibTabError) as e:
            L.choose(b, "host", None, [], {"alpha.h": "hostui.cc"})
        self.assertIn("hostui.cc includes alpha.h", str(e.exception))
        self.assertIn('kind "host"', str(e.exception))

    def test_the_include_scan_goes_through_the_applications_headers_and_stops_at_a_block(self):
        d = tempfile.mkdtemp()
        write(os.path.join(d, "lib.cc"), '#include "mine.h"\n')
        write(os.path.join(d, "mine.h"), '#include "gamma.h"\n')
        write(os.path.join(d, "gamma.h"), '#include "deep.h"\n')
        write(os.path.join(d, "deep.h"), "\n")
        got = L.scan_includes([os.path.join(d, "lib.cc")], [d], {"gamma.h"})
        self.assertIn("gamma.h", got)
        self.assertNotIn("deep.h", got)                                      # a block's own includes are not the application's

    def test_the_table_has_the_blocks_in_front_and_their_entries(self):
        b = self.blocks()
        t = L.table_text([x for x in b if x["name"] == "alpha"] + [self.lib("a")])
        self.assertNotIn('"alpha"', t.split("g_libtab[]")[1].split("g_libblk")[0])                       # a block with only block entries is no row of the library table ...
        self.assertIn("const LibBlock *const g_libblk[] = { &blk_alpha };", t)                             # ... its entries are a LibBlock of their own in g_libblk
        self.assertIn("const unsigned g_libblk_n = 1;", t)
        self.assertIn('static const LibBlock blk_alpha = { alpha_hold, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 };', t)
        self.assertIn("void alpha_hold(CoreCtx *);", t)
        d = tempfile.mkdtemp()
        libs, rest = L.with_blocks(L.load(SHARED), ["table", SHARED, d, "--blocks", BLOCKS, "--take", "freeze"])
        self.assertEqual(libs[0]["name"], "freeze")
        self.assertEqual(rest, ["table", SHARED, d])
        with self.assertRaises(L.LibTabError):
            L.with_blocks([], ["--blocks", BLOCKS, "--take", "nothing"])

    def lib(self, n):
        return {"name": n, "sources": [n + ".cc"]}

    def test_a_block_includes_only_the_blocks_it_needs(self):
        root = tempfile.mkdtemp()
        for f, text in (("alpha.cc", '#include "alpha.h"\n#include "gamma.h"\n'), ("alpha.h", ""), ("beta.cc", '#include "alpha.h"\n#include "gamma.h"\n'), ("beta.h", ""),
                        ("gamma.cc", ""), ("gamma.h", ""), ("kern.cc", "")):
            write(os.path.join(root, "coreapp", "src", f), text)
        found = L.blocklint(self.blocks(), root)
        self.assertEqual(len(found), 2)                                       # alpha.cc takes gamma.h without needing gamma; beta.cc takes alpha.h without needing alpha (gamma it needs)
        self.assertIn("alpha.cc:2 (block alpha) includes gamma.h of block gamma", found[0])
        self.assertIn("beta.cc:1 (block beta) includes alpha.h of block alpha", found[1])
        self.assertEqual(L.blocklint(L.load(BLOCKS, "block"), ROOT), [])         # the blocks of the SDK hold it

    @unittest.skipUnless(HAVE_CC, "needs cc and nm")
    def test_a_block_with_a_global_constructor_is_a_finding(self):
        d = tempfile.mkdtemp()
        write(os.path.join(d, "a.cc"), "struct S { S(); int x; }; S::S() : x(1) {}\nS g;\n")
        write(os.path.join(d, "b.cc"), "int f(void) { return 1; }\n")
        for n in ("a", "b"):
            subprocess.run(["cc", "-x", "c++", "-c", os.path.join(d, n + ".cc"), "-o", os.path.join(d, n + ".o")], check=True)
        blocks = [{"name": "p", "sources": ["a.cc"]}, {"name": "q", "sources": ["b.cc"]}]
        self.assertEqual(L.ctorcheck(blocks, d), ["block p: a.cc has a global constructor"])

    def test_the_ledger_lets_a_known_finding_through_and_refuses_a_stale_line(self):
        import tempfile
        d = tempfile.mkdtemp()
        led = os.path.join(d, "blocks.ledger")
        open(led, "w").write("# comment\ninclude menuctl.h run.h\nsymbol menuctl _Z3foov\nctor run.cc\ninclude gone.cc ui.h\n")
        ledger = L.ledger_load(led)
        found = ["coreapp/src/menuctl.h:14 includes run.h (library coreloop)", "coreapp/src/other.cc:3 includes run.h (library coreloop)"]
        rest, stale = L.ledger_filter(found, ledger, ("include",))
        self.assertEqual(rest, [found[1]])                                          # the ledger names menuctl.h, not other.cc
        self.assertEqual(len(stale), 1)
        self.assertIn("blocks.ledger:5", stale[0])                                  # gone.cc no longer includes ui.h: the line goes
        rest, stale = L.ledger_filter(["menuctl.o uses _Z3foov (library hotkeys)", "block coreloop: run.cc has a global constructor"], ledger, ("symbol", "ctor"))
        self.assertEqual((rest, stale), ([], []))
        open(led, "w").write("include a b c\n")
        with self.assertRaises(L.LibTabError):
            L.ledger_load(led)

    def test_the_include_scan_matches_the_file_the_include_resolves_to(self):
        d, own = tempfile.mkdtemp(), tempfile.mkdtemp()
        sdk = os.path.join(d, "sdk")
        os.mkdir(sdk)
        for h in ("ui.h", "run.h", "volume.h", "tone.h"):
            write(os.path.join(sdk, h), "\n")                                  # the blocks' headers
            write(os.path.join(own, h), "\n")                                  # the core's own, of the same name
        write(os.path.join(own, "core.cc"), '#include "ui.h"\n#include <run.h>\n#include "volume.h"\n#include "tone.h"\n')
        stop = {"ui.h", "run.h", "volume.h", "tone.h"}
        self.assertEqual(L.scan_includes([os.path.join(own, "core.cc")], [own, sdk], stop, [own]), {})        # all four are the core's own
        write(os.path.join(own, "core.cc"), '#include "ui.h"\n#include <run.h>\n')
        os.remove(os.path.join(own, "run.h"))
        self.assertEqual(L.scan_includes([os.path.join(own, "core.cc")], [own, sdk], stop, [own]), {"run.h": "core.cc"})   # angle brackets count like quotes; run.h is the block's
        self.assertEqual(sorted(L.scan_includes([os.path.join(own, "core.cc")], [own, sdk], stop)), ["run.h", "ui.h"])     # without own directories: by name, as before
        write(os.path.join(own, "mine.h"), '#include "ui.h"\n')
        write(os.path.join(own, "core.cc"), '#include "mine.h"\n')
        self.assertEqual(L.scan_includes([os.path.join(own, "core.cc")], [own, sdk], stop, [own]), {})        # through the core's own header: still its own ui.h

    def test_the_name_check_refuses_what_only_an_absent_block_provides(self):
        absent = {"alpha": ('r.add_op("alpha.go", a, 0, f); r.add_state("alpha.state", g);', ["alpha."])}
        names = [("operation", "alpha.go", 'task "Go"'), ("state", "alpha.state", 'media "X"'), ("operation", "mine.run", 'task "Run"'), ("operation", "alpha.dyn", 'task "Dyn"')]
        bad = L.name_check(names, absent, ['r.add_op("mine.run", a, 0, f);'])
        self.assertEqual(len(bad), 3)                                          # alpha.go, alpha.state and alpha.dyn (the prefix it owns: nobody here has it)
        self.assertIn('task "Go": the operation "alpha.go" needs the block "alpha"', bad[0])
        self.assertTrue(all("mine.run" not in x for x in bad))                 # the core's own name: let through
        self.assertEqual(L.name_check(names, absent, ['r.add_op("alpha.go", a, 0, f); r.add_state("alpha.state", g); r.add_op("alpha.dyn", a, 0, f);']), [])   # the core registers them itself
        self.assertEqual(L.name_check([("operation", "other.thing", "row")], absent, []), [])     # an unknown name is the core's C++: no alarm

    def test_record_names_reads_the_fields_the_check_of_ops_reads(self):
        fake = {"task": [{"label": "Go", "op": "t.go", "ask_state": "", "show_state": "t.s !x"}], "media": [{"name": "D", "state": "t.m", "eject_op": "t.eject"}],
                "ftype": [{"ext": "d64", "actions": [{"label": "Mount", "op": "t.mount", "repeat_op": ""}], "inner": []}], "cset": [{"key": "K", "apply": "t.apply"}],
                "node": [], "key": [{"do": "op", "op": "t.key", "when": "!t.when"}], "place": [], "action": [], "setting": [], "poll": None}
        got = {(k, n) for k, n, _ in L.record_names(fake)}
        self.assertEqual(got, {("operation", "t.go"), ("state", "t.s"), ("state", "t.m"), ("operation", "t.eject"), ("operation", "t.mount"), ("operation", "t.apply"), ("operation", "t.key"), ("state", "t.when")})


if __name__ == "__main__":
    unittest.main()
