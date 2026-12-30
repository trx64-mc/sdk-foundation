#!/usr/bin/env python3
# PROVENANCE: copied from TRX64U MultiCore (https://github.com/Jondalar/TRX64U-MultiCore, GPL-3.0-or-later), tools/test_cor_pack.py, commit 6b58f9441. Changed: nothing.
"""Host test for tools/cor_pack.py (T84 S3): round trip, corrupt hash refused; since T284 only large cores are packed and a partial core of 0.3.x is refused.

  python3 tools/test_cor_pack.py        (also collected by python3 -m pytest tools/test_cor_pack.py)
"""
import atexit
import contextlib
import io
import os
import hashlib
import json
import struct
import sys
import subprocess
import shutil
import tempfile
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import cor_pack as C  # noqa: E402
import descrec  # noqa: E402


def bit_file(words=300):
    hdr = C.BIT_MAGIC
    for key in b"abcd":
        txt = b"x" * 5 + b"\0"
        hdr += bytes([key]) + struct.pack(">H", len(txt)) + txt
    data = b"\xFF" * 8 + C.SYNC + bytes(range(256)) * (words // 64)
    data = data[: len(data) // 4 * 4]
    return hdr + b"e" + struct.pack(">I", len(data)) + data, data


APP = bytes((i * 5) & 0xFF for i in range(4096))
ICON = bytes(2048)
T_PARTIAL = 2                              # the record of a 0.3.x partial core; cor_pack knows it no more


def legacy_partial(name="Port Diagnostics", version="0.1", partial=None, app=APP, load=0x30000, entry=0x30000, host_key="820eded2", contract=2, icon=None, short=None, desc=None, libs=None, files=None, pre=None, post=None):
    """A bundle of 0.3.x (T284 S3): a manifest without kind "large", record 2 the partial bitstream. cor_pack.py cannot write one since T284; the host's and the core app's
    refusal units need the file, so this is its format written out by hand (the layout of cor_pack.py of 0.3.x)."""
    if partial is None:
        partial = bit_file()[1]
    m = {"name": name, "version": version, "contract": contract, "fpga": "xc7a50t", "host_key": host_key,
         "partial_size": len(partial), "partial_sha256": hashlib.sha256(partial).hexdigest(),
         "app_size": len(app), "app_load": load, "app_entry": entry, "app_sha256": hashlib.sha256(app).hexdigest()}
    if short is not None:
        m["short"] = short
    if icon is not None:
        m.update(icon_size=len(icon), icon_sha256=hashlib.sha256(icon).hexdigest())
    extra = C.optional_records(m, desc, libs, files, pre, post)
    body = C.rec(C.T_MANIFEST, json.dumps(m, sort_keys=True, separators=(",", ":")).encode()) + C.rec(T_PARTIAL, partial) + C.rec(C.T_APP, app)
    if icon is not None:
        body += C.rec(C.T_ICON, icon)
    body += extra
    return C.MAGIC + struct.pack("<I", len(body)) + body


def make(**kw):
    """A large core in the shape the old layer-2 tests had: (blob, the bitstream's configuration data). The fields of a partial core (load, entry, host_key, contract, partial) are not."""
    bit = full_bit()
    args = dict(cid="diag", name="Port Diagnostics", version="0.1", bit=bit, app=APP)
    args.update(kw)
    return C.pack_large(**args), C.bit_config_data(bit)


class CorTest(unittest.TestCase):
    def test_round_trip(self):
        blob, data = make(icon=ICON)
        m, r = C.parse(blob)
        self.assertEqual(C.bit_config_data(r[C.T_BIT]), data)
        self.assertEqual(r[C.T_APP], APP)
        self.assertEqual(r[C.T_ICON], ICON)
        self.assertEqual((m["name"], m["kind"], m["app_load"]), ("Port Diagnostics", "large", 0x30000))

    def test_corrupt_part_refused(self):
        blob, _ = make()
        for pos in (len(blob) - 1, len(blob) // 2):    # bitstream / application
            bad = bytearray(blob)
            bad[pos] ^= 1
            with self.assertRaises(C.CorError):
                C.parse(bytes(bad))

    def test_truncated_and_magic(self):
        blob, _ = make()
        with self.assertRaises(C.CorError):
            C.parse(blob[:-5])
        with self.assertRaises(C.CorError):
            C.parse(b"XXXXXXXX" + blob[8:])

    def test_a_partial_core_of_0_3_x_is_refused_and_named(self):
        """T284 S3: the packer's check says what the bundle is, however well formed it is."""
        for kw in ({}, {"icon": ICON}, {"short": "PET"}):
            with self.assertRaises(C.CorError) as e:
                C.parse(legacy_partial(**kw))
            self.assertIn("partial core of 0.3.x", str(e.exception))

    def test_app_with_header_refused(self):
        # What shipped in trx64mc-main-51e89821 (T93 5.12): the .app, which is the image behind a 12-byte
        # header, packed where the raw image belongs. The header then sits on the entry point.
        dotapp = struct.pack("<III", 0x30000, len(APP), 0x30000) + APP
        with self.assertRaises(C.CorError) as e:
            make(app=dotapp)
        self.assertIn("this is a .app", str(e.exception))

    def test_image_that_only_looks_like_a_header_passes(self):
        # The negative control of the control: three words that do not describe this file are data, not a header.
        other = struct.pack("<III", 0x30000, len(APP), 0x40000) + APP
        C.parse(make(app=other)[0])

    def test_cli(self):
        with tempfile.TemporaryDirectory() as d:
            p, a, o = (os.path.join(d, n) for n in ("p.bit", "a.bin", "c.cor"))
            open(p, "wb").write(full_bit())
            open(a, "wb").write(APP)
            self.assertEqual(C.main(["pack-large", "-o", o, "--id", "t", "--name", "T", "--version", "1", "--bit", p, "--app", a]), 0)
            self.assertEqual(C.main(["check", o]), 0)
            with contextlib.redirect_stderr(io.StringIO()):
                for gone in (["pack", "-o", o + "2"], ["hostkey", p]):
                    with self.assertRaises(SystemExit):                    # T284: the partial packer and the host key are no subcommands any more
                        C.main(gone)
                open(o + "p", "wb").write(legacy_partial())
                self.assertEqual(C.main(["check", o + "p"]), 1)


# ---- T115 §7: the large .cor (a full bitstream started by IPROG) ------------------------------------------------------

def full_bit(idcode=0x0362C093, axss=0x553525D3, frames=2000, name=b"top;UserID=0XFFFFFFFF;Version=2024.1"):
    """A synthetic full 7-series .bit: header, then dummy words, sync, IDCODE, [AXSS], FDRI + frames, DESYNC."""
    def w(*v):
        return b"".join(struct.pack(">I", x) for x in v)
    hdr = C.BIT_MAGIC
    for key, txt in zip(b"abcd", (name + b"\0", b"7a100tfgg484\0" if idcode & 0x0FFFFFFF == 0x03631093 else b"7a50tfgg484\0", b"2026/10/25\0", b"12:00:00\0")):
        hdr += bytes([key]) + struct.pack(">H", len(txt)) + txt
    cfg = w(0xFFFFFFFF, 0xFFFFFFFF, 0x000000BB, 0x11220044, 0xFFFFFFFF, 0xFFFFFFFF, 0xAA995566, 0x20000000,
            0x30008001, 0, 0x30018001, idcode)
    if axss is not None:
        cfg += w(0x3001A001, axss)
    cfg += w(0x30004000, 0x50000000 | frames) + b"".join(struct.pack(">I", (i * 2654435761) & 0xFFFFFFFF) for i in range(frames))
    cfg += w(0x30008001, 0x0000000D, 0x20000000, 0x20000000)
    return hdr + b"e" + struct.pack(">I", len(cfg)) + cfg


def make_large(**kw):
    args = dict(cid="amiga1200", name="Amiga 1200", version="0.3.0", bit=full_bit(), app=APP, icon=ICON)
    args.update(kw)
    return C.pack_large(**args)


class ShortTest(unittest.TestCase):
    """T209 D15: the optional `short` of the boot menu's text tile."""

    def test_no_short_keeps_the_bytes_and_the_key_away(self):
        a, _ = make()
        b, _ = make(short=None)
        self.assertEqual(a, b)
        m, _ = C.parse(a)
        self.assertNotIn("short", m)

    def test_short_round_trips(self):
        blob, _ = make(short="PET")
        m, _ = C.parse(blob)
        self.assertEqual(m["short"], "PET")
        m, _ = C.parse(C.pack_large(cid="x", name="X", version="1", bit=full_bit(), app=APP, short="C128"))
        self.assertEqual(m["short"], "C128")

    def test_bad_short_refused(self):
        for bad in ("FIVE5", "SIXSIX", "A B", "VIC-", "\u00e4"):
            with self.assertRaises(C.CorError):
                make(short=bad)

    def test_check_refuses_a_bad_short_in_a_made_file(self):
        blob, _ = make(short="PET")
        bad = blob.replace(b'"short":"PET"', b'"short":"P T"')
        self.assertEqual(len(bad), len(blob))
        with self.assertRaises(C.CorError):
            C.parse(bad)


class BuildWordTest(unittest.TestCase):
    """T239.3 P1-4 (D30 condition 2, D31): cor_pack writes the bitstream's AXSS word as the build of TOML A's identity; the service compares ID and build with the standard block at start
    (tests/coreapp/test_identity.cc is the reader's side)."""
    TOML = ('[io]\niobase = 0x04000000\nu2p_io_base = 0xA0000000\n[identity]\nid = "TSTA"\n%sblock = "ident"\n'
            '[[block]]\nname = "ident"\nmodule = "trx_io"\nowner = "base"\naddress = 0xA0000800\nsize = 0x100\n'
            '[[block.property]]\nname = "id"\noffset = 0\nwidth = 32\ndir = "r"\n'
            '[[block.property]]\nname = "build"\noffset = 4\nwidth = 32\ndir = "r"\n')
    AXSS = 0x553525D3

    def desc(self, build=""):
        return descrec.compile_text(self.TOML % build)

    def large(self, desc, **kw):
        return C.pack_large(cid="tsta", name="Tsta", version="1", bit=full_bit(**kw), app=APP, desc=desc)

    def test_the_bitstreams_axss_word_is_the_build_of_the_record(self):
        src = self.desc()
        self.assertIsNone(descrec.identity_build(src))
        blob = self.large(src)
        m, recs = C.parse(blob)
        self.assertEqual(descrec.identity_build(recs[C.T_DESC]), self.AXSS)
        d = descrec.parse_desc(recs[C.T_DESC])
        self.assertEqual(d["identity"], {"id": "TSTA", "block": "ident", "build": self.AXSS})
        self.assertEqual(len(recs[C.T_DESC]), len(src))                                  # the flag and the word only
        self.assertEqual(descrec.compile_desc(descrec.decoded_to_doc(d)), recs[C.T_DESC])  # the stamped bytes are what the compiler makes of that identity

    def test_a_source_with_the_same_build_passes_and_another_is_refused(self):
        self.large(self.desc("build = 0x%08X\n" % self.AXSS))
        with self.assertRaises(C.CorError):
            self.large(self.desc("build = 0x12345678\n"))

    def test_a_bitstream_without_an_axss_word_is_refused(self):
        with self.assertRaises(C.CorError):
            self.large(self.desc(), axss=None)

    def test_a_record_that_is_no_toml_a_is_left_alone(self):
        self.assertIsNone(C.stamp_desc(None, 1, "x"))
        menu = descrec.compile_text('[core]\nid = "TSTA"\nname = "Tsta"\ntitle = "Tsta"\nshort_title = "Tsta"\nfolder = "tsta"\nstore = "tsta"\n')
        self.assertEqual(C.stamp_desc(menu, 1, "x"), menu)
        self.assertEqual(C.stamp_desc(menu, None, "x"), menu)

    def test_check_refuses_a_record_of_another_bitstream(self):
        blob = self.large(self.desc())
        _, recs = C.parse(blob)
        other = dict(recs)
        other[C.T_DESC] = descrec.stamp_build(self.desc(), 0xDEADBEEF)
        with self.assertRaises(C.CorError):
            C.check_build(other, self.AXSS, "the bitstream")
        with self.assertRaises(C.CorError):
            C.check_build({C.T_DESC: self.desc()}, self.AXSS, "the bitstream")      # never stamped
        C.check_build(recs, self.AXSS, "the bitstream")


class OriginTest(unittest.TestCase):
    """T137 D1/D2: `origin` and the flash fields of a backup."""

    def test_trx_writes_no_key_and_keeps_the_bytes(self):
        a = make_large()
        b = make_large(origin="trx")
        self.assertEqual(a, b)
        m, _ = C.parse(a)
        self.assertNotIn("origin", m)

    def test_foreign_and_backup_round_trip(self):
        m, _ = C.parse(make_large(origin="foreign"))
        self.assertEqual(m["origin"], "foreign")
        self.assertNotIn("flash_id", m)
        m, _ = C.parse(make_large(origin="backup", flash_id="Winbond W25Q128"))
        self.assertEqual((m["origin"], m["flash_bit"], m["flash_app"], m["flash_id"]), ("backup", 0, 0x220000, "Winbond W25Q128"))

    def test_refusals(self):
        with self.assertRaises(C.CorError):
            make_large(origin="vendor")
        with self.assertRaises(C.CorError):
            make_large(origin="backup")                       # a backup without its chip
        with self.assertRaises(C.CorError):
            make_large(origin="foreign", flash_id="x")        # the chip belongs to a backup
        # a hand-made manifest: backup layout other than the fixed one
        blob = make_large(origin="backup", flash_id="Winbond W25Q128")
        m, r = C.parse(blob)
        m["flash_app"] = 0x300000
        body = C.rec(1, json.dumps(m, sort_keys=True, separators=(",", ":")).encode()) + C.rec(3, r[3]) + C.rec(4, r[4]) + C.rec(5, r[5])
        with self.assertRaises(C.CorError):
            C.parse(C.MAGIC + struct.pack("<I", len(body)) + body)


class LargeTest(unittest.TestCase):
    def test_round_trip(self):
        bit = full_bit()
        blob = make_large(bit=bit, bit_commit="aaaa1111", app_commit="bbbb2222")
        m, r = C.parse(blob)
        self.assertEqual(r[C.T_BIT], bit)                    # the .bit file as it is, header included
        self.assertEqual(r[C.T_APP], APP)
        self.assertEqual(r[C.T_ICON], ICON)
        self.assertEqual((m["kind"], m["format"], m["idcode"], m["map"]), ("large", 2, "0362c093", "identity"))
        self.assertEqual((m["app_load"], m["app_entry"], m["bit_commit"]), (0x30000, 0x30000, "aaaa1111"))
        self.assertNotIn("host_key", m)
        self.assertNotIn("contract", m)
        self.assertEqual([t for t in (1, 2, 3, 4, 5) if t in r], [1, 3, 4, 5])

    def test_map_follows_the_axss_write(self):
        self.assertEqual(C.parse(make_large(bit=full_bit(axss=None)))[0]["map"], "gideon_bl4")
        self.assertEqual(C.parse(make_large(bit=full_bit(axss=None), map_kind="identity"))[0]["map"], "identity")

    def test_wrong_idcode_refused(self):
        with self.assertRaises(C.CorError) as e:
            make_large(bit=full_bit(idcode=0x03631093))      # the 100T
        self.assertIn("not the XC7A50T", str(e.exception))
        # the version nibble does not count
        self.assertEqual(C.parse(make_large(bit=full_bit(idcode=0x1362C093)))[0]["idcode"], "1362c093")

    def test_wrong_idcode_in_a_made_file_refused(self):
        # a file whose manifest says 50T but whose bitstream is the 100T's: the check on adding finds it
        blob = make_large()
        bad = bytearray(blob)
        i = bytes(bad).find(struct.pack(">I", 0x0362C093))
        bad[i:i + 4] = struct.pack(">I", 0x03631093)
        with self.assertRaises(C.CorError):
            C.parse(bytes(bad))                              # SHA-256 first: the part is damaged

    def test_manifest_idcode_must_match_the_bitstream(self):
        m, r = C.parse(make_large())
        m = dict(m, idcode="03631093")
        body = C.rec(1, json.dumps(m, sort_keys=True, separators=(",", ":")).encode()) + C.rec(3, r[3]) + C.rec(4, r[4]) + C.rec(5, r[5])
        with self.assertRaises(C.CorError) as e:
            C.parse(C.MAGIC + struct.pack("<I", len(body)) + body)
        self.assertIn("IDCODE", str(e.exception))

    def test_truncated_refused(self):
        blob = make_large()
        for cut in (1, 100, 5000, len(blob) - 20, len(blob) - 12):
            with self.assertRaises(C.CorError):
                C.parse(blob[:-cut])

    def test_hooks_records_are_written_announced_and_checked(self):
        """T239.4.4 S5: pack-large with hooks writes records 9 and 10; the manifest announces size and SHA-256; check verifies them."""
        pre, post = b'[[step]]\nop = "mkdir"\n', b'[[step]]\nop = "rm"\n'
        blob = make_large(pre=pre, post=post, desc=None)
        m, r = C.parse(blob)
        self.assertEqual((r[C.T_PRE], r[C.T_POST]), (pre, post))
        self.assertEqual((m["pre_size"], m["pre_sha256"], m["post_size"], m["post_sha256"]),
                         (len(pre), hashlib.sha256(pre).hexdigest(), len(post), hashlib.sha256(post).hexdigest()))
        self.assertEqual(m["records"], 1)
        # one hook alone is fine; none = the bytes of a .cor without them
        m1, r1 = C.parse(make_large(post=post))
        self.assertTrue(C.T_PRE not in r1 and "pre_size" not in m1 and m1["post_size"] == len(post))
        self.assertTrue("records" not in C.parse(make_large())[0])
        # a damaged hook and an empty one are refused
        bad = bytearray(blob)
        bad[blob.rindex(post) + 3] ^= 1
        with self.assertRaises(C.CorError):
            C.parse(bytes(bad))
        with self.assertRaises(C.CorError):
            make_large(pre=b"")

    def test_unknown_record_types_are_skipped_like_the_reader_does(self):
        """T239.4.4 review L3: check skips a type above 12 (increasing, inside the file); a type not above the one before it, a short record and more than 32 records are refused."""
        def with_records(blob, extra):
            body = blob[12:] + b"".join(C.rec(t, v) for t, v in extra)
            return C.MAGIC + struct.pack("<I", len(body)) + body
        base = make_large(post=b"[x]\n")
        m0, r0 = C.parse(base)
        m, r = C.parse(with_records(base, [(13, b"abcd"), (40, b"")]))
        self.assertEqual((m, r), (m0, r0))
        m, r = C.parse(with_records(make()[0], [(13, b"zz")]))
        self.assertEqual(r[C.T_APP], APP)
        for bad in ([(13, b"a"), (13, b"b")], [(14, b"a"), (13, b"b")], [(10, b"[x]\n")], [(11, b"not announced")], [(12, b"not announced")]):
            with self.assertRaises(C.CorError):
                C.parse(with_records(base, bad))
        with self.assertRaises(C.CorError):                          # the length runs past the end of the file
            C.parse(with_records(base, [(13, b"abcd")])[:-2])
        with self.assertRaises(C.CorError):
            C.parse(with_records(base, [(13 + i, b"") for i in range(C.REC_MAX)]))

    def test_rom_sums(self):
        """T378 (#517): the `sha1` lists of --desc become record 11, announced by the manifest; record 6 and every other record stay what they are without the lists."""
        d = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, d, True)
        text = open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "tests", "coreapp", "golden", "desc_romsums.toml")).read()
        plain = "".join(x for x in text.splitlines(True) if not x.startswith(("sha1", "        ")))
        self.assertNotIn("sha1 =", plain)
        for name, data in (("b.bit", full_bit()), ("a.bin", APP), ("with.toml", text.encode()), ("without.toml", plain.encode())):
            open(os.path.join(d, name), "wb").write(data)
        got = {}
        for n in ("with", "without"):
            out = os.path.join(d, n + ".cor")
            with contextlib.redirect_stdout(io.StringIO()):
                self.assertEqual(C.main(["pack-large", "-o", out, "--id", "test", "--name", "Test Machine", "--version", "1", "--bit", d + "/b.bit", "--app", d + "/a.bin",
                                         "--desc", d + "/" + n + ".toml"]), 0)
                self.assertEqual(C.main(["check", out]), 0)
            got[n] = C.parse(open(out, "rb").read())
        (m, r), (m0, r0) = got["with"], got["without"]
        self.assertEqual({k: v for k, v in m.items() if not k.startswith("sums_")}, m0)
        sums = r.pop(C.T_SUMS)
        for x in (r, r0):
            x.pop(C.T_MANIFEST, None)
        self.assertEqual(r, r0)
        self.assertEqual((m["sums_size"], m["sums_sha256"], len(sums)), (len(sums), hashlib.sha256(sums).hexdigest(), 12 + 3 * 48))
        rows = descrec.parse_rom_sums(sums)
        self.assertEqual([(a, c) for a, _, c in rows], [(0, "901486-07 PAL"), (0, ""), (1, "901460-03")])
        with self.assertRaises(C.CorError):                          # a sum for a ROM the description does not have
            C.pack_large("test", "Test Machine", "1", full_bit(), APP, desc=r[C.T_DESC], sums=sums[:-28] + bytes([5]) + sums[-27:])

    def test_cli_pack_large_with_hooks(self):
        """T239.4.4 review L9: pack-large --pre/--post through main(), then check."""
        d = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, d, True)
        for name, data in (("b.bit", full_bit()), ("a.bin", APP), ("pre.toml", b"[pre]\n"), ("post.toml", b"[post]\n")):
            open(os.path.join(d, name), "wb").write(data)
        out = os.path.join(d, "h.cor")
        with contextlib.redirect_stdout(io.StringIO()):
            rc = C.main(["pack-large", "-o", out, "--id", "hk", "--name", "Hk", "--version", "1", "--bit", d + "/b.bit", "--app", d + "/a.bin",
                         "--pre", d + "/pre.toml", "--post", d + "/post.toml"])
            self.assertEqual(rc, 0)
            self.assertEqual(C.main(["check", out]), 0)
        m, r = C.parse(open(out, "rb").read())
        self.assertEqual((r[C.T_PRE], r[C.T_POST]), (b"[pre]\n", b"[post]\n"))
        self.assertEqual((m["pre_size"], m["post_size"], m["records"]), (6, 7, 1))

    def test_damaged_part_refused(self):
        blob = make_large()
        for pos in (len(blob) - 5, len(blob) // 2, 300):
            bad = bytearray(blob)
            bad[pos] ^= 1
            with self.assertRaises(C.CorError):
                C.parse(bytes(bad))

    def test_no_sync_or_not_a_bitstream_refused(self):
        with self.assertRaises(C.CorError):
            make_large(bit=bytes(4096))

    def test_app_rules(self):
        with self.assertRaises(C.CorError):
            make_large(app=b"")
        dotapp = struct.pack("<III", 0x30000, len(APP), 0x30000) + APP
        with self.assertRaises(C.CorError):
            make_large(app=dotapp)
        with self.assertRaises(C.CorError):
            make_large(app=bytes(C.LARGE_APP_MAX + 1))

    def test_partial_fields_not_allowed_in_a_large_manifest(self):
        m, r = C.parse(make_large())
        for extra in ({"host_key": "820eded2"}, {"contract": 2}):
            mm = dict(m, **extra)
            body = C.rec(1, json.dumps(mm, sort_keys=True, separators=(",", ":")).encode()) + C.rec(3, r[3]) + C.rec(4, r[4]) + C.rec(5, r[5])
            with self.assertRaises(C.CorError):
                C.parse(C.MAGIC + struct.pack("<I", len(body)) + body)

    def test_a_partial_bundle_with_record_5_is_refused(self):
        body = legacy_partial(icon=ICON)[12:] + C.rec(5, full_bit())
        with self.assertRaises(C.CorError):
            C.parse(C.MAGIC + struct.pack("<I", len(body)) + body)

    def test_cli(self):
        with tempfile.TemporaryDirectory() as d:
            b, a, o = (os.path.join(d, n) for n in ("x.bit", "a.bin", "c.cor"))
            open(b, "wb").write(full_bit())
            open(a, "wb").write(APP)
            self.assertEqual(C.main(["pack-large", "-o", o, "--id", "amiga1200", "--name", "A", "--version", "1", "--bit", b, "--app", a]), 0)
            self.assertEqual(C.main(["check", o]), 0)
            open(b, "wb").write(full_bit(idcode=0x03631093))
            self.assertEqual(C.main(["pack-large", "-o", o + "2", "--id", "x", "--name", "A", "--version", "1", "--bit", b, "--app", a]), 1)
            self.assertFalse(os.path.exists(o + "2"))


class Part100tTest(unittest.TestCase):
    """T239.4.4 P4 (S9): a 100T bitstream packs into a .cor with idcode 03631093 and fpga xc7a100t; a bitstream whose IDCODE is not the asked part is refused;
    check accepts both parts."""

    def test_100t_packs_and_checks(self):
        blob = make_large(bit=full_bit(idcode=0x03631093), fpga="xc7a100t")
        m, _ = C.parse(blob)
        self.assertEqual((m["idcode"], m["fpga"]), ("03631093", "xc7a100t"))
        self.assertEqual(C.parse(make_large())[0]["fpga"], "xc7a50t")

    def test_the_asked_part_decides(self):
        for bit, fpga in ((full_bit(), "xc7a100t"), (full_bit(idcode=0x03631093), "xc7a50t")):
            with self.assertRaises(C.CorError) as e:
                make_large(bit=bit, fpga=fpga)
            self.assertIn("is not the " + fpga.upper(), str(e.exception))
        with self.assertRaises(C.CorError):
            make_large(fpga="xc7a35t")

    def test_a_manifest_for_the_other_part_is_refused(self):
        m, r = C.parse(make_large(bit=full_bit(idcode=0x03631093), fpga="xc7a100t"))
        m = dict(m, fpga="xc7a50t")                          # the manifest names the 50T, the bitstream is the 100T's
        body = C.rec(1, json.dumps(m, sort_keys=True, separators=(",", ":")).encode()) + C.rec(3, r[3]) + C.rec(4, r[4]) + C.rec(5, r[5])
        with self.assertRaises(C.CorError) as e:
            C.parse(C.MAGIC + struct.pack("<I", len(body)) + body)
        self.assertIn("not the XC7A50T", str(e.exception))

    def test_a_backup_keeps_the_layout_of_its_part(self):
        b50 = C.parse(make_large(origin="backup", flash_id="Winbond W25Q128"))[0]
        b100 = C.parse(make_large(bit=full_bit(idcode=0x03631093), fpga="xc7a100t", origin="backup", flash_id="Winbond W25Q128"))[0]
        self.assertEqual((b50["flash_bit"], b50["flash_app"]), (0, 0x220000))
        self.assertEqual((b100["flash_bit"], b100["flash_app"]), (0, 0x3C0000))

    def test_cli_fpga(self):
        with tempfile.TemporaryDirectory() as d:
            b, a, o = (os.path.join(d, n) for n in ("x.bit", "a.bin", "c.cor"))
            open(b, "wb").write(full_bit(idcode=0x03631093))
            open(a, "wb").write(APP)
            base = ["pack-large", "-o", o, "--id", "x", "--name", "A", "--version", "1", "--bit", b, "--app", a]
            self.assertEqual(C.main(base + ["--fpga", "xc7a100t"]), 0)
            self.assertEqual(C.main(["check", o]), 0)
            self.assertEqual(C.main(base[:2] + [o + "2"] + base[3:]), 1)      # no --fpga: the 50T, which this bitstream is not
            self.assertFalse(os.path.exists(o + "2"))


# ---- T104.1 D9, D12: the optional records 6 (description) and 7 (libraries) ----------------------------------------------------------

LARGE_GOLDEN = "311d02a9c4df134d91ef859fe427b234560ffb56b1269188671588b26c0f4bb5"
ROOT = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))


def needs_tree(*rel):
    """a test that reads a file of TRX64U MultiCore's tree (a core of its own, its packers): skipped where this repository does not hold it"""
    missing = [r for r in rel if not os.path.exists(os.path.join(ROOT, r))]
    return unittest.skipIf(bool(missing), "needs %s of the TRX64U MultiCore tree, which this repository does not hold" % ", ".join(missing))


DESC_TOML = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "tests", "coreapp", "golden", "desc_test.toml")


POLL1 = '[[node]]\nanchor = "F7/settings"\nkind = "op"\nlabel = "P1"\nop = "p1.go"\n[poll]\nop = "p1.go"\nperiod_ms = 10\n'
POLL2 = '[[node]]\nanchor = "F7/settings"\nkind = "op"\nlabel = "P2"\nop = "p2.go"\n[poll]\nop = "p2.go"\nperiod_ms = 20\n'
GAMMA = '[[node]]\nanchor = "F7/settings"\nkind = "op"\nlabel = "Gamma"\nop = "gamma.go"\n'


def toml_b_file(libs, extra=""):
    """A TOML B in a temp dir (base 4.0): libs = [(name, [(export, major)], menu TOML text or None)]. A library with a menu links with `register` (a menu is for those); its exports
    then name no table. Returns the path; the menu files lie beside it."""
    d = tempfile.mkdtemp()
    atexit.register(shutil.rmtree, d, True)
    out = '[app]\nname = "t"\n' + extra
    for name, exports, menu in libs:
        out += '[[library]]\nname = "%s"\nsources = ["%s.cc"]\n' % (name, name)
        if menu is not None:
            out += 'register = "%s_register"\nmenu = "%s.toml"\n' % (name, name)
            open(os.path.join(d, name + ".toml"), "w").write(menu)
        if exports:
            out += "exports = [%s]\n" % ", ".join('{ name = "%s", major = %d%s }' % (n, mj, "" if menu is not None else ', table = "%s_table"' % n) for n, mj in exports)
    path = os.path.join(d, "b.toml")
    open(path, "w").write(out)
    return path


def blibs(libs):
    """What the packer is given for a core's app: toml_b_libs of that TOML B."""
    return C.toml_b_libs(toml_b_file(libs))


def desc_record():
    import descrec
    return descrec.compile_text(open(DESC_TOML).read())


class RecordsTest(unittest.TestCase):
    def test_without_the_records_nothing_changes(self):
        # a bundle that asks for none is the bundle of before, byte for byte: the golden hash made by main's packer
        large = C.pack_large(cid="amiga1200", name="Amiga 1200", version="0.3.0", bit=full_bit(), app=APP, icon=ICON)
        self.assertEqual(hashlib.sha256(large).hexdigest(), LARGE_GOLDEN)
        # the golden can fail: the same inputs with a record are another file
        self.assertNotEqual(hashlib.sha256(make_large(desc=desc_record())).hexdigest(), LARGE_GOLDEN)
        # and the manifest has none of the new keys
        m, r = C.parse(large)
        for k in ("records", "desc_size", "libs_size", "desc_sha256", "libs_sha256", "libs_count"):
            self.assertNotIn(k, m)
        self.assertNotIn(C.T_DESC, r)

    def test_identical_to_the_packer_of_main(self):
        # the same inputs through main's file (git), when this is a checkout that has a main
        try:
            src = subprocess.run(["git", "show", "main:tools/cor_pack.py"], cwd=os.path.dirname(os.path.abspath(__file__)),
                                 capture_output=True, check=True).stdout
        except (OSError, subprocess.CalledProcessError):
            self.skipTest("no main to compare with here: the golden hashes above carry the check")
        import importlib.util
        with tempfile.TemporaryDirectory() as d:
            f = os.path.join(d, "cor_pack_main.py")
            open(f, "wb").write(src)
            spec = importlib.util.spec_from_file_location("cor_pack_main", f)
            Mn = importlib.util.module_from_spec(spec)
            spec.loader.exec_module(Mn)
        for icon in (None, ICON):
            a = C.pack_large("amiga1200", "A", "1", full_bit(), APP, icon)
            b = Mn.pack_large("amiga1200", "A", "1", full_bit(), APP, icon)
            self.assertEqual(a, b)

    @needs_tree('cores/diag/app/desc.toml')
    def test_a_description_with_the_cores_data_sections(self):
        # T239.3 D17: diag's own description (cores/diag/app/desc.toml; the VIC-20's until T336 S9) is record 6 of its bundle; the core section names the manifest's core
        import descrec
        diag = os.path.join(os.path.dirname(DESC_TOML), "..", "..", "..", "cores", "diag", "app", "desc.toml")
        with open(diag) as f:
            desc = descrec.compile_text(f.read(), diag)
        blob, _ = make(desc=desc)
        m, r = C.parse(blob)
        self.assertEqual(r[C.T_DESC], desc)
        C.check_optional(m, r)
        self.assertTrue(descrec.parse_desc(r[C.T_DESC])["sections"])
        with self.assertRaisesRegex(C.CorError, "core section names"):
            make(desc=desc, name="Another Machine")
        blob, _ = make(desc=desc, libs=blibs([("alpha", [], GAMMA)]))                # the libraries' menus are merged in: the sections stay
        self.assertTrue(descrec.parse_desc(C.parse(blob)[1][C.T_DESC])["sections"])

    def test_round_trip_both_kinds(self):
        desc = desc_record()
        libs = blibs([("poller", [], POLL1), ("poller2", [], POLL2)])                # menus with a poll stay for the run time: record 7 holds them
        blob, _ = make(icon=ICON, desc=desc, libs=libs)
        m, r = C.parse(blob)
        self.assertEqual(r[C.T_DESC], desc)
        self.assertEqual(C.parse_libs(r[C.T_LIBS]), [(n, mb) for n, _, mb in libs])
        self.assertEqual((m["records"], m["desc_size"], m["libs_count"]), (1, len(desc), 2))
        self.assertEqual([t for t in sorted(r)], [1, 3, 4, 5, 6, 7])
        big = make_large(desc=desc, libs=libs[:1])
        m, r = C.parse(big)
        self.assertEqual([t for t in sorted(r)], [1, 3, 4, 5, 6, 7])
        self.assertEqual(m["records"], 1)
        # one of them alone
        m, r = C.parse(make(desc=desc)[0])
        self.assertNotIn(C.T_LIBS, r)
        self.assertNotIn("libs_size", m)
        m, r = C.parse(make(libs=libs)[0])
        self.assertEqual([n for n, _ in C.parse_libs(r[C.T_LIBS])], ["poller", "poller2"])
        self.assertNotIn(C.T_DESC, r)
        self.assertNotIn("desc_size", m)

    def test_the_records_follow_the_icon_and_precede_nothing(self):
        # the order the reader of the board requires: increasing types, the manifest first
        blob, _ = make(icon=ICON, desc=desc_record(), libs=blibs([("poller", [], POLL1)]))
        types, p = [], 12
        while p < len(blob):
            t, n = struct.unpack_from("<II", blob, p)
            types.append(t)
            p += 8 + n
        self.assertEqual(types, [1, 3, 4, 5, 6, 7])

    def test_damaged_records_refused(self):
        blob, _ = make(desc=desc_record(), libs=blibs([("poller", [], POLL1)]))
        for t in (C.T_DESC, C.T_LIBS):
            off, p = None, 12
            while p < len(blob):
                tt, n = struct.unpack_from("<II", blob, p)
                if tt == t:
                    off = p + 8 + n // 2
                p += 8 + n
            bad = bytearray(blob)
            bad[off] ^= 1
            with self.assertRaises(C.CorError) as e:
                C.parse(bytes(bad))
            self.assertIn("SHA-256", str(e.exception))

    def test_manifest_and_records_must_agree(self):
        desc = desc_record()
        blob, _ = make(desc=desc, libs=blibs([("poller", [], POLL1)]))
        m, r = C.parse(blob)

        def rebuild(mm, drop=(), keep_desc=True):
            body = C.rec(1, json.dumps(mm, sort_keys=True, separators=(",", ":")).encode())
            for t in (3, 4, 5, 6, 7):
                if t in r and t not in drop:
                    body += C.rec(t, r[t])
            return C.MAGIC + struct.pack("<I", len(body)) + body
        C.parse(rebuild(m))                                             # the rebuild itself is sound
        # a record the manifest does not announce, and a manifest that announces a record that is not there
        m2 = {k: v for k, v in m.items() if k not in ("desc_size", "desc_sha256")}
        with self.assertRaises(C.CorError):
            C.parse(rebuild(m2))
        with self.assertRaises(C.CorError):
            C.parse(rebuild(m, drop=(6,)))
        # a version of the extension this tool does not know
        with self.assertRaises(C.CorError) as e:
            C.parse(rebuild(dict(m, records=2)))
        self.assertIn("records", str(e.exception))
        with self.assertRaises(C.CorError):
            C.parse(rebuild({k: v for k, v in m.items() if k != "records"}))
        # the count of libraries
        with self.assertRaises(C.CorError):
            C.parse(rebuild(dict(m, libs_count=3)))

    def test_a_description_that_is_not_one_is_refused_when_packing(self):
        with self.assertRaises(C.CorError):
            make(desc=b"TRXD" + bytes(200))
        with self.assertRaises(C.CorError):
            make(desc=desc_record()[:-1])

    def test_record_7_is_version_2_menu_records_and_nothing_else_is_read(self):
        menu = descrec.compile_text(POLL1)
        good = C.pack_libs([("poller", menu)])
        self.assertEqual(good[:4], b"TRXL")
        self.assertEqual(struct.unpack_from("<II", good, 4), (2, 1))
        self.assertEqual(C.parse_libs(good), [("poller", menu)])
        for bad_pack in ([], [("Poller", menu)], [("", menu)], [("x" * 16, menu)], [("poller", b"")], [("p", menu), ("p", menu)]):
            with self.assertRaises(C.CorError):
                C.pack_libs(bad_pack)
        # version 1 held library files: refused, naming the reason (base 4.0 loads no library file)
        with self.assertRaisesRegex(C.CorError, "loads no library file"):
            C.parse_libs(good[:4] + struct.pack("<I", 1) + good[8:])
        # a library set that lies: a count that is not what follows, a length past the end, bytes behind the last, a wrong magic or version, a record that is no menu record
        for bad in (good[:8] + struct.pack("<I", 2) + good[12:], good[:28] + struct.pack("<I", 9999) + good[32:], good + b"\0\0\0\0", good[:-1],
                    b"TRXM" + good[4:], good[:4] + struct.pack("<I", 3) + good[8:], good[:32] + b"\xFF" * len(menu) + good[32 + len(menu):]):
            with self.assertRaises(C.CorError):
                C.parse_libs(bad)

    def test_a_core_whose_code_is_a_library_needs_that_library_with_the_export_corehooks(self):
        # T239.3 base 3.3 (core_hooks.h), base 4.0: [core] hooks = "<library>" names the library whose export corehooks=1 is the core's code. The packer refuses a bundle whose TOML B
        # (--sizes) does not link that library, or links it without the export corehooks at major 1; without a TOML B a core that names hooks is refused.
        desc = descrec.compile_text('[core]\nid = "VC20"\nname = "Port Diagnostics"\ntitle = "V"\nshort_title = "V"\nfolder = "vic"\nstore = "V"\nhooks = "cmodel"\n')
        good = blibs([("other", [], None), ("cmodel", [("corehooks", 1)], None)])
        blob, _ = make(desc=desc, libs=good)
        m, r = C.parse(blob)
        C.check_optional(m, r)                                                    # a made file passes its own check
        self.assertEqual(descrec.parse_desc(r[C.T_DESC])["core"]["hooks"], "cmodel")
        C.pack_large("amiga1200", "Port Diagnostics", "1", full_bit(), APP, ICON, desc=desc, libs=good)                     # the large kind has the same records
        make(desc=desc, libs=blibs([("cmodel", [("corehooks", 1), ("ring", 2)], None)]))
        with self.assertRaisesRegex(C.CorError, 'names the hooks library "cmodel".*--sizes'):
            make(desc=desc)                                                       # no TOML B at all
        with self.assertRaisesRegex(C.CorError, r'names the hooks library "cmodel".*does not link \(other\)'):
            make(desc=desc, libs=blibs([("other", [("corehooks", 1)], None)]))    # the export is there, in another library
        with self.assertRaisesRegex(C.CorError, "does not export corehooks major 1.*nothing"):
            make(desc=desc, libs=blibs([("cmodel", [], None)]))                   # the library exports nothing
        with self.assertRaisesRegex(C.CorError, "does not export corehooks major 1.*corehooks=2"):
            make(desc=desc, libs=blibs([("cmodel", [("corehooks", 2)], None)]))   # exact major 1
        with self.assertRaisesRegex(C.CorError, "does not export corehooks major 1.*ring=1"):
            make(desc=desc, libs=blibs([("cmodel", [("ring", 1)], None)]))
        with self.assertRaisesRegex(C.CorError, "does not export corehooks major 1"):
            make_large(name="Port Diagnostics", desc=desc, libs=blibs([("cmodel", [], None)]))
        blob, _ = make(desc=desc_record(), libs=blibs([("cmodel", [], None)]))    # a core that names no library is as before
        C.check_optional(*C.parse(blob))
        # check_hooks directly: no description, or one without hooks, passes with any TOML B or none
        C.check_hooks(None, None)
        C.check_hooks(desc_record(), None)
        with self.assertRaises(C.CorError):
            C.check_hooks(desc, None)
        # the command line: hooks without --sizes are refused, with a TOML B that links the library they pass
        bit = full_bit()
        with tempfile.TemporaryDirectory() as d:
            p, a, o, dt = (os.path.join(d, n) for n in ("p.bit", "a.bin", "c.cor", "hooks.toml"))
            open(p, "wb").write(bit)
            open(a, "wb").write(APP)
            open(dt, "w").write('[core]\nid = "VC20"\nname = "T"\ntitle = "V"\nshort_title = "V"\nfolder = "vic"\nstore = "V"\nhooks = "cmodel"\n')
            args = ["pack-large", "-o", o, "--id", "t", "--name", "T", "--version", "1", "--bit", p, "--app", a, "--desc", dt]
            with contextlib.redirect_stderr(io.StringIO()):
                self.assertEqual(C.main(args), 1)
            self.assertFalse(os.path.exists(o))
            self.assertEqual(C.main(args + ["--sizes", toml_b_file([("cmodel", [("corehooks", 1)], None)])]), 0)
            self.assertEqual(C.main(["check", o]), 0)

    def test_a_record_twice_or_out_of_order_refused(self):
        blob, _ = make(desc=desc_record())
        m, r = C.parse(blob)
        body = blob[12:] + C.rec(6, r[6])
        with self.assertRaises(C.CorError):
            C.parse(C.MAGIC + struct.pack("<I", len(body)) + body)
        body = C.rec(1, blob[20:20 + struct.unpack_from("<I", blob, 16)[0]]) + C.rec(6, r[6]) + C.rec(5, r[5]) + C.rec(3, r[3])
        with self.assertRaises(C.CorError):
            C.parse(C.MAGIC + struct.pack("<I", len(body)) + body)

    def test_cli(self):
        bit = full_bit()
        with tempfile.TemporaryDirectory() as d:
            p, a, o = (os.path.join(d, n) for n in ("p.bit", "a.bin", "c.cor"))
            open(p, "wb").write(bit)
            open(a, "wb").write(APP)
            tb = toml_b_file([("poller", [], POLL1), ("poller2", [], POLL2)])                # the TOML B of the core's app: two libraries with a menu that stays for the run time
            self.assertEqual(C.main(["pack-large", "-o", o, "--id", "t", "--name", "T", "--version", "1", "--bit", p, "--app", a,
                                      "--desc", DESC_TOML, "--sizes", tb]), 0)
            self.assertEqual(C.main(["check", o]), 0)
            m, r = C.parse(open(o, "rb").read())
            self.assertEqual(m["libs_count"], 2)
            self.assertEqual([n for n, _ in C.parse_libs(r[C.T_LIBS])], ["poller", "poller2"])
            self.assertEqual(r[C.T_DESC], desc_record())
            # a description with a typo is refused with the file named, and nothing is written
            bad = os.path.join(d, "bad.toml")
            open(bad, "w").write(open(DESC_TOML).read().replace("[[node]]", "[[nodes]]", 1))
            self.assertEqual(C.main(["pack-large", "-o", o + "2", "--id", "t", "--name", "T", "--version", "1", "--bit", p, "--app", a,
                                      "--desc", bad]), 1)
            self.assertFalse(os.path.exists(o + "2"))
            # the large form
            b = os.path.join(d, "x.bit")
            open(b, "wb").write(full_bit())
            self.assertEqual(C.main(["pack-large", "-o", o + "3", "--id", "x", "--name", "A", "--version", "1", "--bit", b, "--app", a,
                                      "--desc", DESC_TOML, "--sizes", tb]), 0)
            self.assertEqual(C.main(["check", o + "3"]), 0)

    def test_desc_more_than_once_compiles_the_files_into_one_record(self):
        """T239.3 base 3.3: a core's menu.toml (menu, key table) and desc.toml (core data, windows) are one record 6; a table or key in both files is refused naming both."""
        menu = 'key = [ { layout = "timeline", key = "esc", op = "tw.cancel", close = true } ]\n[[task]]\nlabel = "Dump"\nop = "ring.dump"\njob = true\n'
        desc = ('[core]\nid = "VC20"\nname = "T"\ntitle = "T"\nshort_title = "T"\nfolder = "t"\nstore = "t"\n'
                '[[window]]\nname = "audio_mixer"\naddress = 0xA0000600\nsize = 0x14\n')
        bit = full_bit()
        with tempfile.TemporaryDirectory() as d:
            p, a, o, m_, d_ = (os.path.join(d, n) for n in ("p.bit", "a.bin", "c.cor", "menu.toml", "desc.toml"))
            open(p, "wb").write(bit)
            open(a, "wb").write(APP)
            open(m_, "w").write(menu)
            open(d_, "w").write(desc)
            args = ["pack-large", "-o", o, "--id", "t", "--name", "T", "--version", "1", "--bit", p, "--app", a]
            self.assertEqual(C.main(args + ["--desc", m_, "--desc", d_]), 0)
            self.assertEqual(C.main(["check", o]), 0)
            m, r = C.parse(open(o, "rb").read())
            rec = descrec.parse_desc(r[C.T_DESC])
            self.assertEqual((rec["core"]["name"], len(rec["key"]), rec["window"][0]["name"], rec["task"][0]["job"]), ("T", 1, "audio_mixer", True))
            self.assertEqual(r[C.T_DESC], descrec.compile_files([("a", menu), ("b", desc)]))
            self.assertEqual(r[C.T_DESC], descrec.compile_desc({**descrec.toml_loads(menu), **descrec.toml_loads(desc)}))
            # the order of the files does not change the record
            o2 = o + "2"
            self.assertEqual(C.main(["pack-large", "-o", o2, "--id", "t", "--name", "T", "--version", "1", "--bit", p, "--app", a, "--desc", d_, "--desc", m_]), 0)
            self.assertEqual(C.parse(open(o2, "rb").read())[1][C.T_DESC], r[C.T_DESC])
            # one file is what it always was
            only = os.path.join(d, "only.toml")
            open(only, "w").write(menu)
            o3 = o + "3"
            self.assertEqual(C.main(args[:2] + [o3] + args[3:] + ["--desc", only]), 0)
            self.assertEqual(C.parse(open(o3, "rb").read())[1][C.T_DESC], descrec.compile_text(menu))
            # a table in both files: refused, both files named, nothing written
            twice = os.path.join(d, "twice.toml")
            open(twice, "w").write(menu)
            o4 = o + "4"
            buf = io.StringIO()
            with contextlib.redirect_stderr(buf):
                self.assertEqual(C.main(args[:2] + [o4] + args[3:] + ["--desc", m_, "--desc", twice]), 1)
            self.assertIn("menu.toml", buf.getvalue())
            self.assertIn("twice.toml", buf.getvalue())
            self.assertIn("'key'", buf.getvalue())
            self.assertFalse(os.path.exists(o4))
            # the large form takes it too
            b = os.path.join(d, "x.bit")
            open(b, "wb").write(full_bit())
            self.assertEqual(C.main(["pack-large", "-o", o + "5", "--id", "x", "--name", "T", "--version", "1", "--bit", b, "--app", a, "--desc", m_, "--desc", d_]), 0)
            self.assertEqual(C.parse(open(o + "5", "rb").read())[1][C.T_DESC], r[C.T_DESC])


class MergedMenusTest(unittest.TestCase):
    """T104.2 D10, base 4.0: the menus of the libraries the core's app links (TOML B `menu`) are merged into the description when it is packed, and the record names them."""

    def setUp(self):
        self.d = descrec

    def test_the_menu_is_in_record_6_and_the_library_is_named(self):
        blob, _ = make(desc=desc_record(), libs=blibs([("gamma", [], GAMMA)]))
        m, r = C.parse(blob)
        rec = self.d.parse_desc(r[C.T_DESC])
        self.assertEqual(rec["merged"], ["gamma"])
        self.assertIn("Gamma", [n["label"] for n in rec["node"]])
        self.assertEqual(m["desc_size"], len(r[C.T_DESC]))
        self.assertNotIn(C.T_LIBS, r)                                   # merged: nothing is left for the run time

    def test_no_description_still_gets_one_for_a_library_with_a_menu(self):
        blob, _ = make(libs=blibs([("gamma", [], GAMMA)]))
        m, r = C.parse(blob)
        self.assertEqual(self.d.parse_desc(r[C.T_DESC])["merged"], ["gamma"])

    def test_a_library_without_a_menu_leaves_the_description_as_it_was(self):
        blob, _ = make(desc=desc_record(), libs=blibs([("alpha", [], None)]))
        self.assertEqual(C.parse(blob)[1][C.T_DESC], desc_record())
        self.assertNotIn(C.T_LIBS, C.parse(blob)[1])

    def test_a_library_with_a_poll_keeps_its_menu_for_the_run_time(self):
        libs = blibs([("poller", [], POLL1)])
        blob, _ = make(desc=desc_record(), libs=libs)
        m, r = C.parse(blob)
        self.assertEqual(r[C.T_DESC], desc_record())
        self.assertEqual(C.parse_libs(r[C.T_LIBS]), [("poller", libs[0][2])])
        self.assertEqual(m["libs_count"], 1)

    def test_merge_menus_returns_the_description_and_the_menus_that_stay(self):
        poll = descrec.compile_text(POLL1)
        gamma = descrec.compile_text(GAMMA)
        desc, kept = C.merge_menus(desc_record(), [("gamma", gamma), ("poller", poll)])
        self.assertEqual(descrec.parse_desc(desc)["merged"], ["gamma"])
        self.assertEqual(kept, [("poller", poll)])
        self.assertEqual(C.merge_menus(desc_record(), []), (desc_record(), []))

    def test_a_menu_that_is_a_cores_description_is_refused(self):
        for text, why in (('[[window]]\nname = "w"\naddress = 0xA0000600\nsize = 0x14\n', "windows"), ('hide = ["F7/settings"]\n', "hides or renames"),
                          ('[[area]]\nname = "X"\n', "route")):
            with self.assertRaisesRegex(C.CorError, why):
                blibs([("bad", [], text)])

    def test_a_menu_that_is_missing_or_without_register_is_refused(self):
        path = toml_b_file([("gamma", [], GAMMA)])
        os.remove(os.path.join(os.path.dirname(path), "gamma.toml"))
        with self.assertRaisesRegex(C.CorError, "gamma"):
            C.toml_b_libs(path)
        p2 = toml_b_file([("alpha", [], None)])
        open(p2, "a").write('[[library]]\nname = "m"\nsources = ["m.cc"]\nmenu = "m.toml"\n')
        with self.assertRaisesRegex(C.CorError, "register"):
            C.toml_b_libs(p2)


class FilesTest(unittest.TestCase):
    """Record 8, the files a core installs on the SD (T175)."""
    FILES = [("tests/a.toml", b"new a\n", [(3, 0x1234567890ABCDEF)]), ("b.txt", b"b" * 5, [])]

    def test_roundtrip_in_both_kinds(self):
        for blob in (make(files=self.FILES)[0], make_large(files=self.FILES)):
            m, r = C.parse(blob)
            self.assertEqual(C.parse_files(r[C.T_FILES]), self.FILES)
            self.assertEqual((m["records"], m["files_count"], m["files_size"]), (1, 2, len(r[C.T_FILES])))
            self.assertEqual(list(r)[-1], C.T_FILES)                       # after the others
        m, r = C.parse(make()[0])
        self.assertNotIn("files_size", m)                                  # a bundle without it is what it was

    def test_a_damaged_record_is_refused(self):
        blob = bytearray(make_large(files=self.FILES))
        blob[-9] ^= 1
        with self.assertRaises(C.CorError):
            C.parse(bytes(blob))

    def test_paths_are_relative_and_inside(self):
        for bad in ("/a", "../a", "a/../b", "a//b", "a\\b", ""):
            with self.assertRaises(C.CorError, msg=bad):
                C.pack_files([(bad, b"x", [])])

    def test_collect_pairs_earlier_versions_with_their_file(self):
        import tempfile
        with tempfile.TemporaryDirectory() as d:
            os.makedirs(d + "/sd/tests"); os.makedirs(d + "/old")
            open(d + "/sd/tests/x.toml", "wb").write(b"v2")
            open(d + "/old/x.v1.toml", "wb").write(b"v1")
            (p, data, olds), = C.collect_files(d + "/sd", d + "/old")
            self.assertEqual((p, data, olds), ("tests/x.toml", b"v2", [(2, C.fnv64(b"v1"))]))
            open(d + "/old/y.v1.toml", "wb").write(b"?")
            with self.assertRaises(C.CorError):                             # an earlier version of a file the core does not install
                C.collect_files(d + "/sd", d + "/old")

    @needs_tree('cores/diag/mono/core.toml')
    def test_the_diag_core_carries_no_record_8(self):
        """T260 D6: the diag core's tests and presets are a folder of its lane's delivery (cores/diag/sd), no record of its .cor: its descriptors name no install folder."""
        root = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "cores", "diag")
        t = open(os.path.join(root, "mono", "core.toml")).read()
        self.assertNotIn("install_dir", [l.split("=")[0].strip() for l in t.splitlines()])
        self.assertNotIn("install_old", [l.split("=")[0].strip() for l in t.splitlines()])
        self.assertTrue(os.path.isfile(os.path.join(root, "sd", "tests", "cd32.toml")))
        self.assertFalse(os.path.exists(os.path.join(root, "superseded")))


def heap_app(heap=0x7A0000, image_end=0x400000, region_end=0xE90000, reserve=0x20000, extra=b"\x5a" * 64):
    """An application image that carries the TRXHEAP record (coreapp/src/heapcfg.c)."""
    return APP + C.HEAP_MAGIC + struct.pack("<4I", heap, image_end, region_end, reserve) + extra


class HeapTest(unittest.TestCase):
    """T239.3 D15: the packer writes the core's heap into its copy of the app and refuses an image that does not fit."""

    def test_the_heap_command_checks_the_app_alone(self):
        """T239.5: `cor_pack.py heap` is the check of `pack` on the app alone (step 7 of a core lane): it reports the figures and refuses what pack refuses."""
        d = tempfile.mkdtemp()
        ok, big = os.path.join(d, "ok.bin"), os.path.join(d, "big.bin")
        open(ok, "wb").write(heap_app())
        open(big, "wb").write(heap_app(image_end=0xE80000))
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            self.assertEqual(C.main(["heap", ok, "--core", "t"]), 0)
        self.assertIn("heap (t)", out.getvalue())
        with contextlib.redirect_stderr(io.StringIO()):
            self.assertEqual(C.main(["heap", big, "--core", "t"]), 1)

    def words(self, app):
        o = app.index(C.HEAP_MAGIC) + len(C.HEAP_MAGIC)
        return struct.unpack_from("<4I", app, o)

    def test_fill_sets_only_the_heap_word(self):
        app = heap_app()
        out = C.app_heap(app, 0x950000, "vic20")
        self.assertEqual(self.words(out), (0x950000, 0x400000, 0xE90000, 0x20000))
        self.assertEqual(len(out), len(app))
        o = app.index(C.HEAP_MAGIC) + len(C.HEAP_MAGIC)
        self.assertEqual(out[:o], app[:o])
        self.assertEqual(out[o + 4:], app[o + 4:])

    def test_no_heap_keeps_the_default(self):
        app = heap_app()
        self.assertEqual(C.app_heap(app, None, "vic20"), app)
        self.assertEqual(C.app_heap(APP, None, "trx64g"), APP)            # an app without the record (Gideon's) is left alone

    def test_pack_and_pack_large_carry_the_filled_copy(self):
        blob, _ = make(app=heap_app(), heap=0x600000)
        self.assertEqual(self.words(C.parse(blob)[1][C.T_APP])[0], 0x600000)
        blob, _ = make(app=heap_app())
        self.assertEqual(self.words(C.parse(blob)[1][C.T_APP])[0], 0x7A0000)

    def test_refusal_names_core_figure_and_limit(self):
        with self.assertRaises(C.CorError) as e:
            C.app_heap(heap_app(), 0xB00000, "vic20")
        msg = str(e.exception)
        self.assertIn("vic20", msg)
        self.assertIn("0xb00000", msg)
        self.assertIn("0xe90000", msg)
        with self.assertRaises(C.CorError) as e:
            make(app=heap_app(), heap=0xB00000)                           # through pack as well
        self.assertIn("0xe90000", str(e.exception))

    def test_default_that_does_not_fit_is_refused_too(self):
        with self.assertRaises(C.CorError):
            C.app_heap(heap_app(image_end=0xA00000), None, "big")

    def test_exact_fit_passes_one_more_does_not(self):
        C.app_heap(heap_app(), 0xE90000 - 0x20000 - 0x400000, "x")
        with self.assertRaises(C.CorError):
            C.app_heap(heap_app(), 0xE90000 - 0x20000 - 0x400000 + 16, "x")

    def test_heap_without_record_or_with_two_is_refused(self):
        with self.assertRaises(C.CorError):
            C.app_heap(APP, 0x100000, "x")
        with self.assertRaises(C.CorError):
            C.app_heap(heap_app() + heap_app(), 0x100000, "x")
        for bad in (0x1000, 0x100008 + 1):
            with self.assertRaises(C.CorError):
                C.app_heap(heap_app(), bad, "x")


class HeapLeftTest(unittest.TestCase):
    """T239.3 P4-1: heap word 0 is the region left behind the image and the stack reserve; the report has the figures and the libraries' heap needs."""

    def words(self, app):
        o = app.index(C.HEAP_MAGIC) + len(C.HEAP_MAGIC)
        return struct.unpack_from("<4I", app, o)

    def test_zero_is_the_region_left_and_the_word_stays_zero(self):
        rep = []
        app = heap_app(heap=0x7A0000, image_end=0x400004)
        out = C.app_heap(app, 0, "trx64u", report=rep)
        self.assertEqual(self.words(out)[0], 0)
        left = 0xE90000 - 0x20000 - 0x400010                    # the end of the image aligned up to 16
        self.assertIn("heap 0x%x = %d bytes (word 0: the region left)" % (left, left), rep[0])

    def test_zero_fits_exactly_by_definition(self):
        C.app_heap(heap_app(image_end=0x400010), 0, "x")
        C.app_heap(heap_app(image_end=0x400001), 0, "x")

    def test_zero_with_nothing_left_is_refused(self):
        with self.assertRaises(C.CorError) as e:
            C.app_heap(heap_app(image_end=0xE70000 - 0x8000), 0, "tiny")
        self.assertIn("tiny", str(e.exception))
        self.assertIn("region left", str(e.exception))

    def test_libraries_keeping_more_than_the_heap_fail_the_build(self):
        needs = [("a", 0x300000, 0x400000), ("b", 0x300000, None)]
        with self.assertRaises(C.CorError) as e:
            C.app_heap(heap_app(), 0x500000, "vic20", needs)
        msg = str(e.exception)
        for part in ("vic20", "a 3145728", "b 3145728", "5242880", "1048576 too much"):
            self.assertIn(part, msg)

    def test_report_lists_each_library_and_the_sum(self):
        rep = []
        C.app_heap(heap_app(), 0x500000, "vic20", [("ring", 4096, 65536), ("online", None, None)], rep)
        self.assertTrue(any("library ring keeps 4096, peak 65536" in l for l in rep))
        self.assertTrue(any("library online keeps n/a, peak n/a" in l for l in rep))
        self.assertTrue(any("libraries keep 4096 of 5242880 bytes" in l for l in rep))

    def test_needs_of_the_toml_b(self):
        import tempfile
        with tempfile.TemporaryDirectory() as d:
            f = os.path.join(d, "b.toml")
            open(f, "w").write('[[library]]\nname = "ring"\nsources = ["ring.cc"]\nheap_keep = 100\nheap_peak = 200\n\n[[library]]\nname = "x"\nsources = ["x.cc"]\n')
            self.assertEqual(C.toml_b_heap_needs(f), [("ring", 100, 200), ("x", None, None)])

    def test_pack_large_reports_through_the_list(self):
        rep = []
        blob = make_large(app=heap_app(), heap=0, heap_needs=[("ring", 10, 20)], report=rep)
        self.assertEqual(self.words(C.parse(blob)[1][C.T_APP])[0], 0)
        self.assertEqual(len(rep), 3)


class PackersCarryTheDescriptionTest(unittest.TestCase):
    """T239.3 D17 part 2, D25: the packers put cores/<id>/app/desc.toml into record 6 of the .cor when the core's cores/<id>/app/sdk.toml says desc_record = true
    (the VIC-20); a core with the file and the switch off carries no record; the bundle checks it."""

    ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")

    def desc(self):
        import descrec
        fn = os.path.join(self.ROOT, "cores", "diag", "app", "desc.toml")
        with open(fn) as f:
            return descrec.compile_text(f.read(), fn)

    @needs_tree('tools/pack_large_cor.sh', 'cores/diag/app/desc.toml')
    def test_pack_large_cor_carries_it_and_takes_a_menu_next_to_it_as_one_record(self):
        import descrec
        with tempfile.TemporaryDirectory() as d:
            bit, app, out = (os.path.join(d, x) for x in ("a.bit", "app.bin", "out"))
            open(bit, "wb").write(full_bit())
            open(app, "wb").write(APP)
            cmd = [os.path.join(self.ROOT, "tools", "pack_large_cor.sh"), "--id", "diag", "--name", "Port Diagnostics", "--version", "0.1", "--bit", bit, "--app-bin", app, "--out", out]
            r = subprocess.run(cmd, capture_output=True, text=True)
            self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
            self.assertEqual(C.parse(open(os.path.join(out, "diag.cor"), "rb").read())[1][C.T_DESC], self.desc())
            # a menu.toml (key table, a window) given with --desc is packed with the core's desc.toml as ONE record 6
            menu = os.path.join(d, "menu.toml")
            open(menu, "w").write('key = [\n  { layout = "terminal", key = "f10", do = "decline" },\n]\n[[window]]\nname = "speaker_enable"\naddress = 0xA000000C\nsize = 1\n')
            r = subprocess.run(cmd + ["--desc", menu], capture_output=True, text=True)
            self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
            texts = [(f, open(f).read()) for f in (menu, os.path.join(self.ROOT, "cores", "diag", "app", "desc.toml"))]
            self.assertEqual(C.parse(open(os.path.join(out, "diag.cor"), "rb").read())[1][C.T_DESC], descrec.compile_files(texts))
            # a table in both files is refused
            r = subprocess.run(cmd + ["--desc", os.path.join(self.ROOT, "cores", "diag", "app", "desc.toml")], capture_output=True, text=True)
            self.assertNotEqual(r.returncode, 0)
            # D25: a core with cores/<id>/app/desc.toml and the switch off carries no record. No core of this tree is such a core (T336 S9: every one with a desc.toml has an own app, and the
            # others left), so the case is built on a tree of its own (CI_DATA_ROOT, which core_toml.py reads the cores from): diag's desc.toml under another id and no sdk.toml beside it
            sw = os.path.join(d, "switch_off")
            os.makedirs(os.path.join(sw, "cores", "offcore", "app"))
            shutil.copy(os.path.join(self.ROOT, "cores", "diag", "app", "desc.toml"), os.path.join(sw, "cores", "offcore", "app", "desc.toml"))
            r = subprocess.run(cmd[:2] + ["offcore"] + cmd[3:], capture_output=True, text=True, env=dict(os.environ, CI_DATA_ROOT=sw))
            self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
            self.assertNotIn(C.T_DESC, C.parse(open(os.path.join(out, "offcore.cor"), "rb").read())[1])
            # a core without cores/<id>/app/desc.toml carries no record
            r = subprocess.run(cmd[:2] + ["nodesc"] + cmd[3:], capture_output=True, text=True)
            self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
            self.assertNotIn(C.T_DESC, C.parse(open(os.path.join(out, "nodesc.cor"), "rb").read())[1])


class CoreTomlHeapTest(unittest.TestCase):
    """T239.3 D15: the `heap` key of core.toml."""

    def test_hex_and_decimal_and_range(self):
        import core_toml as T
        with tempfile.TemporaryDirectory() as d:
            f = d + "/c.toml"
            open(f, "w").write('id = "x"\nheap = 0x950000\norder = 07\n')
            self.assertEqual(T.parse(f)["heap"], 0x950000)
            self.assertEqual(T.parse(f)["order"], 7)
        self.assertIn("heap", T.SCHEMA)
        self.assertEqual(T.SCHEMA["heap"], ("int", False))

    def test_check_refuses_a_bad_heap(self):
        import core_toml as T
        saved = T.ROOT, T.CORES
        with tempfile.TemporaryDirectory() as d:
            os.makedirs(d + "/cores/x")
            base = 'id = "x"\nname = "X"\nversion = "0.1.0"\napp = "blueprint"\norder = 1\nexperimental = true\nsources = ["cores/x"]\n'
            try:
                T.ROOT, T.CORES = d, d + "/cores"
                res = {}
                for heap in ("0x950000", "0x1000", "0x7A0001", "0xF00000"):
                    open(d + "/cores/x/core.toml", "w").write(base + "heap = %s\n" % heap)
                    import io, contextlib
                    buf = io.StringIO()
                    with contextlib.redirect_stdout(buf):
                        res[heap] = T.check()
                self.assertEqual(res, {"0x950000": 0, "0x1000": 1, "0x7A0001": 1, "0xF00000": 1})
            finally:
                T.ROOT, T.CORES = saved


if __name__ == "__main__":
    unittest.main()
