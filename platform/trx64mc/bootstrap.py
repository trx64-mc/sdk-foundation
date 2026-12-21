# SPDX-License-Identifier: GPL-3.0-or-later
"""Create an independent core (T342.01). Owner: Claude (MultiCore docs/specs/T342-00-coordination.md).

    trx64mc-cli init [DIR]                                   ask the answers (prompts on stderr), show the plan, create DIR after a yes
    trx64mc-cli init --answers FILE --non-interactive [DIR]   the answers file is the acceptance; nothing is asked
    trx64mc-cli init ... --dry-run                           the plan only; DIR is not created
    trx64mc-cli doctor [--root DIR]                          tools, caches, unresolved requirements and paths; provisions nothing

DIR (default ./<id>) must not exist or be an empty folder. Releases come from one store folder (--store DIR or $TRX64MC_STORE, the
layout of T342.04): <kit>.kit-index.json beside its archive, <tools>.kit-index.json (template groups templates/<g>), <sdk>.sdk.pin.

init resolves the components with gateware.resolve (root scope: blocks/<group>/<name>/...), stages the whole project in a temporary folder
beside DIR (the skeleton of templates/project/tree, the components and template groups through updates.apply_import with their source
history, sdk.pin, trx64.toml, cores/<id>/stage.toml, the resolved answers), then moves it into place. git = true runs `git init` only: no
commit, no remote, no push. The skeleton is the developer's from then on; no update touches it.

cores/<id>/stage.toml (coordination §6): `[files]` maps each legacy stage path to the file of the project the large-core build stages
there. A kit file's stage path comes from the Standard map (templates/project/standard.toml [stage], made from core-example's
blocks.lock, the rows tools/blocks_pin.py wrote), with the file's imported place. A kit file the map does not name has no stage path;
init lists it as wiring to do (cores/<id>/wiring.toml), and doctor lists that file's lines as unresolved.
"""
import os
import re
import shutil
import subprocess
import sys
import tempfile

from . import answers as answers_mod
from . import command, gateware, kitindex, paths, plans, sdk, sources, tomlio, updates
from .delivery import TEMPLATES
from .report import FAILED, NOTICE, OK, InputError, Report, say
from .store import LocalStore

PACKAGE, OWNER = "01", "Claude"
HERE = os.path.dirname(os.path.abspath(__file__))
TEMPLATE_DIR = os.path.join(HERE, "templates")
PROJECT_DIR = os.path.join(TEMPLATE_DIR, "project")
ANSWERS = "trx64.answers.toml"
STAGE = updates.STAGE_MAP     # cores/<id>/stage.toml, the schema of T342.04 (updates.py docstring)
WIRING = "wiring.toml"
TEMPLATE_TOKENS = ("@CORE_ID@", "@CORE_NAME@", "@TARGET@")     # coordination §3: the tokens of the shared template groups


def register(sub):
    p = command.add(sub, "init", "create a project from the answers (interactive or --answers FILE --non-interactive)", _init)
    p.add_argument("path", nargs="?", help="the new project's folder (default ./<id>); it must not exist or be empty")
    p.add_argument("--answers", metavar="FILE", help="answers.toml (schema 1); interactive: its values are the defaults")
    p.add_argument("--non-interactive", action="store_true", help="never prompt; the answers file is the acceptance")
    p.add_argument("--store", default=None, help="the release store folder (default: $TRX64MC_STORE)")
    p.add_argument("--dry-run", action="store_true", help="show the plan, create nothing")
    p = command.add(sub, "doctor", "check tools, caches, unresolved requirements and paths; provisions nothing", _doctor)
    p.add_argument("--root", default=".", help="the project's root (default: the current folder)")
    p.add_argument("--store", default=None, help="the release store folder (default: $TRX64MC_STORE)")


# ---------------------------------------------------------------------------------------------------------------- templates


def standard():
    """templates/project/standard.toml: {components, bindings, stage}."""
    d = tomlio.load(os.path.join(PROJECT_DIR, "standard.toml"))
    return {"components": list(d["components"]), "bindings": dict(d["bindings"]), "stage": dict(d["stage"])}


def tokens(a):
    """The tokens of the project group: the shared three (coordination §3) and the core's identity, as core-example's new_core.py makes it."""
    four = re.sub(r"[^A-Z0-9]", "", a.id.upper())[:4].ljust(4, "X")
    return {"@CORE_ID@": a.id, "@CORE_NAME@": a.name, "@TARGET@": a.target, "@PART@": answers_mod.TARGETS[a.target],
            "@FOUR_CC@": four, "@FOUR_CC_HEX@": "".join("%02X" % ord(c) for c in reversed(four)), "@SHORT_TITLE@": a.id.upper()[:12],
            "@PROFILE@": a.profile, "@KIT@": a.kit or "none", "@SDK@": a.sdk or "none"}


def render(data, toks):
    """data with every token replaced; bytes that are not UTF-8 text come back unchanged."""
    try:
        t = data.decode("utf-8")
    except UnicodeDecodeError:
        return data
    for k, v in toks.items():
        t = t.replace(k, v)
    return t.encode("utf-8")


def render_path(rel, toks):
    """A template path: tokens replaced; a part `dot-x` becomes `.x` (setuptools' package data leaves dot files out)."""
    parts = []
    for p in rel.split("/"):
        for k, v in toks.items():
            p = p.replace(k, v)
        parts.append("." + p[4:] if p.startswith("dot-") else p)
    return "/".join(parts)


def tree_files(folder, toks, mode=None):
    """{project path: (bytes, mode)} of a template folder, rendered. Modes are set, not read: a wheel need not keep them (mode(rel) or
    100644)."""
    out = {}
    for dp, dns, fns in os.walk(folder):
        dns[:] = sorted(d for d in dns if d != "__pycache__")
        for fn in sorted(fns):
            full = os.path.join(dp, fn)
            rel = render_path(os.path.relpath(full, folder).replace(os.sep, "/"), toks)
            with open(full, "rb") as f:
                out[rel] = (render(f.read(), toks), (mode(rel) if mode else None) or "100644")
    return out


def copy_folder(src, dest_prefix, field):
    """{dest_prefix + path: (bytes, mode)} of a developer's folder: regular files only (a link is refused, never followed)."""
    if not os.path.isdir(src):
        raise InputError("%s is not a folder" % src, field=field, path=src)
    out = {}
    for dp, dns, fns in os.walk(src):
        dns.sort()
        for n in sorted(dns + fns):
            full = os.path.join(dp, n)
            if os.path.islink(full):
                raise InputError("%s is a symbolic link; init copies regular files only" % full, field=field, path=full)
            if n in fns:
                rel = paths.check_rel(os.path.relpath(full, src).replace(os.sep, "/"), field)
                with open(full, "rb") as f:
                    out[dest_prefix + rel] = (f.read(), paths.git_mode(full))
    if not out:
        raise InputError("%s holds no file" % src, field=field, path=src)
    return out


# ---------------------------------------------------------------------------------------------------------------- answers


def releases_of(store, kind):
    """Release names of one kind in the store: kit-*, tools-* (a .kit-index.json) or sdk-* (a .sdk.pin), newest first."""
    if not store or not os.path.isdir(store):
        return []
    suffix = ".sdk.pin" if kind == "sdk" else "." + kitindex.NAME
    names = [n[:-len(suffix)] for n in os.listdir(store) if n.endswith(suffix) and n.startswith(kind + "-")]
    return sorted(names, key=lambda r: updates._vkey(r)[1], reverse=True)


def check_answers(a):
    """The rules between fields (answers.py checks each field on its own)."""
    if a.profile == "standard":
        if a.hdl:
            raise InputError("hdl is for the custom profile; standard brings its own core", field="hdl")
        if a.app != "standard":
            raise InputError("the standard profile has the standard app", field="app")
        if not a.kit:
            raise InputError("the standard profile imports the Standard components: kit names their release", field="kit")
    if a.app == "standard" and not a.sdk:
        raise InputError("the standard app links against the App SDK: sdk names its release", field="sdk")
    if a.app == "custom" and not a.app_source:
        raise InputError("app = \"custom\" copies app_source into cores/<id>/app/", field="app_source")
    if a.app != "custom" and a.app_source:
        raise InputError("app_source is used only with app = \"custom\"", field="app_source")
    if a.components and not a.kit:
        raise InputError("components come from a kit release: set kit", field="kit")
    for k in ("kit", "sdk", "tools"):
        v = getattr(a, k)
        if v and not re.match(r"^%s-[0-9]+(\.[0-9]+)*$" % k, v):
            raise InputError("%s must be a release name %s-X.Y.Z" % (k, k), field=k)
    for k in ("hdl", "app_source"):
        v = getattr(a, k)
        if v and not os.path.isabs(v):
            raise InputError("%s must be an absolute path (in an answers file a relative one is read from the file's folder)" % k, field=k)


def from_file(path):
    try:
        d = tomlio.load(path)
    except OSError as e:
        raise InputError("cannot read %s: %s" % (path, e), field="answers", path=path)
    base = os.path.dirname(os.path.abspath(path))
    for k in ("hdl", "app_source"):
        if isinstance(d.get(k), str) and d[k] and not os.path.isabs(d[k]):
            d[k] = os.path.normpath(os.path.join(base, d[k]))
    return answers_mod.from_dict(d)


def _prompt(question, default, check=None):
    """One answer from stdin; the question goes to stderr, never to stdout (the report's)."""
    while True:
        sys.stderr.write("%s%s: " % (question, " [%s]" % default if default not in (None, "") else ""))
        sys.stderr.flush()
        line = sys.stdin.readline()
        if line == "":
            raise InputError("the input ended before every answer was given (use --answers FILE --non-interactive)")
        v = line.strip() or (default if default is not None else "")
        err = check(v) if check else None
        if not err:
            return v
        say("  " + err)


def _one(allowed):
    return lambda v: None if v in allowed else "one of " + ", ".join(allowed)


def _ids(text):
    return [c.strip() for c in text.split(",") if c.strip()]


def ask(base, store):
    """The answers, asked one by one; base (from --answers) gives the defaults."""
    d = answers_mod.to_dict(base) if base else {}
    out = {"schema": 1}
    out["id"] = _prompt("Core id (a-z, 0-9, _; 2-24 characters, a letter first)", d.get("id"),
                        lambda v: None if answers_mod.ID.match(v) else "not a core id")
    out["name"] = _prompt("Display name", d.get("name") or out["id"].replace("_", " ").title(),
                          lambda v: None if answers_mod.NAME.match(v) else "1-40 characters, no quote, backslash or control character")
    out["target"] = _prompt("Board (%s)" % ", ".join("%s = %s" % kv for kv in answers_mod.TARGETS.items()), d.get("target", "c64u"),
                            _one(tuple(answers_mod.TARGETS)))
    out["profile"] = _prompt("Profile: standard (a working full design) or custom (your HDL)", d.get("profile", "standard"),
                             _one(answers_mod.PROFILES))
    kits = releases_of(store, "kit")
    out["kit"] = _prompt("Kit release (%s)" % (", ".join(kits) or "none in the store"), d.get("kit") or (kits[0] if kits else ""))
    if out["profile"] == "standard":
        std = standard()["components"]
        say("The Standard components: " + ", ".join(std))
        extra = _prompt("More components (catalog ids, comma separated; empty: none)", ",".join(c for c in d.get("components", []) if c not in std))
        out["components"] = std + [c for c in _ids(extra) if c not in std]
        out["app"] = "standard"
    else:
        out["components"] = _ids(_prompt("Components (catalog ids, comma separated, e.g. cpus/cpu-6502-skibo; empty: none)",
                                         ",".join(d.get("components", []))))
        out["hdl"] = _prompt("Folder of your HDL (copied into cores/<id>/rtl/; empty: none yet)", d.get("hdl", ""),
                             lambda v: None if not v or os.path.isdir(v) else "no such folder")
        out["app"] = _prompt("App: standard (the example app), custom (your folder) or none", d.get("app", "standard"), _one(answers_mod.APPS))
        if out["app"] == "custom":
            out["app_source"] = _prompt("Folder of your app (copied into cores/<id>/app/)", d.get("app_source", ""),
                                        lambda v: None if v and os.path.isdir(v) else "no such folder")
    sdks = releases_of(store, "sdk")
    out["sdk"] = _prompt("App SDK release (%s; empty: no TRX64 SDK)" % (", ".join(sdks) or "none in the store"),
                         d.get("sdk") or (sdks[0] if sdks and out["app"] == "standard" else ""))
    tools = releases_of(store, "tools")
    out["tools"] = _prompt("Template release (%s; empty: the CLI's own templates, no update history)" % (", ".join(tools) or "none in the store"),
                           d.get("tools") or (tools[0] if tools else ""))
    out["ci"] = _prompt("CI workflow: none or github (a workflow file only; no repository is created)", d.get("ci", "none"), _one(answers_mod.CIS))
    out["git"] = _prompt("git init the new folder (no commit, no remote)? yes/no", "yes" if d.get("git", True) else "no",
                         _one(("yes", "no"))) == "yes"
    for k in ("hdl", "app_source"):
        if out.get(k):
            out[k] = os.path.abspath(out[k])
    out["bindings"] = dict(d.get("bindings", {}))
    return answers_mod.from_dict(out)


# ---------------------------------------------------------------------------------------------------------------- the plan


class Plan:
    """Everything init writes, decided before anything is written. Bad answers raise InputError naming the field."""

    def __init__(self, a, store, interactive):
        self.a, self.store = a, store
        self.files = {}                 # project path -> (bytes, mode): skeleton, generated files, the CLI's own templates
        self.imports = plans.ImportPlan()
        self.render = []                # destinations of imported template files, rendered after the import
        self.wiring = []                # what the developer still has to wire, listed before the build
        self.notices = []
        self.toks = tokens(a)
        check_answers(a)
        self._kit(interactive)
        self._templates()
        self._skeleton()
        self._generated()
        self._collisions()

    def _store_file(self, name, field):
        if not self.store:
            raise InputError("%s needs the release store: give --store DIR or set TRX64MC_STORE" % field, field="store")
        p = os.path.join(self.store, name)
        if not os.path.isfile(p):
            raise InputError("%s is not in the store %s" % (name, self.store), field=field, path=p)
        return p

    def _index(self, release, field):
        return kitindex.load(self._store_file(release + "." + kitindex.NAME, field))

    def _kit(self, interactive):
        a = self.a
        std = standard() if a.profile == "standard" else None
        comps = list(a.components)
        if std:
            comps = comps or list(std["components"])
            missing = [c for c in std["components"] if c not in comps]
            if missing:
                raise InputError("the standard profile needs the Standard components; missing: " + ", ".join(missing), field="components")
        if not comps:
            return
        index = self._index(a.kit, "kit")
        bindings = dict(std["bindings"] if std else {})
        bindings.update(a.bindings)
        while True:
            try:
                plan = gateware.resolve(index, comps, bindings, "")
            except InputError as e:
                raise InputError("%s (kit %s)" % (e, a.kit), field="bindings" if "does not provide" in str(e) else "components")
            if not plan.ambiguities or not interactive:
                break
            for amb in plan.ambiguities:
                choices = amb["choices"] + ["local"]
                v = _prompt("%s needs %s: bind it to %s" % (amb["component"], amb["need"], " or ".join(choices)),
                            amb["choices"][0] if len(amb["choices"]) == 1 else "local", _one(tuple(choices)))
                bindings[amb["need"]] = a.bindings[amb["need"]] = v
        if plan.ambiguities:
            raise InputError("unresolved needs (bind each in [bindings] to \"local\" or a catalog id): " + "; ".join(
                "%s needs %s (candidates: %s)" % (x["component"], x["need"], ", ".join(x["choices"]) or "none in the kit")
                for x in plan.ambiguities), field="bindings")
        additions = [c.id for c in plan.components if not c.requested]
        if additions and not interactive:
            raise InputError("the components need %s: add them to components (the answers are the acceptance)" % ", ".join(additions),
                             field="components")
        a.components = comps + [c for c in additions if c not in comps]
        self.imports.components += plan.components
        wired = set(std["components"]) if std else set()       # the Standard skeleton wires its own components
        self.wiring += [n for n in plan.notes if n.split(":", 1)[0] not in wired]
        # the stage map: each kit file the Standard map names, at its imported place
        by_from = {f.from_: f.to for c in plan.components for f in c.files}
        smap, mapped = {}, set()
        for st, kit_path in (std or standard())["stage"].items():
            if kit_path in by_from:
                smap[st] = by_from[kit_path]
                mapped.add(kit_path)
            elif std:
                raise InputError("kit %s has no %s, which the Standard build stages at %s" % (a.kit, kit_path, st), field="kit", path=kit_path)
        for c in plan.components:
            notices = set(index.get(c.id).licence_files)
            n = sum(1 for f in c.files if f.from_ not in mapped and f.from_ not in notices)
            if n and c.id not in wired:
                self.wiring.append("%s: %d of its files have no stage path; add the ones your build reads to cores/%s/%s" % (c.id, n, a.id, STAGE))
        if smap:
            self.files["cores/%s/%s" % (a.id, STAGE)] = (tomlio.dumps({"schema": 1, "files": dict(sorted(smap.items()))}).encode(), "100644")

    def _templates(self):
        a = self.a
        groups = ["tools"] + (["ci"] if a.ci == "github" else [])
        if not a.tools:
            self.notices.append("the templates are the CLI's own, not under source history (no tools release): `trx64mc-cli update` "
                                "cannot update tools/ or the workflow")
            toks = {k: self.toks[k] for k in TEMPLATE_TOKENS}
            for g in groups:
                for rel, v in tree_files(os.path.join(TEMPLATE_DIR, g), toks, lambda p: "100755" if p.endswith(".sh") else None).items():
                    self.files[TEMPLATES[g] + rel] = v
            return
        index = self._index(a.tools, "tools")
        for g in groups:
            c = index.get("templates/" + g)
            if not c:
                raise InputError("%s holds no template group templates/%s" % (a.tools, g), field="tools")
            base = "blocks/templates/%s/" % g
            files = []
            for f in c.files:
                if not f.path.startswith(base):
                    raise InputError("%s: %s is outside %s" % (a.tools, f.path, base), field="tools", path=f.path)
                files.append(plans.PlannedFile(f.path, TEMPLATES[g] + f.path[len(base):], f.sha256, f.mode))
            self.imports.components.append(plans.PlannedComponent("template:" + g, index.release, index.repository, index.commit,
                                                                  index.archive, index.archive_sha256, "", files))
            self.render += [f.to for f in files]

    def _skeleton(self):
        a, t = self.a, self.toks
        tree = os.path.join(PROJECT_DIR, "tree")
        self.files.update(tree_files(os.path.join(tree, "common"), t))
        core = "cores/%s/" % a.id
        if a.profile == "standard":
            self.files.update(tree_files(os.path.join(tree, "standard"), t))
        else:
            hdl = copy_folder(a.hdl, core + "rtl/", "hdl") if a.hdl else {}
            top = core + "rtl/layer2_%s.v" % a.id
            if top in hdl:
                hdl[core + "layer2_%s.v" % a.id] = hdl.pop(top)
            else:
                self.wiring.append("cores/%s/layer2_%s.v: write the module layer2_%s with the host's port list "
                                   "(blocks/host-platform/large-core-host/contract/layer2_ports.txt)" % (a.id, a.id, a.id))
            rtl = [p[len(core):] for p in sorted(hdl) if p.startswith(core + "rtl/") and re.search(r"\.(v|sv|vhd|vhdl)$", p)]
            self.files.update(tree_files(os.path.join(tree, "custom"), dict(t, **{"@RTL@": ", ".join('"%s"' % r for r in rtl)})))
            self.files.update(hdl)
            self.wiring.append("cores/%s/core.toml rtl lists your HDL in sorted order: put it in compile order" % a.id)
            self.wiring.append("cores/%s/%s: name every file your design reads outside cores/%s/ at the place the build reads it"
                               % (a.id, STAGE, a.id))
        if a.app == "standard":
            self.files.update(tree_files(os.path.join(tree, "app"), t))
        elif a.app == "custom":
            self.files.update(copy_folder(a.app_source, core + "app/", "app_source"))
        else:
            self.wiring.append("no app: tools/pack_core.sh needs cores/%s/app/ (sdk.toml, desc.toml) to make a .cor" % a.id)

    def _generated(self):
        a = self.a
        if a.sdk:
            with open(self._store_file(a.sdk + ".sdk.pin", "sdk"), "rb") as f:
                pin = f.read()
            if updates._pin_fields(pin).get("sdk_release") != a.sdk:
                raise InputError("%s.sdk.pin names another release" % a.sdk, field="sdk")
            self.files["sdk.pin"] = (pin, "100644")
        cfg = ("# Repository settings (the sections core-example's tools/trx64cfg.py knows; a missing key takes its default).\n" +
               tomlio.dumps({"fork": {"name": a.name, "cores": [a.id]}, "vivado": {"host": "none", "image": "vivado-env:2024.1"},
                             "registry": {"publish": False}}))
        self.files["trx64.toml"] = (cfg.encode(), "100644")
        if self.wiring:
            self.files["cores/%s/%s" % (a.id, WIRING)] = (
                ("# What init could not wire (T342.01 S2). doctor lists each entry as unresolved; delete an entry when it is done.\n" +
                 tomlio.dumps({"schema": 1, "open": list(self.wiring)})).encode(), "100644")

    def answers_bytes(self):
        return ("# The answers this project was made from (trx64mc-cli init, schema 1). They replay the creation only; later changes go\n"
                "# through the project's files and trx64mc-cli update.\n" + tomlio.dumps(answers_mod.to_dict(self.a))).encode()

    def _collisions(self):
        seen = set()
        for p in list(self.files) + [ANSWERS, sources.NAME] + self.imports.destinations():
            paths.check_rel(p, "path")
            if p in seen:
                raise InputError("two parts of the plan write %s" % p, field="path", path=p)
            seen.add(p)

    def all_paths(self):
        return sorted(list(self.files) + [ANSWERS] + self.imports.destinations() + ([sources.NAME] if self.imports.components else []))


# ---------------------------------------------------------------------------------------------------------------- init


def _target(args, a):
    path = os.path.abspath(args.path or a.id)
    if os.path.lexists(path):
        if os.path.islink(path) or not os.path.isdir(path):
            raise InputError("%s exists and is not a folder" % path, field="path", path=path)
        if os.listdir(path):
            raise InputError("%s is not empty; init never writes into an occupied folder" % path, field="path", path=path)
    parent = os.path.dirname(path)
    if not os.path.isdir(parent):
        raise InputError("the parent folder %s does not exist" % parent, field="path", path=parent)
    return path


def _write(root, files):
    for rel, (data, mode) in sorted(files.items()):
        full = paths.contained(root, rel)
        os.makedirs(os.path.dirname(full), exist_ok=True)
        with open(full, "xb") as f:
            f.write(data)
        os.chmod(full, 0o755 if mode == "100755" else 0o644)


def _show(plan, target):
    a = plan.a
    say("Plan: %s (%s, profile %s, %s)" % (target, a.id, a.profile, a.target))
    groups = {}
    for p in plan.all_paths():
        groups.setdefault(p.split("/")[0], []).append(p)
    for g in sorted(groups):
        say("  %-28s %d file%s" % (g, len(groups[g]), "" if len(groups[g]) == 1 else "s"))
    for c in plan.imports.components:
        say("  import %s %s (%d files)%s" % (c.id, c.release, len(c.files), "" if c.requested else "  [needed by the selection]"))
    for w in plan.wiring:
        say("  to wire: " + w)
    for n in plan.notices:
        say("  notice: " + n)
    say("  git: %s" % ("git init only (no commit, no remote)" if a.git else "no repository"))


def _init(args):
    store = args.store or os.environ.get("TRX64MC_STORE") or None
    interactive = not args.non_interactive
    base = from_file(args.answers) if args.answers else None
    if not interactive and base is None:
        raise InputError("--non-interactive needs --answers FILE", field="answers")
    a = ask(base, store) if interactive else base
    target = _target(args, a)
    plan = Plan(a, store, interactive)
    r = Report(args.command)
    r.data = {"root": target, "answers": answers_mod.to_dict(a), "files": plan.all_paths(), "wiring": list(plan.wiring),
              "components": [{"id": c.id, "release": c.release, "requested": c.requested, "files": len(c.files)}
                             for c in plan.imports.components], "created": False}
    for n in plan.notices:
        r.check("templates", NOTICE, n)
    for w in plan.wiring:
        r.check("wiring", NOTICE, w)
    stage = tempfile.mkdtemp(prefix=".trx64mc-init-", dir=os.path.dirname(target))
    try:
        _write(stage, plan.files)
        if plan.imports.components:
            res = updates.apply_import(stage, plan.imports, LocalStore(store))
            if res.status == FAILED:
                r.checks += [c for c in res.checks if c["status"] == FAILED]
                r.step("nothing was created")
                return r
            for rel in plan.render:
                full = paths.contained(stage, rel)
                with open(full, "rb") as f:
                    data = f.read()
                out = render(data, {k: plan.toks[k] for k in TEMPLATE_TOKENS})
                if out != data:
                    with open(full, "wb") as f:
                        f.write(out)
        _write(stage, {ANSWERS: (plan.answers_bytes(), "100644")})
        if args.dry_run:
            r.check("plan", OK, "%d files for %s; nothing was created (--dry-run)" % (len(plan.all_paths()), target))
            return r
        if interactive:
            _show(plan, target)
            if _prompt("Create it? yes/no", "no", _one(("yes", "no", "y", "n"))) not in ("yes", "y"):
                r.check("cancelled", FAILED, "init was cancelled; nothing was created", path=target)
                return r
        if os.path.isdir(target):
            if os.listdir(target):
                raise InputError("%s is not empty any more" % target, field="path", path=target)
            for n in sorted(os.listdir(stage)):
                os.rename(os.path.join(stage, n), os.path.join(target, n))
        else:
            os.rename(stage, target)
    finally:
        if os.path.isdir(stage):
            shutil.rmtree(stage)
    r.data["created"] = True
    r.check("created", OK, "%d files in %s" % (len(plan.all_paths()), target), path=target)
    if a.git:
        try:
            g = subprocess.run(["git", "init", "-q", target], capture_output=True, text=True)
            ok, err = g.returncode == 0, g.stderr.strip()
        except OSError as e:
            ok, err = False, str(e)
        if ok:
            r.check("git", OK, "git init (no commit, no remote)", path=target)
        else:
            r.check("git", FAILED, "git init failed: %s; the files are in place, run git init yourself" % err, path=target)
    r.step("cd %s" % target)
    if a.git:
        r.step("git add -A && git commit -m \"Initial project\"   (managed updates need this first commit; building does not)")
    if a.sdk:
        r.step("trx64mc-cli restore")
    if plan.wiring:
        r.step("wire what cores/%s/%s lists, then delete its entries" % (a.id, WIRING))
    r.step("bash tools/build.sh")
    return r


# ---------------------------------------------------------------------------------------------------------------- doctor


def _doctor(args):
    root = os.path.abspath(args.root)
    if not os.path.isdir(root):
        raise InputError("%s is not a folder" % root, field="root", path=root)
    store = args.store or os.environ.get("TRX64MC_STORE") or None
    r = Report(args.command)
    r.check("python", OK, "Python %d.%d" % sys.version_info[:2])
    for tool, why, missing in (("git", "source history, `update` and `adopt`", FAILED), ("bash", "the project's tools/*.sh", FAILED),
                               ("docker", "the Vivado build and the app link (tools/build_local.sh, tools/pack_core.sh)", NOTICE)):
        if shutil.which(tool):
            r.check("tool:" + tool, OK, "%s on the PATH" % tool)
        else:
            r.check("tool:" + tool, missing, "%s is not on the PATH (needed for %s)" % (tool, why))
    cfg_path = os.path.join(root, "trx64.toml")
    if not os.path.isfile(cfg_path):
        r.check("project", NOTICE, "no trx64.toml in %s: tool checks only" % root, path=root)
        r.step("trx64mc-cli init   (or doctor --root DIR in a project)")
        return r
    try:
        cfg = tomlio.load(cfg_path)
    except InputError as e:
        r.check("project", FAILED, str(e), path="trx64.toml")
        return r
    viv = cfg.get("vivado") if isinstance(cfg.get("vivado"), dict) else {}
    image = viv.get("image", "vivado-env:2024.1")
    if shutil.which("docker"):
        try:
            have = subprocess.run(["docker", "image", "inspect", str(image)], capture_output=True, timeout=30).returncode == 0
        except (OSError, subprocess.TimeoutExpired):
            have = False
        r.check("vivado-image", OK if have else NOTICE,
                "%s %s" % (image, "is there" if have else "is not there: no local bitstream (trx64mc-cli setup vivado --dry-run)"))
    rv = shutil.which("riscv32-unknown-elf-g++")
    r.check("tool:riscv", OK if rv else NOTICE, "riscv32-unknown-elf-g++ on the PATH" if rv else
            "no riscv32-unknown-elf-g++: tools/pack_core.sh links the app in its build image instead")
    cores = _doctor_paths(r, root, cfg)
    _doctor_caches(r, root, store)
    _doctor_requirements(r, root, cfg, cores, store)
    return r


def _exists(root, rel):
    return os.path.isfile(os.path.join(root, *rel.split("/")))


def _doctor_paths(r, root, cfg):
    fork = cfg.get("fork") if isinstance(cfg.get("fork"), dict) else {}
    cores = [c for c in fork.get("cores", []) if isinstance(c, str) and answers_mod.ID.match(c)]
    if not cores or len(cores) != len(fork.get("cores", [])):
        r.check("cores", FAILED, "trx64.toml [fork] cores must list core ids", path="trx64.toml")
    for cid in cores:
        core = "cores/%s/" % cid
        for rel in ("core.toml", "layer2_%s.v" % cid):
            if not _exists(root, core + rel):
                r.check("path", FAILED, "%s%s is missing" % (core, rel), path=core + rel)
        if _exists(root, core + "core.toml"):
            try:
                for rel in tomlio.load(os.path.join(root, core, "core.toml")).get("rtl", []):
                    if not _exists(root, core + rel):
                        r.check("path", FAILED, "core.toml rtl names %s%s, which is missing" % (core, rel), path=core + rel)
            except InputError as e:
                r.check("path", FAILED, str(e), path=core + "core.toml")
        if _exists(root, core + STAGE):
            try:
                smap = tomlio.load(os.path.join(root, core, STAGE))
                files = smap.get("files", {}) if isinstance(smap.get("files"), dict) else {}
                bad = [v for v in files.values() if not isinstance(v, str) or not _exists(root, v)]
                if smap.get("schema") != 1:
                    r.check("stage", FAILED, "schema must be 1", path=core + STAGE)
                for v in bad:
                    r.check("stage", FAILED, "%s names %s, which is missing" % (core + STAGE, v), path=str(v))
                if not bad:
                    r.check("stage", OK, "%d staged files, each there" % len(files), path=core + STAGE)
            except InputError as e:
                r.check("stage", FAILED, str(e), path=core + STAGE)
        else:
            r.check("stage", NOTICE, "no %s: the large-core build stages the core's own files only" % (core + STAGE), path=core + STAGE)
        for rel in ("app/sdk.toml", "app/desc.toml"):
            if not _exists(root, core + rel):
                r.check("app", NOTICE, "%s%s is missing: no .cor without an app" % (core, rel), path=core + rel)
    for stage in ("build", "lint", "test", "package"):
        if not _exists(root, "tools/%s.sh" % stage):
            r.check("path", NOTICE, "tools/%s.sh is missing (trx64mc-cli %s runs it)" % (stage, stage), path="tools/%s.sh" % stage)
    try:
        with open(os.path.join(root, ".gitignore"), encoding="utf-8") as f:
            ignore = f.read().split()
    except OSError:
        ignore = []
    for want in ("/.sdk/", "/build/"):
        if want not in ignore:
            r.check("gitignore", NOTICE, ".gitignore lacks %s: the cache shows as untracked and blocks `update`" % want, path=".gitignore")
    try:
        scopes = sources.load_all(root)
    except InputError as e:
        r.check("history", FAILED, str(e), path=e.path)
        return cores
    n = 0
    for s in scopes.values():
        for src in s.sources:
            for f in src.files:
                n += 1
                if not os.path.lexists(os.path.join(root, *f.to.split("/"))):
                    r.check("history", FAILED, "%s of %s is missing (git restore it, or `trx64mc-cli detach %s`)" % (f.to, src.id, src.id),
                            path=f.to)
    if scopes:
        r.check("history", OK, "%d tracked files in %d scope files" % (n, len(scopes)))
    return cores


def _doctor_caches(r, root, store):
    pin_path = os.path.join(root, "sdk.pin")
    if os.path.isfile(pin_path):
        with open(pin_path, "rb") as f:
            pin = updates._pin_fields(f.read())
        digest, version = pin.get("sdk_tarball_sha256", ""), pin.get("sdk_version", "")
        if not paths.SHA256.match(digest) or not re.match(r"^[0-9]+\.[0-9]+\.[0-9]+$", version):
            r.check("sdk", FAILED, "sdk.pin has no valid sdk_version and sdk_tarball_sha256", path="sdk.pin")
        elif os.path.isfile(os.path.join(root, ".sdk", digest, "trx64-sdk-" + version, "VERSION")):
            r.check("sdk", OK, "SDK %s restored in .sdk/" % version)
        else:
            r.check("sdk", NOTICE, "SDK %s is not restored in .sdk/" % version, path=".sdk")
            r.step("trx64mc-cli restore")
    else:
        r.check("sdk", NOTICE, "no sdk.pin: the project uses no TRX64 SDK")
    if store and os.path.isdir(store):
        r.check("store", OK, "release store %s" % store, path=store)
    elif store:
        r.check("store", FAILED, "the release store %s does not exist" % store, field="store", path=store)
    else:
        r.check("store", NOTICE, "no release store (--store DIR or $TRX64MC_STORE): `outdated` and `update` need one")


def _doctor_requirements(r, root, cfg, cores, store):
    for cid in cores:
        rel = "cores/%s/%s" % (cid, WIRING)
        if _exists(root, rel):
            try:
                items = tomlio.load(os.path.join(root, *rel.split("/"))).get("open", [])
            except InputError as e:
                r.check("wiring", FAILED, str(e), path=rel)
                continue
            for w in items:
                r.check("unresolved", NOTICE, str(w), path=rel)
    pin_path = os.path.join(root, "sdk.pin")
    if not (store and os.path.isdir(store) and os.path.isfile(pin_path)):
        return
    with open(pin_path, "rb") as f:
        release = updates._pin_fields(f.read()).get("sdk_release", "")
    req = os.path.join(store, release + ".requirements.toml")
    if not os.path.isfile(req):
        r.check("requirements", NOTICE, "%s: no requirements metadata in the store, coverage unknown" % release)
        return
    try:
        reqs = sdk.requirements(req)
        rel = updates.Releases(store)
        provided = []
        for s in sources.load_all(root).values():
            for src in s.sources:
                k = rel.find(src.release, src.repository, src.archive_sha256)
                c = k.get(src.id) if k else None
                if c:
                    provided += updates._parse_provides(c.provides)
        for t in cfg.get("provides", []) if isinstance(cfg.get("provides"), list) else []:
            if isinstance(t, dict) and isinstance(t.get("id"), str):
                provided.append({"id": t["id"], "major": t.get("major"), "minor": t.get("minor")})
        gaps = [g for q in reqs for g in updates._gaps(q, provided)]
    except InputError as e:
        r.check("requirements", FAILED, str(e), path=e.path or req)
        return
    for g in gaps:
        need, have = g["need"], g["have"]
        r.check("unresolved", FAILED, "%s requires %s%s; the project provides %s" % (
            release, need["id"], " %d.%d or newer" % (need["major"], need["min_minor"]) if "major" in need else "",
            "%s.%s" % (have.get("major"), have.get("minor")) if have else "nothing"))
    if not gaps:
        r.check("requirements", OK, "%s: %d service requirements met" % (release, len(reqs)))
