#!/usr/bin/env python3
"""T300 D1: the unit cache of the application tests travels from integration to the branches as an artifact. GitHub restores a cache only from the
run's own branch or from main, and main runs no tests (T239.1 D51): without this a branch never finds a test cache.

  ci/apptests_cache.py pack <ci-cache dir> <out.tgz>
      Packs the folders of the test cache that exist in <ci-cache dir> (DIRS: the suite markers, the unit entries, the key texts) into <out.tgz>,
      with their times (tests/ctlcache.sh drops entries by age). The apptests job of every green pipeline run of this repository (a push or a dispatch on any
      branch, not a fork's pull request) uploads it as the artifact `apptests-cache`: the run that leaves green-tree2-<tree> (T300 D6) has left its cache too
      when its apptests job ran (a run whose plan wants no apptests leaves the marker and no cache).
      The archive is written beside <out.tgz> and renamed when whole; a pack that fails leaves no <out.tgz> and exits 1 (the job then uploads nothing).
  ci/apptests_cache.py fetch <ci-cache dir>
      Takes that artifact from the newest green push run of the pipeline on integration that has one, itself or - when that run took its tree's result from
      the run that left green-tree2-<tree> (T300 D6: it ran no apptests job, so it kept no cache) - from that run of this repository (the same tree: the same
      units). Runs older than the artifact's life (KEEP_DAYS) are not read. (T325: an integration run that took its result from the runs of its two parents' trees
      - a clean merge - has no marker of a tree that tested; its cache is not found through it, the search goes on to the next older integration run.)
      It unpacks the artifact into a temp directory beside <ci-cache dir>;
      only when every file is out whole do they move into <ci-cache dir>, where a file that is already there stays (the run's own cache restore is the
      newer one for its branch). One line says what it took, or why the run is cold. Never fails: no token, no run, no artifact, no right to read it,
      an API error, a broken download or archive = rc 0 and that line, and nothing half-written in <ci-cache dir>.
  env (fetch): GH_TOKEN, GITHUB_REPOSITORY, GITHUB_API_URL (default https://api.github.com)
"""
import datetime
import http.client
import io
import os
import shutil
import sys
import tarfile
import tempfile
import urllib.error
import zipfile
import zlib

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from base_cor import api, download, green_runs  # noqa: E402  (the same API calls as T239.5 D24's base package; T300 D6's marker)

ART = "apptests-cache"
KEEP_DAYS = 14     # the artifact's life (retention-days in .github/workflows/apptests.yml): an older run kept none, its marker's run neither
DIRS = ("apptests-ok", "controls-ok", "keytext")   # CI_APPTESTS_OK, CONTROLS_CACHE and its key texts, as .github/workflows/apptests.yml places them


def pack(src, out):
    have = [d for d in DIRS if os.path.isdir(os.path.join(src, d))]
    if not have:
        print("apptests cache: nothing to pack in %s" % src)
        return 1
    part = out + ".part"
    try:
        if os.path.exists(out):
            os.remove(out)
        with tarfile.open(part, "w:gz") as tf:
            for d in have:
                tf.add(os.path.join(src, d), arcname=d)
        os.replace(part, out)
    except (OSError, tarfile.TarError) as e:
        try:
            os.remove(part)
        except OSError:
            pass
        print("apptests cache: the pack failed (%s): nothing to upload" % e)
        return 1
    print("apptests cache: packed %s (%d KiB)" % (", ".join(have), os.path.getsize(out) // 1024))
    return 0


def safe(m):
    parts = m.name.split("/")
    return (m.isfile() or m.isdir()) and not m.name.startswith("/") and ".." not in parts and parts[0] in DIRS


def cache_of(get, rid):
    """the apptests-cache artifacts of run <rid> that have not expired"""
    return [a for a in get("actions/runs/%d/artifacts?name=%s&per_page=5" % (rid, ART)).get("artifacts", []) if not a.get("expired")]


def find(get, repo):
    """(artifact, run whose artifact it is, the integration run it stands for, number of runs read) - the cache of the newest green integration run that has one.
    T300 D6: an integration run whose tree a run before it had tested green (green-tree2-<tree>) ran no apptests job and kept no cache; it stands for the cache of
    the run of this repository that left the marker (the same tree: the same units). Runs older than the artifact's life (KEEP_DAYS) are not read."""
    since = (datetime.datetime.now(datetime.timezone.utc) - datetime.timedelta(days=KEEP_DAYS)).strftime("%Y-%m-%dT%H:%M:%SZ")
    # event=push: a fork's pull request can name its branch integration too, its runs are never taken
    runs = get("actions/workflows/pipeline.yml/runs?branch=integration&event=push&status=success&per_page=100").get("workflow_runs", [])
    runs = sorted((r for r in runs if r.get("created_at", "") >= since), key=lambda r: r.get("created_at", ""), reverse=True)
    for r in runs:
        arts = cache_of(get, r["id"])
        if arts:
            return arts[0], r, r, len(runs)
        for g, _ in green_runs(get, (r.get("head_commit") or {}).get("tree_id") or "", repo):
            if g["id"] != r["id"]:
                arts = cache_of(get, g["id"])
                if arts:
                    return arts[0], g, r, len(runs)
    return None, None, None, len(runs)


def fetch(dst, get=None, dl=None):
    """get, dl: GitHub's API below /repos/<repo>/ and the download of an artifact's zip (default: base_cor's, with GH_TOKEN; the test gives fakes)"""
    token, repo = os.environ.get("GH_TOKEN", ""), os.environ.get("GITHUB_REPOSITORY", "")
    root = os.environ.get("GITHUB_API_URL", "https://api.github.com").rstrip("/")
    if get is None:
        if not token or not repo:
            print("apptests cache: no token or repository: the run is cold")
            return 0
        get = lambda path: api("%s/repos/%s/%s" % (root, repo, path), token)   # noqa: E731
        dl = lambda url: download(url, token)                                  # noqa: E731
    try:
        art, run, integ, nruns = find(get, repo)
        if not art:
            print("apptests cache: none of the last %d green integration runs (%d days) kept %s, itself or through the run that tested its tree: the run is cold"
                  % (nruns, KEEP_DAYS, ART))
            return 0
        z = zipfile.ZipFile(io.BytesIO(dl(art["archive_download_url"])))
        tf = tarfile.open(fileobj=io.BytesIO(z.read(z.namelist()[0])), mode="r:gz")
        os.makedirs(dst, exist_ok=True)
        tmp = tempfile.mkdtemp(prefix=".apptests-cache-", dir=os.path.dirname(os.path.abspath(dst)))   # the same disk: a move is a rename
        try:
            names = []
            for m in tf.getmembers():   # first every file out whole (a truncated archive breaks off here, with nothing in the cache) ...
                if safe(m) and m.isfile():
                    tf.extract(m, tmp, **({"filter": "data"} if hasattr(tarfile, "data_filter") else {}))
                    names.append(m.name)
            took = kept = 0
            for n in names:   # ... then into the cache, file by file; a file of the run's own restore stays
                d = os.path.join(dst, n)
                if os.path.exists(d):
                    kept += 1
                    continue
                os.makedirs(os.path.dirname(d), exist_ok=True)
                os.replace(os.path.join(tmp, n), d)
                took += 1
        finally:
            shutil.rmtree(tmp, ignore_errors=True)
    except (urllib.error.URLError, http.client.HTTPException, OSError, EOFError, zlib.error, ValueError, KeyError, IndexError, TypeError, zipfile.BadZipFile,
            tarfile.TarError) as e:
        print("apptests cache: the artifact of integration could not be read (%s): the run is cold" % e)
        return 0
    if run is integ:
        print("apptests cache: %d files from integration run %d (%s, %s), %d already here" % (took, run["id"], run.get("head_sha", "")[:8], run.get("created_at", ""), kept))
    else:
        print("apptests cache: %d files from run %d (%s of %s, %s), which tested the tree of integration run %d (%s) green (T300 D6), %d already here"
              % (took, run["id"], run.get("event", "?"), run.get("head_branch", "?"), run.get("head_sha", "")[:8], integ["id"], integ.get("head_sha", "")[:8], kept))
    return 0


def main(argv):
    if len(argv) == 3 and argv[0] == "pack":
        return pack(argv[1], argv[2])
    if len(argv) == 2 and argv[0] == "fetch":
        return fetch(argv[1])
    print(__doc__, file=sys.stderr)
    return 2


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
