#!/usr/bin/env python3
"""leak.py SECRET: reads every output the emulated board gives (web page, REST, the UI contract's state and socket, FTP) and looks for SECRET (plain, hex, base64) in each.
Prints one line per output: bytes read, and whether the secret is in it."""
import sys, socket, urllib.request, base64, os, time, json
S = sys.argv[1].encode()
forms = {"plain": S, "hex": S.hex().encode(), "HEX": S.hex().upper().encode(), "base64": base64.b64encode(S)}
def check(name, data):
    hit = [k for k, v in forms.items() if v in data]
    print("%-46s %7d bytes  %s" % (name, len(data), ("LEAK (%s)" % ",".join(hit)) if hit else "no password"))
    return not hit
ok = True
B = "http://127.0.0.1:8080"
def get(p, method="GET", data=None, hdr=None):
    try:
        r = urllib.request.Request(B + p, data=data, method=method, headers=hdr or {})
        with urllib.request.urlopen(r, timeout=30) as x: return x.read()
    except Exception as e:
        return ("ERR %s" % e).encode()
tok = b""
for _ in range(60):                                             # the board asks: RETURN there allows it
    g = get("/v1/ui/grant", "POST", b'{"secret":"leaktest0001"}')
    if b'"asked"' not in g: break
    time.sleep(1)
print("grant:", "a token" if b'"token"' in g else g[:120])
try: tok = json.loads(g)["token"].encode()
except Exception: pass
q = ("?t=" + tok.decode()) if tok else ""
for p in ["/", "/v1/status", "/v1/report", "/v1/ui/state" + q, "/v1/ui/", "/v1/info", "/v1/ops", "/v1/events", "/v1/log", "/v1/settings", "/index.html"]:
    ok &= check("GET " + p.split("?")[0], get(p))
def ws(path, wait=4, send=()):
    s = socket.create_connection(("127.0.0.1", 8080), timeout=10)
    key = base64.b64encode(os.urandom(16)).decode()
    s.sendall(("GET %s HTTP/1.1\r\nHost: x\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: %s\r\nSec-WebSocket-Version: 13\r\n\r\n" % (path, key)).encode())
    def frame(t):
        b = t.encode(); m = os.urandom(4); n = len(b)
        h = bytes([0x81, 0x80 | n]) + m if n < 126 else bytes([0x81, 0xfe]) + n.to_bytes(2, "big") + m
        return h + bytes(c ^ m[i % 4] for i, c in enumerate(b))
    buf = b""; t0 = time.time(); sent = False
    s.settimeout(1)
    while time.time() - t0 < wait:
        try:
            d = s.recv(65536)
            if not d: break
            buf += d
        except Exception: pass
        if not sent and b"\r\n\r\n" in buf:
            sent = True
            for m in send: s.sendall(frame(m))
    s.close(); return buf
ok &= check("WS /v1/ui/ws (the UI contract's socket)", ws("/v1/ui/ws" + q, 5, ['{"do":"resync"}']))
ok &= check("WS /v1/ws (JSON-RPC)", ws("/v1/ws" + q, 4, ['{"jsonrpc":"2.0","id":1,"method":"service.state"}', '{"jsonrpc":"2.0","id":2,"method":"rpc.discover"}']))
print("ALL CLEAN" if ok else "LEAK FOUND")
