# SPDX-License-Identifier: GPL-3.0-or-later
"""Run developer-owned project commands and preview Vivado setup."""
from pathlib import Path
import os
import re
import subprocess
import sys

from . import command, report, tomlio
from .report import InputError


TEMPLATES = {"tools": "", "ci": ".github/workflows/"}


def _tools_version(path):
    data = tomlio.load(path).get("tools")
    return data.get("version") if isinstance(data, dict) else None


def _version_key(value):
    if not isinstance(value, str) or not re.fullmatch(r"[0-9]+\.[0-9]+\.[0-9]+", value):
        raise ValueError("expected [tools] version X.Y.Z")
    return tuple(map(int, value.split(".")))


def check_tools(root, result, public_version=None):
    """Informational only. The caller may supply a public version after an explicit online check."""
    rel = "tools/tools.toml"
    local = Path(root) / rel
    if not local.is_file():
        return
    try:
        version = _tools_version(local)
        reference = public_version
        source = "public Foundation repository"
        if reference is None:
            reference = _tools_version(Path(__file__).parent / "templates/tools" / rel)
            source = "installed CLI templates"
        newer = _version_key(version) < _version_key(reference)
    except (OSError, ValueError, InputError) as e:
        result.check("tools-version", report.NOTICE, f"Cannot compare tools versions: {e}", path=rel)
        return
    message = f"Local tools {version}, {source} {reference}."
    if newer:
        message += " Review the public scripts and copy any changes you want."
    result.check("tools-version", report.NOTICE if newer else report.OK, message,
                 path=rel, installed=version, reference=reference, source=source, newer=newer)


def register(sub):
    for stage in ("build", "lint", "test", "package"):
        p = command.add(sub, stage, "run the project's " + stage + " command", _run)
        if stage == "package":
            p.add_argument("--check", metavar="FILE", help="check an existing .cor without rebuilding")
    p = command.add(sub, "setup", "preview developer-owned Vivado infrastructure", _setup)
    p.add_argument("tool", choices=["vivado"])
    p.add_argument("--host", choices=["none", "local", "ephemeral"])
    p.add_argument("--dry-run", action="store_true")


def _settings():
    if not Path("trx64.toml").exists():
        return {}
    try:
        return tomlio.load("trx64.toml")
    except (OSError, ValueError) as e:
        raise InputError(str(e), path="trx64.toml") from e


def _run(args):
    r = report.Report(args.command)
    if getattr(args, "check", None):
        argv = ["bash", "tools/check_cor.sh", args.check]
    else:
        argv = ["bash", "tools/" + args.command + ".sh"]
    try:
        env = dict(os.environ)
        env.setdefault("PYTHON", sys.executable)
        result = subprocess.run(argv, env=env, stdout=sys.stderr if args.json else None)
    except OSError as e:
        r.check(args.command, report.FAILED, str(e))
        return r
    r.data["exit_code"] = result.returncode
    r.check(args.command, report.FAILED if result.returncode else report.OK, f"exit {result.returncode}")
    return r


def _setup(args):
    settings = _settings()
    vivado = settings.get("vivado", {})
    if not isinstance(vivado, dict):
        raise InputError("expected [vivado]")
    host = args.host or vivado.get("host", "none")
    if host not in ("none", "local", "ephemeral"):
        raise InputError("unknown Vivado host", field="vivado.host")
    r = report.Report(args.command)
    r.data.update(host=host, dry_run=True)
    r.check("vivado", report.NOTICE, f"{host} plan only. No resources created.")
    r.step("Prepare Linux x86-64, Docker and your Vivado installation. Run vivado/build_image.sh <install-dir>.")
    if host == "none":
        r.step("Run bash tools/build.sh or bash tools/build_local.sh <core-id> --bit FILE for an existing bitstream.")
    elif host == "local":
        r.step("Restrict the runner to trusted jobs and follow runners/local/install.sh on your own host.")
    else:
        cfg = settings.get("ephemeral", {})
        if not isinstance(cfg, dict):
            raise InputError("expected [ephemeral]")
        for key, default in (("types", ["ccx23", "ccx33"]), ("locations", ["nbg1", "fsn1"])):
            values = cfg.get(key, default)
            if not isinstance(values, list) or not values or not all(isinstance(v, str) and v for v in values):
                raise InputError("expected a nonempty list", field="ephemeral." + key)
            r.data[key] = values
        cap = cfg.get("cap_minutes", 360)
        if type(cap) is not int or cap <= 0:
            raise InputError("expected positive minutes", field="ephemeral.cap_minutes")
        r.data["cap_minutes"] = cap
        r.step(f"Review paid server choices {r.data['types']} in {r.data['locations']}, power-off cap {cap} minutes.")
        r.step("Create a Hetzner project and repository-only GitHub App. Configure HCLOUD_TOKEN and EPH_APP_KEY as secrets, "
               "EPH_APP_ID as a variable. Require approval for the vivado environment.")
        r.step("Save the image with --save vivado-env.tar.zst. Preview ci/ephemeral/snapshot.sh --dry-run before approving costs.")
        r.step("Enable the sweep. Check vivado_server.py status and hcloud.sh list after cancellation. "
               "Verify server deletion and runner removal. A retained snapshot still costs money.")
    if not args.dry_run:
        r.check("apply", report.FAILED, "automated setup is unavailable, use --dry-run for manual steps")
    return r
