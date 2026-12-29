#!/usr/bin/env python3
"""T355: the packed host application. The packer, the unpacker and the checks of the image the boot ROM starts at 0x220000.

The image keeps today's format {dest, length, run}, little endian, then `length` data bytes (the boot ROM, the guard, the recovery, the installers and every
host in the field read nothing else). What lies there is the unpacking stub (host/hoststub/hoststub.c, built position independent) and behind it the application
as one LZ4 block:

    flash 0x220000   record {dest = HOST_PACK_BASE, length, run = HOST_PACK_BASE}
    data  +0         stub: j _start, the descriptor (below), the code, its text "TRX64 ..." (the word the installers search an application for, ourfw.h)
          +in_off    the LZ4 block of the application, in_len bytes
    the stub copies nothing: the boot ROM put the whole image at HOST_PACK_BASE; the stub unpacks it to out_addr (0x30000), checks the Fletcher pair (sum of the words, sum of the sums) of the words
    (the stamp fields apart), cleans the instruction cache and jumps to the unpacked application's own run address.

Descriptor, 4-byte words at data offset 4 (HPK_*): magic, algorithm, out_addr, out_len, run, in_off, in_len, sum, sum2, nskip, then HPK_SKIPS pairs {byte offset in the
unpacked image, byte length}.

Stamps: the version fields TRXVSTAMP / TRXHSTAMP / TRXBSTAMP (tools/stamp_version.py) are changed after the build, in every place the image is handled. The packer keeps
each field (marker and 54 bytes) in a literal run and lets no match copy from it or into it, so the unchanged byte patch of stamp_version.py works on the packed
image and the unpacked application shows the new text; the check pair leaves the words of the fields out, so the stamp does not break them. The stamp therefore
needs no repacking, and the packing is one step: ci/lib.sh link_host_app, right after the link, before anything stamps.

Reproducible: the encoder is deterministic (no hash seeds, no time, no dictionary order), the same application and stub give the same bytes on every machine.

  tools/hostpack.py pack  APP.app STUB.bin -o PACKED.app   [--base 0x800000]
  tools/hostpack.py unpack PACKED.app -o APP.app
  tools/hostpack.py info  PACKED.app                        the descriptor, the sizes, the margins; exit 1 when the image is not a packed host application
  tools/hostpack.py check PACKED.app                        the whole of it: unpack, the check words, the slot, the RAM (what the stub does)
  tools/hostpack.py selftest
"""
import struct
import sys

HOST_PACK_BASE = 0x00800000          # where the boot ROM puts the image: above the application's .bss (0x4B6708 in 0.3.7), below the heap's end and the stack, away from 0x1800000 (the recovery program) and 0x3000000 (staging)
STUB_STACK = 0x400                   # the stub's stack lies below HOST_PACK_BASE
OVERSHOOT = 16                       # the decoder's blind copies write up to this many bytes past the end of the output
APP_BASE = 0x00030000                # the application's link address (host-app/target/u64ii/riscv/coreapp/linker.x)
APP_RAM_END = 0x00E90000             # the end of the application's region (linker.x memory), the heap and the stack top
SLOT = 0x1E0000                      # tools/check_app_size.py
HEADER = 12
MAGIC = 0x314B5048                   # "HPK1"
ALGO_LZ4 = 1
HPK_DESC_OFF = 4
HPK_WORDS = 10
HPK_SKIPS = 8
HPK_DESC_LEN = (HPK_WORDS + 2 * HPK_SKIPS) * 4
MARKERS = (b"TRXVSTAMP:", b"TRXHSTAMP:", b"TRXBSTAMP:")
FIELD = 54                           # tools/stamp_version.py
OUR_WORD = b"TRX64"                  # ourfw.h: an application of ours names this


class PackError(Exception):
    pass


# ---- LZ4 block format ------------------------------------------------------------------------------------------------------------------------------------

def lz4_decode(src, out_len=None, limit=None):
    """Decode one LZ4 block (the standard format). Returns the bytes; raises PackError on any damage, as the stub would."""
    ip, iend = 0, len(src)
    out = bytearray()
    while True:
        if ip >= iend:
            raise PackError("the block ends inside a token")
        tok = src[ip]
        ip += 1
        lit = tok >> 4
        if lit == 15:
            while True:
                if ip >= iend:
                    raise PackError("the block ends inside a literal length")
                s = src[ip]
                ip += 1
                lit += s
                if s != 255:
                    break
        if lit > iend - ip:
            raise PackError("a literal run reaches past the block")
        out += src[ip:ip + lit]
        ip += lit
        if limit is not None and len(out) > limit:
            raise PackError("the output grows past its size")
        if ip == iend:
            break
        if iend - ip < 2:
            raise PackError("the block ends inside an offset")
        off = src[ip] | (src[ip + 1] << 8)
        ip += 2
        if off == 0 or off > len(out):
            raise PackError("a match reaches before the start of the output")
        ml = tok & 15
        if ml == 15:
            while True:
                if ip >= iend:
                    raise PackError("the block ends inside a match length")
                s = src[ip]
                ip += 1
                ml += s
                if s != 255:
                    break
        ml += 4
        if limit is not None and len(out) + ml > limit:
            raise PackError("the output grows past its size")
        if off >= ml:
            out += out[len(out) - off:len(out) - off + ml]
        else:
            for _ in range(ml):
                out.append(out[len(out) - off])
    if out_len is not None and len(out) != out_len:
        raise PackError("the block unpacks to %d bytes, the descriptor says %d" % (len(out), out_len))
    return bytes(out)


def _put_len(out, n):
    while n >= 255:
        out.append(255)
        n -= 255
    out.append(n)


def _emit(out, data, lit_from, lit_to, mlen, off):
    """One sequence: the literals data[lit_from:lit_to], then a match of mlen >= 4 at distance off (mlen 0: the last sequence, literals only)."""
    ll = lit_to - lit_from
    if mlen:
        tok = (min(ll, 15) << 4) | min(mlen - 4, 15)
    else:
        tok = min(ll, 15) << 4
    out.append(tok)
    if ll >= 15:
        _put_len(out, ll - 15)
    out += data[lit_from:lit_to]
    if mlen:
        out.append(off & 255)
        out.append(off >> 8)
        if mlen - 4 >= 15:
            _put_len(out, mlen - 4 - 15)


def _forbidden(data, markers):
    """The ranges [lo, hi) that stay literal and are copied from by no match: every marker with its field."""
    r = []
    for m in markers:
        i = 0
        while True:
            i = data.find(m, i)
            if i < 0:
                break
            r.append((i, min(len(data), i + len(m) + FIELD)))
            i += len(m)
    r.sort()
    return r


def lz4_encode(data, forbidden=(), depth=48, nice=96):
    """A greedy-lazy LZ4 encoder with hash chains. Deterministic. The ranges of `forbidden` ((lo, hi) pairs) are kept in literal runs: no match covers
    a byte of them and none copies from them. The last 5 bytes are literals and the last match starts at least 12 bytes before the end (what the
    reference decoder requires)."""
    n = len(data)
    out = bytearray()
    if n < 13:
        _emit(out, data, 0, n, 0, 0)
        return bytes(out)
    forb = sorted(forbidden)
    # next forbidden start at or after each position is looked up by bisect
    from bisect import bisect_right
    fstarts = [lo for lo, hi in forb]

    def in_forb(p):
        k = bisect_right(fstarts, p) - 1
        return k >= 0 and p < forb[k][1]

    def next_forb(p):
        """The start of the first forbidden range that begins after p (n when none): a match from p may not reach it."""
        k = bisect_right(fstarts, p)
        return fstarts[k] if k < len(fstarts) else n

    def max_len(p, ref):
        """The longest match of p against ref that keeps both its output range and its source range out of the forbidden ranges."""
        m = n - 5 - p
        m = min(m, next_forb(p) - p)
        s = next_forb(ref) - ref
        if s < m:
            m = s
        return m

    mfend = n - 12                       # a match may start only before this
    last_lit = n - 5
    head = {}
    prev = [-1] * n
    anchor = 0
    i = 0

    def key(p):
        return data[p:p + 4]

    def insert(p):
        if p + 4 <= n and not in_forb(p):       # a place inside a forbidden range is no source: next_forb() names the next range, not the one p lies in
            k = key(p)
            prev[p] = head.get(k, -1)
            head[k] = p

    def common(a, b, limit):
        """Length of the common run of data[a:], data[b:] (a < b), at most limit."""
        if limit <= 0:
            return 0
        step = 32
        done = 0
        while done < limit:
            c = min(step, limit - done)
            if data[a + done:a + done + c] == data[b + done:b + done + c]:
                done += c
                step = min(step * 2, 4096)
            else:
                lo = 0
                x, y = a + done, b + done
                while lo < c and data[x + lo] == data[y + lo]:
                    lo += 1
                return done + lo
        return done

    def best(p):
        """(length, offset) of the best match at p, (0, 0) when none."""
        if p >= mfend or in_forb(p):
            return 0, 0
        cand = head.get(key(p), -1)
        bl, bo = 0, 0
        d = depth
        while cand >= 0 and d > 0 and p - cand <= 65535:
            if bl == 0 or (p + bl < n and data[cand + bl] == data[p + bl]):
                lim = max_len(p, cand)
                if lim >= 4 and lim > bl:
                    l = common(cand, p, lim)
                    if l > bl:
                        bl, bo = l, p - cand
                        if bl >= nice:
                            break
            cand = prev[cand]
            d -= 1
        return (bl, bo) if bl >= 4 else (0, 0)

    while i < mfend:
        ml, off = best(i)
        if ml == 0:
            insert(i)
            i += 1
            continue
        # one step of lazy matching: a clearly better match one byte on is taken instead
        insert(i)
        if ml < 32 and i + 1 < mfend:
            ml2, off2 = best(i + 1)
            if ml2 > ml + 1:
                i += 1
                continue
        _emit(out, data, anchor, i, ml, off)
        for p in range(i + 1, i + ml):
            insert(p)
        i += ml
        anchor = i
    _emit(out, data, anchor, n, 0, 0)
    return bytes(out)


def fields_apart(blk, data, forb):
    """The stamp fields can be patched in the packed block and change nothing else: every field gets other bytes there, and what unpacks differs in the fields only."""
    b, want, pos = bytearray(blk), bytearray(data), 0
    for lo, hi in forb:                                 # the fields lie in the block in the order of the application, each one literal
        mark, new = data[lo:hi - FIELD], bytes(0x80 | (i & 0x7F) for i in range(FIELD))
        at = b.find(mark, pos)
        if at < 0 or hi - lo != len(mark) + FIELD:
            return False
        b[at + len(mark):at + len(mark) + FIELD] = new
        want[hi - FIELD:hi] = new
        pos = at + len(mark) + FIELD
    try:
        return lz4_decode(bytes(b), len(data)) == bytes(want)
    except PackError:
        return False


# ---- the check words (the stub's: a Fletcher style pair over the little endian words, mod 2**32: s1 += w, s2 += s1) ---------------------------------------

def skip_words(skips):
    """The word indexes the check leaves out: every word a stamp field touches."""
    s = set()
    for off, ln in skips:
        for w in range(off // 4, (off + ln + 3) // 4):
            s.add(w)
    return s


def check_words(data, skips=()):
    """(s1, s2) of the 32-bit little endian words of data (zero padded to 4), without the words of the skip ranges: s1 the sum of the words, s2 the sum of the
    running s1, so a swapped pair of words shows too."""
    pad = data + b"\0" * (-len(data) % 4)
    words = struct.unpack("<%dI" % (len(pad) // 4), pad)
    sk = skip_words(skips)
    s1, s2 = 0, 0
    for i, w in enumerate(words):
        if i in sk:
            continue
        s1 = (s1 + w) & 0xFFFFFFFF
        s2 = (s2 + s1) & 0xFFFFFFFF
    return s1, s2


# ---- the image --------------------------------------------------------------------------------------------------------------------------------------------

def stamp_ranges(app):
    """The (offset, length) of every stamp field of the application, marker included; HPK_SKIPS at most."""
    r = [(lo, hi - lo) for lo, hi in _forbidden(app, MARKERS)]
    if len(r) > HPK_SKIPS:
        raise PackError("%d stamp fields, the descriptor takes %d" % (len(r), HPK_SKIPS))
    return r


def parse_record(img):
    if len(img) < HEADER:
        raise PackError("shorter than the record")
    dest, length, run = struct.unpack_from("<III", img, 0)
    if len(img) != HEADER + length:
        raise PackError("the record says %d bytes of data, the file holds %d" % (length, len(img) - HEADER))
    return dest, length, run


def parse_desc(img):
    """The descriptor of a packed image as a dict, None when the image is not a packed host application."""
    try:
        dest, length, run = parse_record(img)
    except PackError:
        return None
    if length < HPK_DESC_OFF + HPK_DESC_LEN:
        return None
    w = struct.unpack_from("<%dI" % (HPK_WORDS + 2 * HPK_SKIPS), img, HEADER + HPK_DESC_OFF)
    if w[0] != MAGIC:
        return None
    ns = w[9]
    if ns > HPK_SKIPS:
        raise PackError("the descriptor names %d stamp fields" % ns)
    return {"dest": dest, "length": length, "run_rec": run, "algo": w[1], "out_addr": w[2], "out_len": w[3], "run": w[4], "in_off": w[5], "in_len": w[6],
            "sum": w[7], "sum2": w[8], "skips": [(w[HPK_WORDS + 2 * k], w[HPK_WORDS + 2 * k + 1]) for k in range(ns)]}


def is_packed(img):
    try:
        return parse_desc(img) is not None
    except PackError:
        return False


def pack(app, stub, base=HOST_PACK_BASE, codec=None):
    """app: an application image {dest, length, run} + data (hex2bin's); stub: the stub's binary (descriptor zeroed). Returns the packed image."""
    adest, alen, arun = parse_record(app)
    data = app[HEADER:]
    data += b"\0" * (-len(data) % 4)            # the unpacked image is whole words: the stub checks words, the boot ROM copies words
    alen = len(data)
    if len(stub) < 4 + HPK_DESC_LEN or len(stub) % 4:
        raise PackError("the stub is %d bytes: not a stub of this layout" % len(stub))
    if OUR_WORD not in stub:
        raise PackError("the stub does not name %s: an installer would not take the application for ours (ourfw.h)" % OUR_WORD.decode())
    if stub[HPK_DESC_OFF:HPK_DESC_OFF + HPK_DESC_LEN] != b"\0" * HPK_DESC_LEN:
        raise PackError("the stub's descriptor is not empty")
    skips = stamp_ranges(data)
    forb = [(o, o + l) for o, l in skips]
    algo, enc, dec = codec or (ALGO_LZ4, lz4_encode, lz4_decode)      # another codec only in the measuring program (tools/packbench.py); the pipeline packs LZ4
    blk = enc(data, forb)
    if dec(blk, len(data)) != data:
        raise PackError("the packed block does not unpack to the application (encoder bug)")
    if algo == ALGO_LZ4 and not fields_apart(blk, data, forb):
        raise PackError("a version stamp in the packed image would change more than its field (encoder bug)")
    in_off = len(stub)
    pad = -len(blk) % 4
    s, x = check_words(data, skips)
    desc = struct.pack("<%dI" % HPK_WORDS, MAGIC, algo, adest, alen, arun, in_off, len(blk), s, x, len(skips))
    for k in range(HPK_SKIPS):
        desc += struct.pack("<II", *(skips[k] if k < len(skips) else (0, 0)))
    body = stub[:HPK_DESC_OFF] + desc + stub[HPK_DESC_OFF + HPK_DESC_LEN:] + blk + b"\0" * pad
    img = struct.pack("<III", base, len(body), base) + body
    if algo == ALGO_LZ4:
        check_image(img)
    return img


def unpack(img):
    """The application image {dest, length, run} + data. Raises PackError when the image is damaged or is not a packed application."""
    d = parse_desc(img)
    if d is None:
        raise PackError("not a packed host application")
    if d["algo"] != ALGO_LZ4:
        raise PackError("algorithm %d" % d["algo"])
    body = img[HEADER:]
    if d["in_off"] + d["in_len"] > len(body) or d["in_off"] % 4 or d["in_off"] < HPK_DESC_OFF + HPK_DESC_LEN:
        raise PackError("the packed block lies outside the image")
    data = lz4_decode(body[d["in_off"]:d["in_off"] + d["in_len"]], d["out_len"], d["out_len"])
    if check_words(data, d["skips"]) != (d["sum"], d["sum2"]):
        raise PackError("the check words of the unpacked application differ")
    return struct.pack("<III", d["out_addr"], d["out_len"], d["run"]) + data


def check_image(img, slot=SLOT):
    """What the stub and the boot ROM need, from the image alone: the numbers that must hold before anything is flashed. Returns the descriptor."""
    d = parse_desc(img)
    if d is None:
        raise PackError("not a packed host application")
    dest, length = d["dest"], d["length"]
    if length > slot - HEADER:
        raise PackError("the packed image is %d bytes, the slot takes %d" % (length, slot - HEADER))
    if dest != d["run_rec"]:
        raise PackError("the record starts at 0x%X, not at the stub (0x%X)" % (d["run_rec"], dest))
    if dest & 3 or dest < 0x10000:
        raise PackError("the load address 0x%X is not one the boot ROM takes" % dest)
    end = d["out_addr"] + d["out_len"]
    if d["out_addr"] < APP_BASE or end + OVERSHOOT > dest - STUB_STACK:
        raise PackError("the unpacked application 0x%X..0x%X does not fit below the stub (0x%X with %d bytes of stack)" % (d["out_addr"], end, dest, STUB_STACK))
    if end > APP_RAM_END:
        raise PackError("the unpacked application ends at 0x%X, past the RAM of the application (0x%X)" % (end, APP_RAM_END))
    if not d["out_addr"] <= d["run"] < end:
        raise PackError("the application's start address 0x%X lies outside it" % d["run"])
    if dest + length > APP_RAM_END:
        raise PackError("the packed image ends at 0x%X, past the RAM of the application (0x%X)" % (dest + length, APP_RAM_END))
    unpack(img)
    return d


def info(img):
    d = parse_desc(img)
    if d is None:
        return None
    return d


def test_stub(extra=64):
    """A stand-in for the stub, for the tests of the tools that handle the image (never run: a jump to itself after the empty descriptor, and the word ourfw.h looks for)."""
    code = struct.pack("<I", 0x0000006F)                           # j .
    body = code + b"\0" * HPK_DESC_LEN + b"\x6f\x00\x00\x00" + b"TRX64 stub stand-in\0"
    body += b"\0" * (-len(body) % 4) + b"\0" * extra
    return body


def selftest():
    import random
    rnd = random.Random(355)
    base = bytes(rnd.getrandbits(8) for _ in range(300)) * 40 + b"TRXVSTAMP:" + b"0.3.7+abcd".ljust(FIELD, b"\0") + bytes(range(256)) * 20 + b"TRXHSTAMP:" + b"h".ljust(FIELD, b"\0") + b"x" * 5000 + bytes(rnd.getrandbits(8) for _ in range(4000))
    forb = _forbidden(base, MARKERS)
    blk = lz4_encode(base, forb)
    assert lz4_decode(blk, len(base)) == base
    for lo, hi in forb:
        assert blk.find(base[lo:hi]) >= 0, "a stamp field is not literal"
    assert fields_apart(blk, base, forb), "a stamp changes something else"
    # the version's commit stands in the application a second time (the build's own commit id, run 52077834944): it is no copy of the field
    twice = bytes(rnd.getrandbits(8) for _ in range(900)) + b"TRXHSTAMP:" + b"0.4.0-dev+f4935c00".ljust(FIELD, b"\0") + bytes(rnd.getrandbits(8) for _ in range(900)) + b"f4935c0\0" + bytes(900)
    blk = lz4_encode(twice, _forbidden(twice, MARKERS))
    assert lz4_decode(blk, len(twice)) == twice and fields_apart(blk, twice, _forbidden(twice, MARKERS)), "a part of a stamp field was copied from"
    for n in (0, 1, 5, 12, 13, 14, 30, 255, 256, 1000):
        for data in (b"a" * n, bytes(rnd.getrandbits(8) for _ in range(n)), (b"abcdefgh" * 400)[:n]):
            assert lz4_decode(lz4_encode(data), len(data)) == data, n
    print("hostpack selftest ok: %d bytes -> %d" % (len(base), len(blk)))


def main(a):
    if not a:
        sys.exit(__doc__)
    cmd = a[0]
    try:
        if cmd == "selftest":
            return selftest()
        if cmd == "pack":
            base = HOST_PACK_BASE
            if "--base" in a:
                k = a.index("--base")
                base = int(a[k + 1], 0)
                a = a[:k] + a[k + 2:]
            k = a.index("-o")
            out = a[k + 1]
            app, stub = (open(p, "rb").read() for p in a[1:3])
            img = pack(app, stub, base)
            open(out, "wb").write(img)
            d = parse_desc(img)
            print("hostpack: %s: %d bytes of application -> %d bytes of image (%d stub, %d packed, %.1f %%), base 0x%X" % (
                out, d["out_len"], len(img), d["in_off"], d["in_len"], 100.0 * len(img) / (d["out_len"] + HEADER), d["dest"]))
            return
        if cmd == "unpack":
            k = a.index("-o")
            open(a[k + 1], "wb").write(unpack(open(a[1], "rb").read()))
            return
        if cmd == "info":
            d = info(open(a[1], "rb").read())
            if d is None:
                print("%s: not a packed host application" % a[1])
                sys.exit(1)
            print("%s: image 0x%X + %d bytes; unpacks to 0x%X + %d bytes, run 0x%X; stub %d bytes, packed %d; %d stamp field(s)" % (
                a[1], d["dest"], d["length"], d["out_addr"], d["out_len"], d["run"], d["in_off"], d["in_len"], len(d["skips"])))
            return
        if cmd == "check":
            img = open(a[1], "rb").read()
            d = check_image(img)
            print("%s: ok: %d bytes in the slot of %d (%d left), unpacks to 0x%X..0x%X (RAM up to 0x%X, %d left below the stub)" % (
                a[1], len(img), SLOT, SLOT - len(img), d["out_addr"], d["out_addr"] + d["out_len"], APP_RAM_END, d["dest"] - STUB_STACK - d["out_addr"] - d["out_len"]))
            return
    except (PackError, OSError, ValueError, IndexError) as e:
        sys.exit("hostpack: %s" % e)
    sys.exit(__doc__)


if __name__ == "__main__":
    main(sys.argv[1:])
