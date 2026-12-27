# SPDX-License-Identifier: GPL-3.0-or-later
"""Run developer-owned project commands and preview Vivado setup."""
from pathlib import Path
import os
import subprocess
import sys

from . import command, report, tomlio
from .report import InputError


# the script set of a project made with trx64mc-cli 0.2 or older (init copied it once); today's projects have repo/stage, repo/tools and repo/pipeline
OLD_SET = ("build.sh", "build_local.sh", "check_cor.sh", "large_core.tcl", "lint.sh", "pack_core.sh", "package.sh", "stage_core.py", "test.sh", "tools.toml",
           "tools_version.py")
REPO = ("repo/stage", "repo/tools", "repo/pipeline")


def old_set(root):
    """The files of the older script set in a project, [] when it has another one."""
    tools = Path(root) / "tools"
    if not (tools / "tools_version.py").is_file() or not (tools / "large_core.tcl").is_file() or (Path(root) / "ci/keys.py").is_file():
        return []
    return ["tools/" + n for n in OLD_SET if (tools / n).is_file()] + [n for n in (".github/workflows/checks.yml",) if (Path(root) / n).is_file()]


def old_set_steps(files):
    return ["did you change one of them? Keep your copy; a changed tools/large_core.tcl goes on as cores/<id>/build.tcl",
            "git rm %s && git commit -m \"The scripts of trx64mc-cli 0.2 go\"" % " ".join(files),
            " && ".join("trx64mc-cli add " + c for c in REPO) + "   (then commit; from there on `trx64mc-cli update` keeps them up to date)"]


def check_tools(root, result):
    """Informational only: a project with the older script set hears how it gets today's."""
    files = old_set(root)
    if files:
        result.check("old-scripts", report.NOTICE, "the scripts of trx64mc-cli 0.2 or older: they go on working, for the XC7A50T only and without updates",
                     path="tools", files=files)
        for step in old_set_steps(files):
            result.step(step)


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


def _cores():
    fork = _settings().get("fork")
    cores = fork.get("cores") if isinstance(fork, dict) else None
    if not isinstance(cores, list) or not cores or not all(isinstance(c, str) for c in cores):
        raise InputError("expected a list of core ids", field="fork.cores", path="trx64.toml")
    return cores


def _commands(command, check):
    """The argument lists a command stands for: the project's own tools/<command>.sh, else the scripts of repo/tools and repo/pipeline for every core."""
    own = "tools/check_cor.sh" if check else "tools/%s.sh" % command
    if Path(own).is_file():
        return [["bash", own] + ([check] if check else [])]
    need = {"build": "tools/build_local.sh", "lint": "ci/lint.sh", "test": "ci/lint.sh", "package": "tools/pack_core.sh"}[command]
    if not Path(need).is_file():
        raise InputError("the project has neither %s nor %s: %s" % (own, need, " && ".join("trx64mc-cli add " + c for c in REPO)), path=need)
    py = os.environ.get("PYTHON") or sys.executable
    if check:
        sdk = subprocess.run([py, "-I", "tools/sdk_pin.py", "--path"], capture_output=True, text=True).stdout.strip()
        if not sdk or not Path(sdk, "tools/cor_pack.py").is_file():
            raise InputError("the pinned SDK is not unpacked: python3 tools/sdk_pin.py --fetch", path="sdk.pin")
        pack = str(Path(sdk, "tools/cor_pack.py"))
        return [[py, "-I"] + (["tools/cor_part.py", pack] if check.endswith("_100T.cor") else [pack]) + ["check", check]]
    if command == "build":
        return [["bash", need, c] for c in _cores()]
    if command == "lint":
        return [["bash", need, "tree"]]
    if command == "test":
        unit = [[py, "-m", "unittest", "discover", "-s", "tests", "-p", "test_*.py"]] if list(Path("tests").glob("test_*.py")) else []
        return unit + [["bash", need, "core:" + c] for c in _cores()]
    out = [["bash", need, c, "--bit", "build/%s/out/%s.bit" % (t, t)] for c in _cores() for t in (c, c + "_100t") if Path("build", t, "out", t + ".bit").is_file()]
    if not out:
        raise InputError("no bitstream in build/<id>/out: trx64mc-cli build, or bash tools/pack_core.sh <id> --bit FILE", path="build")
    return out


def _run(args):
    r = report.Report(args.command)
    env = dict(os.environ)
    env.setdefault("PYTHON", sys.executable)
    r.data["exit_code"] = 0
    for argv in _commands(args.command, getattr(args, "check", None)):
        try:
            code = subprocess.run(argv, env=env, stdout=sys.stderr if args.json else None).returncode
        except OSError as e:
            r.check(args.command, report.FAILED, str(e))
            return r
        r.data["exit_code"] = r.data["exit_code"] or code
        r.check(args.command, report.FAILED if code else report.OK, "%s: exit %d" % (" ".join(argv), code))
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
        r.step("Run trx64mc-cli build, or bash tools/build_local.sh <core-id> --bit FILE for an existing bitstream.")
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
