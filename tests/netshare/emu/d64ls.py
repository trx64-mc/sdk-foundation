#!/usr/bin/env python3
"""d64ls.py FILE: list the directory of a D64 and print the first data bytes of every file (proves what the board wrote into an image on a share)."""
import sys
SPT = [21]*17 + [19]*7 + [18]*6 + [17]*5
d = open(sys.argv[1], "rb").read()
def off(t, s): return (sum(SPT[:t-1]) + s) * 256
t, s = 18, 1
seen = 0
while t and seen < 20:
    b = off(t, s); seen += 1
    for i in range(8):
        e = d[b + 2 + i*32: b + 2 + i*32 + 30]
        if e[0] & 0x07 and e[0] != 0:
            name = bytes(e[3:19]).rstrip(b"\xa0").decode("latin1")
            ft, fs = e[1], e[2]
            data = d[off(ft, fs)+2: off(ft, fs)+2+16]
            print("%-16s type %d start %d/%d blocks %d first bytes %s" % (name, e[0] & 7, ft, fs, e[28] + 256*e[29], data.hex()))
    t, s = d[b], d[b+1]
print("size", len(d), "dir sectors", seen)
