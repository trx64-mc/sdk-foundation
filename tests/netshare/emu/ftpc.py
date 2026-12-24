#!/usr/bin/env python3
"""ftpc.py CMD ARG...: a small FTP client for the emulated board (control 127.0.0.1:2121, data connections in active mode towards 10.0.2.2, the guest's host).
  cmds: ls DIR | mkd DIR | rmd DIR | rm FILE | mv FROM TO | put LOCAL REMOTE | get REMOTE LOCAL | size FILE | raw 'CMD' ...  Prints every reply line."""
import socket, sys, time, os
def conn():
    s = socket.create_connection(("127.0.0.1", 2121), timeout=60)
    f = s.makefile("rwb", buffering=0)
    def rd():
        out = []
        while True:
            l = f.readline().decode("latin1").rstrip()
            out.append(l)
            if len(l) >= 4 and l[:3].isdigit() and l[3] == " ":
                return out
    def cmd(c, quiet=False):
        f.write((c + "\r\n").encode("latin1")); r = rd()
        if not quiet: print(">", c if not c.startswith("PASS") else "PASS ***", "=>", " | ".join(r))
        return r
    print("<", " | ".join(rd()))
    cmd("USER anonymous"); cmd("PASS anon@x"); cmd("TYPE I")
    return s, f, cmd
def data(cmd, line, fn_out=None, payload=None):
    ls = socket.socket(); ls.bind(("0.0.0.0", 0)); ls.listen(1); ls.settimeout(60)
    p = ls.getsockname()[1]
    cmd("PORT 10,0,2,2,%d,%d" % (p >> 8, p & 255))
    r = cmd(line)
    if not r[-1].startswith(("150", "125")):
        return None
    d, _ = ls.accept(); buf = b""
    if payload is not None:
        d.sendall(payload); d.close()
    else:
        while True:
            x = d.recv(65536)
            if not x: break
            buf += x
        d.close()
    print("  data done:", cmd.__name__ if False else "", len(buf) if payload is None else len(payload), "bytes")
    return buf
a = sys.argv[1:]
s, f, cmd = conn()
c = a[0]
if c == "ls":
    b = data(cmd, "LIST " + a[1]); print((b or b"").decode("latin1")[:2000]); print(cmd("226 ok?", True) if False else "")
elif c == "mkd": cmd("MKD " + a[1])
elif c == "rmd": cmd("RMD " + a[1])
elif c == "rm": cmd("DELE " + a[1])
elif c == "mv": cmd("RNFR " + a[1]); cmd("RNTO " + a[2])
elif c == "size": cmd("SIZE " + a[1])
elif c == "put":
    data(cmd, "STOR " + a[2], payload=open(a[1], "rb").read())
    f.readline  # the 226 follows
    time.sleep(1)
    try:
        s.settimeout(30); print("  final:", f.readline().decode().rstrip())
    except Exception as e: print("  final: none", e)
elif c == "get":
    b = data(cmd, "RETR " + a[1]); open(a[2], "wb").write(b or b"")
    try:
        s.settimeout(30); print("  final:", f.readline().decode().rstrip())
    except Exception as e: print("  final: none", e)
elif c == "cdls":                                     # CWD into DIR (a disk image is entered like a folder), then LIST
    r = cmd("CWD " + a[1]); b = data(cmd, "LIST"); print((b or b"").decode("latin1")[:2000])
elif c == "cdput":                                    # CWD into DIR, STOR NAME from LOCAL
    cmd("CWD " + a[1]); data(cmd, "STOR " + a[3], payload=open(a[2], "rb").read()); time.sleep(1)
    try:
        s.settimeout(30); print("  final:", f.readline().decode().rstrip())
    except Exception as e: print("  final: none", e)
elif c == "cdget":
    cmd("CWD " + a[1]); b = data(cmd, "RETR " + a[2]); open(a[3], "wb").write(b or b"")
    try:
        s.settimeout(30); print("  final:", f.readline().decode().rstrip())
    except Exception as e: print("  final: none", e)
elif c == "raw":
    for x in a[1:]: cmd(x)
cmd("QUIT")
