#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""The rules of .github/workflows/*.yml (T279.1 P-5), read line by line (no YAML library in the images):

1. every `uses:` is a local workflow (./...) or an action pinned by its 40-digit commit;
2. every `image:` is one of ci/images.env (the one place that names them; the workflows repeat them because GitHub reads no file);
3. every `runs-on:` is ubuntu-latest, except the two jobs that reach the fork's Vivado machines (RUNS_ON below), and those two jobs are
   guarded against a pull request (their `if:` names github.event_name == 'push' and 'workflow_dispatch');
4. no `pull_request_target` trigger (it would run a foreign pull request with this repository's secrets).

    python3 ci/check_workflows.py          exit 1 and one line per breach
"""
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
RUNS_ON = {
    "vivado_local": "['${{ needs.dispatch.outputs.vivado_label }}']",
    "hz_vivado": "['${{ needs.hz_start.outputs.label }}']",
}


def images():
    out = set()
    for line in open(os.path.join(ROOT, "ci", "images.env")):
        m = re.match(r"^[A-Z_]+_IMAGE=(\S+)$", line.strip())
        if m:
            out.add(m.group(1))
    return out


def check(path, imgs):
    bad = []
    name = os.path.relpath(path, ROOT)
    job, guards = None, {}
    for n, line in enumerate(open(path, encoding="utf-8"), 1):
        m = re.match(r"^  ([A-Za-z0-9_-]+):\s*$", line)
        if m:
            job = m.group(1)
        s = line.split("#", 1)[0].strip() if not line.strip().startswith("run:") else line.strip()
        if "pull_request_target" in s:
            bad.append("%s:%d: pull_request_target" % (name, n))
        m = re.match(r"^-?\s*uses:\s*(\S+)", s)
        if m and not m.group(1).startswith("./") and not re.match(r"^[\w.-]+/[\w./-]+@[0-9a-f]{40}$", m.group(1)):
            bad.append("%s:%d: %s is not pinned by a commit" % (name, n, m.group(1)))
        m = re.match(r"^image:\s*(\S+)$", s)
        if m and m.group(1) not in imgs:
            bad.append("%s:%d: image %s is not one of ci/images.env" % (name, n, m.group(1)))
        m = re.match(r"^runs-on:\s*(.+)$", s)
        if m:
            v = m.group(1).strip()
            if v != "ubuntu-latest" and RUNS_ON.get(job) != v:
                bad.append("%s:%d: job %s runs on %s (only ubuntu-latest; ci/check_workflows.py RUNS_ON names the two exceptions)" % (name, n, job, v))
            if v != "ubuntu-latest":
                guards[job] = n
    text = open(path, encoding="utf-8").read()
    for job, n in guards.items():
        block = re.search(r"(?ms)^  %s:\n(.*?)(?=^  [A-Za-z0-9_-]+:\n|\Z)" % re.escape(job), text).group(1)
        cond = re.search(r"(?ms)^    if: (.*?)\n    [a-z-]+:", block)
        c = cond.group(1) if cond else ""
        if "github.event_name == 'push'" not in c or "github.event_name == 'workflow_dispatch'" not in c or "pull_request" in c:
            bad.append("%s:%d: job %s reaches a Vivado machine; its if: must allow only push and workflow_dispatch" % (name, n, job))
    return bad


def main():
    imgs = images()
    d = os.path.join(ROOT, ".github", "workflows")
    bad = []
    for f in sorted(os.listdir(d)):
        if f.endswith((".yml", ".yaml")):
            bad += check(os.path.join(d, f), imgs)
    for b in bad:
        print(b)
    print("check_workflows: %s" % ("%d breaches" % len(bad) if bad else "every rule holds"))
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
