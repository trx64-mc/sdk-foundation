#!/usr/bin/env python3
"""T239.6 D17: the host application of two trees behaves the same on screen. Every run of the key files is played in the tree BEFORE and the tree
AFTER (run.sh --host --steps, hostsim.cc "the A/B steps": the frame and the UI service's snapshot at every step), and the two step lists are compared.
A run that differs is played again with the pictures and snapshots written, and each difference is named: key file, run, mode, step, the pixels (count,
box, first pixel with both colours) or the snapshot's first differing members. Exit 1 when anything differs, 2 when a run cannot be made.

  tools/menusim/same_host.sh --before TREE --after TREE [--mode M]... [--keys-file F]... [--run NAME]... [--all-modes] [--redraw-each]
                             [--jobs N] [--no-cache] [--keep DIR] [--list]

  --mode M        480p, 576p, 720p, 720p60, 1080p, 1080p60 (default 480p 720p 1080p; --all-modes: all six)
  --keys-file F   a key file of tools/menusim (default: every host_keys_*.txt); a bare name is looked for there
  --run NAME      only the runs of that name (a run's name, or file:name)
  --redraw-each   the whole screen is drawn again before each step's frame (default: the frame as the display holds it)
  --jobs N        runs side by side (default 1; the machine's rule: at most 2 heavy processes)
  --no-cache      play BEFORE too (default: a clean BEFORE tree's step lists are kept in .ci/menusim/abcache by its commit and the tools' content)
  --keep DIR      keep every run's step lists (and the pictures of the runs that differ) in DIR
  --list          the runs of the key files, one per line, and nothing played

A key file holds one run per line: NAME: [OPTIONS ::] KEYS. '#' starts a comment line, a trailing backslash continues the line. KEYS is run.sh's
--keys list (F1-F8, UP, DOWN, LEFT, RIGHT, RETURN, ESC, BACK, DEL, HOME, END, PGUP, PGDN, SPACE, CBMSPACE, TAB, one character; after '|' the keys a page
takes that waits inside the key before); KEY*N is the key N times, 'text' its characters (a space is SPACE; no comma). OPTIONS: tree=NAME (the sibling
tree of mktree.py, run.sh's MENUSIM_HOST_TREE), first-start=new|update, edid=FILE (%T is the trees' base path: edid=%T_wiz/edid60.bin), esp=VER|none,
modes=M,M (the run only in these modes), fh=N (the rig's flash drive, MENUSIM_FH: 1 fragmented), gate=N (the rig's HTTPS gate, MENUSIM_REG_GATE: the
check that fails, 1 network .. 4 random generator)."""
import argparse, concurrent.futures, glob, hashlib, json, os, shutil, struct, subprocess, sys, tempfile, zlib

HERE = os.path.dirname(os.path.abspath(__file__))
TOOL = os.path.dirname(os.path.dirname(HERE))
ALL_MODES = ["480p", "576p", "720p", "720p60", "1080p", "1080p60"]
DEF_MODES = ["480p", "720p", "1080p"]


def die(msg, rc=2):
    print("same_host: " + msg, file=sys.stderr)
    sys.exit(rc)


# ---- key files ------------------------------------------------------------------------------------------------------------------------------
def expand_keys(text, where):
    out = []
    for part in text.split("|"):
        keys = []
        for tok in [t.strip() for t in part.split(",")]:
            if not tok:
                continue
            if tok.startswith("'") and tok.endswith("'") and len(tok) >= 2:
                keys += ["SPACE" if c == " " else c for c in tok[1:-1]]
                continue
            if "*" in tok and tok.rsplit("*", 1)[1].isdigit() and tok.rsplit("*", 1)[0]:
                k, n = tok.rsplit("*", 1)
                keys += [k] * int(n)
                continue
            keys.append(tok)
        out.append(",".join(keys))
    if len(out) > 2:
        die("%s: more than one '|'" % where)
    return "|".join(out)


def parse_keys_file(path):
    runs, buf, start = [], "", 0
    lines = open(path, encoding="utf-8").read().split("\n")
    for i, raw in enumerate(lines + [""]):
        line = raw.rstrip()
        if not buf:
            start = i + 1
        if line.lstrip().startswith("#") and not buf:
            continue
        if line.endswith("\\"):
            buf += line[:-1] + " "
            continue
        line = (buf + line).strip()
        buf = ""
        if not line:
            continue
        where = "%s:%d" % (os.path.basename(path), start)
        if ":" not in line:
            die("%s: no 'NAME:'" % where)
        name, rest = line.split(":", 1)
        name = name.strip()
        if not name or not all(c.isalnum() or c in "_-." for c in name):
            die("%s: bad run name %r" % (where, name))
        opts = {}
        if "::" in rest:
            o, rest = rest.split("::", 1)
            for kv in o.split():
                if "=" not in kv:
                    die("%s: option %r is not KEY=VALUE" % (where, kv))
                k, v = kv.split("=", 1)
                if k not in ("tree", "first-start", "edid", "esp", "modes", "fh", "gate"):
                    die("%s: unknown option %s" % (where, k))
                opts[k] = v
        keys = expand_keys(rest.strip(), where)
        if any(r["name"] == name for r in runs):
            die("%s: run %s twice in %s" % (where, name, path))
        runs.append({"file": os.path.basename(path), "name": name, "opts": opts, "keys": keys, "line": start})
    return runs


# ---- one run ---------------------------------------------------------------------------------------------------------------------------------
def run_args(run, mode):
    a = ["--host", "--mode", mode]
    o = run["opts"]
    if "first-start" in o:
        a += ["--first-start"] + (["update"] if o["first-start"] == "update" else [])
    if "edid" in o:
        a += ["--edid", o["edid"]]
    if "esp" in o:
        a += ["--esp", o["esp"]]
    if run["keys"]:
        a += ["--keys", run["keys"]]
    return a


def play(tree, run, mode, out_dir, work, shots, redraw_each, build=False):
    """Plays one run; returns the step list's lines. out_dir receives steps.txt and the log (and with shots the pictures)."""
    os.makedirs(out_dir, exist_ok=True)
    env = dict(os.environ)
    env["MENUSIM_HOST_DIR"] = work
    env["MENUSIM_FIXED_TIME"] = "1"
    env.pop("MENUSIM_HOST_TREE", None)
    if run["opts"].get("tree"):
        env["MENUSIM_HOST_TREE"] = run["opts"]["tree"]
    env.pop("MENUSIM_FH", None)
    env.pop("MENUSIM_REG_GATE", None)
    if run["opts"].get("fh"):
        env["MENUSIM_FH"] = run["opts"]["fh"]
    if run["opts"].get("gate"):
        env["MENUSIM_REG_GATE"] = run["opts"]["gate"]
    if not build:
        env["MENUSIM_NO_BUILD"] = "1"
    steps = os.path.join(out_dir, "steps.txt")
    if os.path.exists(steps):
        os.remove(steps)
    cmd = ["nice", "-n", "15", os.path.join(HERE, "run.sh"), "--tree", tree] + run_args(run, mode) + ["--steps", steps]
    if shots:
        cmd += ["--shots", out_dir]
    if redraw_each:
        cmd += ["--redraw-each"]
    with open(os.path.join(out_dir, "log.txt"), "w") as log:
        rc = subprocess.call(cmd, stdout=log, stderr=subprocess.STDOUT, env=env)
    lines = open(steps).read().split("\n") if os.path.exists(steps) else []
    lines = [l for l in lines if l]
    if not lines or not lines[-1].startswith("end "):
        tail = open(os.path.join(out_dir, "log.txt"), errors="replace").read()[-1500:]
        lines.append("end crash rc=%d" % rc)
        lines.append("# log tail: " + tail.replace("\n", "\n# "))
    return lines


# ---- comparing -------------------------------------------------------------------------------------------------------------------------------
def png_rows(path):
    b = open(path, "rb").read()
    pos, idat, w, h = 8, b"", 0, 0
    while pos < len(b):
        n, t = struct.unpack(">I4s", b[pos:pos + 8])
        d = b[pos + 8:pos + 8 + n]
        if t == b"IHDR":
            w, h = struct.unpack(">II", d[:8])
        if t == b"IDAT":
            idat += d
        pos += 12 + n
    raw = zlib.decompress(idat)
    st = w * 3 + 1
    return w, h, [raw[y * st + 1:(y + 1) * st] for y in range(h)]


def pixel_diff(a, b):
    wa, ha, ra = png_rows(a)
    wb, hb, rb = png_rows(b)
    if (wa, ha) != (wb, hb):
        return "frame size %dx%d / %dx%d" % (wa, ha, wb, hb)
    cnt, x0, y0, x1, y1, first = 0, 1 << 30, 1 << 30, -1, -1, None
    for y in range(ha):
        if ra[y] == rb[y]:
            continue
        r1, r2 = ra[y], rb[y]
        for x in range(wa):
            if r1[x * 3:x * 3 + 3] != r2[x * 3:x * 3 + 3]:
                cnt += 1
                x0, x1, y0, y1 = min(x0, x), max(x1, x), min(y0, y), max(y1, y)
                if first is None:
                    first = (x, y, r1[x * 3:x * 3 + 3].hex(), r2[x * 3:x * 3 + 3].hex())
    if not cnt:
        return "frame: the pictures are equal (the step lists' checksums differ)"
    return "frame %d px in box %d,%d-%d,%d, first at %d,%d before %s after %s" % ((cnt, x0, y0, x1, y1) + first)


def json_diff(a, b, path="$", out=None, limit=5):
    out = [] if out is None else out
    if len(out) >= limit:
        return out
    if type(a) != type(b):
        out.append("%s: before %s after %s" % (path, short(a), short(b)))
    elif isinstance(a, dict):
        for k in list(a.keys()) + [k for k in b.keys() if k not in a]:
            if k not in b:
                out.append("%s.%s: only before (%s)" % (path, k, short(a[k])))
            elif k not in a:
                out.append("%s.%s: only after (%s)" % (path, k, short(b[k])))
            else:
                json_diff(a[k], b[k], "%s.%s" % (path, k), out, limit)
            if len(out) >= limit:
                break
    elif isinstance(a, list):
        for i in range(max(len(a), len(b))):
            if i >= len(a):
                out.append("%s[%d]: only after (%s)" % (path, i, short(b[i])))
            elif i >= len(b):
                out.append("%s[%d]: only before (%s)" % (path, i, short(a[i])))
            else:
                json_diff(a[i], b[i], "%s[%d]" % (path, i), out, limit)
            if len(out) >= limit:
                break
    elif a != b:
        out.append("%s: before %s after %s" % (path, short(a), short(b)))
    return out


def short(v):
    s = json.dumps(v, ensure_ascii=False)
    return s if len(s) <= 90 else s[:87] + "..."


def parse_step(line):
    f = line.split()
    if len(f) < 7 or not f[0].isdigit():
        return None
    return {"n": f[0], "kind": f[1], "key": f[2], "dims": f[3], "place": f[4], "frame": f[5].split("=", 1)[1], "state": f[6].split("=", 1)[1],
            "name": "%s-%s-%s" % (f[0], f[1], f[2])}


def compare(before, after):
    """The differences of two step lists, as (step or None, what, needs pictures)."""
    diffs = []
    sa = [parse_step(l) for l in before if parse_step(l)]
    sb = [parse_step(l) for l in after if parse_step(l)]
    ea = next((l for l in before if l.startswith("end ")), "end ?")
    eb = next((l for l in after if l.startswith("end ")), "end ?")
    for i in range(max(len(sa), len(sb))):
        if i >= len(sa) or i >= len(sb):
            s = sb[i] if i >= len(sa) else sa[i]
            diffs.append((s, "step %s %s %s only %s" % (s["n"], s["kind"], s["key"], "after" if i >= len(sa) else "before"), False))
            continue
        a, b = sa[i], sb[i]
        tag = "step %s %s %s" % (a["n"], a["kind"], a["key"])
        if (a["kind"], a["key"]) != (b["kind"], b["key"]):
            diffs.append((a, "%s: the step is %s %s after" % (tag, b["kind"], b["key"]), False))
            break                                                         # the runs went apart: what follows is not comparable step for step
        if (a["dims"], a["place"]) != (b["dims"], b["place"]):
            diffs.append((a, "%s: frame %s at %s before, %s at %s after" % (tag, a["dims"], a["place"], b["dims"], b["place"]), False))
        if a["frame"] != b["frame"]:
            diffs.append((a, tag + ": frame", True))
        if a["state"] != b["state"]:
            diffs.append((a, tag + ": state", True))
    if ea.split()[:2] != eb.split()[:2]:
        diffs.append((None, "the run ends %r before, %r after" % (ea, eb), False))
    return diffs


def detail(diffs, dir_a, dir_b):
    out = []
    for s, what, pics in diffs:
        if not pics or s is None:
            out.append(what)
            continue
        if what.endswith(": frame"):
            pa, pb = os.path.join(dir_a, s["name"] + ".png"), os.path.join(dir_b, s["name"] + ".png")
            if os.path.exists(pa) and os.path.exists(pb):
                out.append("%s: %s (%s, %s)" % (what[:-len(": frame")], pixel_diff(pa, pb), pa, pb))
            else:
                out.append(what + " (no pictures: the run played again went another way)")
        else:
            ja, jb = os.path.join(dir_a, s["name"] + ".json"), os.path.join(dir_b, s["name"] + ".json")
            if os.path.exists(ja) and os.path.exists(jb):
                d = json_diff(json.load(open(ja)), json.load(open(jb)))
                out.append("%s: %s (%s, %s)" % (what, "; ".join(d) if d else "the snapshots are equal as JSON (their text differs)", ja, jb))
            else:
                out.append(what + " (no snapshot: the run played again went another way)")
    return out


# ---- the cache of a clean BEFORE tree --------------------------------------------------------------------------------------------------------
def tree_key(tree):
    try:
        head = subprocess.check_output(["git", "-C", tree, "rev-parse", "HEAD"], text=True).strip()
        dirty = subprocess.check_output(["git", "-C", tree, "status", "--porcelain", "--untracked-files=normal"], text=True).strip()
    except (subprocess.CalledProcessError, FileNotFoundError):
        return None
    return None if dirty else head


def tools_key():
    h = hashlib.sha256()
    for f in ("hostsim.cc", "simwin.h", "run.sh", "same_host.py"):
        h.update(open(os.path.join(HERE, f), "rb").read())
    return h.hexdigest()


def main():
    ap = argparse.ArgumentParser(add_help=False)
    ap.add_argument("--before")
    ap.add_argument("--after")
    ap.add_argument("--mode", action="append", default=[])
    ap.add_argument("--keys-file", action="append", default=[])
    ap.add_argument("--run", action="append", default=[])
    ap.add_argument("--all-modes", action="store_true")
    ap.add_argument("--redraw-each", action="store_true")
    ap.add_argument("--jobs", type=int, default=1)
    ap.add_argument("--no-cache", action="store_true")
    ap.add_argument("--keep")
    ap.add_argument("--list", action="store_true")
    ap.add_argument("-h", "--help", action="store_true")
    a = ap.parse_args()
    if a.help or (not a.list and (not a.before or not a.after)):
        print(__doc__.split("\n\n", 1)[1])
        sys.exit(0 if a.help else 2)
    files = []
    for f in a.keys_file or sorted(glob.glob(os.path.join(HERE, "host_keys_*.txt"))):
        p = f if os.path.exists(f) else os.path.join(HERE, f)
        if not os.path.exists(p):
            die("no key file %s" % f)
        files.append(p)
    runs = [r for f in files for r in parse_keys_file(f)]
    if a.run:
        runs = [r for r in runs if r["name"] in a.run or "%s:%s" % (r["file"], r["name"]) in a.run]
        if not runs:
            die("no run named %s" % ", ".join(a.run))
    modes = ALL_MODES if a.all_modes else (a.mode or DEF_MODES)
    for m in modes:
        if m not in ALL_MODES:
            die("unknown mode %s (%s)" % (m, " ".join(ALL_MODES)))
    jobs = [(r, m) for r in runs for m in modes if "modes" not in r["opts"] or m in r["opts"]["modes"].split(",")]
    if a.list:
        for r, m in jobs:
            print("%s:%s %s %s :: %s" % (r["file"], r["name"], m, " ".join("%s=%s" % kv for kv in sorted(r["opts"].items())), r["keys"]))
        print("same_host: %d runs" % len(jobs))
        return 0
    before, after = os.path.abspath(a.before), os.path.abspath(a.after)
    for t in (before, after):
        if not os.path.isdir(t):
            die("no tree %s" % t)
    W = tempfile.mkdtemp(prefix="same_host.")
    keep = os.path.abspath(a.keep) if a.keep else None
    # the pictures of the runs that differ stay where the report names them: --keep DIR, else .ci/menusim/same_host-last (emptied at each start)
    pics = keep or os.path.join(TOOL, ".ci", "menusim", "same_host-last")
    if not keep:
        shutil.rmtree(pics, ignore_errors=True)
    try:
        # one build per tree, before anything runs side by side (a run of the first key file's first run)
        for side, t in (("before", before), ("after", after)):
            d = os.path.join(W, "build-" + side)
            lines = play(t, {"opts": {}, "keys": "", "name": "build"}, modes[0], d, os.path.join(W, "work-build"), False, False, build=True)
            if lines[-1].startswith("end crash") or any(l.startswith("end crash") for l in lines):
                print(open(os.path.join(d, "log.txt"), errors="replace").read()[-3000:], file=sys.stderr)
                die("the host of %s does not build or start" % t)
        cache_dir = os.path.join(TOOL, ".ci", "menusim", "abcache")
        bkey = None if a.no_cache else tree_key(before)
        tkey = tools_key()

        def one(idx_job):
            idx, (r, m) = idx_job
            slot = os.path.join(W, "work-%d" % (idx % max(1, a.jobs)))
            base = os.path.join(W, "runs", "%s-%s-%s" % (r["file"][:-4], r["name"], m))
            ck = None
            if bkey:
                ck = hashlib.sha256(json.dumps([bkey, tkey, r["opts"], r["keys"], m, a.redraw_each], sort_keys=True).encode()).hexdigest()
                cf = os.path.join(cache_dir, ck + ".steps")
            if ck and os.path.exists(cf):
                la = [l for l in open(cf).read().split("\n") if l]
            else:
                la = play(before, r, m, base + "/before", slot + "-b", False, a.redraw_each)
                if ck and la and la[-1].startswith("end ") and not la[-1].startswith("end crash"):
                    os.makedirs(cache_dir, exist_ok=True)
                    open(cf + ".tmp%d" % os.getpid(), "w").write("\n".join(la) + "\n")
                    os.replace(cf + ".tmp%d" % os.getpid(), cf)
            lb = play(after, r, m, base + "/after", slot + "-a", False, a.redraw_each)
            diffs = compare(la, lb)
            text = []
            if diffs:
                da, db = base + "/before-shots", base + "/after-shots"
                play(before, r, m, da, slot + "-b", True, a.redraw_each)
                play(after, r, m, db, slot + "-a", True, a.redraw_each)
                da, db = [os.path.join(pics, os.path.relpath(x, os.path.join(W, "runs"))) for x in (da, db)]
                for src, dst in ((base + "/before-shots", da), (base + "/after-shots", db)):
                    shutil.copytree(src, dst, dirs_exist_ok=True)
                text = detail(diffs, da, db)
                crash = [l for l in la + lb if l.startswith("end crash") or l.startswith("# log tail")]
                text += crash[:4]
            if keep:
                kd = os.path.join(keep, "%s-%s-%s" % (r["file"][:-4], r["name"], m))
                os.makedirs(kd, exist_ok=True)
                open(os.path.join(kd, "before.steps"), "w").write("\n".join(la) + "\n")
                open(os.path.join(kd, "after.steps"), "w").write("\n".join(lb) + "\n")
            nsteps = len([l for l in lb if parse_step(l)])
            return r, m, nsteps, text

        bad = steps = 0
        with concurrent.futures.ThreadPoolExecutor(max_workers=max(1, a.jobs)) as ex:
            for r, m, n, text in ex.map(one, enumerate(jobs)):
                steps += n
                tag = "%s %s %s" % (r["file"], r["name"], m)
                if text:
                    bad += 1
                    for t in text:
                        print("DIFF %s: %s" % (tag, t))
                    print("DIFF %s: %d steps, %d differences" % (tag, n, len(text)))
                else:
                    print("SAME %s: %d steps" % (tag, n))
                sys.stdout.flush()
        print("same_host: %d runs, %d steps, %d runs with differences" % (len(jobs), steps, bad))
        return 1 if bad else 0
    finally:
        shutil.rmtree(W, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(main())
