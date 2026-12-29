#!/usr/bin/env python3
"""T303 D5: the SDK by pin - sdk.pin at the repository root names the one SDK release of the SDK foundation repository (trx64-mc/sdk-foundation) that our core lanes and the host lane build
against; nothing of the SDK is in git. The same file format and checks as the example repository's tools/sdk_pin.py (T279.1 D7), without its trial override.

    python3 tools/sdk_pin.py <release> [--repository R]
                          write sdk.pin from the release (e.g. sdk-0.6.3): download the tarball, check it against the release's SHA256SUMS, unpack it and take
                          sdk_version, source_commit, base_api, abi_major, api_headers_sha256 and base_archive_sha256 from its VERSION
    python3 tools/sdk_pin.py --fetch      download the pinned tarball (or take .sdk/<tarball> when its SHA-256 is the pin's), check it and unpack it into
                                          .sdk/trx64-sdk-<version>/; its VERSION must equal the pin
    python3 tools/sdk_pin.py --stage DIR  --fetch, then put the tarball and archives.sha256 (the SHA-256 of the base archives in its lib/, the list the app lanes
                                          link against, tools/sdk_core_app.sh SDK_ARCHIVES_REF) into DIR: what ci/lane.sh reads as $CI_HANDOFF/sdk
    python3 tools/sdk_pin.py --resolve    (T303 D10) the SDK release this run builds against: the newest complete `sdk-X.Y.Z` of the SDK foundation repository (trx64-mc/sdk-foundation) (find_newest: by
                                          version, not by date; no draft, no pre-release, its tarball and SHA256SUMS present) when it is newer than sdk.pin's sdk_version, else
                                          the one sdk.pin names; sdk.pin is the floor and the fallback when the repository cannot be read. Prints key=value lines (sdk_pin,
                                          sdk_pin_sha256, sdk_pin_source committed|newer|offline, sdk_pin_moved yes|no, sdk_pin_note); writes nothing
    python3 tools/sdk_pin.py --use RELEASE [SHA256]
                                          make this run's sdk.pin name RELEASE (the working tree only, no commit), checked against the tarball SHA-256 the dispatcher
                                          resolved; a RELEASE sdk.pin names already changes nothing
    python3 tools/sdk_pin.py --path       print the unpacked SDK's folder (after --fetch)
    python3 tools/sdk_pin.py --built      print .sdk/BUILT.json: the SDK the last --fetch unpacked

The releases live in the repository sdk_repository (the foundation repository, trx64-mc/sdk-foundation, T334 D3); the download is anonymous (public assets).
"""
import hashlib
import json
import os
import re
import shutil
import sys
import tarfile
import tempfile
import urllib.error
import urllib.parse
import urllib.request

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
PIN = os.path.join(ROOT, "sdk.pin")
SDKDIR = os.path.join(ROOT, ".sdk")
BUILT = os.path.join(SDKDIR, "BUILT.json")
CURRENT = os.path.join(SDKDIR, "CURRENT")
DEFAULT_REPO = "trx64-mc/sdk-foundation"
KEYS = ["sdk_version", "sdk_release", "sdk_repository", "sdk_tarball", "sdk_tarball_sha256", "source_commit", "base_api", "abi_major",
        "api_headers_sha256", "base_archive_sha256"]
API = "https://api.github.com"
RELEASE_TAG = re.compile(r"^sdk-(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)$")      # no leading zero (T321 M2)
# VERSION's key -> the pin's
FROM_VERSION = {"sdk": "sdk_version", "commit": "source_commit", "base_api": "base_api", "abi_major": "abi_major",
                "api_headers_sha256": "api_headers_sha256", "base_archive_sha256": "base_archive_sha256"}


def die(msg):
    raise SystemExit("sdk_pin: " + msg)


def read_pin(path=None):
    path = path or PIN
    if not os.path.exists(path):
        die("no sdk.pin")
    pin = {}
    for line in open(path):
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
    req = urllib.request.Request(url, headers={"User-Agent": "trx64-mc-sdk-pin"})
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
            res[f[1].lstrip("*").removeprefix("./")] = f[0]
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


def tarball_name(names):
    t = [n for n in names if n.startswith("trx64-sdk-") and n.endswith(".tar.gz")]
    if len(t) != 1:
        die("the release lists %d SDK tarballs in SHA256SUMS: %s" % (len(t), ", ".join(t) or "none"))
    return t[0]


def pin_text(release, pin):
    lines = ["# The TRX64 SDK our core lanes and the host lane build against (T303 D4, D5). Written by tools/sdk_pin.py %s; not edited by hand." % release,
             "# tools/sdk_pin.py --fetch downloads the tarball, checks its SHA-256 and unpacks it into .sdk/ (not in git); the build checks",
             "# the unpacked VERSION against every value below. The floor: a run builds against a newer published release when there is one (tools/sdk_pin.py --resolve, T303 D10)."]
    return "\n".join(lines + ["%s=%s" % (k, pin[k]) for k in KEYS]) + "\n"


def pin_release(release, repo, pin_path=None):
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
        open(pin_path or PIN, "w").write(pin_text(release, pin))
        print("sdk.pin: %s (%s, commit %s, base API %s, ABI %s), tarball sha256 %s" % (release, name, pin["source_commit"], pin["base_api"],
                                                                                    pin["abi_major"], got))
    finally:
        shutil.rmtree(w, ignore_errors=True)


def vtuple(v):
    m = re.match(r"^([0-9]+)\.([0-9]+)\.([0-9]+)", v or "")
    return tuple(int(x) for x in m.groups()) if m else (0, 0, 0)


def api_get(url, token=""):
    """(JSON, Link header) at an API address, None for a 404; a token that is refused (401, 403) is dropped (a public repository)"""
    for tok in ([token, ""] if token else [""]):
        hdr = {"Accept": "application/vnd.github+json", "User-Agent": "trx64-mc-sdk-pin"}
        if tok:
            hdr["Authorization"] = "Bearer " + tok
        try:
            with urllib.request.urlopen(urllib.request.Request(url, headers=hdr), timeout=30) as r:
                return json.load(r), r.headers.get("Link") or ""
        except urllib.error.HTTPError as e:
            if e.code == 404:
                return None
            if tok and e.code in (401, 403):
                continue
            raise


def sdk_tags(repo, api=API, token=""):
    """(T321 M2) the tags sdk-X.Y.Z of the SDK foundation repository (trx64-mc/sdk-foundation): git matching-refs lists every tag, where the releases list gives pages of 100 in no
    useful order (727 releases on 2026-12-17, the first 300 of which were all this read before)"""
    out, url = [], "%s/repos/%s/git/matching-refs/tags/sdk-" % (api, repo)
    while url:
        got = api_get(url, token)
        if got is None:
            break
        refs, link = got
        out += [r["ref"][len("refs/tags/"):] for r in refs if RELEASE_TAG.match(r.get("ref", "")[len("refs/tags/"):])]
        m = re.search(r'<([^>]+)>\s*;\s*rel="next"', link)
        url = m.group(1) if m else None
    return out


def release_of(repo, tag, api=API, token=""):
    """the release object of a tag, None when the tag has no published release"""
    got = api_get("%s/repos/%s/releases/tags/%s" % (api, repo, urllib.parse.quote(tag, safe="")), token)
    return None if got is None else got[0]


def newest_release(releases):
    """(tag, (x, y, z)) of the newest complete sdk-X.Y.Z among release objects (no draft, no pre-release; its tarball and SHA256SUMS among the assets), or None"""
    best = None
    for r in releases:
        m = RELEASE_TAG.match((r or {}).get("tag_name", ""))
        if not m or r.get("draft") or r.get("prerelease"):
            continue
        names = [a.get("name", "") for a in r.get("assets", [])]
        if "SHA256SUMS" not in names or "trx64-sdk-%s.%s.%s.tar.gz" % m.groups() not in names:
            continue
        v = tuple(int(x) for x in m.groups())
        if best is None or v > best[1]:
            best = (r["tag_name"], v)
    return best


def find_newest(repo, token="", tags=sdk_tags, release=release_of):
    """(T303 D10, T321 M2) (tag, (x, y, z)) of the newest complete release, or None: the tags sdk-X.Y.Z from the highest version down, the first whose
    release newest_release takes"""
    cands = sorted(((tuple(int(x) for x in RELEASE_TAG.match(t).groups()), t) for t in set(tags(repo, token=token)) if RELEASE_TAG.match(t)), reverse=True)
    for _, t in cands:
        best = newest_release([release(repo, t, token=token)])
        if best and best[0] == t:
            return best
    return None


def release_sums(repo, tag):
    w = tempfile.mkdtemp(prefix="sdkpin-")
    try:
        download(repo, tag, "SHA256SUMS", os.path.join(w, "SHA256SUMS"))
        return sums(os.path.join(w, "SHA256SUMS"))
    finally:
        shutil.rmtree(w, ignore_errors=True)


def resolve(pin, finder=find_newest, sums_of=release_sums, token=""):
    """T303 D10: the release this run builds against, as {sdk_pin, sdk_pin_sha256, sdk_pin_source, sdk_pin_moved, sdk_pin_note}; never raises: sdk.pin is the floor and the
    answer when the foundation repository cannot be read or has nothing newer"""
    repo = pin["sdk_repository"]
    base = {"sdk_pin": pin["sdk_release"], "sdk_pin_sha256": pin["sdk_tarball_sha256"], "sdk_pin_moved": "no"}
    try:
        best = finder(repo, token=token)
        if best is None:
            return dict(base, sdk_pin_source="committed", sdk_pin_note="the foundation repository lists no complete sdk-X.Y.Z release; sdk.pin %s stays" % pin["sdk_release"])
        tag, v = best
        if v <= vtuple(pin["sdk_version"]):
            return dict(base, sdk_pin_source="committed", sdk_pin_note="sdk.pin %s is the newest release (the repository's newest: %s)" % (pin["sdk_release"], tag))
        name = "trx64-sdk-%d.%d.%d.tar.gz" % v
        sha = sums_of(repo, tag).get(name)
        if not sha:
            return dict(base, sdk_pin_source="committed", sdk_pin_note="%s has no %s in its SHA256SUMS; sdk.pin %s stays" % (tag, name, pin["sdk_release"]))
        return {"sdk_pin": tag, "sdk_pin_sha256": sha, "sdk_pin_source": "newer", "sdk_pin_moved": "yes",
                "sdk_pin_note": "%s is newer than the committed sdk.pin %s" % (tag, pin["sdk_release"])}
    except (SystemExit, urllib.error.URLError, OSError, ValueError, KeyError) as e:
        return dict(base, sdk_pin_source="offline", sdk_pin_note="the foundation repository could not be read (%s); the committed sdk.pin %s is used" % (" ".join(str(e).split())[:120], pin["sdk_release"]))


def use(release, want_sha=None, pin_path=None):
    """this run's sdk.pin names release (the working tree, no commit); its tarball must have the SHA-256 the dispatcher resolved"""
    pin = read_pin(pin_path)
    if release == pin["sdk_release"]:
        if want_sha and want_sha != pin["sdk_tarball_sha256"]:
            die("sdk.pin names %s with sha256 %s, the dispatcher resolved %s" % (release, pin["sdk_tarball_sha256"], want_sha))
        print("sdk.pin already names %s" % release)
        return
    pin_release(release, pin["sdk_repository"], pin_path)
    got = read_pin(pin_path)["sdk_tarball_sha256"]
    if want_sha and got != want_sha:
        die("%s has sha256 %s, the dispatcher resolved %s: the release changed during the run" % (release, got, want_sha))


def archives_list(sdk):
    """what `cd <sdk>/lib && sha256sum ./*.a` prints: the list the app lanes compare the archives they link with"""
    lib = os.path.join(sdk, "lib")
    names = sorted(n for n in os.listdir(lib) if n.endswith(".a"))
    if not names:
        die("%s holds no base archive" % lib)
    return "".join("%s  ./%s\n" % (sha256(os.path.join(lib, n)), n) for n in names)


def write_built(pin, sdk):
    v = version_file(sdk)
    built = {"sdk_version": v["sdk"], "sdk_release": pin["sdk_release"], "sdk_repository": pin["sdk_repository"], "sdk_tarball": pin["sdk_tarball"],
             "sdk_tarball_sha256": pin["sdk_tarball_sha256"], "source_commit": v["commit"], "base_api": v["base_api"], "abi_major": v["abi_major"]}
    with open(BUILT, "w") as f:
        json.dump(built, f, indent=2, sort_keys=True)
        f.write("\n")
    open(CURRENT, "w").write(sdk + "\n")


def fetch(pin=None, sdkdir=None):
    pin = pin or read_pin()
    sdkdir = sdkdir or SDKDIR
    os.makedirs(sdkdir, exist_ok=True)
    for p in (BUILT, CURRENT):          # a failed fetch leaves no SDK that looks usable
        if os.path.exists(p):
            os.remove(p)
    tgz = os.path.join(sdkdir, pin["sdk_tarball"])
    if not (os.path.exists(tgz) and sha256(tgz) == pin["sdk_tarball_sha256"]):
        download(pin["sdk_repository"], pin["sdk_release"], pin["sdk_tarball"], tgz)
    got = sha256(tgz)
    if got != pin["sdk_tarball_sha256"]:
        die("%s has sha256 %s, sdk.pin wants %s" % (tgz, got, pin["sdk_tarball_sha256"]))
    sdk = unpack(tgz, pin["sdk_version"], sdkdir)
    v = version_file(sdk)
    for vk, pk in FROM_VERSION.items():
        if v.get(vk) != pin[pk]:
            die("%s/VERSION has %s %r, sdk.pin's %s is %r" % (sdk, vk, v.get(vk), pk, pin[pk]))
    write_built(pin, sdk)
    print("SDK %s (%s, commit %s) in %s" % (pin["sdk_version"], pin["sdk_release"], pin["source_commit"], sdk))
    return tgz, sdk


def stage(dest):
    tgz, sdk = fetch()
    os.makedirs(dest, exist_ok=True)
    shutil.copyfile(tgz, os.path.join(dest, os.path.basename(tgz)))
    open(os.path.join(dest, "archives.sha256"), "w").write(archives_list(sdk))
    print("staged %s and archives.sha256 in %s" % (os.path.basename(tgz), dest))


def main(argv):
    if argv == ["--resolve"]:
        res = resolve(read_pin(), token=os.environ.get("GH_TOKEN", ""))
        for k in ("sdk_pin", "sdk_pin_sha256", "sdk_pin_source", "sdk_pin_moved", "sdk_pin_note"):
            print("%s=%s" % (k, res[k]))
        return 0
    if len(argv) in (2, 3) and argv[0] == "--use":
        use(argv[1], argv[2] if len(argv) == 3 else None)
        return 0
    if argv == ["--fetch"]:
        fetch()
        return 0
    if len(argv) == 2 and argv[0] == "--stage":
        stage(argv[1])
        return 0
    if argv == ["--built"]:
        if not os.path.exists(BUILT):
            die("no SDK unpacked: run tools/sdk_pin.py --fetch")
        print(open(BUILT).read(), end="")
        return 0
    if argv == ["--path"]:
        if not (os.path.exists(BUILT) and os.path.exists(CURRENT)):
            die("no SDK unpacked: run tools/sdk_pin.py --fetch")
        if json.load(open(BUILT))["sdk_release"] != read_pin()["sdk_release"]:
            die(".sdk holds another release than sdk.pin: run tools/sdk_pin.py --fetch")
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
