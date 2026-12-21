# SPDX-License-Identifier: GPL-3.0-or-later
"""How a module adds its commands (framework). A command module calls add() from its register(sub); cli.py is not edited per command.

The handler gets the parsed arguments and returns a report.Report; it may raise report.InputError for bad input (exit 2).
"""
from . import report


def add(sub, name, help_text, handler):
    p = sub.add_parser(name, help=help_text, description=help_text)
    p.add_argument("--json", action="store_true", help="print the result as JSON on stdout (schema 1)")
    p.set_defaults(handler=handler, command=name)
    return p


def not_implemented(package, owner):
    """The handler of a command whose work package has not delivered it yet: a failed check that names the package and its owner."""

    def handler(args):
        r = report.Report(args.command)
        r.check("not-implemented", report.FAILED, "%s is not implemented yet (MultiCore T342.%s, %s)" % (args.command, package, owner))
        return r

    return handler
