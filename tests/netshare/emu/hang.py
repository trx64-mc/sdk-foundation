#!/usr/bin/env python3
"""hang.py PORT: a server that accepts every connection and then says nothing (T352 F2: a server that hangs after the accept). Runs until it is killed."""
import socket, sys, time
s = socket.socket()
s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
s.bind(("0.0.0.0", int(sys.argv[1])))
s.listen(16)
held = []
while True:
    c, _ = s.accept()
    held.append(c)          # never read, never answer, never close
