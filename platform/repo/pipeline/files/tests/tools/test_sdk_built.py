#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""deliver.json names the SDK that was built, the pin's or a trial's (T279.1 D19; no network, no Vivado).

    python3 -I tests/tools/test_sdk_built.py

Works in a copy of the working tree. A fake SDK release (SHA256SUMS and a tarball with a VERSION) stands in for the download.
  S0  tools/sdk_pin.py <release> writes sdk.pin from the fake release
  S1  [sdk] release empty:  tools/sdk_pin.py --fetch unpacks the pin's SDK, .sdk/BUILT.json names the pin's release
  S2  [sdk] release = a trial: --fetch unpacks the trial, BUILT.json names the trial (release, version, commit, tarball SHA-256, base_api)
  S4  --path follows the release the build wants, a failed --fetch leaves no BUILT.json or CURRENT
  S3  ci/lane.sh <core> deliver with the trial set: deliver.json's "sdk" is the trial's, not sdk.pin's
"""
import hashlib
import io
import json
import os
import re
import shutil
import subprocess
import sys
import tarfile
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
fails = 0


def check(ok, what):
    global fails
    print("%s %s" % ("ok  " if ok else "FAIL", what))
    if not ok:
        fails += 1


def make_release(version, commit, rel_dir, base_api="4.1"):
    """rel_dir/SHA256SUMS and rel_dir/trx64-sdk-<version>.tar.gz whose VERSION says <commit>"""
    os.makedirs(rel_dir)
    name = "trx64-sdk-%s.tar.gz" % version
    ver = "sdk %s\ncommit %s\nbase_api %s\nabi_major 4\napi_headers_sha256 aa\nbase_archive_sha256 bb\n" % (version, commit, base_api)
    with tarfile.open(os.path.join(rel_dir, name), "w:gz") as t:
        data = ver.encode()
        ti = tarfile.TarInfo("trx64-sdk-%s/VERSION" % version)
        ti.size = len(data)
        t.addfile(ti, io.BytesIO(data))
    sha = hashlib.sha256(open(os.path.join(rel_dir, name), "rb").read()).hexdigest()
    open(os.path.join(rel_dir, "SHA256SUMS"), "w").write("%s  %s\n" % (sha, name))
    return name, sha


t = tempfile.mkdtemp(prefix="sdkbuilt-")
try:
    w = os.path.join(t, "repo")
    os.makedirs(w)
    ls = subprocess.run(["git", "ls-files", "--cached", "--others", "--exclude-standard", "-z"], cwd=ROOT, capture_output=True).stdout
    for f in ls.split(b"\0"):
        if f and os.path.exists(os.path.join(ROOT, f.decode())):
            dst = os.path.join(w, f.decode())
            os.makedirs(os.path.dirname(dst), exist_ok=True)
            shutil.copy2(os.path.join(ROOT, f.decode()), dst)
    subprocess.run("git init -q && git add -A && git -c user.name=t -c user.email=t@t commit -q -m t", shell=True, cwd=w, check=True)

    pin_rel, trial_rel = "sdk-1.0.0-aaaaaaaa", "sdk-1.0.1-bbbbbbbb"
    rels = os.path.join(t, "releases")
    pname, psha = make_release("1.0.0", "aaaaaaaa", os.path.join(rels, pin_rel))
    tname, tsha = make_release("1.0.1", "bbbbbbbb", os.path.join(rels, trial_rel), base_api="4.2")
    # a sitecustomize in front of the script: the download is a copy from the fake releases
    sc = os.path.join(t, "site")
    os.makedirs(sc)
    open(os.path.join(sc, "fakedl.py"), "w").write(
        "import shutil, sys\n"
        "def install(m):\n"
        "    m.download = lambda repo, release, name, dest: shutil.copy(%r + '/' + release + '/' + name, dest)\n" % rels)
    runner = os.path.join(t, "run_pin.py")
    open(runner, "w").write(
        "import sys; sys.path.insert(0, %r); sys.path.insert(0, %r)\n"
        "import sdk_pin, fakedl; fakedl.install(sdk_pin); sys.exit(sdk_pin.main(sys.argv[1:]))\n" % (sc, os.path.join(w, "tools")))

    def pin_cmd(*args):
        return subprocess.run([sys.executable, runner] + list(args), cwd=w, capture_output=True, text=True)

    r = pin_cmd(pin_rel)      # the real writer of sdk.pin, from the fake release
    check(r.returncode == 0 and "sdk_release=%s" % pin_rel in open(os.path.join(w, "sdk.pin")).read(), "S0 tools/sdk_pin.py <release> writes sdk.pin (exit %d)" % r.returncode)

    def fetch():
        shutil.rmtree(os.path.join(w, ".sdk"), ignore_errors=True)
        return subprocess.run([sys.executable, runner, "--fetch"], cwd=w, capture_output=True, text=True)

    def built():
        return json.load(open(os.path.join(w, ".sdk", "BUILT.json")))

    r = fetch()
    b = built() if r.returncode == 0 else {}
    check(r.returncode == 0 and b.get("sdk_release") == pin_rel and b.get("sdk_tarball_sha256") == psha and b.get("source_commit") == "aaaaaaaa",
          "S1 no trial: BUILT.json names the pin's release %s (exit %d)" % (pin_rel, r.returncode))

    toml = open(os.path.join(w, "trx64.toml")).read()
    open(os.path.join(w, "trx64.toml"), "w").write(toml.replace('release = ""', 'release = "%s"' % trial_rel, 1))
    r = fetch()
    b = built() if r.returncode == 0 else {}
    check(r.returncode == 0 and b.get("sdk_release") == trial_rel and b.get("sdk_version") == "1.0.1" and b.get("source_commit") == "bbbbbbbb"
          and b.get("sdk_tarball_sha256") == tsha and b.get("base_api") == "4.2" and b.get("sdk_repository") == "trx64-mc/sdk-foundation",
          "S2 trial: BUILT.json names the trial %s, not %s (exit %d)" % (trial_rel, pin_rel, r.returncode))

    # S4: --path follows the wanted release; a failed fetch leaves nothing usable
    r = pin_cmd("--path")
    check(r.returncode == 0, "S4 --path after the trial's fetch (exit %d)" % r.returncode)
    open(os.path.join(w, "trx64.toml"), "w").write(toml)          # trial removed: the pin is wanted, .sdk holds the trial
    r = pin_cmd("--path")
    check(r.returncode != 0 and "run tools/sdk_pin.py --fetch" in (r.stdout + r.stderr), "S4 --path fails when .sdk holds another release than the build wants")
    shutil.rmtree(os.path.join(rels, pin_rel))
    r = pin_cmd("--fetch")
    check(r.returncode != 0 and not os.path.exists(os.path.join(w, ".sdk", "BUILT.json")) and not os.path.exists(os.path.join(w, ".sdk", "CURRENT")),
          "S4 a failed --fetch leaves neither BUILT.json nor CURRENT")
    open(os.path.join(w, "trx64.toml"), "w").write(toml.replace('release = ""', 'release = "%s"' % trial_rel, 1))
    r = fetch()

    # S3: deliver with a fake entry and a fake package, the trial set
    cid = sorted(d for d in os.listdir(os.path.join(w, "cores")) if os.path.isfile(os.path.join(w, "cores", d, "core.toml")))[0]
    for n in (cid, cid + "_100t"):                 # both FPGA parts (MultiCore T53); a core for the 50T alone does not look at the second
        e = os.path.join(t, "bits", n + "-0123456789abcdef")
        os.makedirs(e)
        open(os.path.join(e, "DONE"), "w").write("fake\n")
        open(os.path.join(e, n + ".bit"), "wb").write(b"bit")
    hand = os.path.join(t, "handoff")
    os.makedirs(os.path.join(hand, "deliver-" + cid))
    for n in (cid + ".cor", cid + "_100T.cor", cid + ".elf"):
        open(os.path.join(hand, "deliver-" + cid, n), "wb").write(b"x")
    env = dict(os.environ, CI_HANDOFF=hand, CI_BIT_CACHE=os.path.join(t, "bits"))
    r = subprocess.run(["bash", "ci/lane.sh", cid, "deliver"], cwd=w, env=env, capture_output=True, text=True)
    try:
        dj = json.load(open(os.path.join(hand, "deliver-" + cid, "deliver.json")))
    except (OSError, ValueError):
        dj = {"sdk": {}}
        print(r.stdout[-800:], r.stderr[-800:])
    s = dj["sdk"]
    check(r.returncode == 0 and s.get("sdk_release") == trial_rel and s.get("source_commit") == "bbbbbbbb" and s.get("sdk_tarball_sha256") == tsha
          and s.get("sdk_version") == "1.0.1",
          "S3 deliver.json names the built SDK %s, not the pin's %s (exit %d)" % (s.get("sdk_release"), pin_rel, r.returncode))
finally:
    shutil.rmtree(t, ignore_errors=True)
print("test_sdk_built: PASS" if not fails else "test_sdk_built: %d FAIL" % fails)
sys.exit(1 if fails else 0)
