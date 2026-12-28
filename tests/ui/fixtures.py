# PROVENANCE: copied from TRX64U MultiCore (https://github.com/Jondalar/TRX64U-MultiCore, GPL-3.0-or-later), tests/ui/fixtures.py, commit 6b58f9441. Changed: the T335 steps, fixtures and test application of the screen service (tests/ui/ovtest/); the rest as in MultiCore.
"""Test fixtures made on the spot: nothing third-party is checked in. A D64 is built here (35 tracks, one PRG), a PRG is 29 bytes of BASIC."""
import os
import shutil

SECTORS = [21] * 17 + [19] * 7 + [18] * 6 + [17] * 5


def _off(track, sector):
    return (sum(SECTORS[:track - 1]) + sector) * 256


def make_d64(name, prg_name, prg_bytes):
    """A formatted 35 track image holding one closed PRG (track 17, sector 0 on, the BAM and the directory on track 18)."""
    img = bytearray(sum(SECTORS) * 256)
    bam = _off(18, 0)
    img[bam:bam + 2] = bytes([18, 1])
    img[bam + 2] = 0x41
    for t in range(1, 36):
        free = SECTORS[t - 1]
        e = bam + 4 * t
        img[e] = free
        img[e + 1:e + 4] = bytes([0xFF, 0xFF, (1 << (free - 16)) - 1 if free > 16 else 0])
    nm = name.upper().encode("latin-1")[:16].ljust(16, b"\xa0")
    img[bam + 0x90:bam + 0xA0] = nm
    img[bam + 0xA0:bam + 0xA2] = b"\xa0\xa0"
    img[bam + 0xA2:bam + 0xA4] = b"T1"
    img[bam + 0xA4:bam + 0xA9] = b"\xa02A\xa0\xa0"
    # the PRG: one sector at track 17 sector 0
    t, s = 17, 0
    body = prg_bytes[:254]
    o = _off(t, s)
    img[o:o + 2] = bytes([0, len(body) + 1])
    img[o + 2:o + 2 + len(body)] = body
    for (tt, ss) in ((17, 0),):
        e = bam + 4 * tt
        img[e] -= 1
        img[e + 1 + ss // 8] &= ~(1 << (ss % 8)) & 0xFF
    d = _off(18, 1)
    img[d:d + 2] = bytes([0, 0xFF])
    img[d + 2] = 0x82
    img[d + 3:d + 5] = bytes([t, s])
    img[d + 5:d + 21] = prg_name.upper().encode("latin-1")[:16].ljust(16, b"\xa0")
    img[d + 30:d + 32] = bytes([1, 0])
    return bytes(img)


HELLO_PRG = bytes([0x01, 0x08, 0x0B, 0x08, 0x0A, 0x00, 0x99, 0x22, 0x48, 0x49, 0x22, 0x00, 0x00, 0x00])


SCPU_ROM = bytes([0xEA]) * 0xFFFC + bytes([0x00, 0x80, 0x00, 0x00])        # T217 pictures: 64 KiB, reset vector $8000, not empty (what scpu_rom_fault asks); no real SuperCPU ROM is in the repository

ROMFILES = {"c64scpu": (("scpu64.rom", SCPU_ROM), ("basic.bin", 8192), ("kernal.bin", 8192), ("chars.bin", 4096)), "vc20": (("basic.bin", 8192), ("kernal.bin", 8192), ("char.bin", 4096)), "c128": (("c128.rom", 73728), ("1541.rom", 16384)),
            "cpc": tuple((n, 16384) for n in ("os464.rom", "basic464.rom", "os664.rom", "basic664.rom", "os6128.rom", "basic6128.rom", "amsdos.rom")),
            "pet": (("basic.bin", 12288), ("edit.bin", 2048), ("kernal.bin", 4096), ("chargen.bin", 4096), ("dos4040.bin", 12288), ("ctl4040.bin", 2048))}


def _big(stick, ext):
    """T209: a long list with long real names (the Library's rows, the cut, the scroll margin)."""
    os.makedirs(os.path.join(stick, "big"))
    for n in ("Turrican_II_The_Final_Fight_Director_Cut_Disk_1_of_3_Fixed", "Last_Ninja_Remix_(1990)(System_3)[cr Fairlight][t +3]",
              "Impossible_Mission_II_(1988)(Epyx)(Side_A)", "Wizball", "Zak_McKracken_and_the_Alien_Mindbenders_Disk_1_Side_A"):
        with open(os.path.join(stick, "big", n + "." + ext), "wb") as f:
            f.write(make_d64("DISK", "HELLO", HELLO_PRG) if ext == "d64" else bytes(901120))
    for i in range(1, 25):
        with open(os.path.join(stick, "big", "game%02d.prg" % i), "wb") as f:
            f.write(HELLO_PRG)


def make_stick(stick, roms_dir, core="amiga1200", ovtest=False):
    """The USB stick of the test machine of a core (the cores of emu.CORES): games/ with the media the core's features use, its core folder."""
    shutil.rmtree(stick, ignore_errors=True)
    os.makedirs(os.path.join(stick, "games"))
    if core in ("amiga1200", "amiga", "vc20", "c128", "pet", "c64scpu", "cpc"):
        # the core folder (a blank Kickstart image stands in: no ROM is in the repository), two floppies and a program
        os.makedirs(os.path.join(stick, "cores", core, "roms"))
        with open(os.path.join(stick, "cores", core, "roms", "kick31.rom"), "wb") as f:
            f.write(bytes(524288))
        if core == "pet":                            # T216 P6: a model's own VICE-named files are required, the generic names no longer count; the files come from the
            # local VICE data dir (PET_ROMS_DIR) and the Waterloo set in cores/pet/sim/media; UI_PET_DROP="a.bin,b.bin" leaves files out (the missing-ROM picture)
            drop = [x for x in os.environ.get("UI_PET_DROP", "").split(",") if x]
            corrupt = [x for x in os.environ.get("UI_PET_CORRUPT", "").split(",") if x]
            vice = os.environ.get("PET_ROMS_DIR", os.path.expanduser("~/Development/C64/Tools/vice/vice/data/PET"))
            media = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "cores", "pet", "sim", "media")
            for src in (vice, media):
                for n in (sorted(os.listdir(src)) if os.path.isdir(src) else ()):
                    if n.endswith(".bin") and n not in drop and (src == media or n.startswith(("basic-", "edit-", "kernal-", "characters"))):
                        shutil.copy(os.path.join(src, n), os.path.join(stick, "cores", core, "roms", n))
                        if n in corrupt:                                # T216 D15: a copy with one byte changed (the wrong-content picture)
                            with open(os.path.join(stick, "cores", core, "roms", n), "r+b") as cf:
                                cf.seek(100); b0 = cf.read(1); cf.seek(100); cf.write(bytes([b0[0] ^ 0xFF]))
        if core == "pet" and os.environ.get("UI_PET_CFG"):      # T216 D14: a saved settings file (Model=SuperPET), so the boot itself meets the missing Waterloo files
            shutil.copy(os.environ["UI_PET_CFG"], os.path.join(stick, "cores", core, "pet.cfg"))
        for n, b in ROMFILES.get(core, ()) if core != "pet" else (("dos4040.bin", 12288), ("ctl4040.bin", 2048)):          # the ROMs the core wants (blank images stand in: no ROM is in the repository), else it waits for them and the UI service stays down
            with open(os.path.join(stick, "cores", core, "roms", n), "wb") as f:
                f.write(b if isinstance(b, bytes) else bytes([0xA5]) * b if core == "pet" else bytes(b))       # PET: a pattern, so the read-back of the ROM aperture proves something
        for n, b in (("alpha.adf", 1), ("beta.adf", 2), ("Turrican_II_The_Final_Fight_Director_Cut_Disk_1_of_3_Fixed.adf", 3)):
            with open(os.path.join(stick, "games", n), "wb") as f:
                f.write(bytes([b]) * 901120)
        with open(os.path.join(stick, "games", "hello.prg"), "wb") as f:
            f.write(HELLO_PRG)
        if core in ("pet", "vc20", "c128", "c64scpu"):  # T206: a disk to run (the PET core mounts .d64); T212: the CBM cores mount one from their drive list; T217: a program inside a disk
            with open(os.path.join(stick, "games", "alpha.d64"), "wb") as f:
                f.write(make_d64("ALPHA", "hello", HELLO_PRG))
            if core == "c128":                       # T170 D9: the longest real name (the badge must stay whole behind it), 61 characters
                with open(os.path.join(stick, "games", "Turrican_II_The_Final_Fight_Director_Cut_Disk_1_of_3_Fixed.d64"), "wb") as f:
                    f.write(make_d64("TURRICAN", "hello", HELLO_PRG))
        if core == "cpc":                            # T92 #17: two disks for the F1 drive list (a blank CPCEMU image, nothing third-party)
            for n in ("alpha.dsk", "beta.dsk"):
                with open(os.path.join(stick, "games", n), "wb") as f:
                    f.write(b"MV - CPCEMU Disk-File\r\nDisk-Info\r\n".ljust(256, b"\0") + bytes(40000))
        _big(stick, "adf")
        if ovtest:
            for n, b in OVTEST_ROMS:
                with open(os.path.join(stick, "cores", core, "roms", n), "wb") as f:
                    f.write(b)
            make_ovtest_cor(stick, core)
        return
    if core == "snes":
        # a core with no drives: one synthetic 1 MiB LoROM image (header at 0x7FC0: title, LoROM mode, 1 MiB, complement + checksum, reset vector), nothing third-party
        os.makedirs(os.path.join(stick, "cores", "snes"))
        rom = bytearray(1 << 20)
        h = 0x7FC0
        rom[h:h + 21] = b"TRX TEST CARTRIDGE".ljust(21)
        rom[h + 0x15] = 0x20
        rom[h + 0x17] = 0x0A
        rom[h + 0x1C:h + 0x20] = bytes([0xFF, 0xFF, 0x00, 0x00])
        rom[h + 0x3C:h + 0x3E] = bytes([0x00, 0x80])
        with open(os.path.join(stick, "games", "test.sfc"), "wb") as f:
            f.write(rom)
        return
    if core == "neogeo":
        os.makedirs(os.path.join(stick, "cores", "neogeo", "roms"))
        for n, b in (("sp-s2.sp1", 0x20000), ("000-lo.lo", 0x10000), ("sfix.sfix", 0x20000)):     # blank images stand in: no ROM is in the repository
            with open(os.path.join(stick, "cores", "neogeo", "roms", n), "wb") as f:
                f.write(bytes(b))
        return
    if core == "diag":                               # T260 D6: the diag core's tests, panels and presets are the folder cores/diag/sd of the repository, copied to the card as a tester does by FTP
        shutil.copytree(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "cores", "diag", "sd"), os.path.join(stick, "cores", "diag"))
        return
    if core == "nes":
        # a core with no drives and no ROM set: the core folder holds nothing, the games folder one cartridge image (iNES header, 16 KiB PRG, 8 KiB CHR of zeros)
        os.makedirs(os.path.join(stick, "cores", "nes"))
        with open(os.path.join(stick, "games", "blank.nes"), "wb") as f:
            f.write(b"NES\x1a\x01\x01" + bytes(10) + bytes(16384 + 8192))
        return
    raise ValueError("no test stick for the core \"%s\"" % core)


# T256: the overlay features (S3, S5, S10) run the SDK's example app linked with the test library (T239.5 D19: the SDK lane only; base 4.0 loads no library file, T239.3 D58: tests/ui/ovtest/build.sh links it
# through the example's TOML B; emu.py runs that image, ovtest_app) on the machine of the emulator profile named by the feature (vc20) and a .cor that carries the UI TOML of the test element (tests/ui/ovtest/ovtest.toml). The .cor is made by the real
# packer (pack_large) on a stand-in bitstream (the tests of the packer's readers do the same: tests/coreapp/gen_bundle.py); the application reads the description from it at the hand-over path of
# the core's profile. The names are the core names the profiles hand over (cores/<core>/app/ue2emu.toml, `core`).
OVTEST_DIR = os.path.join(os.path.dirname(os.path.abspath(__file__)), "ovtest")
OVTEST_ROMS = (("kernal.bin", bytes(8192)), ("from the old machine.bin", b"\x5a" * 8192), ("patched.bin", b"\x33" * 8192))      # T378: two listed dumps of ovtest.toml's role and a file nobody lists
OVTEST_NAMES = {"vc20": "VIC-20", "c64scpu": "C64 with SuperCPU"}


def ovtest_app(core=None):
    """The image of the test app: the SDK example's app with the test library linked (tests/ui/ovtest/build.sh), or OVTEST_APP. `core` is the profile's name and does not change the image."""
    return os.environ.get("OVTEST_APP", os.path.join(os.path.dirname(os.path.abspath(__file__)), "build", "example_ovtest.app"))


def _stand_in_bit():
    """A full bitstream of the packer's own test (T284: every core is a large core; the bits are synthetic: header, IDCODE, AXSS, frames, DESYNC)."""
    import test_cor_pack
    return test_cor_pack.full_bit(frames=40)


def make_ovtest_cor(stick, core):
    """stick/cores/<core>.cor: the description of tests/ui/ovtest/ovtest.toml (the library is in the app the emulator runs, not in the .cor)."""
    import sys
    sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "tools"))
    import cor_pack
    import descrec
    sibling = os.path.splitext(ovtest_app(core))[0] + ".desc"          # the description build.sh compiled for the app (T335): identity of the profile and the test element in one record
    if os.path.exists(sibling):
        desc = open(sibling, "rb").read()
    else:
        desc = descrec.compile_text(open(os.path.join(OVTEST_DIR, "ovtest.toml")).read())
    # the description names the hooks library ([core] hooks = "example"); the app that runs is already linked with it (build.sh), so the pack is told what its TOML B says: the library, exporting corehooks, no menu of its own
    libs = [("example", [("corehooks", 1)], None)] if os.path.exists(sibling) else None
    sums = descrec.rom_sums_files([("ovtest.toml", open(os.path.join(OVTEST_DIR, "ovtest.toml")).read())])       # T378: record 11; the example's own description has no [[rom]], so the numbers of the roles are ovtest.toml's
    blob = cor_pack.pack_large(core, OVTEST_NAMES[core], "0.1", _stand_in_bit(), bytes(0x60 for _ in range(64)), desc=desc, libs=libs, sums=sums)
    os.makedirs(os.path.join(stick, "cores"), exist_ok=True)
    with open(os.path.join(stick, "cores", core + ".cor"), "wb") as f:
        f.write(blob)
    scr = os.path.join(os.path.dirname(ovtest_app(core)), "screenapp.u2a")     # T335 S4: the test application, in the apps folder of the core (build.sh)
    if os.path.exists(scr):
        os.makedirs(os.path.join(stick, "cores", core, "apps"), exist_ok=True)
        shutil.copy(scr, os.path.join(stick, "cores", core, "apps", "screenapp.u2a"))


def make_sd_dir(sd):
    """The SD card of the test machine: one program (nothing third-party)."""
    shutil.rmtree(sd, ignore_errors=True)
    os.makedirs(os.path.join(sd, "cards"))
    with open(os.path.join(sd, "cards", "sdgame.prg"), "wb") as f:
        f.write(HELLO_PRG)
    with open(os.path.join(sd, "sdhello.prg"), "wb") as f:
        f.write(HELLO_PRG)
