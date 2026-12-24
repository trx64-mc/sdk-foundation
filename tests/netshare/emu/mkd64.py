#!/usr/bin/env python3
"""mkd64.py OUT: an empty, formatted 35-track D64 (BAM and directory, DOS version A)."""
import sys
SPT = [21]*17 + [19]*7 + [18]*6 + [17]*5
d = bytearray(174848)
def off(t, s): return (sum(SPT[:t-1]) + s) * 256
b = off(18, 0)
d[b:b+2] = bytes([18, 1]); d[b+2] = 0x41
for t in range(1, 36):
    n = SPT[t-1]; free = n
    bits = (1 << n) - 1
    if t == 18: bits &= ~0x3; free = n - 2
    d[b+4*t:b+4*t+4] = bytes([free, bits & 255, (bits >> 8) & 255, (bits >> 16) & 255])
name = b"T352 TEST".ljust(16, b"\xa0"); d[b+0x90:b+0xa0] = name
d[b+0xa0:b+0xa2] = b"\xa0\xa0"; d[b+0xa2:b+0xa4] = b"T3"; d[b+0xa4] = 0xa0; d[b+0xa5:b+0xa7] = b"2A"; d[b+0xa7:b+0xab] = b"\xa0"*4
d[off(18, 1):off(18, 1)+2] = bytes([0, 255])
open(sys.argv[1], "wb").write(d)
