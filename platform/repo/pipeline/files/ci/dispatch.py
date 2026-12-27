#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""The dispatcher of the matrix (T279.1 D4: Kawari's form, the lanes from data): what this run has to do. It reads trx64.toml and
cores/*/core.toml only; no lane, core or per-fork value is written in this file or in the workflows.

    python3 ci/dispatch.py
        prints key=value lines for $GITHUB_OUTPUT (JSON lists and objects on one line):
          lint_groups   ["tree", "core:<id>", ...]
          cores         the cores of trx64.toml [fork] cores
          entries       {"<id>": "<id>-<key>"} (ci/keys.py); a core whose core.toml `parts` names the 100T has "<id>_100t" beside it (MultiCore T53)
          missing       the bitstreams (<id>, <id>_100t) whose entry no release holds (ci/bits.py)
          vivado_host   none | local | ephemeral | builder: trx64.toml [vivado] host, none for a pull request (no code of a pull request
                        reaches a machine of the fork's or the maintainer's builder)
          vivado_label  [vivado] runner_label;  vivado_image  [vivado] image;  vivado_timeout  [vivado] timeout_minutes, the limit of one build
          hz_timeout    the limit of the rented server's one job for all missing bitstreams: vivado_timeout, twice that (at most 340) with a 100T among them
          trusted       true for a push or dispatch whose actor is in [vivado] approvers and started the run (no approval needed); with host
                        builder for a push only (the builder's rule a; a dispatch is its rule b when main holds the commit, else rule c: the approval of `vivado`)
          work_order    true when host is builder and a key is missing: WORK_ORDER_OUT (when set) is then written, the builder's work order
                        {"version": 1, "sha": GITHUB_SHA, "lanes": ["bits:<id>", ...], "entries": ["<id>-<key>", ...]}, one per missing bitstream
          publish       true for a push to a branch of [releases] publish_refs or of a tag v<x.y.z>
          registry      true when publish is, the ref is a tag v<x.y.z> and [registry] publish is on (T239.4.5)
          eph_*         the [ephemeral] values (types, locations, cap_minutes, snapshot_selector)
        and appends the plan to $GITHUB_STEP_SUMMARY when that is set.
    env  GITHUB_EVENT_NAME, GITHUB_REF_TYPE, GITHUB_REF_NAME, GITHUB_ACTOR_ID, GITHUB_ACTOR, GITHUB_TRIGGERING_ACTOR, GITHUB_SHA (GitHub
         sets them); WORK_ORDER_OUT (the matrix sets it)
"""
import json
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.join(ROOT, "tools"))
import bits  # noqa: E402
import keys  # noqa: E402
import trx64cfg  # noqa: E402


def main(argv):
    if argv:
        raise SystemExit(__doc__)
    cfg, errs = trx64cfg.load()
    if errs:
        raise SystemExit("dispatch: trx64.toml: " + "; ".join(errs))
    env = os.environ.get
    event, ref_type, ref = env("GITHUB_EVENT_NAME", "push"), env("GITHUB_REF_TYPE", "branch"), env("GITHUB_REF_NAME", "")
    cores = cfg["fork"]["cores"]
    for c in cores:
        trx64cfg.core(c)
    v = cfg["vivado"]
    targets = [t for c in cores for t in trx64cfg.targets(c)]
    entries = {c: keys.entry(c, image=v["image"]) for c in targets}
    found = {c: bits.where(e) for c, e in entries.items()}
    missing = [c for c in targets if found[c][1] is None]
    host, why = v["host"], "trx64.toml [vivado] host"
    if event not in ("push", "workflow_dispatch") and host != "none":
        host, why = "none", "a %s never reaches the fork's Vivado machines (trx64.toml says %s)" % (event, v["host"])
    trusted = (event in (("push",) if host == "builder" else ("push", "workflow_dispatch"))
               and env("GITHUB_ACTOR", "") == env("GITHUB_TRIGGERING_ACTOR", "") and env("GITHUB_ACTOR_ID", "") in [str(a) for a in v["approvers"]])
    work_order = host == "builder" and bool(missing)
    if work_order and env("WORK_ORDER_OUT"):
        sha = env("GITHUB_SHA", "")
        if not re.match(r"^[0-9a-f]{40}$", sha):
            raise SystemExit("dispatch: GITHUB_SHA %r is no commit: no work order" % sha)
        with open(env("WORK_ORDER_OUT"), "w") as f:
            json.dump({"version": 1, "sha": sha, "lanes": ["bits:" + c for c in missing], "entries": [entries[c] for c in missing]}, f, indent=1)
            f.write("\n")
    tag_v = ref_type == "tag" and re.match(r"^v\d+\.\d+\.\d+$", ref) is not None
    publish = event == "push" and (tag_v or (ref_type == "branch" and ref in cfg["releases"]["publish_refs"]))
    e = cfg["ephemeral"]
    big = any(trx64cfg.split_target(t)[1] == "t100" for t in missing)
    hz_timeout = max(v["timeout_minutes"], min(340, 2 * v["timeout_minutes"])) if big else v["timeout_minutes"]
    out = {
        "lint_groups": ["tree"] + ["core:" + c for c in cores], "cores": cores, "entries": entries, "missing": missing,
        "vivado_host": host, "vivado_label": v["runner_label"], "vivado_image": v["image"], "vivado_timeout": v["timeout_minutes"], "hz_timeout": hz_timeout,
        "trusted": trusted, "work_order": work_order, "publish": publish, "registry": publish and tag_v and cfg["registry"]["publish"],
        "eph_types": " ".join(e["types"]), "eph_locations": " ".join(e["locations"]), "eph_cap_minutes": e["cap_minutes"],
        "eph_snapshot_selector": e["snapshot_selector"],
    }
    for k, val in out.items():
        print("%s=%s" % (k, json.dumps(val, separators=(",", ":")) if isinstance(val, (list, dict, bool)) else val))
    summary = env("GITHUB_STEP_SUMMARY")
    if summary:
        rows = ["### The plan of this run", "",
                "Vivado: **%s** (%s)%s" % (host, why, "" if not missing or host == "none" else
                                           (", no approval needed" if trusted else ", after the approval of the environment `vivado`")),
                "", "| bitstream | entry | where |", "|---|---|---|"]
        for c in targets:
            repo, rel = found[c]
            rows.append("| %s | `%s` | %s |" % (c, entries[c], "%s `%s`" % (repo, rel["tag_name"]) if rel else
                                                 ("**missing**: Vivado builds it (%s)" % host if host != "none" else "**missing** (host none: red)")))
        rows += ["", "Pre-release: %s; registry entry: %s" % ("yes" if publish else "no", "yes" if out["registry"] else "no"), ""]
        with open(summary, "a") as f:
            f.write("\n".join(rows) + "\n")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
