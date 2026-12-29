#!/usr/bin/env python3
"""Writes into the /flash volume of a 16 MiB flash image for ue2emu, the writing half of fatread.py (T294 D20: the flows of tests/hostapp/emu_host.sh start
as an installed host, whose /Flash/trx/host.cfg says [Setup] Wizard=none).

  fatwrite.py put FLASH PATH SRC [--caps HEX]
      the file SRC as /flash/PATH: its folders are made, a file of that name is replaced; a name that is no 8.3 name gets a long-name entry and a ~1 alias
  fatwrite.py section FLASH PATH SECTION ITEM=VALUE... [--caps HEX]
      the section [SECTION] of the text file /flash/PATH with these items, as the host's hostcfg_save writes a store (coreapp/src/hostcfg.cc with
      cfgfile_begin / cfgfile_item / cfgfile_end of coreapp/src/cfgfile.cc): the section is replaced where it stands, else appended; the file is made when
      it is not there

--caps: the capability word of the machine (default 24E40226, the c64u of emu_host.sh). The volume written is the one its firmware mounts
(fatread.mounted_region). A region that holds no volume and whose first sector is erased is formatted first, as the firmware formats it at boot
(blockdev_flash.cc format_flash, filesystem_fat.cc format: f_mkfs with FM_SFD | FM_ANY, one FAT, n_root 0, on 4096-byte sectors; the port of ue2emu
c64roms.rs mkfs, whose test compares it with the VBR the firmware wrote); anything else there is refused. FAT12 and FAT16, as the flash volumes are. A
name is 8.3 in one case and is stored as FatFs stores it (ff.c create_name, dir_register): the short name in capitals, the NT flags of a lower-case body
or extension, no long-name entry. The file is read back with fatread.Fat and compared byte for byte before the image is written."""
import datetime
import os
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from fatread import C64U_CAPS, SECTOR, Fat, holds_volume, mounted_region  # noqa: E402

FLASH_SIZE = 16 << 20
HOSTCFG_MAX = 8192          # coreapp/src/hostcfg.h: the whole host.cfg; hostcfg_save refuses a save that reaches it
SFN_CHARS = set("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789!#$%&'()-@^_`{}~")
AM_DIR, AM_ARC = 0x10, 0x20
NS_BODY, NS_EXT = 0x08, 0x10


def fat_stamp(t=None):
    """(date, time) words of FatFs' GET_FATTIME; UTC, as the emulated RTC counts (ue2emu c64roms.rs fattime)."""
    t = t or datetime.datetime.now(datetime.timezone.utc)
    return ((t.year - 1980) << 9) | (t.month << 5) | t.day, (t.hour << 11) | (t.minute << 5) | (t.second // 2)


def mkfs(region, sectors, serial):
    """ue2emu c64roms.rs mkfs: with FM_ANY the type starts as FAT16; fewer than 4096 sectors give 1 sector per cluster and at most 0xFF5 clusters, so FAT12
    with (n * 3 + 1) / 2 + 3 FAT bytes, 1 reserved sector, 512 root entries (4 sectors). The VBR, FAT[0..1] = 0xFFFFF8 and a zeroed root folder are written,
    the data area is left as it is. Returns (clusters, FAT sectors)."""
    assert len(region) == sectors * SECTOR
    pau = 1
    for boundary in (1, 4, 16, 64, 256, 512):
        if boundary > sectors // 0x1000:
            break
        pau <<= 1
    if sectors // pau > 0xFF5:
        raise ValueError("%d sectors make a FAT16 volume, which is not replicated here" % sectors)
    fat_sectors = ((sectors // pau * 3 + 1) // 2 + 3 + SECTOR - 1) // SECTOR
    data = 1 + fat_sectors + 512 * 32 // SECTOR
    if not (sectors >= data + pau * 16 and sectors < 0x10000):
        raise ValueError("%d sectors do not make a FAT12 volume" % sectors)
    region[:data * SECTOR] = bytes(data * SECTOR)
    region[0:11] = b"\xEB\xFE\x90MSDOS5.0"
    struct.pack_into("<HBHBHHBHHH", region, 11, SECTOR, pau, 1, 1, 512, sectors, 0xF8, fat_sectors, 63, 255)
    region[36] = 0x80
    region[38] = 0x29
    struct.pack_into("<I", region, 39, serial)
    region[43:62] = b"NO NAME    FAT     "
    region[510:512] = b"\x55\xAA"
    struct.pack_into("<I", region, SECTOR, 0x00FFFFF8)
    return (sectors - data) // pau, fat_sectors


def short_name(name):
    """(11-byte short name, NT flags) of an 8.3 name in one case per part; ValueError for a name that needs a long-name entry."""
    body, _, ext = name.partition(".")
    if not (1 <= len(body) <= 8 and len(ext) <= 3) or not set(body + ext) <= SFN_CHARS:
        raise ValueError("%r is no 8.3 name (a long name is not written here)" % name)
    nt = 0
    for part, flag in ((body, NS_BODY), (ext, NS_EXT)):
        if part != part.upper() and part != part.lower():
            raise ValueError("%r mixes the case of a part (a long name is not written here)" % name)
        if part != part.upper():
            nt |= flag
    return (body.upper().ljust(8) + ext.upper().ljust(3)).encode("ascii"), nt


def lfn_alias(name, taken):
    """FatFs create_name for a long name: the short alias BODY~N.EXT (capitals, ~1 first) that no entry of the folder has, and the long-name entries (last piece first)."""
    body, _, ext = name.rpartition(".") if "." in name.strip(".") else (name, "", "")
    clean = lambda s: "".join(c if c in SFN_CHARS else "_" for c in s.upper().replace(" ", "").replace(".", ""))
    for n in range(1, 10):
        sfn = (clean(body)[:8 - len(str(n)) - 1] + "~%d" % n).ljust(8) + clean(ext)[:3].ljust(3)
        if sfn.encode("ascii") not in taken:
            break
    else:
        raise ValueError("no free short alias for %r" % name)
    sfn = sfn.encode("ascii")
    ck = 0
    for b in sfn:
        ck = (((ck & 1) << 7) + (ck >> 1) + b) & 0xFF
    u = name.encode("utf-16le")
    units = [struct.unpack_from("<H", u, i)[0] for i in range(0, len(u), 2)] + [0]
    units += [0xFFFF] * (-len(units) % 13)
    out = []
    n = len(units) // 13
    for k in range(n):
        seq = (k + 1) | (0x40 if k == n - 1 else 0)
        c = units[k * 13:(k + 1) * 13]
        e = bytearray(32)
        e[0] = seq
        for (o, i, m) in ((1, 0, 5), (14, 5, 6), (28, 11, 2)):
            struct.pack_into("<%dH" % m, e, o, *c[i:i + m])
        e[11] = 0x0F
        e[13] = ck
        out.append(bytes(e))
    return sfn, out[::-1]


def find_section(t, name):
    """cfgfile.cc cfgfile_section: (start, end) of the section [name] in the text t (its '[' and the byte after its last line), or None."""
    p, start = 0, None
    while p < len(t):
        e = t.find(b"\n", p)
        e = len(t) if e < 0 else e
        nxt = e + 1 if e < len(t) else e
        if t[p:p + 1] == b"[":
            if start is not None:
                return start, p
            head = t[p:e].rstrip(b"\r ")
            if 2 <= len(head) < 96 and head.endswith(b"]") and head[1:-1].decode("latin1").lower() == name.lower():
                start = p
        p = nxt
    return (start, len(t)) if start is not None else None


def put_section(text, name, items):
    """hostcfg_save: the text with the section [name] of these "item=value" lines, replaced where it stands or appended; ValueError where the host refuses."""
    for it in items:
        if "=" not in it or "\n" in it or "\r" in it:
            raise ValueError("%r is no ITEM=VALUE" % it)
    sec = ("[%s]\n" % name + "".join(it + "\n" for it in items) + "\n").encode("latin1")
    at = find_section(text, name)
    if at:
        a, b = at
        if len(text) - (b - a) + len(sec) >= HOSTCFG_MAX:
            raise ValueError("host.cfg would be full: the host does not save the section")
        return text[:a] + sec + text[b:]
    if len(text) + 1 + len(sec) >= HOSTCFG_MAX:
        raise ValueError("host.cfg would be full: the host does not save the section")
    if text and not text.endswith(b"\n"):
        text += b"\n"
    return text + sec


class Volume:
    """The /flash volume of a flash image held as a bytearray; writes go into that bytearray."""

    def __init__(self, raw, caps=C64U_CAPS):
        self.raw = raw
        self.base, self.sectors = mounted_region(raw, caps)
        self.formatted = False
        if not holds_volume(raw, (self.base, self.sectors)):
            if bytes(raw[self.base:self.base + SECTOR]) != b"\xFF" * SECTOR:
                raise ValueError("/flash at %#x is neither a FAT volume nor erased; nothing written" % self.base)
            region = bytearray(raw[self.base:self.base + self.sectors * SECTOR])
            date, time = fat_stamp()
            mkfs(region, self.sectors, (date << 16) | time)
            raw[self.base:self.base + len(region)] = region
            self.formatted = True
        self.f = self.fat()
        if self.f.type not in (12, 16):
            raise ValueError("FAT%d: only FAT12 and FAT16 are written here" % self.f.type)
        self.ncl = (self.f.tot - self.f.datastart) // self.f.spc
        self.csize = self.f.spc * self.f.bps

    def fat(self):
        return Fat(bytes(self.raw[self.base:self.base + self.sectors * SECTOR]))

    def _fat_at(self, i):
        return self.base + (self.f.rsv + i * self.f.fatsz) * self.f.bps

    def get(self, c):
        o = self._fat_at(0)
        if self.f.type == 12:
            v = struct.unpack_from("<H", self.raw, o + c + c // 2)[0]
            return v >> 4 if c & 1 else v & 0xFFF
        return struct.unpack_from("<H", self.raw, o + c * 2)[0]

    def set(self, c, v):
        for i in range(self.f.nfat):
            o = self._fat_at(i)
            if self.f.type == 12:
                p = o + c + c // 2
                w = struct.unpack_from("<H", self.raw, p)[0]
                struct.pack_into("<H", self.raw, p, (w & 0x000F) | (v << 4) if c & 1 else (w & 0xF000) | v)
            else:
                struct.pack_into("<H", self.raw, o + c * 2, v)

    def eoc(self):
        return 0xFFF if self.f.type == 12 else 0xFFFF

    def chain(self, c):
        out = []
        while 2 <= c <= self.ncl + 1 and len(out) <= self.ncl:
            out.append(c)
            c = self.get(c)
        return out

    def alloc(self, n):
        """n free clusters, linked in order, the last one the end of the chain (FatFs create_chain takes the first free ones of an empty volume too)."""
        free = [c for c in range(2, self.ncl + 2) if self.get(c) == 0][:n]
        if len(free) < n:
            raise ValueError("/flash is full")
        for a, b in zip(free, free[1:] + [None]):
            self.set(a, b if b else self.eoc())
        return free

    def clus(self, c):
        return self.base + (self.f.datastart + (c - 2) * self.f.spc) * self.f.bps

    def slots(self, cl):
        """The offsets of the 32-byte entries of the folder whose first cluster is cl (0: the root folder's fixed area)."""
        if cl == 0:
            o = self.base + (self.f.rsv + self.f.nfat * self.f.fatsz) * self.f.bps
            return [o + 32 * i for i in range(self.f.rootn)]
        return [self.clus(c) + 32 * i for c in self.chain(cl) for i in range(self.csize // 32)]

    def lookup(self, cl, name):
        """The offset of the short entry of `name` (its long or its short name, any case) in the folder cl, or None; the walk of fatread.Fat.entries."""
        lfn = []
        for o in self.slots(cl):
            e = self.raw[o:o + 32]
            if e[0] == 0:
                break
            if e[0] == 0xE5:
                lfn = []
                continue
            if e[11] == 0x0F:
                lfn.insert(0, bytes(e[1:11] + e[14:26] + e[28:32]).decode("utf-16le").split("\x00")[0].replace("￿", ""))
                continue
            if e[11] & 0x08:
                lfn = []
                continue
            sn = e[:8].decode("latin1").rstrip() + ("." + e[8:11].decode("latin1").rstrip() if e[8:11].strip() else "")
            if name.lower() in (sn.lower(), "".join(lfn).lower()):
                return o
            lfn = []
        return None

    def free_slot(self, cl):
        for o in self.slots(cl):
            if self.raw[o] in (0x00, 0xE5):
                return o
        if cl == 0:
            raise ValueError("the root folder of /flash is full")
        last = self.chain(cl)[-1]
        c = self.alloc(1)[0]
        self.set(last, c)
        self.raw[self.clus(c):self.clus(c) + self.csize] = bytes(self.csize)
        return self.clus(c)

    def entry(self, o, sfn, attr, nt, cl, size, stamp, created):
        e = bytearray(32)
        e[0:11] = sfn
        e[11] = attr
        e[12] = nt
        date, time = stamp
        if created:
            struct.pack_into("<HH", e, 14, time, date)
        struct.pack_into("<HHHHI", e, 20, 0, time, date, cl, size)
        self.raw[o:o + 32] = e

    def mkdir(self, parent, name, stamp):
        """ff.c f_mkdir: a zeroed cluster with "." and "..", its entry in the parent."""
        sfn, nt = short_name(name)
        c = self.alloc(1)[0]
        o = self.clus(c)
        self.raw[o:o + self.csize] = bytes(self.csize)
        date, time = stamp
        for i, (dots, cl) in enumerate(((b".          ", c), (b"..         ", parent))):
            d = bytearray(32)
            d[0:11] = dots
            d[11] = AM_DIR
            struct.pack_into("<HHH", d, 22, time, date, cl)
            self.raw[o + 32 * i:o + 32 * (i + 1)] = d
        self.entry(self.free_slot(parent), sfn, AM_DIR, nt, c, 0, stamp, False)
        return c

    def put(self, path, data, stamp):
        parts = [p for p in path.split("/") if p]
        if not parts:
            raise ValueError("no file name in %r" % path)
        cl = 0
        for d in parts[:-1]:
            o = self.lookup(cl, d)
            if o is None:
                cl = self.mkdir(cl, d, stamp)
            elif not self.raw[o + 11] & AM_DIR:
                raise ValueError("/flash/%s is a file, not a folder" % d)
            else:
                cl = struct.unpack_from("<H", self.raw, o + 26)[0]
        o = self.lookup(cl, parts[-1])
        if o is not None:
            if self.raw[o + 11] & AM_DIR:
                raise ValueError("/flash/%s is a folder" % path)
            for c in self.chain(struct.unpack_from("<H", self.raw, o + 26)[0]):
                self.set(c, 0)
            sfn, nt = bytes(self.raw[o:o + 11]), self.raw[o + 12]     # the name stays as it is (a long name in front of it too)
        else:
            try:
                sfn, nt = short_name(parts[-1])
                lfn = []
            except ValueError:
                taken = {bytes(self.raw[s:s + 11]) for s in self.slots(cl) if self.raw[s] not in (0x00, 0xE5)}
                sfn, lfn = lfn_alias(parts[-1], taken)
                nt = 0
        chain = self.alloc(-(-len(data) // self.csize)) if data else []
        for i, c in enumerate(chain):
            piece = data[i * self.csize:(i + 1) * self.csize]
            self.raw[self.clus(c):self.clus(c) + self.csize] = piece + bytes(self.csize - len(piece))
        if o is None:
            if lfn:
                # the long-name entries and the short one are consecutive: they go to the erased end of the folder (never into a deleted gap)
                sl = self.slots(cl)
                first = next((i for i, s in enumerate(sl) if self.raw[s] == 0x00), None)
                if first is None or first + len(lfn) >= len(sl):
                    raise ValueError("no room in the folder for a long name")
                for i, e in enumerate(lfn):
                    self.raw[sl[first + i]:sl[first + i] + 32] = e
                o = sl[first + len(lfn)]
            else:
                o = self.free_slot(cl)
        self.entry(o, sfn, AM_ARC, nt, chain[0] if chain else 0, len(data), stamp, True)

    def read(self, path):
        f = self.fat()
        e = f.find(path)
        return f.read(e) if e and not e["dir"] else None


def main(argv):
    args = list(argv)
    caps = C64U_CAPS
    if "--caps" in args:
        i = args.index("--caps")
        caps = int(args[i + 1], 16)
        del args[i:i + 2]
    if len(args) == 4 and args[0] == "put":
        flash, path = args[1], args[2]
        data, section = open(args[3], "rb").read(), None
    elif len(args) >= 5 and args[0] == "section":
        flash, path, section, items = args[1], args[2], args[3], args[4:]
    else:
        raise SystemExit(__doc__)
    raw = bytearray(open(flash, "rb").read())
    if len(raw) != FLASH_SIZE:
        raise SystemExit("%s: %d bytes, not a 16 MiB flash image" % (flash, len(raw)))
    try:
        v = Volume(raw, caps)
        if section is not None:
            data = put_section(v.read(path) or b"", section, items)
        v.put(path, data, fat_stamp())
    except ValueError as e:
        raise SystemExit("%s: %s" % (flash, e))
    if v.read(path) != data:
        raise SystemExit("%s: /flash/%s reads back other bytes; the image is not written" % (flash, path))
    with open(flash, "r+b") as f:
        f.write(raw)
    print("%s: /flash/%s at %#x, %d bytes%s" % (flash, path.strip("/"), v.base, len(data), " (the erased volume formatted first)" if v.formatted else ""))


if __name__ == "__main__":
    main(sys.argv[1:])
