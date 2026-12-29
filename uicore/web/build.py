#!/usr/bin/env python3
"""The web page of the board as one document in an application (T360 D8, T377).

    uicore/web/build.py            write coreapp/src/webpage_pkg.inc, the page of a running core
    uicore/web/build.py --check    read the .inc and compare it with the sources (what the tests run); exit 1 on a difference

The board has two pages in one design: the host's and a core's. What both show alike is here once: the document (index.html), the look (style.css), the font, the client of the UI service
(client.js) and this generator. The view of a core is core.js; the view of the host is in TRX64U-MultiCore (host/web/pages.js, app.js), whose host/web/build.py uses this file with a table of its own.

The page is ONE document: the style, the font (as a data URI) and the script (the modules as one) are written into index.html, so a browser needs one request. The generator computes the
SHA-256 of the script and of the style and writes the Content-Security-Policy that names exactly those two (WEBUI_PKG_CSP); gzip level 9 with no time stamp, one array, a version of the first
8 hex digits of the SHA-256 over the sources. --check compares the unpacked document and the policy, not the packed bytes, so a different zlib on another machine does not make it red.
"""
import base64
import gzip
import hashlib
import os
import re
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
MAX_PACKED = 60 * 1024


class Page:
    """One page: which application it belongs to (`app` of its hello), its view files (the last is the view, those before it become the object P), the text that differs, where the .inc goes."""
    def __init__(self, app, views, out, about, facts, tool):
        self.app, self.views, self.out, self.about, self.facts, self.tool = app, views, out, about, facts, tool


CORE = Page("core", [os.path.join(HERE, "core.js")], os.path.join(HERE, "..", "..", "coreapp", "src", "webpage_pkg.inc"), "TRX64 MultiCore core",
            "A core runs on this board: the facts as JSON are at /v1/info.", "uicore/web/build.py")
SHARED = ["index.html", "style.css", "client.js", "brand.ttf"]
INDEX_TYPE = "text/html; charset=utf-8"


def sources(page):
    out = [("page", ("%s|%s|%s" % (page.app, page.about, page.facts)).encode())]
    for p in [os.path.join(HERE, n) for n in SHARED] + page.views:
        with open(p, "rb") as f:
            out.append((os.path.basename(p), f.read()))
    return out


def version(files):
    h = hashlib.sha256()
    for name, data in files:
        h.update(name.encode() + b"\0" + data + b"\0")
    return h.hexdigest()[:8]


def module_text(page, files):
    """The page's script as one module: the name of the application, client.js, the helper module (its exports as the object P) and the view, with their import and export words taken out."""
    src = dict(files)
    text = "const APP = '%s'\n" % page.app + re.sub(r"^export ", "", src["client.js"].decode(), flags=re.M)
    for p in page.views[:-1]:
        s = src[os.path.basename(p)].decode()
        names = re.findall(r"^export (?:async )?(?:const|function) (\w+)", s, re.M)
        text += "\nconst P = (() => {\n" + re.sub(r"^export ", "", s, flags=re.M) + "\nreturn { " + ", ".join(names) + " }\n})()\n"
    return text + "\n" + re.sub(r"^import .*$\n?", "", src[os.path.basename(page.views[-1])].decode(), flags=re.M)


def balance(js):
    """The shape of the script, with no JavaScript engine in the lint image: strings, templates, regular expressions and comments are skipped and every ( [ { must meet its partner in order.
    Returns None, or the line and the text of the first fault. A closing brace that a line comment swallowed (`code // text }`) leaves an opener open and is caught here."""
    pair = {")": "(", "]": "[", "}": "{"}
    stack = []                                   # (char, line); a template's `${` is pushed as "$"
    i, n, line, prev = 0, len(js), 1, ""         # prev = the last significant character, to tell a regular expression from a division
    words = ("return", "typeof", "case", "in", "of", "delete", "void", "throw", "new", "else", "do", "yield", "await")
    while i < n:
        c = js[i]
        if c == "\n":
            line += 1
            i += 1
        elif c in " \t\r":
            i += 1
        elif js.startswith("//", i):
            j = js.find("\n", i)
            i = n if j < 0 else j
        elif js.startswith("/*", i):
            j = js.find("*/", i + 2)
            if j < 0:
                return line, "a comment that does not end"
            line += js.count("\n", i, j)
            i = j + 2
        elif c in "'\"":
            j = i + 1
            while j < n and js[j] != c:
                if js[j] == "\n":
                    return line, "a string that does not end"
                j += 2 if js[j] == "\\" else 1
            i, prev = j + 1, c
        elif c == "`" or (c == "}" and stack and stack[-1][0] == "$"):
            if c == "}":
                stack.pop()
            j = i + 1
            while j < n and js[j] != "`":
                if js[j] == "\\":
                    j += 1
                elif js.startswith("${", j):
                    stack.append(("$", line))
                    break
                elif js[j] == "\n":
                    line += 1
                j += 1
            if j >= n:
                return line, "a template that does not end"
            i, prev = (j + 2 if js[j] != "`" else j + 1), "`"
        elif c == "/":
            tail = js[max(0, i - 12):i].rstrip()
            if prev == "" or prev in "(,=:[!&|?{};+-*%<>~^" or any(tail.endswith(w) for w in words):
                j, cls = i + 1, False
                while j < n and (js[j] != "/" or cls):
                    if js[j] == "\n":
                        return line, "a regular expression that does not end"
                    cls = (js[j] == "[") or (cls and js[j] != "]")
                    j += 2 if js[j] == "\\" else 1
                i, prev = j + 1, "/"
            else:
                i, prev = i + 1, c
        else:
            if c in "([{":
                stack.append((c, line))
            elif c in ")]}":
                if not stack or stack[-1][0] != pair[c]:
                    return line, "%r closes nothing that is open%s" % (c, "" if not stack else " (open: %r of line %d)" % stack[-1])
                stack.pop()
            if not c.isspace():
                prev = c
            i += 1
    if stack:
        return stack[-1][1], "%r is never closed" % stack[-1][0]
    return None


def syntax_ok(js):
    """balance() always; the engine's own parser too (`node --check`) where one is installed (a Mac, not the lint image). Prints the fault and returns False."""
    bad = balance(js)
    if bad:
        print("web package: the script does not parse: line %d of the joined script: %s" % bad)
        return False
    node = shutil.which("node")
    if node:
        with tempfile.NamedTemporaryFile("w", suffix=".mjs", delete=False) as f:
            f.write(js)
        r = subprocess.run([node, "--check", f.name], capture_output=True, text=True)
        os.unlink(f.name)
        if r.returncode:
            print("web package: the script does not parse (node --check): " + r.stderr.strip().splitlines()[-1:][0] if r.stderr.strip() else "web package: node --check failed")
            return False
    return True


def sri(data):
    return "'sha256-" + base64.b64encode(hashlib.sha256(data).digest()).decode() + "'"


def document(page, files):
    """(html bytes, csp) : the one page. Script, style and the font are in it; the policy names the hashes of the script and the style and nothing else may run or load."""
    src = {n: d for n, d in files}
    css = src["style.css"].decode().replace("url(brand.ttf)", "url(data:font/ttf;base64," + base64.b64encode(src["brand.ttf"]).decode() + ")")
    js = module_text(page, files)
    if not syntax_ok(js):
        raise SystemExit("build.py: the script of the page does not parse")
    if "</script" in js.lower() or "<!--" in js:
        raise SystemExit("build.py: the script holds a sequence that ends an inline script")
    if "</style" in css.lower():
        raise SystemExit("build.py: the style holds a sequence that ends an inline style")
    html = src["index.html"].decode().replace("{{about}}", page.about).replace("{{facts}}", page.facts)
    for token in ("<!--STYLE-->", "<!--SCRIPT-->"):
        if html.count(token) != 1:
            raise SystemExit("build.py: index.html needs %s once" % token)
    html = html.replace("<!--STYLE-->", "<style>" + css + "</style>").replace("<!--SCRIPT-->", '<script type="module">' + js + "</script>")
    csp = ("default-src 'none'; script-src %s; style-src %s; font-src data:; img-src data:; connect-src 'self' ws:; base-uri 'none'; form-action 'none'; frame-ancestors 'none'"
           % (sri(js.encode()), sri(css.encode())))
    return html.encode(), csp


def served(page, files):
    """[(name, type, bytes)] as the host sends them (one document) and its policy; the version is the first 8 hex digits of the SHA-256 over the sources."""
    v = version(files)
    html, csp = document(page, files)
    return v, [("index.html", INDEX_TYPE, html)], csp


def render(page, files):
    v, out, csp = served(page, files)
    lines = ["// Generated by %s from the page's sources (T360 D8, T377). Do not edit; its --check is red when it differs." % page.tool,
             '#define WEBUI_PKG_VERSION "%s"' % v, '#define WEBUI_PKG_CSP "%s"' % csp]
    total = 0
    entries = []
    for i, (name, typ, data) in enumerate(out):
        z = gzip.compress(data, 9, mtime=0)
        total += len(z)
        body = ",".join("0x%02x" % b for b in z)
        body = re.sub(r"((?:0x..,){24})", r"\1\n", body)
        lines.append("static const unsigned char webpkg_%d[%d] = {\n%s\n};" % (i, len(z), body))
        entries.append('{"%s", "%s", webpkg_%d, %d, %d}' % (name, typ, i, len(z), len(data)))
    if total > MAX_PACKED:
        raise SystemExit("build.py: %d bytes packed, at most %d (T360 D8)" % (total, MAX_PACKED))
    lines.append("static const WebPkgFile webpkg_files[] = {\n    %s\n};" % ",\n    ".join(entries))
    lines.append("#define WEBUI_PKG_COUNT %d" % len(out))
    return "\n".join(lines) + "\n", total


def parse(text):
    """The .inc back: (version, csp, {name: unpacked bytes})."""
    v = re.search(r'#define WEBUI_PKG_VERSION "([0-9a-f]{8})"', text)
    c = re.search(r'#define WEBUI_PKG_CSP "([^"]*)"', text)
    arrays = {int(m.group(1)): bytes(int(x, 16) for x in re.findall(r"0x([0-9a-f]{2})", m.group(3)))
              for m in re.finditer(r"static const unsigned char webpkg_(\d+)\[(\d+)\] = \{(.*?)\};", text, re.S)}
    names = re.findall(r'\{"([^"]+)", "[^"]+", webpkg_(\d+), \d+, \d+\}', text)
    return (v.group(1) if v else None), (c.group(1) if c else None), {n: gzip.decompress(arrays[int(i)]) for n, i in names}


def check(page):
    v, want, csp = served(page, sources(page))
    try:
        with open(page.out) as f:
            got_v, got_csp, got = parse(f.read())
    except FileNotFoundError:
        print("web package: %s is missing; run %s" % (page.out, page.tool))
        return 1
    want = {n: d for n, _t, d in want}
    with open(page.out) as f:
        packed = sum(int(m) for m in re.findall(r"static const unsigned char webpkg_\d+\[(\d+)\]", f.read()))
    if packed > MAX_PACKED:
        print("web package: %d bytes packed, at most %d (T360 D8)" % (packed, MAX_PACKED))
        return 1
    if got_v != v or got != want or got_csp != csp:
        print("web package: %s differs from its sources (version %s, sources %s); run %s" % (os.path.basename(page.out), got_v, v, page.tool))
        return 1
    print("web package: %s, one document of %d bytes, policy %d bytes" % (v, len(want["index.html"]), len(csp)))
    return 0


def main(argv, page=CORE):
    if "--check" in argv:
        return check(page)
    text, total = render(page, sources(page))
    with open(page.out, "w") as f:
        f.write(text)
    print("web package: version %s, one document, %d bytes packed" % (re.search(r'"(.{8})"', text).group(1), total))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
