#!/usr/bin/env python3
"""slowdns.py SECONDS: a DNS server that answers every A query with 10.0.2.2, SECONDS late (T352 F2: a name that resolves very slowly). Runs until it is killed."""
import socket, sys, time, threading
delay = float(sys.argv[1])
ip = socket.inet_aton("10.0.2.2")
s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
s.bind(("0.0.0.0", 53))
def answer(data, addr):
    time.sleep(delay)
    i = 12
    while data[i] != 0:
        i += data[i] + 1
    q = data[12:i + 5]
    s.sendto(data[:2] + b"\x81\x80\x00\x01\x00\x01\x00\x00\x00\x00" + q + b"\xc0\x0c\x00\x01\x00\x01\x00\x00\x00\x3c\x00\x04" + ip, addr)
while True:
    d, a = s.recvfrom(512)
    threading.Thread(target=answer, args=(d, a), daemon=True).start()
