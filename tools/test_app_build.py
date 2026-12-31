#!/usr/bin/env python3
"""Host test for tools/app_build.py (T239.3 P3-2): the [sizes] table of a TOML B (defaults read from the headers, the range of each key, the coupling of two keys), the appsizes.h that
carries what a TOML B names, the record checked against the same table (the compiler and the reader refuse the same record), the split of the sources into the ones that depend on the
core and the ones that do not (from the compiler's own .d file, else from the text), and the flag list of the SDK against the core app Makefile. Unit and happy path.

  python3 tools/test_app_build.py        (also collected by python3 -m pytest tools/test_app_build.py)
"""
import os
import shutil
import subprocess
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import app_build as A  # noqa: E402
import descrec as D  # noqa: E402
import libtab as L  # noqa: E402

ROOT = os.path.abspath(os.path.join(HERE, ".."))


def needs_tree(*rel):
    """a test that reads a file of TRX64U MultiCore's tree (a core of its own, the host's TOML B, its packers): skipped where this repository does not hold it"""
    missing = [r for r in rel if not os.path.exists(os.path.join(ROOT, r))]
    return unittest.skipIf(bool(missing), "needs %s of the TRX64U MultiCore tree, which this repository does not hold" % ", ".join(missing))
INC = [os.path.join(ROOT, "coreapp", "src")]
MAKEFILE = os.path.join(ROOT, "host-app", "target", "u64ii", "riscv", "coreapp", "Makefile")
APPFLAGS = os.path.join(ROOT, "app", "lib", "appflags.mk")
EXAMPLE = os.path.join(ROOT, "app", "sdkpkg", "example", "app")


def write(path, text):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    open(path, "w").write(text)


def toml_b(body):
    d = tempfile.mkdtemp()
    p = os.path.join(d, "b.toml")
    write(p, '[app]\nname = "t"\n' + body)
    return p


class Sizes(unittest.TestCase):
    def test_every_default_is_the_headers(self):
        eff = A.effective({}, INC)
        self.assertEqual(eff["ops"], 400)
        self.assertEqual(eff["report_bytes"], 28672)
        self.assertEqual(eff["record_bytes"], 0x20000)
        self.assertEqual(eff["rec_values"], 8192)
        self.assertEqual(len(eff), len(A.SIZES))

    def test_the_shared_app_names_no_size(self):
        self.assertEqual(A.load_sizes(os.path.join(ROOT, "coreapp", "libs", "shared.toml"), INC), {})

    def test_appsizes_carries_what_is_named(self):
        p = toml_b("[sizes]\nops = 500\nrecord_bytes = 65536\nrec_ftypes = 20\n")
        out = tempfile.mkdtemp()
        named = A.cmd_sizes(p, out, INC)
        self.assertEqual(named, {"ops": 500, "record_bytes": 65536, "rec_ftypes": 20})
        text = open(os.path.join(out, "appsizes.h")).read()
        self.assertIn("#define OPS_MAX 500\n", text)
        self.assertIn("#define DESCREC_MAX_SIZE 65536U\n", text)
        self.assertIn("#define DR_FTYPES 20\n", text)
        self.assertNotIn("STATES_MAX", text)
        self.assertFalse([l for l in text.split("\n") if l.lstrip().startswith("//")])        # -include of assembler files too: no // comment line

    def test_elements_reach_appsizes_and_the_compiler(self):
        p = toml_b("[sizes]\nelements = 3\n")
        out = tempfile.mkdtemp()
        named = A.cmd_sizes(p, out, INC)
        self.assertEqual(named, {"elements": 3})
        self.assertIn("#define OVL_ELEMENTS_MAX 3\n", open(os.path.join(out, "appsizes.h")).read())
        self.assertEqual(A.effective({}, INC)["elements"], 16)                         # overlay.h's own number when TOML B names none
        self.assertEqual(A.effective({"elements": 3}, INC)["elements"], 3)

    def test_every_key_names_a_macro_the_headers_define(self):
        for key, (macro, header, _, _) in A.SIZES.items():
            text = open(os.path.join(INC[0], header)).read()
            self.assertRegex(text, r"(?m)^#ifndef %s\b" % macro, key)         # the header lets the build override it


class Record(unittest.TestCase):
    def setUp(self):
        self.limits = dict(D.LIMITS)
        self.mods = {k: getattr(D, k) for k in ("MAX_SIZE", "KEYS_MAX", "WINDOWS_MAX", "BLOCKS_MAX", "PROPS_MAX", "FIELDS_MAX", "STATES_MAX", "ELEMENTS_MAX")}

    def tearDown(self):
        D.LIMITS.clear()
        D.LIMITS.update(self.limits)
        for k, v in self.mods.items():
            setattr(D, k, v)

    def test_the_example_record_fits_the_example_sizes(self):
        rec = os.path.join(tempfile.mkdtemp(), "r.bin")
        D.apply_sizes(A.load_sizes(os.path.join(EXAMPLE, "toml_b.toml"), INC))
        open(rec, "wb").write(D.compile_checked(open(os.path.join(EXAMPLE, "desc.toml")).read(), None, what="desc.toml", maps={}))
        A.cmd_record(os.path.join(EXAMPLE, "toml_b.toml"), rec, INC)

    def test_the_element_maximum_of_toml_b_is_the_compilers(self):
        def ui(n):
            return "".join('[[element]]\nname = "e%d"\nanchor = "center"\nw = 10\nh = 10\n' % i for i in range(n))
        D.apply_sizes(A.load_sizes(toml_b("[sizes]\nelements = 3\n"), INC))
        self.assertEqual(D.ELEMENTS_MAX, 3)
        D.compile_checked(ui(3), None, what="ui.toml", maps={})
        with self.assertRaises(D.DescError):
            D.compile_checked(ui(4), None, what="ui.toml", maps={})

    def test_apply_sizes_moves_the_compilers_limits(self):
        D.apply_sizes({"rec_binds": 900, "rec_keys": 80, "record_bytes": 0x40000, "ops": 5})
        self.assertEqual(D.LIMITS["bind"], 900)
        self.assertEqual(D.KEYS_MAX, 80)
        self.assertEqual(D.MAX_SIZE, 0x40000)


class HostRecord(unittest.TestCase):
    """T239.6 S1: [app] record of a host-kind TOML B, compiled against its [sizes] into apprec.c (app_record[], app_record_n)."""
    setUp, tearDown = Record.setUp, Record.tearDown                    # the compiler's maxima are put back after each test
    HOST = os.path.join(ROOT, "host", "app", "sdk.toml")
    MAPS = [os.path.join(ROOT, "app", "sdkpkg", "maps")]

    @staticmethod
    def c_bytes(text):
        body = text.split("app_record[] __attribute__((aligned(4))) = {", 1)[1].split("};", 1)[0]
        return bytes(int(x, 16) for x in body.replace(",", " ").split())

    @needs_tree('host/app/sdk.toml')
    def test_the_hosts_record_is_its_files_merged_and_compiled(self):
        files = A.record_files(self.HOST)
        self.assertEqual([os.path.relpath(p, os.path.dirname(self.HOST)) for p in files],
                         ["menu/%s.toml" % n for n in ("frame", "route", "f1", "f3", "f5", "f7", "f8", "keys", "legends", "api")])
        blob = A.app_record(self.HOST, INC, self.MAPS)
        self.assertEqual(blob, D.compile_files([(os.path.basename(p), open(p).read()) for p in files], maps=D.load_maps(self.MAPS)))
        self.assertEqual(D.KEYS_MAX, 256)                               # the host's [sizes] rec_keys
        out = tempfile.mkdtemp()
        self.assertEqual(A.cmd_apprec(self.HOST, out, INC, self.MAPS), len(blob))
        text = open(os.path.join(out, "apprec.c")).read()
        self.assertEqual(self.c_bytes(text), blob)
        self.assertIn("const uint32_t app_record_n = %du;" % len(blob), text)
        self.assertIn('extern "C" {', text)
        stamp = os.stat(os.path.join(out, "apprec.c")).st_mtime_ns
        os.utime(os.path.join(out, "apprec.c"), ns=(stamp - 10 ** 9, stamp - 10 ** 9))
        A.cmd_apprec(self.HOST, out, INC, self.MAPS)                    # the same record: the file is not written again (make rebuilds nothing)
        self.assertEqual(os.stat(os.path.join(out, "apprec.c")).st_mtime_ns, stamp - 10 ** 9)

    def test_the_record_is_held_to_the_sizes_of_its_toml_b(self):
        rows = "".join('[[key]]\nnode = "menu"\nkey = "f%d"\ndo = "swallow"\n' % (1 + i % 8) for i in range(65))
        small = toml_b('record = "r.toml"\n')
        write(os.path.join(os.path.dirname(small), "r.toml"), rows)
        with self.assertRaises(A.BuildError):
            A.app_record(small, INC)                                    # descrec.h's 64 rows
        big = toml_b('record = ["r.toml"]\n[sizes]\nrec_keys = 256\n')
        write(os.path.join(os.path.dirname(big), "r.toml"), rows)
        self.assertTrue(A.app_record(big, INC))

    def test_what_record_may_name(self):
        self.assertEqual(A.record_files(toml_b("")), [])
        self.assertIsNone(A.app_record(toml_b(""), INC))
        for bad in ('record = "../x.toml"\n', 'record = []\n', 'record = 3\n', 'record = "x.txt"\n', 'record = "gone.toml"\n', 'record = ["a.toml", "a.toml"]\n'):
            p = toml_b(bad)
            write(os.path.join(os.path.dirname(p), "a.toml"), "")
            with self.assertRaises(A.BuildError, msg=bad):
                A.record_files(p)
        with self.assertRaises(A.BuildError):
            A.cmd_apprec(toml_b(""), tempfile.mkdtemp(), INC)          # nothing to link


class Split(unittest.TestCase):
    def tree(self):
        d = tempfile.mkdtemp()
        inc = os.path.join(d, "inc")
        src = os.path.join(d, "src")
        write(os.path.join(inc, "ops.h"), "#define OPS_MAX 4\n")
        write(os.path.join(inc, "plain.h"), "int plain(void);\n")
        write(os.path.join(inc, "viaops.h"), '#include "ops.h"\n')
        write(os.path.join(src, "a.cc"), '#include "plain.h"\n')
        write(os.path.join(src, "b.cc"), '#include "viaops.h"\n')
        write(os.path.join(src, "c.c"), '#include <stdint.h>\n#include "plain.h"\n')
        listing = os.path.join(d, "incdirs.txt")
        write(listing, inc + "\n")
        return d, inc, src, listing

    def test_by_text(self):
        d, inc, src, listing = self.tree()
        got = A.sized([inc], [os.path.join(src, f) for f in ("a.cc", "b.cc", "c.c")])
        self.assertEqual([os.path.basename(x) for x in got], ["b.cc"])

    def test_split_writes_both_lists(self):
        d, inc, src, listing = self.tree()
        out = os.path.join(d, "out", "sdkbase")
        A.cmd_split([inc], out, [os.path.join(src, f) for f in ("a.cc", "b.cc")])
        self.assertEqual([os.path.basename(x.strip()) for x in open(os.path.join(out, "sized.real"))], ["b.cc"])
        self.assertEqual([os.path.basename(x.strip()) for x in open(os.path.join(out, "unsized.real"))], ["a.cc"])

    def test_the_core_apps_sources_split_into_both_groups(self):
        # the real include path: what the closure of the text says about the tree's own sources
        incs = [os.path.join(ROOT, d) for d in ("coreapp/src", "app/sdk", "app/loaders", "app/lib/cbm1541", "uicore", "coreapp/cores")]
        got = {os.path.basename(x) for x in A.sized(incs, [os.path.join(ROOT, "coreapp/src", f) for f in ("ops.cc", "descrec.cc", "diag.cc", "sha256.c", "heapcfg.c")])}
        self.assertEqual(got, {"ops.cc", "descrec.cc", "diag.cc"})


class RetiredBaseBlocks(unittest.TestCase):
    def test_a_toml_b_of_sdk_0_7_may_still_name_partition(self):
        import contextlib, io
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            got = A.drop_retired(["cart_regs", "partition", "audio_master"], "sdk.toml")
        self.assertEqual(got, ["cart_regs", "audio_master"])
        self.assertIn("base_blocks names partition", out.getvalue())
        self.assertIn("left out", out.getvalue())

    def test_a_block_that_is_not_retired_stays(self):
        self.assertEqual(A.drop_retired(["cart_regs"], "sdk.toml"), ["cart_regs"])


class CoreAppToml(unittest.TestCase):
    """V-4: a core's app is linked against its own TOML A and the blocks of the base's TOML A that its TOML B names (descrec.merge_toml_a). T336 S9: the core is diag, the only one of this tree (the VIC-20 was)."""

    def diag_head(self):
        app = os.path.join(ROOT, "cores", "diag", "app")
        core = D.toml_loads(open(os.path.join(app, "gateware.toml")).read())
        sdk = D.toml_loads(open(os.path.join(app, "sdk.toml")).read())["app"]
        base = D.toml_loads(open(os.path.join(ROOT, "coreapp", "gateware", sdk["base_toml_a"])).read())
        doc = D.resolve_maps(D.merge_toml_a(core, base, sdk["base_blocks"], "t"), D.load_maps([os.path.join(ROOT, "app", "sdkpkg", "maps")]))
        return sdk, core, doc, D.drivers_files(doc, "t")[0]

    @needs_tree('cores/diag/app/gateware.toml')
    def test_the_diag_driver_table_holds_the_blocks_its_two_files_name(self):
        sdk, core, doc, head = self.diag_head()
        self.assertEqual(sdk["base_toml_a"], "host.toml")        # V-4b: the core runs on the host bitstream, its base blocks are the host's
        self.assertEqual(sorted(b["name"] for b in doc["block"]), sorted(sdk["base_blocks"] + [b["name"] for b in core["block"]]))
        for macro in ("DRV_HAS_cart_regs", "DRV_HAS_icap_id", "DRV_ident_caps_RD()", "DRV_cart_regs_mode_WR(v)",
                      "DRV_icap_id_id_loader", "DRV_icap_data_data_WR(v)", "DRV_icap_enable_enable_on_on"):
            self.assertIn(macro, head)
        for macro in ("DRV_HAS_drive_a", "DRV_HAS_iec_status"):      # diag has no drive and no IEC bus: the base blocks its TOML B does not name are not in its table
            self.assertNotIn(macro, head)
        self.assertEqual(doc["identity"]["id"], "DIAG")          # the core's identity, not the shared app's
        D.ldfrag_doc(doc, "t")

    @needs_tree('cores/diag/app/gateware.toml')
    def test_the_diag_driver_table_has_the_block_of_no_probe_the_app_does_not_run(self):
        # hw.cc HwBoardProbe::blocks() sets a bit of board.h BB_* from DRV_HAS_<block>: diag's table has the block of the ICAP loader and none of the others (the VIC-20's had drive_a and iec_status too)
        import re
        _, _, doc, head = self.diag_head()
        with open(os.path.join(ROOT, "coreapp", "src", "hw.cc")) as f:
            text = f.read()
        body = text[text.index("uint32_t blocks()"):text.index("uint8_t icap_id()")]
        asked = re.findall(r"#ifdef (DRV_HAS_\w+|HW_HAS_ICAP)\s+b \|= (BB_\w+);", body)
        self.assertEqual(sorted(bb for _, bb in asked), ["BB_CART", "BB_CMD_IF", "BB_DRIVE_A", "BB_ICAP", "BB_IEC", "BB_REU", "BB_RING"])
        have = {bb for macro, bb in asked if macro == "HW_HAS_ICAP" or ("#define %s 1" % macro) in head.splitlines()}
        self.assertEqual(have, {"BB_ICAP"})
        # the shared app's table (shared.toml) has every one of them: no probe of the C64 app is lost
        sh = D.resolve_maps(D.toml_loads(open(os.path.join(ROOT, "coreapp", "gateware", "shared.toml")).read()), D.load_maps([os.path.join(ROOT, "app", "sdkpkg", "maps")]))
        shared = D.drivers_files(sh, "s")[0].splitlines()
        for macro, bb in asked:
            if macro != "HW_HAS_ICAP":
                self.assertIn("#define %s 1" % macro, shared, bb)
        self.assertIn("#define DRV_HAS_icap 1", shared)


class Blocks(unittest.TestCase):
    """T354 D5, D6, S9, S10: the build takes the blocks the record and the sources use, writes the choice with its reasons, and refuses a name that only a block the application
    does not have provides. Built over a copy of the sources as an SDK package holds them (dry run: nothing is compiled)."""

    @classmethod
    def setUpClass(cls):
        import shutil
        d = cls.sdk = tempfile.mkdtemp()
        for top in ("src", "inc"):
            shutil.copytree(os.path.join(ROOT, "coreapp", "src"), os.path.join(d, "base", top, "coreapp", "src"))
            shutil.copytree(os.path.join(ROOT, "app", "loaders"), os.path.join(d, "base", top, "app", "loaders"))
        for sub, src in (("libs", "coreapp/libs"), ("gateware", "coreapp/gateware"), ("maps", "app/sdkpkg/maps"), ("tools", "tools")):
            shutil.copytree(os.path.join(ROOT, src), os.path.join(d, sub), ignore=shutil.ignore_patterns("__pycache__", "*.bin", "test_*", "menusim", "golden"))
        write(os.path.join(d, "base", "SIZED.txt"), "")
        write(os.path.join(d, "base", "incdirs.txt"), "coreapp/src\n")
        # a block of the test: it registers tb.go, owns the prefix tb. and is taken by the table [freeze] only
        write(os.path.join(d, "base", "src", "coreapp", "src", "tb.cc"), 'void tb_register(OpRegistry &r) { r.add_op("tb.go", 0, 0, 0); r.add_state("tb.state", 0); }\n')
        write(os.path.join(d, "base", "inc", "coreapp", "src", "tb.h"), "void tb_register(OpRegistry &);\n")
        write(os.path.join(d, "libs", "blocks.toml"), open(os.path.join(ROOT, "coreapp", "libs", "blocks.toml")).read() +
              '\n[[block]]\nname = "tb"\nsources = ["tb.cc"]\nheaders = ["tb.h"]\nregister_ops = "tb_register"\nowns = ["tb."]\ntake = { kinds = ["core"], tables = ["rom"] }\n')

    def build(self, desc, extra=""):
        out = tempfile.mkdtemp()
        b = tempfile.mkdtemp()
        text = open(os.path.join(EXAMPLE, "toml_b.toml")).read() + extra
        write(os.path.join(b, "toml_b.toml"), text)
        write(os.path.join(b, "desc.toml"), desc)
        recbin = os.path.join(out, "desc.bin")
        ex = os.path.dirname(EXAMPLE)
        for f in ("example.cc", "greet.cc", "greet.h"):
            write(os.path.join(b, f), open(os.path.join(ex, f)).read())
        D.apply_sizes(D.toml_loads(text).get("sizes", {}))
        open(recbin, "wb").write(D.compile_files([("desc.toml", desc)], maps=D.load_maps([os.path.join(self.sdk, "maps"), os.path.join(ex, "gateware")])))
        a = {"sdk": self.sdk, "toml-a": os.path.join(ex, "gateware", "example.toml"), "toml-b": os.path.join(b, "toml_b.toml"), "out": out, "src": [b],
             "maps": [os.path.join(ex, "gateware")], "record": recbin, "dry-run": True}
        A.cmd_build(a)
        return out

    def test_an_application_without_the_abilities_takes_no_block(self):                  # S9
        desc = open(os.path.join(EXAMPLE, "desc.toml")).read()
        out = self.build(desc)
        self.assertEqual([l.split(":")[0] for l in open(os.path.join(out, "sdkblocks.txt")) if not l.startswith("#")], ["start", "coreloop", "view", "web", "ultimate_rest", "saves", "install", "sound"])   # a core's own life, its server with the web page (T377), the Ultimate's REST routes (T354 D16), saves and install by every core; media, hotkeys and roms only when the record uses them; sound: the example's TOML A has audio_master
        self.assertNotIn("freeze", open(os.path.join(out, "build.mk")).read())
        self.assertNotIn("freeze_hold", open(os.path.join(out, "lib", "libtab_table.cc")).read())

    def test_the_ultimate_rest_block_is_left_out_by_the_flag(self):                      # T354 D16, issue #505
        desc = open(os.path.join(EXAMPLE, "desc.toml")).read()
        self.assertIn("[core]\n", desc)
        out = self.build(desc.replace("[core]\n", "[core]\nno_ultimate_rest = true\n", 1))
        names = [l.split(":")[0] for l in open(os.path.join(out, "sdkblocks.txt")) if not l.startswith("#")]
        self.assertNotIn("ultimate_rest", names)
        self.assertEqual(names, ["start", "coreloop", "view", "web", "saves", "install", "sound"])      # nothing else changes
        table = open(os.path.join(out, "lib", "libtab_table.cc")).read()
        self.assertNotIn("restx", table)                                               # no export slot, no table function: rest.cc finds no table and answers 404
        self.assertNotIn("restx", open(os.path.join(out, "build.mk")).read() + open(os.path.join(out, "lib", "libtab.mk")).read())
        on = self.build(desc)                                                          # the default: linked, with its table
        self.assertIn("restx_table", open(os.path.join(on, "lib", "libtab_table.cc")).read())
        self.assertIn("restinput_http", open(os.path.join(on, "lib", "libtab.mk")).read())

    def test_the_web_block_is_left_out_by_the_flag(self):                              # T377: no_network
        desc = open(os.path.join(EXAMPLE, "desc.toml")).read()
        out = self.build(desc.replace("[core]\n", "[core]\nno_network = true\n", 1))
        names = [l.split(":")[0] for l in open(os.path.join(out, "sdkblocks.txt")) if not l.startswith("#")]
        self.assertEqual(names, ["start", "coreloop", "view", "ultimate_rest", "saves", "install", "sound"])   # nothing else changes
        self.assertNotIn("web_table", open(os.path.join(out, "lib", "libtab_table.cc")).read())         # no export slot: run.cc finds no table and starts no server
        self.assertNotRegex(open(os.path.join(out, "build.mk")).read() + open(os.path.join(out, "lib", "libtab.mk")).read(), r"restsrv|webpage")   # neither the server nor the page is linked
        on = self.build(desc)                                                          # the default: linked, with its table
        self.assertIn("web_table", open(os.path.join(on, "lib", "libtab_table.cc")).read())
        self.assertRegex(open(os.path.join(on, "lib", "libtab.mk")).read(), r"restsrv")

    def test_the_flag_and_a_source_that_includes_the_block_disagree(self):
        blocks = L.load(os.path.join(ROOT, "coreapp", "libs", "blocks.toml"), "block")
        got, why = L.choose(blocks, "core", {"core": {}}, [], {"restx.h": "mylib.cc"})
        self.assertIn("ultimate_rest", [b["name"] for b in got])
        self.assertEqual(sum(1 for r in why["ultimate_rest"] if r == "always"), 1)
        with self.assertRaises(L.LibTabError):
            L.choose(blocks, "core", {"core": {"no_ultimate_rest": True}}, [], {"restx.h": "mylib.cc"})
        got, why = L.choose(blocks, "core", {"core": {"no_ultimate_rest": True}}, [], None)
        self.assertNotIn("ultimate_rest", [b["name"] for b in got])
        self.assertEqual([b["name"] for b in got], ["start", "coreloop", "view", "web", "saves", "install"])

    def test_sound_follows_the_gateware_the_record_or_a_setting(self):                  # T354 step 2
        blocks = L.load(os.path.join(ROOT, "coreapp", "libs", "blocks.toml"), "block")
        names = lambda **k: [b["name"] for b in L.choose(blocks, "core", k.pop("rec", {}), k.pop("names", []), None, **k)[0]]
        self.assertNotIn("sound", names())                                              # no audio_master in the TOML A, nothing in the record: no Volume, no Tone
        self.assertIn("sound", names(drivers={"audio_master"}))
        self.assertIn("sound", names(names=["volume.change"]))
        self.assertIn("sound", names(rec={"cset": [{"key": "Volume"}]}))
        self.assertIn("sound", names(rec={"core": {"own_volume": True}}))               # TRX64U: no audio_master, own_volume + no_tone: the base registered volume.apply, volume.change and tone.apply for it
        self.assertIn("sound", names(rec={"core": {"no_tone": True}}))

    def test_a_core_with_its_own_start_does_not_take_the_base_start(self):
        got, why = L.choose(L.load(os.path.join(ROOT, "coreapp", "libs", "blocks.toml"), "block"), "core", {}, [], None, start="own")
        self.assertEqual([b["name"] for b in got], ["coreloop", "view", "web", "ultimate_rest", "saves", "install"])

    def test_a_host_takes_no_block_of_a_core(self):                                    # T354 step 1: the host's link has none of the core's own life
        got, why = L.choose(L.load(os.path.join(ROOT, "coreapp", "libs", "blocks.toml"), "block"), "host", None, [], None, start="own")
        self.assertEqual(got, [])
        with self.assertRaises(L.LibTabError):                                         # a host source that includes a core's header is refused with the file
            L.choose(L.load(os.path.join(ROOT, "coreapp", "libs", "blocks.toml"), "block"), "host", None, [], {"run.h": "hostui.cc"}, start="own")

    def test_a_table_of_the_record_takes_its_block_and_says_why(self):
        desc = open(os.path.join(EXAMPLE, "desc.toml")).read().replace("[[area]]", "[video]\n\n[freeze]\nreg_status = 0\nmask = 0\ntimeout_ms = 200\n\n[[area]]", 1)
        out = self.build(desc)
        self.assertIn("freeze: the record has [freeze]", open(os.path.join(out, "sdkblocks.txt")).read())
        self.assertIn("freeze.cc freeze_block.cc", open(os.path.join(out, "build.mk")).read())
        self.assertIn("freeze_hold, freeze_frozen, freeze_release", open(os.path.join(out, "lib", "libtab_table.cc")).read())

    def test_a_name_that_only_an_absent_block_provides_is_refused_with_the_row_and_the_block(self):     # S10
        desc = open(os.path.join(EXAMPLE, "desc.toml")).read() + '\n[[task]]\nlabel = "Go there"\nop = "tb.go"\n'
        with self.assertRaises(A.BuildError) as e:
            self.build(desc)
        self.assertIn('task "Go there": the operation "tb.go" needs the block "tb"', str(e.exception))
        # with the table the block is taken for, the same record builds

    def test_a_name_nobody_here_knows_is_the_cores_own_and_is_let_through(self):
        desc = open(os.path.join(EXAMPLE, "desc.toml")).read() + '\n[[task]]\nlabel = "Mine"\nop = "mine.go"\n'
        out = self.build(desc)
        self.assertTrue(os.path.isfile(os.path.join(out, "build.mk")))


class Flags(unittest.TestCase):
    def test_the_sdk_flags_are_the_makefiles(self):
        A.cmd_flags(MAKEFILE, APPFLAGS)



class SampleApp(unittest.TestCase):
    """T324 D12: the SDK's sample application (app/sdkpkg/example-app): its menu record compiles as the packer makes it, the screens bind only what sample.cc registers,
    and the source compiles (the build for the board and the .u2a are tools/sdk_check.sh's)."""
    DIR = os.path.join(ROOT, "app", "sdkpkg", "example-app")

    def test_the_menu_record_and_the_names(self):
        doc = D.toml_loads(open(os.path.join(self.DIR, "app.toml")).read())
        self.assertIs(doc.pop("apps_page"), True)                  # no part of the record: u2a_pack.py writes it into the manifest
        self.assertEqual([a["app"] for a in doc["file_action"]], ["sample"])      # before compile_desc, which rewrites the app form into an operation
        D.compile_desc(doc)
        src = open(os.path.join(self.DIR, "sample.cc")).read()
        names = [n[k] for n in doc["node"] for k in ("op", "state") if k in n] + [t["ui"]["keys"] for a in doc["area"] for t in a["tab"] if "ui" in t]
        for name in names:
            self.assertIn('{ "%s", ' % name, src)

    @unittest.skipUnless(shutil.which(os.environ.get("CXX_HOST", "c++")), "no host C++ compiler")
    def test_the_source_compiles(self):
        cmd = [os.environ.get("CXX_HOST", "c++"), "-std=gnu++11", "-fsyntax-only", "-Wall", "-Werror", "-I", INC[0], os.path.join(self.DIR, "sample.cc")]
        r = subprocess.run(cmd, capture_output=True, text=True)
        self.assertEqual(r.returncode, 0, r.stderr[-2000:])


if __name__ == "__main__":
    unittest.main()
