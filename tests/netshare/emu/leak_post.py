#!/usr/bin/env python3
"""leak_post.py RUNDIR SECRET: the secret in the files a run left (console log, flash image, the USB stick folder), plain, hex (both cases), base64, UTF-16."""
import sys, os, base64
R, S = sys.argv[1], sys.argv[2].encode()
forms = {"plain": S, "hex": S.hex().encode(), "HEX": S.hex().upper().encode(), "base64": base64.b64encode(S), "utf16le": S.decode().encode("utf-16-le")}
files = [os.path.join(R, "emu.log"), os.path.join(R, "flash.bin")]
for d, _, fs in os.walk(os.path.join(R, "stick")):
    files += [os.path.join(d, f) for f in fs]
for f in files:
    b = open(f, "rb").read()
    print("%-60s %9d bytes  %s" % (f.split("/out/")[-1], len(b), ", ".join("%s:%d" % (k, b.count(v)) for k, v in forms.items())))
