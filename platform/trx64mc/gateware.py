# SPDX-License-Identifier: GPL-3.0-or-later
"""Gateware catalog and import planning. Bind a capability to a catalog ID or 'local'."""
from collections import defaultdict
from pathlib import Path

from . import command, kitindex, paths, plans, report, sources, updates
from .report import InputError
from .store import LocalStore, StoreError


def register(sub):
    for name in ("list", "show", "add"):
        p = command.add(sub, name, name + " kit components", _catalog)
        p.add_argument("--index", default=kitindex.NAME)
        if name != "list":
            p.add_argument("id")
        else:
            p.add_argument("--provides")
        if name == "add":
            p.add_argument("--path")
            p.add_argument("--core", default="")
            p.add_argument("--bind", action="append", default=[], metavar="CAPABILITY=ID|local")
            p.add_argument("--dry-run", action="store_true")
            p.add_argument("--yes", action="store_true", help="accept transitive additions")
    for name in ("detach", "remove"):
        p = command.add(sub, name, name + " a tracked component", _manage)
        p.add_argument("id")
        p.add_argument("--core", default="")
        p.add_argument("--dry-run", action="store_true")
        if name == "remove":
            p.add_argument("--index", default=kitindex.NAME)
            p.add_argument("--confirm-unreferenced", action="store_true")


def _validate(index):
    for c in index.components:
        names = {f.path for f in c.files}
        if len(names) != len(c.files):
            raise InputError("duplicate destination in " + c.id)
        for name in names:
            if not name.startswith("blocks/" + c.id + "/"):
                raise InputError("outside component " + c.id, path=name)
        missing = set(c.licence_files) - names
        if missing:
            raise InputError("missing notice for " + c.id, path=min(missing))


def _scope(scope):
    if scope and ("/" in paths.check_rel(scope) or scope.startswith(".")):
        raise InputError("invalid core scope")
    return "cores/" + scope + "/" if scope else ""


def resolve(index, ids, bindings=None, scope=""):
    """Build a write-free ImportPlan. Local providers leave an explicit wiring note."""
    _validate(index)
    prefix = _scope(scope)
    bindings = bindings or {}
    providers = defaultdict(set)
    for c in index.components:
        for cap in c.provides + ["block:" + c.id.split("/")[1]]:
            providers[cap].add(c.id)
    plan = plans.ImportPlan()
    requested = set(ids)
    done, stack = set(), []

    def visit(cid):
        if cid in done:
            return
        if cid in stack:
            raise InputError("dependency cycle: " + " -> ".join(stack + [cid]))
        c = index.get(cid)
        if not c:
            raise InputError("unknown component " + cid, field="id")
        stack.append(cid)
        for cap in c.needs:
            choices = providers[cap]
            selected = bindings.get(cap)
            if selected == "local":
                plan.notes.append(cid + ": wire local " + cap)
                continue
            if selected and selected not in choices:
                raise InputError(selected + " does not provide " + cap)
            candidates = choices & requested or choices
            if not selected and len(candidates) > 1:
                # a block may name itself the default for a capability (`default_for`, kit-index field): a core that says nothing gets it
                preferred = {x for x in candidates if cap in (index.get(x).extra.get("default_for") or [])}
                if len(preferred) == 1:
                    candidates = preferred
            if not selected and len(candidates) != 1:
                plan.ambiguities.append(dict(component=cid, need=cap, choices=sorted(candidates)))
                continue
            visit(selected or next(iter(candidates)))
        stack.pop()
        done.add(cid)
        at_root = c.extra.get("install") == "root"       # a repository component (repo_release.py): its files have fixed places in the project
        if at_root and scope:
            raise InputError(cid + " belongs to the repository, not to one core", field="core")
        files = [plans.PlannedFile(f.path, f.path.removeprefix("blocks/" + cid + "/") if at_root else prefix + f.path, f.sha256, f.mode) for f in c.files]
        plan.components.append(plans.PlannedComponent(cid, index.release, index.repository, index.commit,
                                                     index.archive, index.archive_sha256, scope, files, cid in requested))
        plan.notes.append(cid + ": verify wiring and add HDL sources to the project build list")
    for cid in ids:
        visit(cid)
    return plan


def _index(path):
    try:
        path = _where(path)
        index = kitindex.load(path)
    except OSError as e:
        raise InputError(str(e), path=path) from e
    _validate(index)
    return index


def _where(path):
    """--index: a file, or the name of a release the CLI carries (tools-1.0.0)."""
    carried = Path(updates.BUNDLE) / (path + "." + kitindex.NAME)
    return str(carried) if not Path(path).exists() and carried.is_file() else path


def _catalog(args):
    cid = getattr(args, "id", "")
    if cid.startswith("repo/") and args.index == kitindex.NAME and not Path(args.index).exists():     # the CLI carries these releases itself
        found = updates.Releases().newest_components().get(cid)
        if not found:
            raise InputError("unknown component " + cid, field="id")
        args.index = found[0].release
    index = _index(args.index)
    r = report.Report(args.command)
    if args.command == "list":
        for c in index.components:
            if not args.provides or args.provides in c.provides:
                r.check(c.id, report.OK, c.summary, provides=c.provides)
        return r
    c = index.get(args.id)
    if not c:
        raise InputError("unknown component " + args.id)
    if args.command == "show":
        r.data = next(v for v in kitindex.to_dict(index)["components"] if v["id"] == c.id)
        r.check(c.id, report.OK, str(r.data))
        return r
    bindings = {}
    for pair in args.bind:
        key, sep, value = pair.partition("=")
        if not sep or not key or not value or key in bindings:
            raise InputError("expected unique capability=provider")
        bindings[key] = value
    plan = resolve(index, [args.id], bindings, args.core)
    # a dependency the project already holds is not imported again (changing one SD block for the other needs the two ids only)
    held = {x.id for group in sources.load_all(str(Path.cwd())).values() for x in group.sources}
    for item in [c for c in plan.components if not c.requested and c.id in held]:
        plan.components.remove(item)
        plan.notes.append(item.id + ": already in this project, kept as it is")
    for item in plan.components:
        if item.requested and args.path:
            for f in item.files:
                f.to = paths.check_rel(args.path) + "/" + f.from_.removeprefix("blocks/" + item.id + "/")
        for f in item.files:
            paths.contained(".", f.to)
            r.check("destination", report.OK, f.to)
        r.check(item.id, report.OK, "requested" if item.requested else "dependency")
    if len(set(plan.destinations())) != len(plan.destinations()):
        raise InputError("overlapping destinations")
    r.data.update(paths=plan.destinations(), ambiguities=plan.ambiguities, notes=plan.notes)
    for note in plan.notes:
        r.step(note)
    for a in plan.ambiguities:
        r.check(a["component"], report.FAILED, "bind %s to local or %s" % (a["need"], a["choices"]))
    if not args.yes and len(plan.components) > 1:
        r.step("review dependencies and repeat with --yes")
        if not args.dry_run:
            r.check("dependencies", report.FAILED, "confirmation required")
    if args.dry_run or r.exit_code():
        return r
    try:
        applied = updates.apply_import(".", plan, LocalStore(Path(_where(args.index)).parent))
    except (NotImplementedError, StoreError) as e:
        r.check("import", report.FAILED, str(e))
        return r
    r.checks.extend(applied.checks)
    r.next_steps.extend(applied.next_steps)
    return r


def _manage(args):
    root = Path.cwd()
    history = paths.contained(root, _scope(args.core) + sources.NAME)
    scopes = sources.load_all(str(root))
    scope = scopes.get(history)
    matches = [s for s in scope.sources if s.id == args.id] if scope else []
    if len(matches) != 1:
        raise InputError("expected one tracked kit component in this scope")
    src = matches[0]
    r = report.Report(args.command)
    files = []
    if args.command == "remove":
        index = _index(args.index)
        c = index.get(src.id)
        if not c or index.archive_sha256 != src.archive_sha256:
            raise InputError("supply the original kit index")
        supplied = set(c.provides) | {"block:" + c.id.split("/")[1]}
        candidates = [scope] if args.core else scopes.values()
        held = [item for group in candidates for item in group.sources if item is not src]
        # what the other tracked components of this kit still provide (the SD block that replaces the one removed): not lost by this removal
        for other in held:
            c2 = index.get(other.id)
            if c2 and other.archive_sha256 == index.archive_sha256:
                supplied -= set(c2.provides) | {"block:" + c2.id.split("/")[1]}
        for other in held:
            consumer = index.get(other.id)
            if not consumer or other.archive_sha256 != index.archive_sha256:
                r.check(other.id, report.NOTICE, "unknown requirements for this release, check references manually")
            elif supplied.intersection(consumer.needs):
                r.check(other.id, report.FAILED, "possible consumer, verify wiring and detach before manual removal")
        for f in src.files:
            p = Path(paths.contained(root, f.to))
            if p.is_symlink() or (p.exists() and (not p.is_file() or paths.sha256_file(p) != f.sha256
                                                  or (f.mode and paths.git_mode(p) != f.mode))):
                r.check("modified", report.FAILED, "preserve edits using detach", path=f.to)
            elif p.exists():
                files.append(p)
                r.check("remove", report.OK, "remove", path=f.to)
        if not args.dry_run and not args.confirm_unreferenced:
            r.check("references", report.FAILED, "review build references and repeat with --confirm-unreferenced")
    if not args.dry_run and not r.exit_code():
        for p in files:
            p.unlink()
        scope.sources.remove(src)
        sources.write(history, scope)
    return r
