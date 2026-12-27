#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# PROVENANCE: TRX64-Ultimate ci/ephemeral/vivado_server.py (branch u27-hetzner, 45ee98e; Alex Damhuis' code in both repositories), K2. Changed
# here: the header, the parser's description, and the keeper's log line when it found nothing. The Hetzner project is shared with
# TRX64-Ultimate; every server this script lists, takes, keeps or deletes carries this repository in its repo label (World.sel,
# World.servers, World.server), so TRX64-Ultimate's server is never touched from here.
"""K2 (docs/specs/K2-vivado-hetzner-switch.md, TRX64-Ultimate's U27): the Hetzner Cloud server the bitstream's Vivado runs on when
VIVADO_HOST=hetzner. One server per repository (D3), one normal (not ephemeral) runner on it with one random label; a server lives until minute 55
of its paid hour, counted from its creation, and further runs in that window take it again (D2). Hetzner bills every started hour.

  vivado_server.py deadline --created T [--now T]            the next minute-55 mark of a server created at T (epoch or RFC 3339)
  vivado_server.py lease  --repo OWNER/NAME --run RUN-ATTEMPT [--cap-minutes N] [--outputs FILE]
      Takes this repository's server for the run when one may be taken (below) and prints reused=true with its server_id, or reused=false
      (the caller then creates one; ci/ephemeral/hcloud.sh create).
  vivado_server.py attach --repo R --server-id ID [--timeout SEC] [--outputs FILE]
      Waits until the server's runner is registered and online, checks that GitHub lists exactly its one label (else the registration is removed
      and the step fails), records the runner id on the server (label rid) and prints the server's and the runner's data.
  vivado_server.py keep   --repo R --run ID --attempt N --ref REF --host H --event E [--workflow F] [--start-job NAME] [--final-job NAME]
                          [--poll SEC] [--max-minutes N]
      The keeper of a pipeline run (job vivado_server of pipeline.yml): keeps the servers this run holds until minute 55 of their paid hour
      and then deletes each one that is idle; a busy one is kept until the next minute 55. Details below.
  vivado_server.py sweep  --repo R      one pass for the hourly sweep (vivado-sweep.yml): deletes every idle server of R that no live run holds,
                                        and runner registrations of R's Vivado runners whose server is gone
  vivado_server.py status --repo R      the servers of R with their deadlines (no change)

  Everywhere: --fake STATE (every request is answered from the JSON file STATE, a simulated Hetzner project, GitHub repository and clock, which
  is written back after each request and each sleep; ci/ephemeral/test_dryrun.sh) and GITHUB_STEP_SUMMARY (keep, sweep, attach write Markdown).
  Tokens, from the environment only and never printed: HCLOUD_TOKEN (Hetzner project, Read & Write), RUNNER_ADMIN_TOKEN (GitHub App installation
  token, Administration: write: the runner registrations), GH_READ_TOKEN (the job's GITHUB_TOKEN with actions: read: runs and jobs). With
  EPH_APP_ID and EPH_APP_KEY (the App's id and key) in the environment instead, the script mints the installation token itself
  (ci/ephemeral/apptoken.sh) and mints a new one when it is TOKEN_AGE_S old: an installation token lives one hour, a keeper up to six.
  HCLOUD_API and GITHUB_API_URL override the base addresses.

The server's Hetzner labels: purpose=gh-ephemeral, role=vivado-runner, repo=<owner>.<name> (D3: every selector names its repository), rname and
rlabel (the runner's name and its one label, set at create), rid (the runner's id, set by attach), lease=<run id>-<attempt> (the run that holds the
server: its keeper keeps it), leased=<epoch> (the last take), state=closing (while a keeper or the sweep deletes it).

Time rules (D2). A mark is minute 55 of a paid hour: created + 55 min, + 115 min, + 175 min, ...
  - A run does not take a server less than GUARD_BEFORE_S before its next mark, nor less than GUARD_AFTER_S after a mark (the keeper decides then),
    nor one older than its power-off cap less CAP_MARGIN_S, nor one that is not running, is closing or whose runner is offline. It creates its own.
  - A keeper decides only in the DECIDE_S after a mark: idle -> deleted; busy -> kept until the next mark. Busy is: the runner runs a job, a job
    of a live run waits for or runs on its label, or the last take is less than FRESH_LEASE_S old. An offline runner is idle (powered off by its
    cap, or broken).
  - No compare-and-swap exists for labels (PUT replaces them all), so the two writers keep apart in time: a take writes lease and leased, waits
    CONFIRM_S and reads again (a closing server is left); a close writes state=closing at most MAX_WRITE_GAP_S after its read, waits RECHECK_S,
    reads again and deletes only if nothing changed and the server is still idle.
Which servers a keeper holds: those whose lease is its run, and those whose lease is a finished run (it adopts them: lease = its run). A server
held by another live run is left to that run's keeper. The keeper of a run ends when it holds nothing and its run's start job is over, or when a
newer run of the same ref waits (the pipeline's concurrency queue) and this run's other jobs are done: the newer run's keeper adopts the server.
"""
import argparse
import calendar
import json
import math
import os
import re
import subprocess
import sys
import time
import urllib.error
import urllib.parse
import urllib.request

HERE = os.path.dirname(os.path.abspath(__file__))
TOKEN_AGE_S = 45 * 60
MARK_S = 55 * 60
HOUR_S = 3600
GUARD_BEFORE_S = 3 * 60
GUARD_AFTER_S = 2 * 60
DECIDE_S = 60
FRESH_LEASE_S = 3 * 60
BOOT_S = 15 * 60
CAP_MARGIN_S = 75 * 60
CONFIRM_S = 5
RECHECK_S = 10
MAX_WRITE_GAP_S = 3
ROLE = "vivado-runner"
RUNNER_PREFIX = "gh-vr-"
LIVE_JOB = ("queued", "in_progress", "waiting", "pending", "requested")
LABEL_OK = re.compile(r"^[A-Za-z0-9]([A-Za-z0-9._-]{0,61}[A-Za-z0-9])?$")


class Fail(Exception):
    pass


def note(msg):
    print(msg, file=sys.stderr, flush=True)


# ---- time ------------------------------------------------------------------------------------------------------------------------------------

def epoch(ts):
    """Epoch seconds of an int/float or an RFC 3339 time ("Z", "+00:00", fractions)."""
    if isinstance(ts, (int, float)):
        return float(ts)
    if re.match(r"^\d+(\.\d+)?$", str(ts)):
        return float(ts)
    m = re.match(r"^(\d{4})-(\d\d)-(\d\d)T(\d\d):(\d\d):(\d\d)(\.\d+)?(Z|[+-]\d\d:?\d\d)?$", str(ts))
    if not m:
        raise Fail("not a time: %r" % str(ts)[:40])
    t = calendar.timegm(tuple(int(m.group(i)) for i in range(1, 7)) + (0, 0, 0))
    z = m.group(8) or "Z"
    if z != "Z":
        off = int(z[1:3]) * 3600 + int(z[-2:]) * 60
        t = t - off if z[0] == "+" else t + off
    return float(t)


def hm(t):
    return time.strftime("%H:%M:%S UTC", time.gmtime(t))


def next_mark(created, now):
    """The first mark (created + 55 min + k hours) at or after now."""
    age = now - created
    if age <= MARK_S:
        return created + MARK_S
    return created + MARK_S + HOUR_S * math.ceil((age - MARK_S) / HOUR_S)


def last_mark(created, now):
    """The latest mark at or before now, None before the first."""
    age = now - created
    if age < MARK_S:
        return None
    return created + MARK_S + HOUR_S * math.floor((age - MARK_S) / HOUR_S)


def in_decide_window(created, now):
    lm = last_mark(created, now)
    return lm is not None and now - lm < DECIDE_S


def started_hours(created, end):
    return max(1, math.ceil((end - created) / HOUR_S))


# ---- transport: the real APIs, or the fake world of --fake ------------------------------------------------------------------------------

class Real:
    def __init__(self, repo=None):
        self.hc = os.environ.get("HCLOUD_API", "https://api.hetzner.cloud/v1").rstrip("/")
        self.gh = os.environ.get("GITHUB_API_URL", "https://api.github.com").rstrip("/")
        self.repo, self.minted = repo, {}

    def token(self, tokvar):
        """The token of tokvar from the environment; RUNNER_ADMIN_TOKEN minted here from the App's key when EPH_APP_KEY is set."""
        if tokvar != "RUNNER_ADMIN_TOKEN" or not os.environ.get("EPH_APP_KEY") or not self.repo:
            return os.environ.get(tokvar, "")
        tok, born = self.minted.get(tokvar, ("", 0.0))
        if not tok or time.time() - born > TOKEN_AGE_S:
            r = subprocess.run([os.path.join(HERE, "apptoken.sh"), "--repo", self.repo, "--permission", "administration=write", "--print"],
                               capture_output=True, text=True)
            lines = r.stdout.splitlines()
            for line in lines:
                if line.startswith("::add-mask::"):
                    print(line, flush=True)         # the runner masks it in every later line of the job
            rest = [x for x in lines if not x.startswith("::")]
            if r.returncode != 0 or len(rest) != 1:
                raise Fail("ci/ephemeral/apptoken.sh: %s" % (r.stderr.strip().splitlines() or ["no token"])[-1][:300])
            tok = rest[0].strip()
            self.minted[tokvar] = (tok, time.time())
            note("a new installation token of the GitHub App (Administration: write on %s)" % self.repo)
        return tok

    def now(self):
        return time.time()

    def sleep(self, s):
        time.sleep(max(0.0, s))

    def call(self, api, method, path, tokvar, body=None):
        """(status, parsed JSON or None). GET, PUT and DELETE are retried on 429, 5xx and no answer; the token goes into a header only."""
        tok = self.token(tokvar)
        if not tok:
            raise Fail("%s is not set" % tokvar)
        url = (self.hc if api == "hc" else self.gh) + path
        hdr = {"Authorization": "Bearer " + tok, "User-Agent": "trx64-vivado-server"}
        if api == "gh":
            hdr.update({"Accept": "application/vnd.github+json", "X-GitHub-Api-Version": "2022-11-28"})
        data = None
        if body is not None:
            data = json.dumps(body).encode()
            hdr["Content-Type"] = "application/json"
        last = ""
        for attempt in range(6):
            try:
                with urllib.request.urlopen(urllib.request.Request(url, data=data, headers=hdr, method=method), timeout=60) as r:
                    raw = r.read()
                    return r.status, (json.loads(raw) if raw else None)
            except urllib.error.HTTPError as e:
                raw = e.read()
                try:
                    obj = json.loads(raw) if raw else None
                except ValueError:
                    obj = None
                if (e.code == 429 or e.code >= 500) and method != "POST" and attempt < 5:
                    last = "HTTP %d" % e.code
                else:
                    return e.code, obj
            except (urllib.error.URLError, OSError) as e:
                last = str(e)
                if method == "POST" or attempt == 5:
                    break
            note("    %s %s: %s, again in %d s" % (method, path.split("?")[0], last, 5 * (attempt + 1)))
            time.sleep(5 * (attempt + 1))
        raise Fail("%s %s: %s" % (method, path.split("?")[0], last))


class Fake:
    """The simulated world of --fake STATE: {"now": epoch, "servers": [...], "runners": [...], "runs": [...], "events": [...]}.
    A server: id, name, status, created (epoch), labels, server_type {name, prices}, location {name}. A runner: id, name, status, busy, labels [names].
    A run: id, status, event, head_branch, head_repository, jobs [{name, status, labels}]. An event changes the world at its time "at":
    {"server_labels": {"id": i, "set": {...}, "drop": [...], "replace": {...}}}, {"runner": {"id": i, ...fields}}, {"run": {"id": i, ...fields}},
    {"job": {"run": i, "name": n, ...fields}}, {"server_status": {"id": i, "status": s}}. Every request is logged to stderr, the token by name."""

    def __init__(self, path):
        self.path = path
        self.w = json.load(open(path))
        self.w.setdefault("servers", [])
        self.w.setdefault("runners", [])
        self.w.setdefault("runs", [])
        self.w.setdefault("events", [])
        self.w.setdefault("deleted", [])
        self._apply()

    def save(self):
        with open(self.path + ".tmp", "w") as f:
            json.dump(self.w, f, indent=1, sort_keys=True)
        os.replace(self.path + ".tmp", self.path)

    def now(self):
        return float(self.w["now"])

    def sleep(self, s):
        self.w["now"] = self.now() + max(0.0, s)
        self._apply()
        self.save()

    def _find(self, kind, i):
        for x in self.w[kind]:
            if x["id"] == i:
                return x
        return None

    def _apply(self):
        rest = []
        for ev in sorted(self.w["events"], key=lambda e: e["at"]):
            if ev["at"] > self.now():
                rest.append(ev)
                continue
            if "server_labels" in ev:
                d = ev["server_labels"]
                s = self._find("servers", d["id"])
                if s:
                    if "replace" in d:
                        s["labels"] = dict(d["replace"])
                    s["labels"].update(d.get("set", {}))
                    for k in d.get("drop", []):
                        s["labels"].pop(k, None)
            if "server_status" in ev:
                s = self._find("servers", ev["server_status"]["id"])
                if s:
                    s["status"] = ev["server_status"]["status"]
            if "runner" in ev:
                r = self._find("runners", ev["runner"]["id"])
                if r:
                    r.update({k: v for k, v in ev["runner"].items() if k != "id"})
            if "run" in ev:
                r = self._find("runs", ev["run"]["id"])
                if r:
                    r.update({k: v for k, v in ev["run"].items() if k != "id"})
                else:
                    self.w["runs"].append(dict(ev["run"]))
            if "job" in ev:
                r = self._find("runs", ev["job"]["run"])
                for j in (r or {}).get("jobs", []):
                    if j["name"] == ev["job"]["name"]:
                        j.update({k: v for k, v in ev["job"].items() if k not in ("run", "name")})
        self.w["events"] = rest

    def _srv(self, s):
        out = dict(s)
        out["created"] = time.strftime("%Y-%m-%dT%H:%M:%S+00:00", time.gmtime(s["created"]))
        out.setdefault("public_net", {"ipv4": None, "ipv6": None})
        return out

    def call(self, api, method, path, tokvar, body=None):
        if not os.environ.get(tokvar, ""):
            raise Fail("%s is not set" % tokvar)
        u = urllib.parse.urlparse(path)
        q = {k: v[0] for k, v in urllib.parse.parse_qs(u.query).items()}
        note("FAKE %s %s %s  (Authorization: Bearer <$%s, not shown>)%s" % (
            "hetzner" if api == "hc" else "github", method, path, tokvar, "  " + json.dumps(body, sort_keys=True) if body is not None else ""))
        st, obj = self._route(api, method, u.path, q, body)
        self.save()
        return st, obj

    def _route(self, api, method, p, q, body):
        w = self.w
        if api == "hc":
            if method == "GET" and p == "/servers":
                terms = [t.split("=", 1) for t in q.get("label_selector", "").split(",") if t]
                hits = [self._srv(s) for s in w["servers"] if all(s["labels"].get(k) == v for k, v in terms)]
                return 200, {"servers": hits, "meta": {"pagination": {"next_page": None}}}
            m = re.match(r"^/servers/(\d+)$", p)
            if m:
                s = self._find("servers", int(m.group(1)))
                if s is None:
                    return 404, {"error": {"code": "not_found", "message": "server not found"}}
                if method == "GET":
                    return 200, {"server": self._srv(s)}
                if method == "PUT":
                    s["labels"] = dict(body["labels"])
                    return 200, {"server": self._srv(s)}
                if method == "DELETE":
                    w["servers"].remove(s)
                    w["deleted"].append({"id": s["id"], "name": s["name"], "at": self.now()})
                    return 200, {"action": {"command": "delete_server", "status": "running"}}
            if re.match(r"^/primary_ips/\d+$", p):
                return 404, {"error": {"code": "not_found"}}
            return 404, {"error": {"code": "not_found", "message": "no fake for %s %s" % (method, p)}}
        m = re.match(r"^/repos/[^/]+/[^/]+/actions/runners$", p)
        if m and method == "GET":
            rs = [r for r in w["runners"] if "name" not in q or r["name"] == q["name"]]
            return 200, {"total_count": len(rs), "runners": [self._runner(r) for r in rs]}
        m = re.match(r"^/repos/[^/]+/[^/]+/actions/runners/(\d+)$", p)
        if m:
            r = self._find("runners", int(m.group(1)))
            if r is None:
                return 404, {"message": "Not Found"}
            if method == "GET":
                return 200, self._runner(r)
            if method == "DELETE":
                w["runners"].remove(r)
                return 204, None
        m = re.match(r"^/repos/[^/]+/[^/]+/actions/runs/(\d+)(/attempts/\d+)?/jobs$", p)
        if m and method == "GET":
            r = self._find("runs", int(m.group(1)))
            return (200, {"jobs": [dict(j) for j in r.get("jobs", [])]}) if r else (404, {"message": "Not Found"})
        m = re.match(r"^/repos/[^/]+/[^/]+/actions/runs/(\d+)$", p)
        if m and method == "GET":
            r = self._find("runs", int(m.group(1)))
            return (200, {k: v for k, v in r.items() if k != "jobs"}) if r else (404, {"message": "Not Found"})
        if re.match(r"^/repos/[^/]+/[^/]+/actions/(workflows/[^/]+/)?runs$", p) and method == "GET":
            rs = [r for r in w["runs"] if ("status" not in q or r["status"] == q["status"]) and ("branch" not in q or r.get("head_branch") == q["branch"])]
            return 200, {"workflow_runs": [{k: v for k, v in r.items() if k != "jobs"} for r in rs]}
        return 404, {"message": "no fake for %s %s" % (method, p)}

    @staticmethod
    def _runner(r):
        return {"id": r["id"], "name": r["name"], "status": r["status"], "busy": r.get("busy", False),
                "labels": [{"name": n, "type": "custom"} for n in r.get("labels", [])]}


# ---- the two APIs ------------------------------------------------------------------------------------------------------------------------

class World:
    def __init__(self, t, repo):
        if not re.match(r"^[A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+$", repo or ""):
            raise Fail("--repo wants OWNER/NAME, not %r" % repo)
        self.t, self.repo = t, repo
        self.sel = "purpose=gh-ephemeral,role=%s,repo=%s" % (ROLE, repo.replace("/", "."))
        self._runs = {}

    def now(self):
        return self.t.now()

    def sleep(self, s):
        self.t.sleep(s)

    # Hetzner
    def servers(self):
        out, page = [], 1
        while page:
            st, obj = self.t.call("hc", "GET", "/servers?label_selector=%s&per_page=50&page=%d" % (urllib.parse.quote(self.sel), page), "HCLOUD_TOKEN")
            if st != 200:
                raise Fail("list servers [%s]: HTTP %d %s" % (self.sel, st, err(obj)))
            out += obj.get("servers", [])
            page = ((obj.get("meta") or {}).get("pagination") or {}).get("next_page")
        # a server of another repository or role never reaches the caller, whatever the API answered
        return [s for s in out if all((s.get("labels") or {}).get(k) == v for k, v in (t.split("=", 1) for t in self.sel.split(",")))]

    def server(self, sid):
        st, obj = self.t.call("hc", "GET", "/servers/%d" % sid, "HCLOUD_TOKEN")
        if st == 404:
            return None
        if st != 200:
            raise Fail("server %d: HTTP %d %s" % (sid, st, err(obj)))
        s = obj["server"]
        if (s.get("labels") or {}).get("repo") != self.repo.replace("/", ".") or (s.get("labels") or {}).get("role") != ROLE:
            raise Fail("server %d is not a Vivado server of %s" % (sid, self.repo))
        return s

    def set_labels(self, sid, labels):
        for k, v in labels.items():
            if not LABEL_OK.match(k) or (v and not LABEL_OK.match(v)):
                raise Fail("label %s=%s is not valid for Hetzner" % (k, v))
        st, obj = self.t.call("hc", "PUT", "/servers/%d" % sid, "HCLOUD_TOKEN", {"labels": labels})
        if st != 200:
            raise Fail("labels of server %d: HTTP %d %s" % (sid, st, err(obj)))

    def delete_server(self, s):
        """Delete, wait until the API answers 404, then delete the Primary IPs it left unassigned."""
        sid = s["id"]
        ips = [x["id"] for x in ((s.get("public_net") or {}).get("ipv4"), (s.get("public_net") or {}).get("ipv6")) if isinstance(x, dict) and x.get("id")]
        st, obj = self.t.call("hc", "DELETE", "/servers/%d" % sid, "HCLOUD_TOKEN")
        if st not in (200, 201, 204, 404):
            raise Fail("delete server %d: HTTP %d %s" % (sid, st, err(obj)))
        for _ in range(40):
            st, obj = self.t.call("hc", "GET", "/servers/%d" % sid, "HCLOUD_TOKEN")
            if st == 404:
                break
            self.sleep(3)
        else:
            raise Fail("server %d is still there 120 s after its delete" % sid)
        for ip in ips:
            st, obj = self.t.call("hc", "GET", "/primary_ips/%d" % ip, "HCLOUD_TOKEN")
            if st == 200 and not (obj.get("primary_ip") or {}).get("assignee_id"):
                st, obj = self.t.call("hc", "DELETE", "/primary_ips/%d" % ip, "HCLOUD_TOKEN")
                if st not in (200, 204, 404):
                    raise Fail("primary IP %d: HTTP %d %s" % (ip, st, err(obj)))
                note("  primary IP %d: deleted (left unassigned by the server)" % ip)

    # GitHub: runner registrations (RUNNER_ADMIN_TOKEN)
    def runner(self, rid):
        st, obj = self.t.call("gh", "GET", "/repos/%s/actions/runners/%d" % (self.repo, rid), "RUNNER_ADMIN_TOKEN")
        if st == 404:
            return None
        if st != 200:
            raise Fail("runner %d: HTTP %d %s" % (rid, st, err(obj)))
        return obj

    def runners(self, name=None):
        q = "?per_page=100" + ("&name=" + urllib.parse.quote(name) if name else "")
        st, obj = self.t.call("gh", "GET", "/repos/%s/actions/runners%s" % (self.repo, q), "RUNNER_ADMIN_TOKEN")
        if st != 200:
            raise Fail("runners of %s: HTTP %d %s" % (self.repo, st, err(obj)))
        return [r for r in obj.get("runners", []) if name is None or r.get("name") == name]

    def delete_runner(self, rid):
        st, obj = self.t.call("gh", "DELETE", "/repos/%s/actions/runners/%d" % (self.repo, rid), "RUNNER_ADMIN_TOKEN")
        if st not in (204, 404):
            raise Fail("delete runner %d: HTTP %d %s" % (rid, st, err(obj)))

    # GitHub: runs and jobs (GH_READ_TOKEN)
    def run_status(self, run_id):
        st, obj = self.t.call("gh", "GET", "/repos/%s/actions/runs/%d" % (self.repo, run_id), "GH_READ_TOKEN")
        if st == 404:
            return "completed"      # a run that is gone holds nothing
        if st != 200:
            raise Fail("run %d: HTTP %d %s" % (run_id, st, err(obj)))
        return obj.get("status")

    def jobs(self, run_id, attempt=None):
        path = "/repos/%s/actions/runs/%d%s/jobs?per_page=100%s" % (self.repo, run_id, "/attempts/%d" % attempt if attempt else "",
                                                                     "" if attempt else "&filter=latest")
        st, obj = self.t.call("gh", "GET", path, "GH_READ_TOKEN")
        if st != 200:
            raise Fail("jobs of run %d: HTTP %d %s" % (run_id, st, err(obj)))
        return obj.get("jobs", [])

    def live_runs(self):
        out = []
        for status in ("in_progress", "queued"):
            st, obj = self.t.call("gh", "GET", "/repos/%s/actions/runs?status=%s&per_page=100" % (self.repo, status), "GH_READ_TOKEN")
            if st != 200:
                raise Fail("runs of %s: HTTP %d %s" % (self.repo, st, err(obj)))
            out += obj.get("workflow_runs", [])
        return out

    def workflow_runs(self, workflow, branch):
        st, obj = self.t.call("gh", "GET", "/repos/%s/actions/workflows/%s/runs?branch=%s&per_page=30" % (
            self.repo, urllib.parse.quote(workflow), urllib.parse.quote(branch)), "GH_READ_TOKEN")
        if st != 200:
            raise Fail("runs of %s on %s: HTTP %d %s" % (workflow, branch, st, err(obj)))
        return obj.get("workflow_runs", [])


def err(obj):
    if not isinstance(obj, dict):
        return ""
    e = obj.get("error") or {}
    return ": ".join(x for x in (e.get("code"), e.get("message") or obj.get("message")) if x)


def labels_of(s):
    return dict(s.get("labels") or {})


def closing(s):
    return labels_of(s).get("state") == "closing"


def lease_run(s):
    m = re.match(r"^(\d+)-\d+$", labels_of(s).get("lease", ""))
    return int(m.group(1)) if m else None


def price(s):
    loc = (s.get("location") or {}).get("name")
    for p in (s.get("server_type") or {}).get("prices", []) or []:
        if p.get("location") == loc:
            return (p.get("price_hourly") or {}).get("net", "?")
    return "?"


def describe(s, now, mark=True):
    c = epoch(s["created"])
    return "server %s (%s, %s in %s, created %s, age %d min%s)" % (
        s["id"], s.get("name"), (s.get("server_type") or {}).get("name"), (s.get("location") or {}).get("name"), hm(c), (now - c) // 60,
        ", next minute 55 at %s" % hm(next_mark(c, now)) if mark else "")


# ---- the rules -------------------------------------------------------------------------------------------------------------------------------

def busy(w, s, now):
    """Why the server is busy now, or None when it is idle."""
    L = labels_of(s)
    if s.get("status") != "running":
        return None                     # off (its cap) or stopping: nothing runs there
    if now - float(L.get("leased") or 0) < FRESH_LEASE_S:
        return "taken %d s ago (lease %s)" % (now - float(L["leased"]), L.get("lease"))
    rid = L.get("rid")
    if rid:
        r = w.runner(int(rid))
        if r and r.get("busy"):
            return "its runner %s runs a job" % rid
    elif now - epoch(s["created"]) < BOOT_S:
        return "its runner is not registered yet (booting)"
    label = L.get("rlabel")
    if label:
        for run in w.live_runs():
            for j in w.jobs(run["id"]):
                if j.get("status") in LIVE_JOB and label in (j.get("labels") or []):
                    return "job '%s' of run %s waits for or runs on its label" % (j.get("name"), run["id"])
    return None


def not_takeable(w, s, now, cap_s):
    L = labels_of(s)
    c = epoch(s["created"])
    if s.get("status") != "running":
        return "status %s" % s.get("status")
    if closing(s):
        return "a keeper is deleting it"
    if not L.get("rlabel") or not L.get("rname"):
        return "no runner name or label among its labels"
    to_mark = next_mark(c, now) - now
    if to_mark < GUARD_BEFORE_S:
        return "%d s before its minute 55 (a run takes no server within %d s of it)" % (to_mark, GUARD_BEFORE_S)
    lm = last_mark(c, now)
    if lm is not None and now - lm < GUARD_AFTER_S:
        return "%d s after its minute 55 (its keeper decides then)" % (now - lm)
    if now - c > cap_s - CAP_MARGIN_S:
        return "%d min old, its power-off cap is %d min" % ((now - c) // 60, cap_s // 60)
    rid = L.get("rid")
    if rid:
        r = w.runner(int(rid))
        if r is None:
            return "its runner registration %s is gone" % rid
        if r.get("status") != "online":
            return "its runner %s is %s" % (rid, r.get("status"))
    elif now - c > BOOT_S:
        return "its runner never registered (%d min old)" % ((now - c) // 60)
    return None


class Closer:
    def __init__(self, w, log):
        self.w, self.log = w, log

    def close(self, sid, expect_lease, window):
        """Delete the server if it is still idle and still held as expected. Returns None when it was deleted, else why not."""
        w = self.w
        cur = w.server(sid)
        t_read = w.now()
        if cur is None:
            return "gone already"
        L = labels_of(cur)
        c = epoch(cur["created"])
        if expect_lease is not None and L.get("lease") != expect_lease:
            return "now held by %s" % L.get("lease")
        if window and not in_decide_window(c, t_read):
            return "the minute after its minute 55 passed"
        if L.get("state") != "closing":
            L["state"] = "closing"
            if w.now() - t_read > MAX_WRITE_GAP_S:
                return "too slow between read and write"
            w.set_labels(sid, L)
            w.sleep(RECHECK_S)
            again = w.server(sid)
            if again is None:
                return "gone meanwhile"
            L2 = labels_of(again)
            if L2.get("state") != "closing" or L2.get("lease") != L.get("lease") or L2.get("leased") != L.get("leased"):
                return "taken meanwhile (lease %s)" % L2.get("lease")
            cur = again
        why = busy(w, cur, w.now())
        if why:
            L3 = labels_of(cur)
            L3.pop("state", None)
            w.set_labels(sid, L3)
            return "busy: " + why
        L = labels_of(cur)
        removed = []
        if L.get("rid"):
            w.delete_runner(int(L["rid"]))
            removed.append(L["rid"])
        if L.get("rname"):
            for r in w.runners(L["rname"]):
                w.delete_runner(r["id"])
                removed.append(str(r["id"]))
        w.delete_server(cur)
        end = w.now()
        hours = started_hours(c, end)
        p = price(cur)
        cost = "EUR %.4f" % (hours * float(p)) if re.match(r"^[0-9.]+$", str(p)) else "?"
        self.log("deleted %s at %s, %d min after its creation: %d started hour(s) at EUR %s = %s net; runner registration %s removed" % (
            describe(cur, end, mark=False), hm(end), (end - c) // 60, hours, p, cost, ",".join(sorted(set(removed))) or "none"))
        return None


# ---- commands ---------------------------------------------------------------------------------------------------------------------------

def emitter(path):
    def emit(k, v):
        line = "%s=%s" % (k, v)
        print(line, flush=True)
        if path:
            with open(path, "a") as f:
                f.write(line + "\n")
    return emit


def summary(lines):
    p = os.environ.get("GITHUB_STEP_SUMMARY")
    if p:
        with open(p, "a") as f:
            f.write("\n".join(lines) + "\n")


def cmd_deadline(a, t):
    now = t.now() if a.now is None else epoch(a.now)
    c = epoch(a.created)
    nm = next_mark(c, now)
    print("next_mark=%d" % nm)
    print("next_mark_minute=%d" % ((nm - c) // 60))
    print("seconds_left=%d" % (nm - now))
    return 0


def cmd_lease(a, t):
    w = World(t, a.repo)
    emit = emitter(a.outputs)
    if not re.match(r"^\d+-\d+$", a.run):
        raise Fail("--run wants <run id>-<attempt>, not %r" % a.run)
    now = w.now()
    cands = []
    for s in w.servers():
        why = not_takeable(w, s, now, a.cap_minutes * 60)
        if why:
            note("not taken: %s: %s" % (describe(s, now), why))
        else:
            cands.append(s)
    if not cands:
        note("no server of %s can be taken: a new one is made" % a.repo)
        emit("reused", "false")
        return 0
    pick = max(cands, key=lambda s: next_mark(epoch(s["created"]), now) - now)
    L = labels_of(pick)
    prev = L.get("lease")
    L.update({"lease": a.run, "leased": str(int(now))})
    w.set_labels(pick["id"], L)
    w.sleep(CONFIRM_S)
    s = w.server(pick["id"])
    if s is None or s.get("status") != "running" or closing(s):
        note("server %s was closed while it was taken: a new one is made" % pick["id"])
        emit("reused", "false")
        return 0
    if labels_of(s).get("lease") != a.run:
        note("server %s: its lease is now %s (another run took it at the same time); it is shared, that run's keeper keeps it" % (
            s["id"], labels_of(s).get("lease")))
    note("taken: %s (lease before: %s)" % (describe(s, w.now()), prev or "none"))
    emit("reused", "true")
    emit("server_id", s["id"])
    return 0


def cmd_attach(a, t):
    w = World(t, a.repo)
    emit = emitter(a.outputs)
    s = w.server(a.server_id)
    if s is None:
        raise Fail("server %d does not exist" % a.server_id)
    L = labels_of(s)
    name, label = L.get("rname", ""), L.get("rlabel", "")
    if not name or not label:
        raise Fail("server %d carries no rname/rlabel" % a.server_id)
    t0 = w.now()
    r = None
    while True:
        rs = w.runners(name)
        if len(rs) > 1:
            raise Fail("%d runners are named %s" % (len(rs), name))
        if rs and rs[0].get("status") == "online":
            r = rs[0]
            break
        if w.now() - t0 > a.timeout:
            raise Fail("runner %s: %s after %d s (the server's user data did not register it)" % (name, rs[0].get("status") if rs else "not registered", a.timeout))
        w.sleep(5)
    got = sorted(x.get("name") for x in r.get("labels", []))
    if got != [label]:
        w.delete_runner(r["id"])
        raise Fail("GitHub lists runner %s with the labels %s, not only its own one: registration removed (a fork's job for `self-hosted` must never match it)" % (
            name, got))
    if L.get("rid") != str(r["id"]):
        cur = labels_of(w.server(a.server_id))
        cur["rid"] = str(r["id"])
        w.set_labels(a.server_id, cur)
    now = w.now()
    c = epoch(s["created"])
    note("runner %s (%s) online after %d s of waiting; %s" % (r["id"], name, now - t0, describe(s, now)))
    for k, v in (("server_id", s["id"]), ("server_name", s.get("name")), ("label", label), ("runner_id", r["id"]), ("runner_name", name),
                 ("server_type", (s.get("server_type") or {}).get("name")), ("location", (s.get("location") or {}).get("name")),
                 ("price_hourly", price(s)), ("created", int(c)), ("next_mark", int(next_mark(c, now))), ("t_online", int(now))):
        emit(k, v)
    return 0


def cmd_keep(a, t):
    w = World(t, a.repo)
    me = "%d-%d" % (a.run, a.attempt)
    wait_own = a.host == "hetzner" and a.event in ("push", "workflow_dispatch")
    t_end = w.now() + a.max_minutes * 60
    log_lines = []

    def log(msg):
        line = "%s  %s" % (hm(w.now()), msg)
        note(line)
        log_lines.append("- " + line)

    def finish(why):
        left = w.servers()
        log(why)
        if not (seen or awaited or left):
            note("No server of %s is left." % a.repo)       # the job log says so (K2: the proof that none was left behind)
            return 0        # nothing happened (no server, no Hetzner build in this run): no summary
        lines = ["### Vivado server (Hetzner) of %s: the keeper of run %s" % (a.repo, me), ""] + log_lines + [""]
        if left:
            lines.append("Servers of this repository after this keeper: " + "; ".join(
                "%s (lease %s%s)" % (describe(s, w.now()), labels_of(s).get("lease", "none"), ", closing" if closing(s) else "")
                for s in left))
        else:
            lines.append("No server of %s is left." % a.repo)
        summary(lines)
        return 0

    awaited = wait_own
    log("keeper of run %s (Vivado host %s, event %s); its own start job: %s" % (me, a.host or "builder", a.event, "awaited" if wait_own else "none"))
    closer = Closer(w, log)
    seen = set()        # (server, lease) pairs already reported
    while True:
        now = w.now()
        if wait_own:
            for j in w.jobs(a.run, a.attempt):
                n = j.get("name", "")
                if (n == a.start_job or n.endswith(" / " + a.start_job) or n == a.final_job) and j.get("status") == "completed":
                    wait_own = False
                    log("job '%s' is over (%s)" % (n, j.get("conclusion")))
                    break
        mine = []
        for s in w.servers():
            holder = lease_run(s)
            if holder == a.run:
                mine.append(s)
            elif holder is None or w.run_status(holder) == "completed":
                L = labels_of(s)
                L["lease"] = me
                w.set_labels(s["id"], L)
                log("adopted %s: its holder %s is over" % (describe(s, now), labels_of(s).get("lease", "none")))
                mine.append(w.server(s["id"]) or s)
            elif (s["id"], labels_of(s).get("lease")) not in seen:
                log("left to its holder: %s, held by the live run %s" % (describe(s, now), labels_of(s).get("lease")))
            seen.add((s["id"], labels_of(s).get("lease")))
        if not mine and not wait_own:
            return finish("nothing (more) to keep")
        if mine and newer_waiting(w, a) and own_rest_done(w, a):
            return finish("handed over: a newer run of %s waits for this one (concurrency); its keeper adopts the server" % a.ref)
        for s in mine:
            c = epoch(s["created"])
            stale = closing(s)
            if stale or in_decide_window(c, w.now()):
                why = busy(w, s, w.now())
                if why:
                    if not stale:
                        log("%s: busy at its minute 55 (%s): kept until %s" % (describe(s, w.now()), why, hm(next_mark(c, w.now() + DECIDE_S))))
                    continue
                res = closer.close(s["id"], me, window=not stale)
                if res:
                    log("%s: not deleted: %s" % (describe(s, w.now()), res))
        if w.now() >= t_end:
            return finish("the keeper's time is up (%d min): the next run's keeper, the hourly sweep or the cap takes over" % a.max_minutes)
        now = w.now()
        live = [s for s in w.servers() if lease_run(s) == a.run]
        wake = min([next_mark(epoch(s["created"]), now) for s in live] + [now + a.poll])
        w.sleep(max(1.0, wake - now))


def newer_waiting(w, a):
    for r in w.workflow_runs(a.workflow, a.ref):
        if r.get("id", 0) <= a.run or r.get("status") == "completed":
            continue
        ev = r.get("event")
        same_repo_pr = ev == "pull_request" and ((r.get("head_repository") or {}).get("full_name") == a.repo)
        if ev in ("push", "workflow_dispatch") or same_repo_pr:     # a run with a keeper of its own (a fork's has none)
            return True
    return False


def own_rest_done(w, a):
    """This run's final job (Result) is over: only the keeper keeps the run alive."""
    for j in w.jobs(a.run, a.attempt):
        if j.get("name") == a.final_job and j.get("status") == "completed":
            return True
    return False


def cmd_sweep(a, t):
    w = World(t, a.repo)
    lines = ["### Vivado servers (Hetzner) of %s: the sweep" % a.repo, ""]

    def log(msg):
        note(msg)
        lines.append("- " + msg)
    closer = Closer(w, log)
    now = w.now()
    servers = w.servers()
    for s in servers:
        holder = lease_run(s)
        if holder is not None and w.run_status(holder) != "completed":
            log("kept: %s: held by the live run %s, whose keeper decides" % (describe(s, now), labels_of(s).get("lease")))
            continue
        why = busy(w, s, w.now())
        if why:
            log("kept: %s: busy: %s" % (describe(s, now), why))
            continue
        res = closer.close(s["id"], labels_of(s).get("lease"), window=False)
        if res:
            log("kept: %s: %s" % (describe(s, now), res))
    names = {labels_of(s).get("rname") for s in w.servers()}
    for r in w.runners():
        if r.get("name", "").startswith(RUNNER_PREFIX) and r["name"] not in names:
            w.delete_runner(r["id"])
            log("runner registration %s (%s, %s) removed: its server is gone" % (r["id"], r["name"], r.get("status")))
    left = w.servers()
    lines += ["", "Servers of this repository after the sweep: %d" % len(left)]
    summary(lines)
    return 0


def cmd_status(a, t):
    w = World(t, a.repo)
    now = w.now()
    for s in w.servers():
        L = labels_of(s)
        print("%s  lease %s  %s  runner %s  %s" % (describe(s, now), L.get("lease", "none"), L.get("state", "-"), L.get("rid", "-"), s.get("status")))
    return 0


def main(argv=None):
    ap = argparse.ArgumentParser(description="K2: the Vivado server of a repository on Hetzner Cloud")
    ap.add_argument("--fake", help="answer every request from this JSON world (tests)")
    sub = ap.add_subparsers(dest="cmd", required=True)
    p = sub.add_parser("deadline")
    p.add_argument("--created", required=True)
    p.add_argument("--now")
    p = sub.add_parser("lease")
    p.add_argument("--repo", required=True)
    p.add_argument("--run", required=True)
    p.add_argument("--cap-minutes", type=int, default=360)
    p.add_argument("--outputs")
    p = sub.add_parser("attach")
    p.add_argument("--repo", required=True)
    p.add_argument("--server-id", type=int, required=True)
    p.add_argument("--timeout", type=int, default=600)
    p.add_argument("--outputs")
    p = sub.add_parser("keep")
    p.add_argument("--repo", required=True)
    p.add_argument("--run", type=int, required=True)
    p.add_argument("--attempt", type=int, default=1)
    p.add_argument("--ref", required=True)
    p.add_argument("--host", default="")
    p.add_argument("--event", default="")
    p.add_argument("--workflow", default="pipeline.yml")
    p.add_argument("--start-job", default="Vivado on Hetzner: server (reuse or start)")
    p.add_argument("--final-job", default="Result")
    p.add_argument("--poll", type=int, default=60)
    p.add_argument("--max-minutes", type=int, default=340)
    for n in ("sweep", "status"):
        p = sub.add_parser(n)
        p.add_argument("--repo", required=True)
    a = ap.parse_args(argv)
    t = Fake(a.fake) if a.fake else Real(getattr(a, "repo", None))
    return {"deadline": cmd_deadline, "lease": cmd_lease, "attach": cmd_attach, "keep": cmd_keep, "sweep": cmd_sweep, "status": cmd_status}[a.cmd](a, t)


if __name__ == "__main__":
    try:
        sys.exit(main())
    except Fail as e:
        print("ci/ephemeral/vivado_server.py: %s" % e, file=sys.stderr)
        sys.exit(1)
