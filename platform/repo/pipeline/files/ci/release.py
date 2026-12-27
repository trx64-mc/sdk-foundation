#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""The fork's own pre-releases (T279.1 D9, P-7; the form of MultiCore's hand-over contract §1-2).

    python3 ci/release.py prerelease DIR...     one pre-release per deliver-<id> folder (ci/lane.sh deliver): <id>.cor, <id>_100T.cor when
                                                the core is built for the XC7A100T too (deliver.json bitstream_100t, MultiCore T53), manifest.json and SHA256SUMS;
                                                prints tag=<tag> lines. A DIR that holds deliver.json is one such folder, else each of its
                                                subfolders that holds one is (core_dirs); none at all is an error
    python3 ci/release.py cleanup               deletes the pre-releases <prefix><id>-<sha8> of each core but the newest
                                                [releases] keep_prereleases (release and tag); a tag release and a bitstream entry are kept

The tag is <prefix><id>-<sha8>; a tag v<x.y.z> gives <prefix><id>-v<x.y.z>. manifest.json: "version" (the .cor's own: x.y.z on a tag, else x.y.z-dev+<sha8> of core.toml's version),
core, name, commit, ref, source repository, tag, every file with its SHA-256 and size, the bitstream entry and the SDK; "template": true and a first
line in the release text while the core is the example unchanged under a new name (tools/trx64cfg.py template_unchanged, T321 S8). The releases repository
is [releases] repository (empty: this one; another one needs BUILDS_TOKEN). env: GITHUB_SHA, GITHUB_REF_NAME, GITHUB_REF_TYPE,
GITHUB_REPOSITORY, the token.
"""
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.join(ROOT, "tools"))
import ghrel  # noqa: E402
import trx64cfg  # noqa: E402


def die(msg):
    raise SystemExit("release: " + msg)


def target():
    cfg = trx64cfg.load(strict=True)[0]["releases"]
    src = os.environ.get("GITHUB_REPOSITORY") or die("no GITHUB_REPOSITORY")
    return cfg["repository"] or src, cfg["tag_prefix"], cfg["keep_prereleases"], src


def core_dirs(args):
    """The deliver-<id> folders. actions/download-artifact with a pattern puts a single matching artifact straight into its path and several
    into one subfolder each, so a fork with one core has deliver.json in the path itself."""
    out = []
    for a in args:
        if os.path.isfile(os.path.join(a, "deliver.json")):
            out.append(a)
        elif os.path.isdir(a):
            out += [os.path.join(a, n) for n in sorted(os.listdir(a)) if os.path.isfile(os.path.join(a, n, "deliver.json"))]
    return out or die("no deliver.json in %s or its subfolders" % " ".join(args))


def prerelease(dirs):
    repo, prefix, _, src = target()
    sha = os.environ.get("GITHUB_SHA") or subprocess.run(["git", "-C", ROOT, "rev-parse", "HEAD"], capture_output=True, text=True).stdout.strip()
    ref, ref_type = os.environ.get("GITHUB_REF_NAME", ""), os.environ.get("GITHUB_REF_TYPE", "branch")
    tv = re.match(r"^v(\d+\.\d+\.\d+)$", ref) if ref_type == "tag" else None
    api = ghrel.Api(repo)
    if not api.token:
        die("no token for %s" % repo)
    for d in core_dirs(dirs):
        dj = json.load(open(os.path.join(d, "deliver.json")))
        cid = dj["core"]
        if dj["commit"] != sha:
            die("%s was built from %s, this run is %s" % (d, dj["commit"][:8], sha[:8]))
        tag = "%s%s-%s" % (prefix, cid, "v" + tv.group(1) if tv else sha[:8])
        version = dj["version"]
        with tempfile.TemporaryDirectory() as td:
            cor = os.path.join(td, cid + ".cor")
            shutil.copy(os.path.join(d, cid + ".cor"), cor)
            files = {cid + ".cor": cor}
            b100 = dj.get("bitstream_100t")
            if b100:
                files[cid + "_100T.cor"] = os.path.join(td, cid + "_100T.cor")
                shutil.copy(os.path.join(d, cid + "_100T.cor"), files[cid + "_100T.cor"])
            man = {"version": version, "core": cid, "name": dj["name"], "commit": sha, "ref": ref,
                   "source": src, "tag": tag, "bitstream": dj["bitstream"], "sdk": dj["sdk"],
                   "files": {n: {"sha256": ghrel.sha256_file(p), "size": os.path.getsize(p)} for n, p in sorted(files.items())}}
            if b100:
                man["bitstream_100t"] = b100
            tmpl = cid != "example" and trx64cfg.template_unchanged(cid)
            if tmpl:
                man["template"] = True
            mp = os.path.join(td, "manifest.json")
            with open(mp, "w") as f:
                json.dump(man, f, indent=2, sort_keys=True)
                f.write("\n")
            files["manifest.json"] = mp
            body = ("Unchanged example: `%s` is core-example's example core under a new name (core.toml `template`); it shows the example's "
                    "test picture.\n\n" % cid if tmpl else "") + \
                   ("%s of core `%s` (%s %s) from commit `%s` of %s, made by its pipeline: %s, manifest.json, "
                    "SHA256SUMS. Bitstream entry `%s`, SDK %s." % (
                        "Release" if tv else "Pre-release", cid, dj["name"], version, sha[:8], src, ", ".join(sorted(n for n in files if n.endswith(".cor"))),
                        dj["bitstream"]["entry"] + ("` and `" + b100["entry"] if b100 else ""), dj["sdk"].get("sdk_release", "?")))
            if b100:
                body += ("\n\n`%s.cor` is for the XC7A50T, `%s_100T.cor` for the XC7A100T: the same core, one commit, one version. F8 System of host 0.4.0 shows the board's "
                         "FPGA. On the card the file is always `%s.cor`." % (cid, cid, cid))
            try:
                # a tag v<x.y.z> is a full release: the registry takes full releases only (MultiCore T239.4.5 D15); every other build is a pre-release
                api.publish(tag, sha, files, body, prerelease=not tv)
            except ghrel.Error as e:
                die(str(e))
        print("tag=%s" % tag)
    return 0


def cleanup():
    repo, prefix, keep, _ = target()
    api = ghrel.Api(repo)
    cores = trx64cfg.load(strict=True)[0]["fork"]["cores"]
    for cid in cores:
        pat = re.compile(r"^%s%s-[0-9a-f]{8}$" % (re.escape(prefix), re.escape(cid)))
        mine = sorted((r for r in api.releases() if pat.match(r.get("tag_name", "")) and r.get("prerelease") and not r.get("draft")),
                      key=lambda r: r.get("published_at") or "", reverse=True)
        for r in mine[keep:]:
            api.delete(r)
            print("release: deleted %s (%s)" % (r["tag_name"], r.get("published_at")))
        print("release: %s: %d pre-releases kept" % (cid, min(len(mine), keep)))
    return 0


def main(argv):
    if len(argv) >= 2 and argv[0] == "prerelease":
        return prerelease(argv[1:])
    if argv == ["cleanup"]:
        return cleanup()
    raise SystemExit(__doc__)


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
