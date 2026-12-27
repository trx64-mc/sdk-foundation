#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Bitstream entries by key (T279.1 P-5, D8, D9): an entry <id>-<key> (ci/keys.py) is the GitHub release <prefix>bit-<entry> with
<id>.bit, wns.txt, the reports, vivado.log.gz, key and SHA256SUMS. Vivado runs only for a key no release holds. <id> is a bitstream's name everywhere here:
a core's id for the XC7A50T, <id>_100t for the XC7A100T (MultiCore T53); an entry never holds a bitstream of the other part.

    python3 ci/bits.py where <entry>                         print "<repository> <tag>" of the release that holds it; exit 1 when none does
    python3 ci/bits.py missing                               print the JSON list of the bitstreams of trx64.toml's cores whose entry no release holds, and
                                                             {"<id>": "<entry>"} on a second line
    python3 ci/bits.py fetch <id> --out DIR                  DIR/<entry>/ from its release (every file checked against SHA256SUMS), then DONE
    python3 ci/bits.py stage <id> --build B --to DIR [--entry E]
                                                             DIR/<entry>/ from tools/build_core.sh's output folder B (what publish takes);
                                                             --entry: the dispatcher's entry (a machine without the code-hash libraries)
    python3 ci/bits.py publish --dir DIR [--sha C] [--allow-empty]
                                                             every DIR/<entry>/ as its release: its key file must be this tree's entry, the
                                                             bitstream there, WNS not negative. Nothing in DIR (every Vivado build failed): a message and
                                                             rc 1; with --allow-empty (the pipeline) the same message and rc 0, so the lanes of the cores
                                                             that need no new bitstream go on and the lane that lacks one is red at its own fetch

The releases are searched in [releases] repository (empty: this repository) with [releases] tag_prefix. publish writes to [releases] repository only.
"""
import gzip
import json
import os
import re
import shutil
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.join(ROOT, "tools"))
import ghrel  # noqa: E402
import keys  # noqa: E402
import trx64cfg  # noqa: E402

ENTRY_RE = re.compile(r"^([a-z][a-z0-9_]{1,23}(?:_100t)?)-([0-9a-f]{16})$")
REPORTS = ["timing.rpt", "utilization.rpt", "route_status.rpt", "wns.txt"]
# Vivado's header lines that name the machine and the folder it ran in (the log's "# Running On", "# Current directory", a report's "| Host"):
# an entry is published, so stage keeps their label and leaves the value out (T321 review; the builder filters a failed build's logs the same way)
HEADER = re.compile(rb"^(\s*#\s*Running On|\s*#\s*Current directory|\s*\|\s*Host)\b")


def redact(line):
    m = HEADER.match(line)
    if not m:
        return line
    body = line.rstrip(b"\r\n")
    return m.group(1) + b": <redacted>" + line[len(body):]


def copy_redacted(src, dst, gz=False):
    with open(src, "rb") as i, (gzip.open(dst, "wb") if gz else open(dst, "wb")) as o:
        for line in i:
            o.write(redact(line))


def check_part(bit, target):
    """A 100T entry needs the 100T's IDCODE; a 50T entry refuses a bitstream that says 100T."""
    want, got = trx64cfg.split_target(target)[1], trx64cfg.part_of_bit(open(bit, "rb").read())
    if got != want and (got or want != "t50"):
        raise SystemExit("bits: %s is a bitstream of %s, %s wants %s" % (bit, got or "no known part", target, want))


def own_repo():
    r = os.environ.get("GITHUB_REPOSITORY")
    if r:
        return r
    url = subprocess.run(["git", "-C", ROOT, "remote", "get-url", "origin"], capture_output=True, text=True).stdout.strip()
    m = re.search(r"github\.com[:/]([^/:]+/[^/]+?)(\.git)?$", url)
    if not m:
        raise SystemExit("bits: no GITHUB_REPOSITORY and origin %r is no GitHub repository" % url)
    return m.group(1)


def places():
    """[(repository, tag prefix)] in search order; the first is where publish writes."""
    cfg = trx64cfg.load(strict=True)[0]["releases"]
    mine = (cfg["repository"] or own_repo(), cfg["tag_prefix"])
    return [mine]


def where(entry):
    for repo, prefix in places():
        rel = ghrel.Api(repo).release("%sbit-%s" % (prefix, entry))
        if rel and not rel.get("draft"):
            return repo, rel
    return None, None


def missing_msg(cid, entry):
    tags = ", ".join("%s in %s" % ("%sbit-%s" % (p, entry), r) for r, p in places())
    host = trx64cfg.load(strict=True)[0]["vivado"]["host"]
    msg = "no bitstream for %s: no release %s." % (entry, tags)
    if host == "none":
        msg += (" Vivado host is none (trx64.toml [vivado] host): build it on a machine with your vivado-env image and publish it -"
                " tools/build_local.sh %s --publish%s (docs/upstream/build-local.md) - or set host to local or ephemeral"
                " (docs/upstream/runner-local.md, docs/upstream/runner-ephemeral.md)." % (trx64cfg.split_target(cid)[0], " --part t100" if trx64cfg.split_target(cid)[1] == "t100" else ""))
    elif host == "builder":
        msg += (" Vivado host is builder: the maintainer's builder did not publish it (the commit's statuses builder/bits-%s and"
                " builder/order say why; docs/upstream/pipeline.md)." % cid)
    else:
        msg += " Vivado host is %s: the Vivado job of this run did not publish it (see its log)." % host
    return msg


def cmd_fetch(cid, out):
    entry = keys.entry(cid)
    repo, rel = where(entry)
    if not rel:
        raise SystemExit("LANE RED: %s: %s" % (cid, missing_msg(cid, entry)))
    d = os.path.join(out, entry)
    if os.path.exists(os.path.join(d, "DONE")) and os.path.exists(os.path.join(d, cid + ".bit")):
        print("bits: %s restored from the cache" % entry)
    else:
        shutil.rmtree(d, ignore_errors=True)
        ghrel.Api(repo).download(rel, d)
        open(os.path.join(d, "DONE"), "w").write(rel["tag_name"] + "\n")
    print("bits: %s from %s %s: %s" % (entry, repo, rel["tag_name"], open(os.path.join(d, "wns.txt")).read().strip()
                                       if os.path.exists(os.path.join(d, "wns.txt")) else "no wns.txt"))
    print("entry=%s" % entry)
    return 0


def cmd_stage(cid, build, to, entry=None):
    if entry is None:
        entry = keys.entry(cid)
    m = ENTRY_RE.match(entry)
    if not m or m.group(1) != cid:
        raise SystemExit("bits: %r is no entry of %s" % (entry, cid))
    bit = os.path.join(build, cid + ".bit")
    if not os.path.isfile(bit) or not os.path.getsize(bit):
        raise SystemExit("bits: no %s" % bit)
    check_part(bit, cid)
    d = os.path.join(to, entry)
    shutil.rmtree(d, ignore_errors=True)
    os.makedirs(d)
    shutil.copy(bit, d)
    for f in REPORTS:
        if os.path.exists(os.path.join(build, f)):
            copy_redacted(os.path.join(build, f), os.path.join(d, f))
    log = os.path.join(build, "vivado.log")
    if os.path.exists(log):
        copy_redacted(log, os.path.join(d, "vivado.log.gz"), gz=True)
    sha = subprocess.run(["git", "-C", ROOT, "rev-parse", "HEAD"], capture_output=True, text=True).stdout.strip()
    open(os.path.join(d, "key"), "w").write("entry %s\ncommit %s\n" % (entry, sha))
    print("bits: staged %s in %s" % (entry, d))
    return 0


def wns_ok(d, cid):
    p = os.path.join(d, "wns.txt")
    if not os.path.exists(p):
        return False, "no wns.txt"
    parts = open(p).read().split()
    try:
        w = float(parts[1])
    except (IndexError, ValueError):
        return False, "wns.txt says %r" % " ".join(parts)
    return w >= 0, "WNS %s ns" % parts[1]


def cmd_publish(top, sha, allow_empty=False):
    if not os.path.isdir(top) or not any(ENTRY_RE.match(e) and os.path.isdir(os.path.join(top, e)) for e in os.listdir(top)):
        msg = "bits: nothing to publish: %s holds no <id>-<key> folder (every Vivado build of this run failed or left nothing)" % top
        if allow_empty:
            print(msg)
            return 0
        raise SystemExit(msg)
    repo, prefix = places()[0]
    api = ghrel.Api(repo)
    if not api.token:
        raise SystemExit("bits: no token for %s (GITHUB_TOKEN for this repository, BUILDS_TOKEN for another)" % repo)
    n = 0
    for entry in sorted(os.listdir(top)):
        d = os.path.join(top, entry)
        m = ENTRY_RE.match(entry)
        if not m or not os.path.isdir(d):
            continue
        cid = m.group(1)
        if not os.path.isfile(os.path.join(d, "key")):
            raise SystemExit("bits: %s has no key file" % entry)
        kv = dict(line.split(" ", 1) for line in open(os.path.join(d, "key")).read().splitlines() if " " in line)
        if kv.get("entry") != entry:
            raise SystemExit("bits: %s/key names %r" % (entry, kv.get("entry")))
        mine = keys.entry(cid)
        if mine != entry:
            raise SystemExit("bits: %s is not this tree's entry of %s (%s)" % (entry, cid, mine))
        ok, why = wns_ok(d, cid)
        if not ok:
            raise SystemExit("bits: %s: timing not met (%s): not published" % (entry, why))
        files = {f: os.path.join(d, f) for f in sorted(os.listdir(d)) if f not in ("SHA256SUMS", "DONE")}
        if cid + ".bit" not in files:
            raise SystemExit("bits: %s holds no %s.bit" % (entry, cid))
        check_part(files[cid + ".bit"], cid)
        body = ("Bitstream entry `%s` of core `%s`, %s, built from commit `%s` (%s). Made by ci/bits.py publish; the pipeline fetches it "
                "by its key." % (entry, cid, why, kv.get("commit", "?"), sha or "?"))
        api.publish("%sbit-%s" % (prefix, entry), sha or kv.get("commit"), files, body, prerelease=True)
        n += 1
    if not n:
        raise SystemExit("bits: no <id>-<key> folder in %s" % top)
    return 0


def cmd_missing():
    cfg = trx64cfg.load(strict=True)[0]
    ents = {c: keys.entry(c, image=cfg["vivado"]["image"]) for c in keys.all_targets(cfg)}
    miss = [c for c, e in sorted(ents.items()) if where(e)[1] is None]
    print(json.dumps(miss))
    print(json.dumps(ents, sort_keys=True))
    return 0


def opt(argv, name, default=None):
    if name in argv:
        i = argv.index(name)
        return argv[i + 1]
    return default


def main(argv):
    try:
        if len(argv) == 2 and argv[0] == "where":
            repo, rel = where(argv[1])
            if not rel:
                return 1
            print(repo, rel["tag_name"])
            return 0
        if argv == ["missing"]:
            return cmd_missing()
        if len(argv) >= 2 and argv[0] == "fetch" and opt(argv, "--out"):
            return cmd_fetch(argv[1], opt(argv, "--out"))
        if len(argv) >= 2 and argv[0] == "stage" and opt(argv, "--build") and opt(argv, "--to"):
            return cmd_stage(argv[1], opt(argv, "--build"), opt(argv, "--to"), opt(argv, "--entry"))
        if argv and argv[0] == "publish" and opt(argv, "--dir"):
            return cmd_publish(opt(argv, "--dir"), opt(argv, "--sha"), "--allow-empty" in argv)
    except ghrel.Error as e:
        raise SystemExit("bits: %s" % e)
    raise SystemExit(__doc__)


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
