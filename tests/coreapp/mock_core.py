#!/usr/bin/env python3
"""T377: a stand-in for a running core, to look at its web page (uicore/web/core.js) in a browser of this machine, without a board: python3 tests/coreapp/mock_core.py [port]

Serves the page as a core does (one document at /, with its policy) and a made-up machine whose state has the shape of coreapp/src/uiapp.cc: a closed menu, slots, a drive's page, a library with a sheet of actions, settings
with choices, a text field, the search, a question, a viewer. The page's intents move it as they move the board's menu. It is a rig to see the views of the page, no test of a core: the state itself is tested in
tests/coreapp/test_webstate.cc and in the emulator. The access key is TOKEN below, made up (localStorage trx64-web-token);
MOCK_NOKEY=1: a board without a key."""
import base64, hashlib, json, os, struct, sys, threading, time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import urlparse, parse_qs

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..")
sys.path.insert(0, os.path.join(ROOT, "uicore", "web"))
import build  # noqa: E402

VER, FILES, CSP = build.served(build.CORE, build.sources(build.CORE))
PAGE = FILES[0][2]
TOKEN = "trx_MadeUpKeyForTheTestsNotARealOne01234"
NOKEY = bool(os.environ.get("MOCK_NOKEY"))
lock = threading.RLock()
SOCKS = []
GONE = [0, 0]                                              # Return to host menu, answered yes: for 8 s nothing is answered, what came in that time never, then hello says "host" until the page has loaded again, as it must by itself
AREAS = [("F1", "Home", [("home", "Home")]), ("F3", "Library", [("browse", "Browse"), ("search", "Search")]), ("F5", "Machine", [("machine", "Machine"), ("sound", "Sound")]),
         ("F7", "Tools", [("tools", "Tools"), ("timewarp", "Timewarp"), ("terminal", "Terminal")]), ("F8", "System", [("system", "System"), ("about", "About")])]
VIEW = ["Row %02d of a made-up text file, long enough to reach the edge of a phone and go on behind it" % i for i in range(20)]
S = {"rev": 1, "open": False, "screen": "F1/home", "sel": 0, "page": None, "sheet": None, "modal": None, "find": None, "q": None, "job": None, "path": "/Usb1", "a": "", "b": "", "status": "", "unsaved": False,
     "set": {"Machine model": "Standard", "Memory": "512 KB", "Turbo": "Off", "Name of the machine": "Workbench", "Joystick port": "Port 2"}}
SETS = {"Machine model": (["Standard", "Expanded", "Very long name of a made-up machine model"], False), "Memory": (["256 KB", "512 KB", "1 MB"], False), "Turbo": (["Off", "On"], True), "Joystick port": (["Port 1", "Port 2"], True)}
MARKED = ("games", "second.d64")                            # marked at the board (SPACE)
FILES_ = [("..", 1), ("games", 1), ("demos", 1), ("A quite long name of a disk image that needs two lines on a phone.d64", 0), ("second.d64", 0), ("notes.txt", 0)]


def fixed(t):
    return {"id": "fixed:" + t.lower().replace(" ", "_"), "kind": "fixed", "title": t, "enabled": True}


def rows():
    if S["sheet"]:
        return [{"id": "act:" + t.lower().replace(" ", "_"), "kind": "action", "title": t, "enabled": True} for t in ("Mount in drive A", "Mount in drive B", "View", "Rename", "Delete")]
    if S["modal"] and S["modal"]["kind"] == "pick":
        return [{"id": "pick:%d" % i, "kind": "pick", "title": t, "enabled": True} for i, t in enumerate(("/", "/Usb1", "/Usb1/games"))]
    if S["modal"]:
        return []
    if S["page"]:
        n = S["page"]
        return ([{"id": "fixed:eject", "kind": "fixed", "title": "Eject", "enabled": True}] if S[n] else []) + [{"id": "fixed:mount", "kind": "fixed", "title": "Replace from Library..." if S[n] else "Mount from Library...", "enabled": True},
                {"id": "task:blank", "kind": "task", "title": "Mount a blank disk", "tone": "muted", "enabled": True}]
    s = S["screen"]
    if s == "F1/home":
        m = [{"id": "media:" + n, "kind": "media", "title": "Drive " + n.upper(), "value": S[n] or "No image", "chip": "mounted" if S[n] else "empty", "enabled": True} for n in ("a", "b")]
        return [fixed("Reset"), fixed("Restart Core"), {"id": "h:1", "kind": "heading", "title": "Media", "enabled": False}] + m + [{"id": "h:2", "kind": "heading", "title": "Machine", "enabled": False},
               {"id": "node:pause", "kind": "button", "title": "Pause", "chip": "[P]", "enabled": True}, {"id": "node:save", "kind": "button", "title": "Save the cartridge", "sub": "No cartridge is inserted", "enabled": False, "dim": True},
               {"id": "node:st", "kind": "value", "title": "Video", "value": "PAL, 50 Hz", "enabled": False}]
    if s.startswith("F3/browse"):
        return [{"id": "fs:%d" % i, "kind": "dir" if d else "file", "title": n, "enabled": True, **({} if d else {"primary": "View" if n.endswith("txt") else "Mount", "more": True, "sub": "170 KB"}), **({"marked": True} if n in MARKED else {})} for i, (n, d) in enumerate(FILES_)]
    if s == "F5/machine":
        out = [{"id": "h:3", "kind": "heading", "title": "Model", "enabled": False}]
        for k, (ch, live) in SETS.items():
            v = S["set"][k]
            out.append({"id": "set:" + k.lower().replace(" ", "_"), "kind": "setting", "title": k, "value": v, "enabled": True, "live": live, "choices": ch, "key": k, **({"toggle": True, "on": v == "On"} if k == "Turbo" else {}),
                        **({"dirty": True} if S["unsaved"] and not live else {})})
        return out + [{"id": "set:name", "kind": "setting", "title": "Name of the machine", "value": S["set"]["Name of the machine"], "enabled": True, "live": True, "typed": True},
                      {"id": "set:many", "kind": "setting", "title": "A list too long to be sent", "value": "Entry 12", "enabled": True, "live": True}]
    if s == "F7/tools":
        return [{"id": "task:folder", "kind": "task", "title": "Copy to a folder", "chip": "folder", "enabled": True}, {"id": "node:list", "kind": "button", "title": "Snapshots", "chip": "3", "enabled": True}]
    if s == "F8/system":
        return [{"id": "h:4", "kind": "heading", "title": "Actions", "enabled": False}, fixed("Return to host menu"), fixed("Power cycle"), {"id": "h:5", "kind": "heading", "title": "Network", "enabled": False},
                {"id": "info:ip", "kind": "info", "title": "IP address", "value": "192.0.2.5", "enabled": False}]
    return []


def snap():
    S["rev"] += 1
    s = {"t": "snap", "ui": 2, "app": "core", "rev": S["rev"], "keys_owner": "menu", "menu_open": S["open"], "areas": [{"id": k, "title": n, "active": S["open"] and S["screen"].startswith(k)} for k, n, _ in AREAS],
         "actions": [{"title": "Reset", "place": "F1/home"}, {"title": "Restart Core", "place": "F1/home"}, {"title": "Return to host menu", "place": "F8/system"}], "dialog": S["q"] and {"q": "q1", "text": S["q"], "destructive": True, "kind": "choice", "choices": [{"id": "yes", "label": "Yes"}, {"id": "no", "label": "No"}]},
         "jobs": [S["job"]] if S["job"] else []}
    if not S["open"]:
        return dict(s, screen="closed", title="Made-up Machine")
    area = next(a for a in AREAS if S["screen"].startswith(a[0]))
    it = rows()
    sel = [i for i, r in enumerate(it) if r["kind"] not in ("heading", "info", "value")]
    if sel:
        S["sel"] = min(sel, key=lambda i: abs(i - S["sel"]))
        it[S["sel"]]["focused"] = True
    s.update(screen="F1/drive" if S["page"] else S["screen"], title="Drive " + S["page"].upper() if S["page"] else next(t for i, t in area[2] if S["screen"].endswith("/" + i)), unsaved=S["unsaved"],
             topbar={"core": "Made-up Machine", "media": S["a"] or "none", "net": "192.0.2.5", "state": "Paused", "chips": ["UNSAVED"] if S["unsaved"] else []},
             tabs=[{"id": i, "title": t, "active": not S["page"] and S["screen"].endswith("/" + i)} for i, t in area[2]], layout={"F7/timewarp": "timeline", "F7/terminal": "terminal"}.get(S["screen"], "list"), items=it, rows={"first": 0, "total": len(it)}, status={"text": S["status"], "bad": False}, hint="Help of the row under the cursor")
    if S["screen"] == "F3/browse" and not S["sheet"]:
        s["path"] = S["path"]
        s["rows"] = {"first": 0, "total": 60}
    if S["sheet"]:
        s["sheet"] = S["sheet"]
    if S["modal"] and S["modal"]["kind"] != "pick":
        s["modal"] = S["modal"]
    if S["find"] is not None:
        hits = [r for r in ("Machine model", "Memory", "Turbo", "Return to host menu") if S["find"].lower() in r.lower()]
        s["find"] = {"text": S["find"], "first": 0, "total": len(hits), "rows": [dict({"title": t, "sub": "F5 Machine", "value": S["set"].get(t, "")}, **({"focused": True} if i == S["sel"] % max(1, len(hits)) else {})) for i, t in enumerate(hits)]}
    return s


def back():
    for k in ("sheet", "modal", "page"):
        if S[k]:
            S[k] = None
            return
    if S["screen"] == "F1/home":
        S["open"] = False
    S["screen"] = "F1/home"


def activate(r):
    k, t = r["kind"], r["title"]
    if t in ("Reset", "Restart Core", "Return to host menu", "Power cycle", "Delete"):
        S["q"] = t + "?"
        return "asked"
    if k == "media":
        S["page"], S["sel"] = r["id"][-1], 0
    elif t == "Eject":
        S[S["page"]], S["page"], S["status"] = "", None, "Drive ejected"
    elif "from Library" in t:
        S["mount"], S["page"], S["screen"], S["status"] = S["page"], None, "F3/browse", "Choose a file for the drive - RETURN mounts it"
    elif k == "file":
        S["sheet"] = t
    elif k == "action":
        S["sheet"] = None
        if t.startswith("Mount"):
            S[t[-1].lower()] = "second.d64"
        elif t == "View":
            S["modal"] = {"kind": "viewer", "text": "", "path": "/Usb1/notes.txt", "status": "Row 1 of 20", "lines": VIEW}
        elif t == "Rename":
            S["modal"] = {"kind": "text", "text": "Rename", "label": "New name", "value": "second.d64"}
    elif k == "setting" and r.get("typed"):
        S["modal"] = {"kind": "text", "text": t, "label": t, "value": S["set"][t], "key": t}
    elif k == "setting" and r.get("toggle"):
        S["set"][t] = "On" if S["set"][t] == "Off" else "Off"
    elif k == "task":
        S["modal"] = {"kind": "pick"}
    return "taken"


def intent(b):
    d = b.get("do")
    if d == "open":
        S["open"], S["find"], S["page"], S["sheet"], S["modal"] = True, None, None, None, None
        if b.get("target"):
            a = next((a for a in AREAS if b["target"].startswith(a[0])), None)
            if not a:
                return "gone"
            S["screen"] = b["target"] if "/" in b["target"] else a[0] + "/" + a[2][0][0]
            S["sel"] = 0
    elif d in ("select", "activate"):
        i = next((i for i, r in enumerate(rows()) if r["id"] == b.get("item")), -1)
        if i < 0:
            return "gone"
        S["sel"] = i
        if d == "activate":
            return activate(rows()[i])
    elif d == "set":
        if b.get("key") not in S["set"]:
            return "gone"
        S["set"][b["key"]] = b["value"]
        S["unsaved"] = True
        return "held"
    elif d == "back":
        back()
    elif d == "answer":
        if b.get("choice") == "yes" and "host menu" in (S["q"] or ""):
            GONE[:] = [time.time() + 0.3, time.time() + 8]
        S["q"] = None
    elif d == "text":
        if S["find"] is not None:
            S["find"] = b.get("value", "")
        elif S["modal"]:
            S["modal"]["value"] = b.get("value", "")
            if b.get("submit"):
                S["set"][S["modal"].get("key", "-")] = b["value"]
                S["modal"] = None
    elif d == "key":
        k = b.get("key")
        if k == "find":
            S["find"], S["sel"] = "", 0
        elif S["find"] is not None:
            if k in ("esc", "ret"):
                S["find"] = None
            else:
                S["sel"] += {"down": 1, "up": -1}.get(k, 0)
        elif k == "runstop":
            S["open"] = False
        elif k in ("up", "down"):
            S["sel"] = max(0, S["sel"] + (1 if k == "down" else -1))
        elif k == "right" and S["screen"] == "F3/browse":
            S[S.pop("mount", "a")] = rows()[S["sel"]]["title"]
            S["status"] = "Mounted"
    return "taken"


def frame(text):
    b = text.encode()
    return b"\x81" + (bytes([len(b)]) if len(b) < 126 else b"\x7e" + struct.pack(">H", len(b))) + b


def push():
    with lock:
        f = frame(json.dumps(snap()))
        for s in list(SOCKS):
            try:
                s.sendall(f)
            except OSError:
                SOCKS.remove(s)


class H(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, *a):
        pass

    def send(self, code, body, typ="application/json", extra=None):
        b = body if isinstance(body, bytes) else json.dumps(body).encode()
        self.send_response(code)
        for k, v in dict({"Content-Type": typ, "Content-Length": str(len(b)), "Cache-Control": "no-store"}, **(extra or {})).items():
            self.send_header(k, v)
        self.end_headers()
        self.wfile.write(b)

    def gone(self):
        if GONE[0] <= time.time() < GONE[1]:
            time.sleep(300)
            self.close_connection = True
            return True
        return False

    def do_GET(self):
        u = urlparse(self.path)
        if self.gone():
            return
        if u.path == "/":
            GONE[:] = [0, 0]
            return self.send(200, PAGE, "text/html; charset=utf-8", {"Content-Security-Policy": CSP})
        if u.path == "/v1/ui/hello":
            return self.send(200, {"ui": 2, "app": "host" if GONE[1] and time.time() > GONE[1] else "core", "version": "0.0.1", "name": "Made-up Machine", "page": True, "pin": not NOKEY, "key": not NOKEY})
        if u.path == "/v1/ui/ws":
            return self.ws() if parse_qs(u.query).get("t") == [TOKEN] else self.send(401, {})
        if self.headers.get("X-Trx-Token") != TOKEN:
            return self.send(401, {"error": 401})
        return self.send(200, snap()) if u.path == "/v1/ui/state" else self.send(404, {"error": 404})

    def ws(self):
        k = base64.b64encode(hashlib.sha1((self.headers["Sec-WebSocket-Key"] + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11").encode()).digest()).decode()
        self.wfile.write(("HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: %s\r\n\r\n" % k).encode())
        with lock:                                         # one page at a time: the one before is told
            for s in SOCKS:
                try:
                    s.sendall(frame('{"t":"taken"}'))
                except OSError:
                    pass
            SOCKS[:] = [self.connection]
        push()
        try:
            while self.connection.recv(4096):
                if time.time() < GONE[0] or not GONE[0]:
                    push()
        except OSError:
            pass
        self.close_connection = True

    def do_POST(self):
        if self.gone():
            return
        b = json.loads(self.rfile.read(int(self.headers.get("Content-Length") or 0)) or b"{}")
        if self.path == "/v1/ui/pin":                              # T360 D21
            return self.send(200, {"key": TOKEN}) if b.get("pin") == "1234" else self.send(403, {"error": "That is not the PIN of this board."})
        if self.headers.get("X-Trx-Token") != TOKEN:
            return self.send(401, {"error": 401})
        with lock:
            r = intent(b)
        push()
        self.send({"taken": 200, "held": 200, "asked": 200, "gone": 404}[r], {"r": r, "rev": S["rev"], **({"why": "no such row"} if r == "gone" else {})})


if __name__ == "__main__":
    port = int(sys.argv[1]) if len(sys.argv) > 1 else 8098
    print("mock core on http://127.0.0.1:%d/ (page version %s)" % (port, VER), flush=True)
    ThreadingHTTPServer(("127.0.0.1", port), H).serve_forever()
