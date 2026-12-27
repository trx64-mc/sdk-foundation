#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""ci/release.py finds the deliver-<id> folders in either layout of actions/download-artifact (no network).

    python3 -I tests/tools/test_release_dirs.py

  S1  one core: the artifact lies flat in the path (deliver/deliver.json): the path itself is the folder
  S2  two cores: one subfolder each (deliver/deliver-a, deliver/deliver-b): both, in name order
  S3  no deliver.json anywhere: release.py stops with a message, it does not pass a missing folder on
"""
import json
import os
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, os.path.join(ROOT, "ci"))
import release  # noqa: E402

fails = 0


def check(ok, what):
    global fails
    print("%s %s" % ("PASS" if ok else "FAIL", what))
    fails += 0 if ok else 1


def deliver(d, cid):
    os.makedirs(d, exist_ok=True)
    with open(os.path.join(d, "deliver.json"), "w") as f:
        json.dump({"core": cid}, f)


with tempfile.TemporaryDirectory() as t:
    one = os.path.join(t, "one")
    deliver(one, "msx")
    check(release.core_dirs([one]) == [one], "S1 one core: deliver.json in the path itself")
    two = os.path.join(t, "two")
    deliver(os.path.join(two, "deliver-b"), "b")
    deliver(os.path.join(two, "deliver-a"), "a")
    os.makedirs(os.path.join(two, "other"))
    check(release.core_dirs([two]) == [os.path.join(two, "deliver-a"), os.path.join(two, "deliver-b")],
          "S2 two cores: one subfolder each, in name order")
    empty = os.path.join(t, "empty")
    os.makedirs(empty)
    try:
        release.core_dirs([empty])
        check(False, "S3 no deliver.json: stops")
    except SystemExit as e:
        check("no deliver.json" in str(e), "S3 no deliver.json: stops (%s)" % e)
sys.exit(1 if fails else 0)
