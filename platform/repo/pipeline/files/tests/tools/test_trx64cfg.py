#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""tools/trx64cfg.py reads and checks [registry] listed (MultiCore T239.4.6, S8, S10).

    python3 -I tests/tools/test_trx64cfg.py

  S8   the key defaults to stable (a trx64.toml without it), takes hidden, test and stable, and `trx64cfg.py check` refuses any other value
  S9   a fork's tag run hands listed to the registry: the job registry_config's own Python (read out of .github/workflows/pipeline.yml), run over a
       made-up fork trx64.toml with two cores, prints listed=<id>=<value> for every core of [fork] cores (empty for stable), in the registry's input
       form (<id>=<hidden|test|stable>, space separated; registry tests S5/S6), and the job registry passes that output to publish-entry.yml
  S10  the seed trx64.toml does not change: its [registry] without the key gives stable (the test holds the seed's text itself, so a fork's own trx64.toml cannot turn it red)
"""
import os
import re
import subprocess
import textwrap
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import trx64cfg  # noqa: E402

FAILS = []


def check(ok, msg):
    print(("PASS " if ok else "FAIL ") + msg)
    if not ok:
        FAILS.append(msg)


def loaded(text):
    with tempfile.TemporaryDirectory() as td:
        p = os.path.join(td, "trx64.toml")
        open(p, "w").write(text)
        os.environ["TRX64_TOML"] = p
        try:
            return trx64cfg.load()
        finally:
            del os.environ["TRX64_TOML"]


def run_check(text):
    with tempfile.TemporaryDirectory() as td:
        p = os.path.join(td, "trx64.toml")
        open(p, "w").write(text)
        r = subprocess.run([sys.executable, "-I", os.path.join(ROOT, "tools", "trx64cfg.py"), "check"], env=dict(os.environ, TRX64_TOML=p), capture_output=True, text=True)
        return r.returncode, r.stdout + r.stderr


def main():
    c, errs = loaded('[fork]\nname = "x"\ncores = ["example"]\n')
    check(c["registry"]["listed"] == "stable" and not errs, "S8 a trx64.toml without the key gives listed = stable (%r, %r)" % (c["registry"]["listed"], errs))
    for v in ("hidden", "test", "stable"):
        c, errs = loaded('[registry]\nlisted = "%s"\n' % v)
        check(c["registry"]["listed"] == v and not errs, "S8 listed = %s is taken" % v)
        rc, out = run_check('[registry]\nlisted = "%s"\n' % v)
        check(rc == 0, "S8 `trx64cfg.py check` passes listed = %s (rc %d)" % (v, rc))
    for v in ("Hidden", "beta", ""):
        rc, out = run_check('[registry]\nlisted = "%s"\n' % v)
        check(rc != 0 and "registry.listed" in out and "hidden, test, stable" in out, "S8 `trx64cfg.py check` refuses listed = %r naming the key and the three values (rc %d)" % (v, rc))
    rc, out = run_check('[registry]\nlisted = 1\n')
    check(rc != 0 and "registry.listed" in out, "S8 a listed that is no string is refused (rc %d)" % rc)

    # the seed's [registry] section as upstream wrote it before the key: a fork that never added the key reads as stable
    seed = '[fork]\nname = "x"\ncores = ["example"]\n\n[registry]\npublish = false\nrepository = "Jondalar/TRX64U-MC-CoreRegistry"\nmaintainer = ""\nstate = "experimental"\n'
    c, errs = loaded(seed)
    check(c["registry"]["listed"] == "stable" and not errs, "S10 the unchanged seed's [registry] (no listed key) gives listed = stable, no error")
    s9()
    if FAILS:
        sys.exit("%d check(s) failed" % len(FAILS))


def cfg_snippet(wf):
    """The Python of the step "The [registry] settings" of the job registry_config, as the runner gets it."""
    m = re.search(r"^  registry_config:\n(.*?)^  \S", wf, re.S | re.M)
    job = m.group(1) if m else ""
    m = re.search(r"<<'PY'\n(.*?)^\s*PY\s*$", job, re.S | re.M)
    return job, textwrap.dedent(m.group(1)) if m else ""


def s9():
    wf = open(os.path.join(ROOT, ".github", "workflows", "pipeline.yml")).read()
    job, code = cfg_snippet(wf)
    check("print(\"listed=\"" in code, "S9 the job registry_config prints listed (its step read out of pipeline.yml)")
    check("listed: ${{ steps.cfg.outputs.listed }}" in job, "S9 registry_config hands the printed line on as its output listed")
    m = re.search(r"^  registry:\n(.*?)^  \S", wf, re.S | re.M)
    call = m.group(1) if m else ""
    check("publish-entry.yml@" in call and "listed: ${{ needs.registry_config.outputs.listed }}" in call,
          "S9 the job registry passes that output to the registry's publish-entry.yml as the input listed")
    pair = re.compile(r"^[a-z0-9][a-z0-9_-]*=(hidden|test|stable)( [a-z0-9][a-z0-9_-]*=(hidden|test|stable))*$")
    fork = '[fork]\nname = "Fork"\ncores = ["example", "mycore"]\n\n[registry]\npublish = true\nmaintainer = "someone"\n'
    for v, want in (("test", "example=test mycore=test"), ("hidden", "example=hidden mycore=hidden"), ("stable", ""), (None, "")):
        text = fork + ('listed = "%s"\n' % v if v else "")
        with tempfile.TemporaryDirectory() as td:
            p = os.path.join(td, "trx64.toml")
            open(p, "w").write(text)
            r = subprocess.run([sys.executable, "-I", "-"], input=code, cwd=ROOT, env=dict(os.environ, TRX64_TOML=p), capture_output=True, text=True)
        out = dict(l.split("=", 1) for l in r.stdout.splitlines() if "=" in l)
        got = out.get("listed")
        ok = r.returncode == 0 and got == want and (got == "" or pair.match(got))
        check(ok, "S9 a fork with %s and cores example, mycore: the tag run's input listed is %r (rc %d%s)"
              % ("listed = %s" % v if v else "no listed key", got, r.returncode, ", " + r.stderr.strip()[-120:] if r.returncode else ""))


main()
