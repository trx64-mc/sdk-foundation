#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""The SDK by pin (T279.1 D7, P-3): sdk.pin names one SDK release of trx64-mc/sdk-foundation with every hash; nothing of the SDK is in git.

    python3 tools/sdk_pin.py <release>     write sdk.pin from the release (e.g. sdk-0.6.3-3b30599c): download the tarball, check it
                                           against the release's SHA256SUMS, unpack it and take sdk_version, source_commit, base_api,
                                           abi_major, api_headers_sha256 and base_archive_sha256 from its VERSION
    python3 tools/sdk_pin.py --fetch       download the pinned tarball (or take .sdk/<tarball> when its SHA-256 is the pin's), check it and
                                           unpack it into .sdk/trx64-sdk-<version>/; its VERSION must equal the pin
    python3 tools/sdk_pin.py --built       print .sdk/BUILT.json: the SDK the last --fetch unpacked (the pin's, or the trial's), as deliver.json names it
    python3 tools/sdk_pin.py --path        print the unpacked SDK's folder (after --fetch)

trx64.toml [sdk] release, when set, replaces the pin's release for --fetch (a fork trying a newer SDK before it moves sdk.pin): its
tarball is checked against that release's SHA256SUMS only, and the run says so. The releases live in the repository sdk_repository
(trx64-mc/sdk-foundation, the SDK's home since MultiCore T334; before it MultiCore's builds repository); the download is anonymous (public assets).
"""
import hashlib
import json
import os
import shutil
import sys
import tarfile
import tempfile
import urllib.request

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
sys.path.insert(0, HERE)
import trx64cfg  # noqa: E402

PIN = os.path.join(ROOT, "sdk.pin")
SDKDIR = os.path.join(ROOT, ".sdk")
DEFAULT_REPO = "trx64-mc/sdk-foundation"
KEYS = ["sdk_version", "sdk_release", "sdk_repository", "sdk_tarball", "sdk_tarball_sha256", "source_commit", "base_api", "abi_major",
        "api_headers_sha256", "base_archive_sha256"]
# VERSION's key -> the pin's
FROM_VERSION = {"sdk": "sdk_version", "commit": "source_commit", "base_api": "base_api", "abi_major": "abi_major",
                "api_headers_sha256": "api_headers_sha256", "base_archive_sha256": "base_archive_sha256"}


def die(msg):
    raise SystemExit("sdk_pin: " + msg)


def read_pin():
    if not os.path.exists(PIN):
        die("no sdk.pin")
    pin = {}
    for line in open(PIN):
        line = line.strip()
        if line and not line.startswith("#") and "=" in line:
            k, _, v = line.partition("=")
            pin[k.strip()] = v.strip()
    missing = [k for k in KEYS if not pin.get(k)]
    if missing:
        die("sdk.pin lacks %s" % ", ".join(missing))
    return pin


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for b in iter(lambda: f.read(1 << 20), b""):
            h.update(b)
    return h.hexdigest()


def download(repo, release, name, dest):
    url = "https://github.com/%s/releases/download/%s/%s" % (repo, release, name)
    req = urllib.request.Request(url, headers={"User-Agent": "trx64-core-example"})
    try:
        with urllib.request.urlopen(req, timeout=120) as r, open(dest, "wb") as f:
            shutil.copyfileobj(r, f)
    except Exception as e:  # noqa: BLE001 - every failure is the same answer: no file
        die("cannot download %s: %s" % (url, e))


def sums(path):
    res = {}
    for line in open(path):
        f = line.split()
        if len(f) == 2:
            res[f[1].lstrip("*")] = f[0]
    return res


def unpack(tgz, version, dest_parent):
    top = "trx64-sdk-%s" % version
    with tarfile.open(tgz) as t:
        names = t.getnames()
        if not names or any(not (n == top or n.startswith(top + "/")) for n in names):
            die("%s does not unpack to %s/ alone" % (os.path.basename(tgz), top))
        if any(os.path.isabs(n) or ".." in n.split("/") for n in names):
            die("%s holds an absolute or .. path" % os.path.basename(tgz))
        shutil.rmtree(os.path.join(dest_parent, top), ignore_errors=True)
        try:
            t.extractall(dest_parent, filter="data")
        except TypeError:           # Python before 3.12: the checks above are the filter
            t.extractall(dest_parent)
    return os.path.join(dest_parent, top)


def version_file(sdk):
    v = {}
    for line in open(os.path.join(sdk, "VERSION")):
        k, _, val = line.strip().partition(" ")
        v[k] = val.strip()
    return v


def tarball_name(tgz_names):
    t = [n for n in tgz_names if n.startswith("trx64-sdk-") and n.endswith(".tar.gz")]
    if len(t) != 1:
        die("the release lists %d SDK tarballs in SHA256SUMS: %s" % (len(t), ", ".join(t) or "none"))
    return t[0]


def pin_release(release, repo):
    w = tempfile.mkdtemp(prefix="sdkpin-")
    try:
        download(repo, release, "SHA256SUMS", os.path.join(w, "SHA256SUMS"))
        s = sums(os.path.join(w, "SHA256SUMS"))
        name = tarball_name(s)
        tgz = os.path.join(w, name)
        download(repo, release, name, tgz)
        got = sha256(tgz)
        if got != s[name]:
            die("%s has sha256 %s, the release's SHA256SUMS says %s" % (name, got, s[name]))
        ver = name[len("trx64-sdk-"):-len(".tar.gz")]
        v = version_file(unpack(tgz, ver, w))
        if v.get("sdk") != ver:
            die("%s's VERSION says sdk %s" % (name, v.get("sdk")))
        pin = {"sdk_release": release, "sdk_repository": repo, "sdk_tarball": name, "sdk_tarball_sha256": got}
        for vk, pk in FROM_VERSION.items():
            if not v.get(vk):
                die("%s's VERSION has no %s" % (name, vk))
            pin[pk] = v[vk]
        lines = ["# The TRX64 SDK this repository builds against (T279.1 D7). Written by tools/sdk_pin.py %s; not edited by hand." % release,
                 "# tools/sdk_pin.py --fetch downloads the tarball, checks its SHA-256 and unpacks it into .sdk/ (not in git); the build checks",
                 "# the unpacked VERSION against every value below. An upstream release moves this file; a fork does not touch it."]
        lines += ["%s=%s" % (k, pin[k]) for k in KEYS]
        open(PIN, "w").write("\n".join(lines) + "\n")
        print("sdk.pin: %s (%s, commit %s, base API %s, ABI %s), tarball sha256 %s" % (release, name, pin["source_commit"], pin["base_api"],
                                                                                    pin["abi_major"], got))
    finally:
        shutil.rmtree(w, ignore_errors=True)


BUILT = os.path.join(SDKDIR, "BUILT.json")
CURRENT = os.path.join(SDKDIR, "CURRENT")


def wanted_release(pin):
    """the release the build asks for: trx64.toml [sdk] release (a trial), else the pin's"""
    return trx64cfg.load(strict=True)[0]["sdk"]["release"] or pin["sdk_release"]


def write_built(release, repo, tarball, sha, sdk):
    """What was unpacked, for deliver.json, the manifest and the registry entry: the SDK that is built, the pin's or a trial's.
    Written before CURRENT, so a CURRENT always has its BUILT.json."""
    v = version_file(sdk)
    built = {"sdk_version": v["sdk"], "sdk_release": release, "sdk_repository": repo, "sdk_tarball": tarball,
             "sdk_tarball_sha256": sha, "source_commit": v["commit"], "base_api": v["base_api"], "abi_major": v["abi_major"]}
    with open(BUILT, "w") as f:
        json.dump(built, f, indent=2, sort_keys=True)
        f.write("\n")
    open(CURRENT, "w").write(sdk + "\n")


def check_version(sdk, name, version):
    v = version_file(sdk)
    if v.get("sdk") != version:
        die("%s's VERSION says sdk %s" % (name, v.get("sdk")))
    for vk in FROM_VERSION:
        if not v.get(vk):
            die("%s's VERSION has no %s" % (name, vk))
    return v


def fetch():
    pin = read_pin()
    cfg, _ = trx64cfg.load(strict=True)
    over = cfg["sdk"]["release"]
    os.makedirs(SDKDIR, exist_ok=True)
    for p in (BUILT, CURRENT):          # a failed fetch leaves no SDK that looks usable
        if os.path.exists(p):
            os.remove(p)
    if over and over != pin["sdk_release"]:
        print("sdk_pin: trx64.toml [sdk] release = %s replaces the pin's %s: checked against that release's SHA256SUMS only" % (over, pin["sdk_release"]))
        download(pin["sdk_repository"], over, "SHA256SUMS", os.path.join(SDKDIR, "SHA256SUMS." + over))
        s = sums(os.path.join(SDKDIR, "SHA256SUMS." + over))
        name = tarball_name(s)
        tgz = os.path.join(SDKDIR, name + "." + over)
        if not (os.path.exists(tgz) and sha256(tgz) == s[name]):
            download(pin["sdk_repository"], over, name, tgz)
        if sha256(tgz) != s[name]:
            die("%s of %s does not match its SHA256SUMS" % (name, over))
        ver = name[len("trx64-sdk-"):-len(".tar.gz")]
        sdk = unpack(tgz, ver, SDKDIR)
        check_version(sdk, name, ver)
        write_built(over, pin["sdk_repository"], name, s[name], sdk)
        print("SDK %s in %s (override)" % (over, sdk))
        return 0
    tgz = os.path.join(SDKDIR, pin["sdk_tarball"])
    if not (os.path.exists(tgz) and sha256(tgz) == pin["sdk_tarball_sha256"]):
        download(pin["sdk_repository"], pin["sdk_release"], pin["sdk_tarball"], tgz)
    got = sha256(tgz)
    if got != pin["sdk_tarball_sha256"]:
        die("%s has sha256 %s, sdk.pin wants %s" % (tgz, got, pin["sdk_tarball_sha256"]))
    sdk = unpack(tgz, pin["sdk_version"], SDKDIR)
    v = version_file(sdk)
    for vk, pk in FROM_VERSION.items():
        if v.get(vk) != pin[pk]:
            die("%s/VERSION has %s %r, sdk.pin's %s is %r" % (sdk, vk, v.get(vk), pk, pin[pk]))
    write_built(pin["sdk_release"], pin["sdk_repository"], pin["sdk_tarball"], got, sdk)
    print("SDK %s (%s, commit %s) in %s" % (pin["sdk_version"], pin["sdk_release"], pin["source_commit"], sdk))
    return 0


def read_built():
    if not os.path.exists(BUILT):
        die("no SDK unpacked: run tools/sdk_pin.py --fetch")
    return json.load(open(BUILT))


def main(argv):
    if argv == ["--fetch"]:
        return fetch()
    if argv == ["--built"]:
        print(json.dumps(read_built(), indent=2, sort_keys=True))
        return 0
    if argv == ["--path"]:
        b = read_built()
        if not os.path.exists(CURRENT):
            die("no SDK unpacked: run tools/sdk_pin.py --fetch")
        want = wanted_release(read_pin())
        if b["sdk_release"] != want:
            die(".sdk holds %s, the build wants %s: run tools/sdk_pin.py --fetch" % (b["sdk_release"], want))
        print(open(CURRENT).read().strip())
        return 0
    if len(argv) in (1, 3) and not argv[0].startswith("-"):
        repo = DEFAULT_REPO
        if len(argv) == 3:
            if argv[1] != "--repository":
                raise SystemExit(__doc__)
            repo = argv[2]
        pin_release(argv[0], repo)
        return 0
    raise SystemExit(__doc__)


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
