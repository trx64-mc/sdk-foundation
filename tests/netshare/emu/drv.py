#!/usr/bin/env python3
"""drv.py NAME SCENARIO: runs inside container t352-srv; drives ue2emu over its control port. Lines of the scenario:
  raw control commands (key, type, wait, png NAME, expect-console "text" ms, ...); png NAME -> OUT/NAME.png
  @add_nfs NAME SERVER PATH rw|ro start(0|1)   @add_smb NAME SERVER SHARE USER PW rw|ro start   @tab5   @browse (F3)
  !sh CMD (shell in this container, output logged)   !sleep SECONDS   !log TEXT   # comment"""
import socket, sys, time, subprocess, os
name, scn = sys.argv[1], sys.argv[2]
OUT = os.environ["NS_OUT"] + "/" + name              # the run folder's out/ on the builder, mounted at the same path in this container (run_scn.sh passes it)
log = open("/tmp/drv.log", "a")
def L(*a):
    t = " ".join(str(x) for x in a); print(t, flush=True); log.write(t + "\n"); log.flush()
s = None
for _ in range(120):
    try:
        s = socket.create_connection(("127.0.0.1", 6400), timeout=900); break
    except Exception:
        time.sleep(1)
f = s.makefile("r")
def ctl(c):
    s.sendall((c + "\n").encode())
    out = []
    while True:
        l = f.readline()
        if not l:
            L("CONNECTION CLOSED after", c); return False
        out.append(l.rstrip())
        if l.startswith("ok") or l.startswith("error"):
            break
    if out[-1].startswith("error"):
        L("CTL ERROR:", c, "->", out[-1])
        return False
    return True
def W(ms): ctl("wait %d" % ms)
def K(k, w=700): ctl("key " + k); W(w)
def T(t): ctl("type " + t); W(900)
def PNG(n): ctl("png %s/%s.png" % (OUT, n))
def add(kind, nm, srv, path, user, pw, rw, start):
    K("a", 1200); T(nm); K("return")
    if kind == "nfs":
        K("up")
    else:
        K("down")
    K("return"); T(srv); K("return"); T(path); K("return")
    if kind == "smb":
        T(user); K("return"); T(pw); K("return")
    if rw == "rw":
        K("down")
    K("return")
    if start == "1":
        K("down")
    K("return", 2500)
for raw in open(scn):
    line = raw.rstrip("\n")
    if not line.strip() or line.startswith("#"):
        continue
    if line.startswith("!sh "):
        r = subprocess.run(line[4:], shell=True, capture_output=True, text=True)
        L("SH:", line[4:], "\n" + (r.stdout + r.stderr).rstrip()); continue
    if line.startswith("!sleep "):
        time.sleep(float(line[7:])); continue
    if line.startswith("!log "):
        L("LOG:", line[5:]); continue
    if line.startswith("@"):
        p = line[1:].split()
        if p[0] == "add_nfs": add("nfs", p[1], p[2], p[3], "", "", p[4], p[5])
        elif p[0] == "add_smb": add("smb", p[1], p[2], p[3], p[4], p[5], p[6], p[7])
        elif p[0] == "tab5": K("f8"); W(1500); K("5", 1500)
        elif p[0] == "browse": K("f3", 2500)
        elif p[0] == "rep":                                      # @rep KEY N [MS]: a key N times
            for _ in range(int(p[2])): K(p[1], int(p[3]) if len(p) > 3 else 400)
        elif p[0] == "root":                                     # the File Browser at the top of its root list
            for _ in range(7): K("left", 400)
            for _ in range(8): K("up", 250)
        elif p[0] == "drive":                                    # @drive N: open the root entry N (0 SD, 1 Flash, 2 USB0, 3.. the drives)
            for _ in range(int(p[1])): K("down", 400)
            K("return", 2500)
        elif p[0] == "test": K("t", 300); W(int(p[2]) if len(p) > 2 else 7000); PNG(p[1])
        continue
    if line.startswith("png "):
        PNG(line[4:].strip()); continue
    if line.startswith("expect-console"):
        L("EXPECT", line, "->", "ok" if ctl(line) else "FAILED"); continue
    ctl(line)
ctl("quit")
L("DONE")
