#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""GitHub releases for ci/bits.py, ci/release.py (T279.1 D9; the form of MultiCore's ci/publish_release.py):
a release is made as a draft, filled one file at a time, every asset's digest compared with SHA256SUMS, and only then published, so a
half-made release is never public. A published release is immutable: publishing the same files again is a no-op, other files are an error.

Tokens, from the environment only: GITHUB_TOKEN or GH_TOKEN for this repository (GITHUB_REPOSITORY), BUILDS_TOKEN for another one.
GITHUB_API_URL overrides https://api.github.com (tests).
"""
import hashlib
import json
import os
import re
import time
import urllib.error
import urllib.request

NAME_OK = re.compile(r"^[A-Za-z0-9][A-Za-z0-9._+-]{0,99}$")
UPLOADS = "https://uploads.github.com/"


class Error(Exception):
    pass


class _NoAuthRedirect(urllib.request.HTTPRedirectHandler):
    """An asset download redirects to a storage host that refuses a second credential: the token stays with GitHub's API."""
    def redirect_request(self, req, fp, code, msg, headers, newurl):
        new = super().redirect_request(req, fp, code, msg, headers, newurl)
        if new is not None:
            new.headers.pop("Authorization", None)
            new.unredirected_hdrs.pop("Authorization", None)
        return new


_OPEN = urllib.request.build_opener(_NoAuthRedirect).open


def sha256_file(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for b in iter(lambda: f.read(1 << 20), b""):
            h.update(b)
    return h.hexdigest()


def sums_text(files):
    """SHA256SUMS of {name: path}, sorted by name (sha256sum's form)."""
    return "".join("%s  %s\n" % (sha256_file(p), n) for n, p in sorted(files.items()))


def read_sums(path):
    out = {}
    for line in open(path, encoding="utf-8"):
        h, _, n = line.rstrip("\n").partition("  ")
        if not re.fullmatch(r"[0-9a-f]{64}", h) or not NAME_OK.match(n) or n in out:
            raise Error("%s: bad line %r" % (path, line.strip()))
        out[n] = h
    return out


def token_for(repo):
    """This repository: the job's token. Another one: BUILDS_TOKEN, else the job's token (it reads public repositories, and a read with a
    token is not held to the anonymous limit that the hosted runners share)."""
    job = os.environ.get("GITHUB_TOKEN") or os.environ.get("GH_TOKEN") or ""
    if repo == os.environ.get("GITHUB_REPOSITORY", repo):
        return job
    return os.environ.get("BUILDS_TOKEN") or job


class Api:
    def __init__(self, repo, token=None):
        self.repo = repo
        self.base = os.environ.get("GITHUB_API_URL", "https://api.github.com").rstrip("/")
        self.token = token_for(repo) if token is None else token

    def call(self, method, path, body=None, data_path=None, accept="application/vnd.github+json", tries=3, raw=False):
        url = path if path.startswith("http") else "%s/%s" % (self.base, path.lstrip("/"))
        last = None
        for attempt in range(tries):
            hdr = {"Accept": accept, "User-Agent": "trx64-core-ci", "X-GitHub-Api-Version": "2022-11-28"}
            if self.token:
                hdr["Authorization"] = "Bearer " + self.token
            data, fh = None, None
            if body is not None:
                data = json.dumps(body).encode()
                hdr["Content-Type"] = "application/json"
            if data_path is not None:
                fh = open(data_path, "rb")
                data = fh
                hdr["Content-Type"] = "application/octet-stream"
                hdr["Content-Length"] = str(os.path.getsize(data_path))
            try:
                with _OPEN(urllib.request.Request(url, data=data, headers=hdr, method=method), timeout=600) as r:
                    b = r.read()
                    return b if raw else (json.loads(b) if b else {})
            except urllib.error.HTTPError as e:
                last = "HTTP %d" % e.code
                if e.code == 404 and method in ("GET", "DELETE"):
                    return None
                if e.code < 500 and e.code != 429:
                    raise Error("%s %s: %s %s" % (method, url.split("?")[0], last, e.read()[:2000].decode("utf-8", "replace")))
            except (urllib.error.URLError, OSError) as e:
                last = str(e)
            finally:
                if fh:
                    fh.close()
            time.sleep(2 * (attempt + 1))
        raise Error("%s %s: %s after %d tries" % (method, url.split("?")[0], last, tries))

    def release(self, tag):
        """The published release of a tag, or None (a draft has no tag yet)."""
        return self.call("GET", "repos/%s/releases/tags/%s" % (self.repo, tag))

    def releases(self, pages=20):
        out = []
        for page in range(1, pages + 1):
            items = self.call("GET", "repos/%s/releases?per_page=100&page=%d" % (self.repo, page)) or []
            out += items
            if len(items) < 100:
                break
        return out

    def download(self, rel, out_dir):
        """Every asset of a published release into out_dir, each checked against its SHA256SUMS; returns {name: sha256}."""
        assets = {a["name"]: a for a in rel.get("assets", [])}
        if "SHA256SUMS" not in assets:
            raise Error("%s holds no SHA256SUMS" % rel.get("tag_name"))
        os.makedirs(out_dir, exist_ok=True)

        def get(a):
            p = os.path.join(out_dir, a["name"])
            with open(p, "wb") as f:
                f.write(self.call("GET", a["url"], accept="application/octet-stream", raw=True))
            return p

        sums = read_sums(get(assets["SHA256SUMS"]))
        if set(sums) != set(assets) - {"SHA256SUMS"}:
            raise Error("%s: SHA256SUMS names %s, the assets are %s" % (rel["tag_name"], sorted(sums), sorted(set(assets) - {"SHA256SUMS"})))
        for n, h in sums.items():
            got = sha256_file(get(assets[n]))
            if got != h:
                raise Error("%s/%s: SHA-256 %s, SHA256SUMS says %s" % (rel["tag_name"], n, got[:12], h[:12]))
        return sums

    def publish(self, tag, sha, files, body, prerelease=True, log=print):
        """files: {name: path} without SHA256SUMS; it is written here and uploaded last. Returns the published release."""
        if not NAME_OK.match(tag) or any(not NAME_OK.match(n) for n in files) or "SHA256SUMS" in files:
            raise Error("bad tag or file name: %s %s" % (tag, sorted(files)))
        tmp = os.path.join(os.path.dirname(next(iter(files.values()))), "SHA256SUMS")
        with open(tmp, "w") as f:
            f.write(sums_text(files))
        allf = dict(files, SHA256SUMS=tmp)
        want = {n: sha256_file(p) for n, p in allf.items()}
        cur = self.release(tag)
        if cur and not cur.get("draft"):
            have = {a["name"]: (a.get("digest") or "")[7:] for a in cur.get("assets", [])}
            if have == want:
                log("release: %s is published already with exactly these files" % tag)
                return cur
            raise Error("%s is published already with other files (releases are immutable)" % tag)
        for r in self.releases(5):
            if r.get("draft") and r.get("tag_name") == tag:
                self.call("DELETE", "repos/%s/releases/%d" % (self.repo, r["id"]))       # a half-made release of an earlier try
        own = self.repo == os.environ.get("GITHUB_REPOSITORY", self.repo)
        target = sha if own else (self.call("GET", "repos/%s" % self.repo) or {}).get("default_branch", "main")
        rel = self.call("POST", "repos/%s/releases" % self.repo, {"tag_name": tag, "target_commitish": target, "name": tag, "body": body,
                                                                  "draft": True, "prerelease": prerelease, "make_latest": "false"})
        try:
            up = re.sub(r"\{.*$", "", rel["upload_url"])
            if not (up.startswith(UPLOADS) or up.startswith(self.base + "/")):
                raise Error("upload address %r is not GitHub's" % up[:60])
            for n in sorted(allf, key=lambda x: (x == "SHA256SUMS", x)):
                a = self.call("POST", up + "?name=" + n, data_path=allf[n])
                if (a.get("digest") or "") not in ("", "sha256:" + want[n]):
                    raise Error("%s: uploaded as %s, the file is %s" % (n, a["digest"][7:19], want[n][:12]))
            back = self.call("GET", "repos/%s/releases/%d" % (self.repo, rel["id"]))
            have = {a["name"]: (a.get("digest") or "")[7:] for a in back.get("assets", [])}
            if set(have) != set(want) or any(h and h != want[n] for n, h in have.items()):
                raise Error("the draft holds %s, expected %s" % (sorted(have), sorted(want)))
            out = self.call("PATCH", "repos/%s/releases/%d" % (self.repo, rel["id"]), {"draft": False, "prerelease": prerelease,
                                                                                       "make_latest": "false"})
            if out.get("draft"):
                raise Error("%s is still a draft after publishing" % tag)
        except BaseException:
            try:
                self.call("DELETE", "repos/%s/releases/%d" % (self.repo, rel["id"]), tries=1)
            except Error:
                pass
            raise
        log("release: published %s in %s (%s)" % (tag, self.repo, ", ".join(sorted(allf))))
        return out

    def delete(self, rel):
        """A release and its tag."""
        self.call("DELETE", "repos/%s/releases/%d" % (self.repo, rel["id"]))
        self.call("DELETE", "repos/%s/git/refs/tags/%s" % (self.repo, rel["tag_name"]))
