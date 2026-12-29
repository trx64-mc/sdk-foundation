"""A small read-only FAT12/16/32 reader (superfloppy image, no MBR) for the updater test: list a directory and read a file by short or long name. The /flash
volume of a flash image: flash_volume (by its content) or mounted_volume (the region the firmware mounts); fatwrite.py is the writing half."""
import struct
class Fat:
    def __init__(self, data):
        self.d = data
        bs = data[:512]
        self.bps, self.spc, self.rsv, self.nfat, self.rootn, tot16, _, self.fatsz16 = struct.unpack_from("<HBHBHHBH", bs, 11)
        tot32 = struct.unpack_from("<I", bs, 32)[0]
        self.fatsz = self.fatsz16 or struct.unpack_from("<I", bs, 36)[0]
        self.tot = tot16 or tot32
        self.rootsec = (self.rootn * 32 + self.bps - 1) // self.bps
        self.datastart = self.rsv + self.nfat * self.fatsz + self.rootsec
        n = (self.tot - self.datastart) // self.spc
        self.type = 12 if n < 4085 else 16 if n < 65525 else 32
        self.fat = data[self.rsv * self.bps:(self.rsv + self.fatsz) * self.bps]
        self.rootcl = struct.unpack_from("<I", bs, 44)[0] if self.type == 32 else 0
    def nxt(self, c):
        if self.type == 12:
            o = c + c // 2
            v = struct.unpack_from("<H", self.fat, o)[0]
            return (v >> 4) if c & 1 else (v & 0xFFF)
        if self.type == 16:
            return struct.unpack_from("<H", self.fat, c * 2)[0]
        return struct.unpack_from("<I", self.fat, c * 4)[0] & 0x0FFFFFFF
    def eoc(self, v):
        return v >= {12: 0xFF8, 16: 0xFFF8, 32: 0x0FFFFFF8}[self.type]
    def chain(self, c):
        out = []
        while 2 <= c and not self.eoc(c) and len(out) < 100000:
            out.append(c); c = self.nxt(c)
        return out
    def clus(self, c):
        o = (self.datastart + (c - 2) * self.spc) * self.bps
        return self.d[o:o + self.spc * self.bps]
    def dirdata(self, c):
        if c == 0 and self.type != 32:
            o = (self.rsv + self.nfat * self.fatsz) * self.bps
            return self.d[o:o + self.rootn * 32]
        return b"".join(self.clus(x) for x in self.chain(c or self.rootcl))
    def entries(self, c=0):
        raw = self.dirdata(c); lfn = []; out = []
        for i in range(0, len(raw), 32):
            e = raw[i:i + 32]
            if e[0] == 0: break
            if e[0] == 0xE5: lfn = []; continue
            if e[11] == 0x0F:
                part = e[1:11] + e[14:26] + e[28:32]
                s = part.decode("utf-16le").split("\x00")[0].replace("￿", "")
                lfn.insert(0, s); continue
            if e[11] & 0x08: lfn = []; continue
            sn = e[:8].decode("latin1").rstrip() + ("." + e[8:11].decode("latin1").rstrip() if e[8:11].strip() else "")
            hi = struct.unpack_from("<H", e, 20)[0]; lo = struct.unpack_from("<H", e, 26)[0]
            out.append(dict(name="".join(lfn) or sn, short=sn, dir=bool(e[11] & 0x10), size=struct.unpack_from("<I", e, 28)[0], cl=(hi << 16) | lo))
            lfn = []
        return out
    def read(self, ent):
        b = b"".join(self.clus(x) for x in self.chain(ent["cl"]))
        return b[:ent["size"]]
    def find(self, path):
        c = 0; ent = None
        for part in [p for p in path.split("/") if p]:
            ent = next((e for e in self.entries(c) if e["name"].lower() == part.lower() or e["short"].lower() == part.lower()), None)
            if not ent: return None
            c = ent["cl"]
        return ent


def flash_volume(raw):
    """(offset, Fat) of the /flash volume of a 16 MiB flash image: the emulator puts it at 0x400000 on a 50T (type-2 FPGA, what --caps 24E40226 makes) and at 0x580000
    on a 100T (ue2emu c64roms.rs locate_flash_disk). The volume that holds boot.cfg wins, else the first with entries (the other offset can hold what an
    older image left, so a parseable directory alone does not decide)."""
    found = []
    for off in (0x400000, 0x580000):
        try:
            f = Fat(bytes(raw[off:]))
            if f.entries(): found.append((off, f))
        except Exception: pass
    for off, f in found:
        if f.find("boot.cfg"): return off, f
    if found: return found[0]
    raise ValueError("no /flash volume at 0x400000 or 0x580000")


SECTOR = 0x1000             # a flash sector is a sector of the /flash volume
C64U_CAPS = 0x24E40226      # the capability word of the emulator flows (--board c64u --caps 24E40226): FPGA type 2, the XC7A50T


def flash_disk(caps):
    """(offset, sectors) of the /flash region on a machine with the capability word `caps`: 0x580000 when the FPGA type (bits 29:28) is 3, else 0x400000
    (ue2emu c64roms.rs flash_disk)."""
    return (0x580000, 0xA68000 // SECTOR) if (caps >> 28) & 3 >= 3 else (0x400000, 0xBE8000 // SECTOR)


def holds_volume(raw, region):
    """The region starts with the boot sector of a volume of its size (ue2emu c64roms.rs locate_flash_disk: 0x55AA, 4096-byte sectors, its sector count)."""
    off, n = region
    b = bytes(raw[off:off + SECTOR])
    return len(b) == SECTOR and b[510:512] == b"\x55\xAA" and struct.unpack_from("<H", b, 11)[0] == SECTOR and struct.unpack_from("<H", b, 19)[0] == n


def mounted_region(raw, caps=C64U_CAPS):
    """(offset, sectors) of the region the firmware mounts as /flash (ue2emu c64roms.rs locate_flash_disk): flash_disk's; on a type-3 FPGA the 50T one instead
    when only that one holds a volume. Unlike flash_volume it does not guess from the content: an erased region is the one the firmware formats at boot."""
    pref, older = flash_disk(caps), flash_disk(0)
    return older if pref != older and not holds_volume(raw, pref) and holds_volume(raw, older) else pref


def mounted_volume(raw, caps=C64U_CAPS):
    """(offset, Fat) of the volume the firmware mounts (mounted_region); ValueError when the region holds none yet."""
    off, n = mounted_region(raw, caps)
    if not holds_volume(raw, (off, n)):
        raise ValueError("no /flash volume at %#x" % off)
    return off, Fat(bytes(raw[off:off + n * SECTOR]))
