#!/usr/bin/env python3
"""ftp_die.py REMOTE BYTES KILLCMD: an FTP upload to the emulated board (as ftpc.py) during which the server of the drive dies (T352 F4).
The first half of the data is sent, KILLCMD runs (in this container: pkill smbd, pkill ganesha.nfsd), the second half is sent, the data connection closes.
Prints the reply to the STOR and the final reply of the transfer: 226 is a lost file reported as stored, 452 is the board saying the truth."""
import socket, sys, time, subprocess, os
remote, n, kill = sys.argv[1], int(sys.argv[2]), sys.argv[3]
s = socket.create_connection(("127.0.0.1", 2121), timeout=120)
f = s.makefile("rwb", buffering=0)
def rd():
    out = []
    while True:
        l = f.readline().decode("latin1").rstrip()
        out.append(l)
        if len(l) >= 4 and l[:3].isdigit() and l[3] == " ":
            return out
def cmd(c):
    f.write((c + "\r\n").encode("latin1")); r = rd(); print(">", c, "=>", " | ".join(r), flush=True); return r
print("<", " | ".join(rd()), flush=True)
cmd("USER anonymous"); cmd("PASS anon@x"); cmd("TYPE I")
ls = socket.socket(); ls.bind(("0.0.0.0", 0)); ls.listen(1); ls.settimeout(60)
p = ls.getsockname()[1]
cmd("PORT 10,0,2,2,%d,%d" % (p >> 8, p & 255))
r = cmd("STOR " + remote)
if not r[-1].startswith(("150", "125")):
    sys.exit(1)
d, _ = ls.accept()
data = os.urandom(n)
d.sendall(data[: n // 2])
time.sleep(2)
print("kill:", kill, flush=True)
subprocess.run(kill, shell=True)
time.sleep(2)
try:
    d.sendall(data[n // 2:])
except Exception as e:
    print("data connection:", e, flush=True)
d.close()
s.settimeout(90)
try:
    print("final:", f.readline().decode("latin1").rstrip(), flush=True)
except Exception as e:
    print("final: none", e, flush=True)
try:
    cmd("QUIT")
except Exception:
    pass
