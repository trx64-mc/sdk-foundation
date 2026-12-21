# SPDX-License-Identifier: GPL-3.0-or-later
"""The result of a command, for people and for --json (T342.01 §3).

JSON: {"schema": 1, "command": ..., "status": ..., "checks": [...], "next_steps": [...], "data": {...}} on stdout, nothing else there.
Status and exit code: ok and notice exit 0, failed exits 1, invalid (bad input) exits 2. A prompt or progress line goes to stderr
(say()), never to stdout in JSON mode.
"""
import json
import sys

SCHEMA = 1
OK, NOTICE, FAILED, INVALID = "ok", "notice", "failed", "invalid"
EXIT = {OK: 0, NOTICE: 0, FAILED: 1, INVALID: 2}
_RANK = {OK: 0, NOTICE: 1, FAILED: 2, INVALID: 3}


class InputError(Exception):
    """Invalid input (exit 2). Names the field of a file or argument, or the path, that is wrong."""

    def __init__(self, message, field=None, path=None):
        super().__init__(message)
        self.field = field
        self.path = path


class Report:
    def __init__(self, command):
        self.command = command
        self.checks = []
        self.next_steps = []
        self.data = {}

    def check(self, cid, status, message, **extra):
        if status not in EXIT:
            raise ValueError("unknown status %r" % status)
        c = {"id": cid, "status": status, "message": message}
        c.update({k: v for k, v in extra.items() if v is not None})
        self.checks.append(c)
        return c

    def step(self, text):
        self.next_steps.append(text)

    @property
    def status(self):
        worst = OK
        for c in self.checks:
            if _RANK[c["status"]] > _RANK[worst]:
                worst = c["status"]
        return worst

    def exit_code(self):
        return EXIT[self.status]

    def to_dict(self):
        return {"schema": SCHEMA, "command": self.command, "status": self.status, "checks": self.checks,
                "next_steps": self.next_steps, "data": self.data}


def from_input_error(command, e):
    r = Report(command)
    r.check("input", INVALID, str(e), field=e.field, path=e.path)
    return r


def emit(report, as_json, out=None):
    out = out or sys.stdout
    if as_json:
        out.write(json.dumps(report.to_dict(), indent=2, sort_keys=True) + "\n")
        return
    for c in report.checks:
        where = c.get("path") or c.get("field")
        out.write("%-7s %s%s: %s\n" % (c["status"], c["id"], " (%s)" % where if where else "", c["message"]))
    for s in report.next_steps:
        out.write("next: %s\n" % s)
    if not report.checks:
        out.write("%s: %s\n" % (report.command, report.status))


def say(text):
    """A prompt or progress line: always stderr, so stdout stays the report."""
    sys.stderr.write(text + "\n")
