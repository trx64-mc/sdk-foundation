#!/usr/bin/env python3
"""A blank, formatted 35 track D64 (174,848 bytes) for the media walks of T354 (tools/sdk_measure.py emu --put): made up here, nothing of a real disk. usage: mkd64.py OUT.d64 [NAME]"""
import sys

SPT = [21] * 17 + [19] * 7 + [18] * 6 + [17] * 5          # sectors per track, tracks 1..35


def make(name="WALKDISK"):
    img = bytearray(sum(SPT) * 256)

    def off(t, s):
        return (sum(SPT[:t - 1]) + s) * 256

    bam = off(18, 0)
    img[bam:bam + 4] = bytes([18, 1, 0x41, 0])
    for t in range(1, 36):
        n = SPT[t - 1]
        bits = (1 << n) - 1
        if t == 18:
            bits &= ~0b11                                   # 18/0 (the BAM) and 18/1 (the first directory sector) are used
        free = bin(bits).count("1")
        img[bam + 4 * t:bam + 4 * t + 4] = bytes([free, bits & 255, (bits >> 8) & 255, (bits >> 16) & 255])
    nm = name.upper().encode("ascii")[:16].ljust(16, b"\xa0")
    img[bam + 0x90:bam + 0xA0] = nm
    img[bam + 0xA0:bam + 0xAB] = b"\xa0\xa0" + b"WD" + b"\xa0" + b"2A" + b"\xa0\xa0\xa0\xa0"
    img[off(18, 1):off(18, 1) + 2] = bytes([0, 0xFF])        # an empty directory: no next sector
    return bytes(img)


if __name__ == "__main__":
    open(sys.argv[1], "wb").write(make(*sys.argv[2:3]))
