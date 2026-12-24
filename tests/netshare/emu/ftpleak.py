#!/usr/bin/env python3
"""ftpleak.py SECRET: FTP into the emulated board: list every folder (two levels) and try to read, size, rename and delete the private files by several spellings; look for SECRET in what comes back."""
import socket, sys, base64
S = sys.argv[1].encode(); forms = [S, S.hex().encode(), S.hex().upper().encode(), base64.b64encode(S)]
s = socket.create_connection(("127.0.0.1", 2121), timeout=60); f = s.makefile("rwb", buffering=0)
def rd():
    o = []
    while True:
        l = f.readline().decode("latin1").rstrip(); o.append(l)
        if len(l) >= 4 and l[:3].isdigit() and l[3] == " ": return o
def cmd(c):
    f.write((c + "\r\n").encode()); return rd()
rd(); cmd("USER anonymous"); cmd("PASS a@b"); cmd("TYPE I")
def data(line):
    ls = socket.socket(); ls.bind(("0.0.0.0", 0)); ls.listen(1); ls.settimeout(30); p = ls.getsockname()[1]
    cmd("PORT 10,0,2,2,%d,%d" % (p >> 8, p & 255))
    r = cmd(line)
    if not r[-1].startswith(("150", "125")): return None, r
    d, _ = ls.accept(); b = b""
    while True:
        x = d.recv(65536)
        if not x: break
        b += x
    d.close(); r2 = rd(); return b, r + r2
bad = False
def chk(what, blob):
    global bad
    hit = any(x in blob for x in forms)
    bad |= hit
    print("%-58s %s" % (what, "LEAK" if hit else "no password"))
for d in ["/", "/Flash", "/Flash/trx", "/SD", "/USB0", "/nfsd", "/smbd", "/smbpw", "/Temp"]:
    b, r = data("LIST " + d)
    print("LIST %-12s -> %s, %s" % (d, "%d bytes" % len(b) if b is not None else "no data", r[-1][:70]))
    if b is not None:
        chk("LIST " + d, b)
        names = [l.split()[-1] for l in b.decode("latin1").splitlines() if l.strip()]
        print("   names:", " ".join(names)[:300])
for n in ["/Flash/trx/netdrives.pw", "/flash/trx/NETDRIVES.PW", "/Flash/trx/../trx/netdrives.pw", "//Flash//trx//netdrives.pw", "/Flash/trx/netdrives.pw/", "/Flash/./trx/netdrives.pw"]:
    r1 = cmd("SIZE " + n); b, r = data("RETR " + n)
    print("RETR %-40s -> %s | SIZE %s" % (n, r[-1][:60], r1[-1][:50]))
    chk("RETR " + n, (b or b"") + "".join(r + r1).encode())
    print("   RNFR ->", cmd("RNFR " + n)[-1][:60], "| RNTO ->", cmd("RNTO /Flash/trx/pwcopy.txt")[-1][:60], "| DELE ->", cmd("DELE " + n)[-1][:60])
    b2, r2 = data("LIST /Flash/trx"); names = (b2 or b"").decode("latin1")
    print("   after: pwcopy.txt listed:", "pwcopy" in names, "| netdrives.pw listed:", "netdrives.pw" in names)
b, r = data("RETR /Flash/trx/netdrives.cfg"); print("RETR netdrives.cfg:", r[-1][:50]); chk("RETR netdrives.cfg", b or b"")
print((b or b"").decode("latin1")[:700])
cmd("QUIT"); print("LEAK FOUND" if bad else "ALL CLEAN")
