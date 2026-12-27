# SPDX-License-Identifier: GPL-3.0-or-later
"""trx64mc-cli: the entry point (framework). Each work package's module registers its own commands; this file lists the modules only."""
import argparse
import importlib
import sys

from . import VERSION, report

# one module per work package of MultiCore T342 (owner in docs/specs/T342-00-coordination.md)
MODULES = ("bootstrap", "gateware", "sdk", "updates", "delivery", "registry", "publishsetup")


def parser():
    p = argparse.ArgumentParser(prog="trx64mc-cli", description="Create, update, build and register an independent TRX64 MultiCore core.")
    p.add_argument("--version", action="version", version="trx64mc-cli " + VERSION)
    sub = p.add_subparsers(metavar="COMMAND")
    for name in MODULES:
        importlib.import_module("trx64mc." + name).register(sub)
    return p


def main(argv=None):
    p = parser()
    args = p.parse_args(argv)
    if not getattr(args, "handler", None):
        p.print_help(sys.stderr)
        return 2
    try:
        r = args.handler(args)
    except report.InputError as e:
        r = report.from_input_error(args.command, e)
    except KeyboardInterrupt:           # while something is written, the command itself says how to go on (updates._apply)
        report.say("\ninterrupted")
        return 130
    report.emit(r, args.json)
    return r.exit_code()


if __name__ == "__main__":
    sys.exit(main())
