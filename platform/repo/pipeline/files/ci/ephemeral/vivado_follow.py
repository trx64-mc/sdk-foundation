#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# PROVENANCE: TRX64-Ultimate ci/ephemeral/vivado_follow.py (branch u27-hetzner, 45ee98e; Alex Damhuis' code in both repositories), K2. Changed
# here: the design in the docstring's example.
"""K2 (TRX64-Ultimate U27 D8, Alex, 2026-12-01): Vivado's progress, live and filtered, in the step log of job hz_vivado.

    ci/ephemeral/vivado_follow.py --pid PID [--interval SECONDS] LOG...

ci/ephemeral/vivado_build.sh starts the Vivado container in the background and this script beside it, with the container client's PID and
every designs/<design>/build/vivado.log of the tree. ci/bitstream.sh hands Vivado's own output through a grep that keeps only ERROR,
CRITICAL WARNING and === lines and comes out in blocks (a pipe's buffer); the log file is written as Vivado goes. So this script reads the
log files: each LOG may not exist yet, may grow, may be written anew (its size falls: read from its start again). Every complete line that
FILTER matches goes to stdout at once (flushed per line), behind the design's name ("c64_kawari | "): the start, end and time of each step,
the phases, the intermediate timing summaries (WNS, TNS), the routing overlap counts, every ERROR and CRITICAL WARNING, build.tcl's ===
lines. A few hundred lines per design; the whole log stays in the entry's reports and in the job's artifact logs-vivado-ephemeral (failed, cancelled or timed out too).

The script ends when PID is gone (Vivado finished, failed or was killed), after one last read; a last line without its newline (a Vivado
that died while writing) is printed when it matches. It never waits for more than that, so it cannot hold the job.
"""
import argparse
import os
import re
import sys
import time

FILTER = re.compile(r"""^(?:
    ===\ .*                                         # build.tcl's own marks
  | Command:\ .*                                    # a step starts (synth_design, opt_design, place_design, phys_opt_design, ...)
  | [a-z_]+\ completed\ successfully.*              # ... and ends
  | [a-z_]+:\ Time\ \(s\):.*                        # ... and its time
  | Phase\ [0-9][0-9.]*\ (?!.*\|\ Checksum:).*      # a phase starts (its end line repeats the name with a checksum)
  | (?:Starting|Ending)\ .*\ Task\b.*               # the tasks of opt, place, route, physopt
  | (?:Start|Finished)\ .*                          # synthesis' progress
  | (?:ERROR|CRITICAL\ WARNING):.*
  | .*\b(?:WNS|TNS)=.*                              # the intermediate and final timing summaries
  | .*Number\ of\ Nodes\ with\ overlaps.*           # the router's overlap count per iteration
)$""", re.X)


def design_of(path):
    """designs/<design>/build/vivado.log -> <design>"""
    parts = os.path.normpath(path).split(os.sep)
    return parts[-3] if len(parts) >= 3 else os.path.basename(path)


def alive(pid):
    try:
        os.kill(pid, 0)
    except ProcessLookupError:
        return False
    except PermissionError:
        return True
    return True


class Follower:
    def __init__(self, logs):
        self.logs = logs
        self.pos = {p: 0 for p in logs}
        self.part = {p: b"" for p in logs}

    def emit(self, path, raw):
        line = raw.decode("utf-8", "replace").rstrip("\r")
        if FILTER.match(line):
            sys.stdout.write("%s | %s\n" % (design_of(path), line))
            sys.stdout.flush()

    def read(self, last=False):
        for p in self.logs:
            try:
                size = os.path.getsize(p)
            except OSError:
                continue
            if size < self.pos[p]:          # written anew
                self.pos[p], self.part[p] = 0, b""
            if size > self.pos[p]:
                with open(p, "rb") as f:
                    f.seek(self.pos[p])
                    data = f.read()
                self.pos[p] += len(data)
                lines = (self.part[p] + data).split(b"\n")
                self.part[p] = lines.pop()
                for raw in lines:
                    self.emit(p, raw)
            if last and self.part[p]:
                self.emit(p, self.part[p])
                self.part[p] = b""


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--pid", type=int, required=True, help="the process whose end ends the following (the Vivado container's client)")
    ap.add_argument("--interval", type=float, default=0.5, help="seconds between two reads")
    ap.add_argument("logs", nargs="+")
    a = ap.parse_args()
    f = Follower(a.logs)
    while alive(a.pid):
        f.read()
        time.sleep(a.interval)
    f.read(last=True)
    return 0


if __name__ == "__main__":
    sys.exit(main())
