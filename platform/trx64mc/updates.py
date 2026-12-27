# SPDX-License-Identifier: GPL-3.0-or-later
"""Review, apply or abandon updates of what a project took from the platform (T342.04). Owner: Claude (MultiCore docs/specs/T342-00-coordination.md).

    trx64mc-cli outdated [--advisories]  newer releases of every tracked selection, the pinned SDK's requirements; writes nothing
                                         (--advisories: also the advisories of the release channel that concern the installed SDK and kit)
    trx64mc-cli diff ID                  the plan of one selection with its previews; writes nothing, exit 0
    trx64mc-cli update [ID ...]          plan, then apply from a clean git checkout (--dry-run: plan only); never stages or commits
    trx64mc-cli update [ID ...] --keep PATH ...  the same, and these files stay as they are: the new version is recorded as the base of the next update; a
                                         file upstream dropped is no longer managed; a file the project does not have is left out for good
    trx64mc-cli adopt                    take the build scripts and the release pipeline of an existing core repository under source history
    trx64mc-cli adopt --core ID          take a legacy core (blocks.pin, cores/<id>/blocks.lock, overrides) under source history;
                                         --map STAGE_PATH=DEST settles a collision, --allow-unmanaged accepts cache-only files

A selection is a catalog id (group/name) or sdk. Releases come from one store
folder (--store DIR or $TRX64MC_STORE): <release>.kit-index.json beside trx64-<release>.tar.gz (kit releases), <release>.sdk.pin (the exact pin of an SDK release) and, when published,
<release>.requirements.toml (its service requirements, read by sdk.requirements; missing = compatibility unknown, a notice).

The releases of the repository components (repo/stage, repo/tools, repo/pipeline; repo_release.py) come with the CLI (BUNDLE), so they need no
store folder. `adopt` without --core finds for each of their files the version it came from: the same bytes in <product>-0.0.0 (every version
core-example had) or, for a file with changes of its own, the version with the fewest different lines. That version is the pristine base of
the next update; the working files are not touched.

Per path the plan compares the pristine base (provenance), the committed local file and the incoming file, absence included; divergent
text goes through `git merge-file -p LOCAL BASE INCOMING` on temporary copies. Any unresolved path blocks the whole selection before one
byte is written. Working files are written first, then sdk.pin, then each scope's trx64.sources.toml, which records the pristine incoming
hashes. Before the first write every planned path, the scope files, the commit and git status are read again: a change since the plan was
made stops the update (Plan.changed_since). No transaction engine: an interrupted write is recovered by hand with git, as the output says.

The SDK's requirements are checked per SDK consumer (every cores/<id> with a core.toml): against the services of the components in its
own scope (cores/<id>/trx64.sources.toml) plus the shared ones (the root scope and the root trx64.toml [[provides]]). A sibling core's
components never count. A store's <release>.requirements.toml that is present but malformed is invalid input (exit 2); the candidate sdk.pin passes
sdk.restore's checks before it replaces the old one. `outdated` checks the pinned SDK by the same rule (pinned_requirements, also 01's doctor):
a gap or a malformed requirements file is a FAILED check there, a missing one a notice.

Adoption writes cores/<id>/stage.toml, the core's build input map (T342.00 §6; read by T342.05's build, written for a generated project by
T342.01's init), independent of trx64.sources.toml:

    schema = 1
    [files]
    "host/top.v" = "cores/a/host/top.v"        # legacy stage path = repository-relative local path; a mapped file (--map)
    "cores/common/bus.v" = "cores/common/bus.v"  # identity rows: inputs that stay at their stage path, shared ones and overrides included

One row per staged input of blocks.lock and override/ (variants, cache-only and override-added files included); values are unique. The
build stages each row's file at its key, the core's own files (cores/<id>/, without app/, sim/, trx64.sources.toml, stage.toml and the
files a row names) at their paths, and each core.toml data_files entry as host/<basename>.
"""
import ast
import copy
import difflib
import os
import posixpath
import re
import shlex
import subprocess
import sys
import tarfile
import tempfile

from . import command, delivery, kitindex, repo_release, sources, tomlio
from .paths import COMMIT, check_rel, contained, git_mode, sha256_bytes, sha256_file
from .report import FAILED, NOTICE, OK, InputError, Report, say
from .sources import Source, SourceFile, Sources
from .store import LocalStore, StoreError, Stores

PACKAGE, OWNER = "04", "Claude"
PIN = "sdk.pin"
BUNDLE = str(repo_release.BUNDLE)      # the releases the CLI carries: the repository components
PAST = re.compile(r"^(blocks/[^/]+/[^/]+/)history/[0-9a-f]{12}/")
UNRESOLVED_OPS = (("MERGE_HEAD", "a merge"), ("CHERRY_PICK_HEAD", "a cherry-pick"), ("REVERT_HEAD", "a revert"),
                  ("rebase-merge", "a rebase"), ("rebase-apply", "a rebase or am"), ("BISECT_LOG", "a bisect"),
                  ("sequencer", "a cherry-pick or revert sequence"))
SCOPE_FILE = re.compile(r"^(cores/[^/]+/)?" + re.escape(sources.NAME) + "$")
STAGE_MAP = "stage.toml"
STAGE_FILE = re.compile(r"^cores/[^/]+/" + re.escape(STAGE_MAP) + "$")


def _reserved(path):
    """sdk.pin, the scope files and the stage maps have one owner, the CLI itself: never a component's destination."""
    return path == PIN or bool(SCOPE_FILE.match(path)) or bool(STAGE_FILE.match(path))


def _link_on_path(root, path):
    """The first part of path (under root) that is a symbolic link, or None."""
    cur = root
    for i, part in enumerate(path.split("/")):
        cur = os.path.join(cur, part)
        if os.path.islink(cur):
            return "/".join(path.split("/")[:i + 1])
    return None


def register(sub):
    p = command.add(sub, "outdated", "list newer releases of what the project tracks; writes nothing", _outdated)
    _common(p)
    p.add_argument("--advisories", action="store_true",
                   help="also read the advisories of the release channel (asks GitHub through gh) and show those that concern the installed versions")
    p.add_argument("--channel", default=None, help="the repository whose releases carry advisories (default: the registry command's channel)")
    p = command.add(sub, "diff", "show the incoming change of one selection; writes nothing", _diff)
    p.add_argument("id", help="a catalog id or sdk")
    _common(p)
    p = command.add(sub, "update", "apply selected updates (needs a clean git tree; never commits)", _update)
    p.add_argument("ids", nargs="*", metavar="ID", help="catalog ids, sdk; none: show the choices")
    _common(p)
    p.add_argument("--dry-run", action="store_true", help="show the plan, write nothing (no git precondition)")
    p.add_argument("--non-interactive", action="store_true", help="never prompt; the named selection is the acceptance")
    p.add_argument("--keep", action="extend", nargs="+", default=[], metavar="PATH",
                   help="leave this file as it is and record the new version as its base (settles a conflict); a file you do not have is left out for good")
    p = command.add(sub, "adopt", "take an existing repository under source history: its scripts and pipeline, or with --core a pin-model core", _adopt)
    p.add_argument("--core", help="a pin-model core id (cores/<id>/blocks.lock); without it: the repository's build scripts and release pipeline")
    _common(p)
    p.add_argument("--dry-run", action="store_true", help="show what adoption would do, write nothing")
    p.add_argument("--non-interactive", action="store_true", help="never prompt")
    p.add_argument("--map", action="append", default=[], metavar="STAGE_PATH=DEST",
                   help="put a staged file at DEST instead of its stage path (a collision); repeatable")
    p.add_argument("--stage-map", metavar="ID", help="write cores/ID/stage.toml from the stage your present scripts made (build/ID/stage)")
    p.add_argument("--allow-unmanaged", action="store_true", help="accept files only the legacy cache holds, unmanaged (no history)")


def _common(p):
    p.add_argument("--root", default=".", help="the project's root (default: the current folder)")
    p.add_argument("--store", default=None, help="the release store folder (default: $TRX64MC_STORE)")


# ---------------------------------------------------------------------------------------------------------------- releases, store


def _vkey(release):
    """(product prefix, version tuple) of a release name: kit-1.2.0 -> ("kit-", (1, 2, 0))."""
    m = re.match(r"^(.*?)(\d+(?:\.\d+)*)$", release or "")
    if not m:
        return (release or "", ())
    return (m.group(1), tuple(int(x) for x in m.group(2).split(".")))


def _current(path):
    """The archive path a file of a history release has in the later releases of its component (blocks/<id>/history/<sha>/<place>)."""
    return PAST.sub(r"\1", path)


def _root_place(comp, path):
    """The place of a repository component's file in the project, None for a component of another kind."""
    head = "blocks/" + comp.id + "/"
    return _current(path)[len(head):] if comp.extra.get("install") == "root" and path.startswith(head) else None


KEY_FILES = ("tools/build_core.sh", "tools/build_core.tcl", "tools/stage_core.py")       # ci/keys.py BUILD_FILES, when the project's own cannot be read
KEY_COSTS = "changes the bitstream key: costs a Vivado build"


class KeyFiles:
    """Which paths of a project are in the bitstream key of one of its cores (ci/keys.py specs, without its code-hash libraries): BUILD_FILES, every file a
    cores/<id>/stage.toml names, and the core's folder without app/, sim/, logo/, core.toml and documentation. tools/build_part.py counts for a core with the
    part t100. Projects without stage.toml: none."""

    def __init__(self, root):
        self.folders, self.files = [], {}
        cores = [c for c in _cores(root) if os.path.isfile(os.path.join(root, "cores", c, STAGE_MAP))]
        if not cores:
            return
        build, keys = KEY_FILES, os.path.join(root, "ci", "keys.py")
        if os.path.isfile(keys):
            with open(keys, encoding="utf-8", errors="replace") as f:
                m = re.search(r"^BUILD_FILES = (\[.*?\])", f.read(), re.M | re.S)
            try:
                build = [str(x) for x in ast.literal_eval(m.group(1))] if m else build
            except (ValueError, SyntaxError):
                pass
        self.files.update((f, KEY_COSTS) for f in build)
        for c in cores:
            try:
                rows = tomlio.load(os.path.join(root, "cores", c, STAGE_MAP)).get("files", {})
                parts = tomlio.load(os.path.join(root, "cores", c, "core.toml")).get("parts", [])
            except (InputError, OSError):       # the project's own checks name a broken file
                continue
            self.files.update((f, KEY_COSTS) for f in (rows.values() if isinstance(rows, dict) else ()) if isinstance(f, str))
            self.folders.append("cores/%s/" % c)
            if "t100" in parts:
                self.files.setdefault("tools/build_part.py", "changes the bitstream key of the XC7A100T: costs a Vivado build for that part")

    def __call__(self, path):
        """What a change of path costs, or None."""
        base = posixpath.basename(path)
        if base == "FROM" or base.lower().endswith(".md") or base.startswith(("README", "PROVENANCE", "LICENSE", "LICENCE", "COPYING")):
            return None
        for d in self.folders:
            if path.startswith(d) and not path[len(d):].startswith(("app/", "sim/", "logo/")) and path[len(d):] != "core.toml":
                return KEY_COSTS
        return self.files.get(path)

    def cost(self, paths):
        """The one line for a list of paths, None when none of them is in a key; the 50T's is said before the 100T's."""
        got = {self(p) for p in paths} - {None}
        return KEY_COSTS if KEY_COSTS in got else next(iter(got), None)


def _code(path, b):
    """The lines of b without whole-line comments and blank lines: what is equal here moves no key."""
    marks = {".v": b"//", ".sv": b"//", ".vh": b"//", ".svh": b"//", ".vhd": b"--", ".vhdl": b"--"}
    mark = marks.get(os.path.splitext(path)[1].lower(), b"#" if path.endswith((".sh", ".tcl", ".py", ".xdc")) else None)
    return b if b is None or mark is None else [x.rstrip() for x in b.splitlines() if x.strip() and (x.startswith(b"#!") or not x.lstrip().startswith(mark))]


class Releases:
    """Release discovery (T342.04; an interface question for T342.03, coordination §6): what one store folder and the CLI's own BUNDLE hold.
    Without a folder: the BUNDLE alone."""

    def __init__(self, directory=None):
        if directory and not os.path.isdir(directory):
            raise InputError("no release store folder: give --store DIR or set TRX64MC_STORE", field="store", path=directory)
        self.directory = directory or None
        folders = [d for d in (self.directory, BUNDLE) if d and os.path.isdir(d)]
        self.store = Stores([LocalStore(d) for d in folders or [BUNDLE]])
        self.kits, self.sdks = [], {}
        for folder, n in [(d, n) for d in folders for n in sorted(os.listdir(d))]:
            p = os.path.join(folder, n)
            if n.endswith(".kit-index.json"):
                k = kitindex.load(p)
                if n != k.release + ".kit-index.json":
                    raise InputError("%s names the release %s" % (n, k.release), path=p)
                if not self.find(k.release, k.repository, k.archive_sha256):
                    self.kits.append(k)
            elif n.endswith(".sdk.pin") and folder == self.directory:
                with open(p, "rb") as f:
                    self.sdks[n[:-len(".sdk.pin")]] = f.read()

    def find(self, release, repository, archive_sha256=None):
        for k in self.kits:
            if k.release == release and k.repository == repository and archive_sha256 in (None, k.archive_sha256):
                return k
        return None

    def newest(self, src):
        """(KitIndex, Component) of the newest release of src's product and repository that holds its component and is newer than
        src.release; None when there is none."""
        prefix, cur = _vkey(src.release)
        best = None
        for k in self.kits:
            p, v = _vkey(k.release)
            c = k.get(src.id)
            if c and p == prefix and v > cur and k.repository == src.repository and (best is None or v > _vkey(best[0].release)[1]):
                best = (k, c)
        return best

    def newest_components(self):
        """{component id: (KitIndex, Component)} at the newest release that holds each component."""
        out = {}
        for k in sorted(self.kits, key=lambda k: _vkey(k.release)):
            for c in k.components:
                out[c.id] = (k, c)
        return out

    def newer_sdk(self, current):
        prefix, cur = _vkey(current)
        cands = [r for r in self.sdks if _vkey(r)[0] == prefix and _vkey(r)[1] > cur]
        return max(cands, key=lambda r: _vkey(r)[1]) if cands else None


def _read_archive(store, name, sha256, members):
    """{member: bytes} of the regular files named, read from the verified archive (never unpacked to disk); a missing member is left out."""
    path = store.fetch(name, sha256)
    out = {}
    try:
        with tarfile.open(path, "r:*") as t:
            for m in sorted(set(members)):
                try:
                    ti = t.getmember(m)
                except KeyError:
                    continue
                if ti.isfile():
                    with t.extractfile(ti) as f:
                        out[m] = f.read()
    except (tarfile.TarError, OSError, EOFError) as e:
        raise StoreError("%s cannot be read: %s" % (name, e), artifact=name)
    return out


def _pin_fields(data):
    out = {}
    for line in data.decode("utf-8", "replace").splitlines():
        line = line.strip()
        if line and not line.startswith("#") and "=" in line:
            k, v = line.split("=", 1)
            out[k.strip()] = v.strip()
    return out


def _parse_provides(items):
    """Kit index `provides` entries: "id" (presence only) or "id@major.minor"."""
    out = []
    for s in items:
        m = re.match(r"^(.+)@(\d+)\.(\d+)$", s)
        out.append({"id": m.group(1), "major": int(m.group(2)), "minor": int(m.group(3))} if m else {"id": s, "major": None, "minor": None})
    return out


def _config_provides(path):
    """trx64.toml's [[provides]]: tables with an id, and major and minor (integers) both or neither. Anything else is an InputError."""
    items = tomlio.load(path).get("provides", [])
    if not isinstance(items, list):
        raise InputError("trx64.toml: provides is not an array of tables ([[provides]])", field="provides", path="trx64.toml")
    out = []
    for n, t in enumerate(items):
        field = "provides[%d]" % n
        if not isinstance(t, dict) or not isinstance(t.get("id"), str) or not t["id"]:
            raise InputError("trx64.toml: %s is not a table with an id" % field, field=field, path="trx64.toml")
        rev = (t.get("major"), t.get("minor"))
        if rev != (None, None) and not all(type(v) is int and v >= 0 for v in rev):
            raise InputError("trx64.toml: %s (%s): major and minor must both be integers from 0, or both be left out" % (field, t["id"]),
                             field=field, path="trx64.toml")
        out.append({"id": t["id"], "major": rev[0], "minor": rev[1]})
    return out


def _requirements(rel, release):
    """03's requirements of an SDK release, from <release>.requirements.toml in the store folder; None when the file is missing (a legacy
    release, compatibility unknown). A present file that sdk.requirements refuses raises its InputError (exit 2)."""
    from . import sdk
    p = os.path.join(rel.directory or "", release + ".requirements.toml")
    if not rel.directory or not os.path.exists(p):
        return None
    return sdk.requirements(p)


def pin_problem(data):
    """Why 03 would refuse an sdk.pin (bytes), or None; also init's check of the pin it copies (T342.01). sdk.restore runs offline in an
    empty folder: its field and consistency checks raise InputError; past them it stops with a StoreError, as the archive is never fetched
    offline."""
    from . import sdk
    with tempfile.TemporaryDirectory(prefix="trx64mc-pin-") as d:
        with open(os.path.join(d, PIN), "wb") as f:
            f.write(data)
        try:
            sdk.restore(d, offline=True)
        except (InputError, ValueError) as e:
            return str(e)
        except StoreError:
            return None
    return None


def _gaps(req, provided):
    """03's check of one requirement. sdk.check refuses duplicate provider ids, so it gets one entry for req's id: the highest revision
    within req's major (any entry when none has that major)."""
    from . import sdk
    have = [p for p in provided if p["id"] == req["id"]]
    if len(have) > 1:
        have = [p for p in have if p.get("major") is not None and p.get("major") == req.get("major")] or have
        have = [max(have, key=lambda p: (isinstance(p.get("minor"), int), p.get("minor") or 0))]
    return sdk.check([req], have)


def pinned_requirements(root, rel):
    """03's requirements of the SDK sdk.pin names (<release>.requirements.toml in the store), checked for each SDK consumer against what
    it can use now, by the rule of the update plan (Plan.provided: its own scope, the shared scope, trx64.toml [[provides]]). Read by
    `outdated` and by 01's `doctor` (coordination §3). [(status, message)]: none without sdk.pin; NOTICE for a legacy release (no
    requirements file) or a provider whose index the store lacks; FAILED for a gap or a requirements file sdk.requirements refuses.
    A malformed trx64.toml [[provides]] raises InputError."""
    p = os.path.join(root, PIN)
    if not os.path.isfile(p):
        return []
    with open(p, "rb") as f:
        release = _pin_fields(f.read()).get("sdk_release", "")
    if not release:
        return [(FAILED, "sdk.pin names no sdk_release")]
    try:
        reqs = _requirements(rel, release)
    except InputError as e:
        return [(FAILED, "the store's %s.requirements.toml is invalid: %s" % (release, e))]
    if reqs is None:
        return [(NOTICE, "%s: compatibility unknown (no requirements metadata in the store), manual review of the services it needs"
                 % release)]
    plan, out = Plan(root, rel), []
    consumers = _consumers(root) or [None]
    for core in consumers:
        have, unknown = plan.provided(core)
        for req in reqs:
            gap = _gaps(req, have)
            if gap and unknown:
                out.append((NOTICE, "%s requires %s (%s); the store holds no index of %s, so what they provide is unknown: review it by "
                            "hand" % (release, _req_text(req), _where([core]), ", ".join(unknown))))
            elif gap:
                out.append((FAILED, "%s requires %s; %s provides no match (%s)" % (release, _req_text(req), _where([core]), gap)))
    return out or [(OK, "%s: %d requirement%s met for %s" % (release, len(reqs), "" if len(reqs) == 1 else "s", _where(consumers)))]


# ---------------------------------------------------------------------------------------------------------------- git


def _git(cwd, *args):
    return subprocess.run(["git", "-C", cwd] + list(args), capture_output=True, text=True, encoding="utf-8", errors="replace")


def _tracked(root):
    """The paths git tracks under root (relative to root), or None outside a worktree."""
    r = subprocess.run(["git", "-C", root, "ls-files", "-z"], capture_output=True)
    if r.returncode:
        return None
    return set(p.decode("utf-8", "replace") for p in r.stdout.split(b"\0") if p)


def _ignored(root, paths):
    """The paths of the list git ignores (git check-ignore); empty outside a worktree."""
    if not paths:
        return set()
    r = subprocess.run(["git", "-C", root, "check-ignore", "-z", "--stdin"], input="".join(p + "\0" for p in paths).encode(),
                       capture_output=True)
    return set(p.decode("utf-8", "replace") for p in r.stdout.split(b"\0") if p) if r.returncode in (0, 1) else set()


def _managed(root):
    """The paths an update may write that git already tracks: sdk.pin, the scope files and every recorded destination."""
    out = {PIN}
    for p, s in sources.load_all(root).items():
        out.add(_rel(root, p))
        out.update(f.to for src in s.sources for f in src.files)
    return out


def _flagged(root):
    """The paths flagged skip-worktree or assume-unchanged (git ls-files -v: S, or a lowercase tag)."""
    ls = _git(root, "ls-files", "-v", "-z").stdout.split("\0")
    return {e[2:] for e in ls if len(e) > 2 and (e[0] == "S" or e[0].islower())}


def precondition(root, managed=()):
    """The reasons an update may not write (T342.04 §3 Git precondition); empty = clean committed worktree. managed: paths that must
    not be flagged skip-worktree or assume-unchanged (git status would not show their changes)."""
    top = _git(root, "rev-parse", "--show-toplevel")
    if top.returncode:
        return ["%s is not inside a git worktree: managed updates need one (git init, then commit the project)" % root]
    top = top.stdout.strip()
    probs = []
    if _git(root, "rev-parse", "--verify", "-q", "HEAD").returncode:
        probs.append("the repository has no commit yet (no HEAD): commit the project first")
    for name, what in UNRESOLVED_OPS:
        gp = _git(root, "rev-parse", "--git-path", name).stdout.strip()
        if gp and os.path.exists(os.path.join(root, gp)):
            probs.append("%s is in progress (%s): finish or abort it with git first" % (what, name))
    st = _git(top, "status", "--porcelain=v1", "--untracked-files=all")
    if st.returncode:
        probs.append("git status failed at %s: %s" % (top, st.stderr.strip()))
    elif st.stdout.strip():
        probs.append("the working tree is not clean (git status --porcelain=v1 --untracked-files=all at %s):\n%s" % (top, st.stdout.rstrip()))
    if managed:
        flagged = sorted(_flagged(root) & set(managed))
        if flagged:
            probs.append("managed paths are flagged skip-worktree or assume-unchanged, so git status cannot show their changes: %s "
                         "(clear it with git update-index --no-skip-worktree --no-assume-unchanged)" % ", ".join(flagged))
    return probs


def _precondition_report(r, probs):
    for p in probs:
        r.check("git", FAILED, p)
    r.step("inspect your changes with `git status` and `git diff`, then commit or stash them yourself (nothing is stashed for you); "
           "ignored build caches may stay")
    r.step("the preview needs no clean tree: add --dry-run")


# ---------------------------------------------------------------------------------------------------------------- one path


def _binary(*blobs):
    return any(b is not None and b"\0" in b[:8000] for b in blobs)


def _lf(b):
    """b with Unix line endings when every line of it ends as on Windows (a checkout with core.autocrlf), else b."""
    return b.replace(b"\r\n", b"\n") if b is not None and b"\r\n" in b and not _binary(b) and b.count(b"\n") == b.count(b"\r\n") else b


def _merge(local, base, incoming):
    """git merge-file -p on temporary copies: (exit code, stdout bytes, stderr text)."""
    with tempfile.TemporaryDirectory(prefix="trx64mc-merge-") as d:
        names = []
        for n, b in (("local", local), ("base", base), ("incoming", incoming)):
            p = os.path.join(d, n)
            with open(p, "wb") as f:
                f.write(b)
            names.append(p)
        r = subprocess.run(["git", "merge-file", "-p", "-L", "local", "-L", "base", "-L", "incoming"] + names, capture_output=True)
        return r.returncode, r.stdout, r.stderr.decode("utf-8", "replace")


class Change:
    """One destination: pristine base, committed local and incoming content (None = absent), and what the plan does with it."""

    def __init__(self, path, selection, base, base_mode, incoming, incoming_mode, notice=False):
        self.path, self.selection, self.notice = path, selection, notice
        self.base, self.base_mode, self.incoming, self.incoming_mode = base, base_mode, incoming, incoming_mode
        self.local = self.local_mode = self.raw = None      # raw: the bytes on the disk; local: the same without Windows line endings
        self.untracked = self.crlf = self.kept = self.known = False
        self.action, self.kind, self.message, self.preview = "keep", "", "", ""
        self.result = self.result_mode = None

    @property
    def local_state(self):
        if self.local == self.base:
            return "unchanged" if self.local is not None else "absent"
        return "deleted" if self.local is None else "diverged"

    def conflict(self, kind, message, preview=""):
        self.action, self.kind, self.message, self.preview = "conflict", kind, message, preview

    def decide(self):
        b, l, i = self.base, self.local, self.incoming
        how = None
        if l == i:
            content, how = l, "equal"
        elif i == b:
            content, how = l, "local"
        elif l == b:
            content, how = i, "incoming"
        elif b is None:
            return self.conflict("occupied", "the new upstream path is occupied by a different file")
        elif l is None:
            return self.conflict("delete-edit", "deleted locally, changed upstream")
        elif i is None:
            return self.conflict("edit-delete", "changed locally, deleted upstream")
        elif _binary(b, l, i):
            return self.conflict("binary", "a binary file changed locally and upstream")
        else:
            rc, out, err = _merge(l, b, i)
            if rc == 0:
                content, how = out, "merge"
            elif 0 < rc < 128:
                return self.conflict("text", "local and upstream changed the same lines (%d conflict%s)" % (rc, "" if rc == 1 else "s"),
                                     out.decode("utf-8", "replace"))
            else:
                return self.conflict("tool", "git merge-file failed (%d): %s" % (rc, err.strip()))
        lm, im, bm = self.local_mode, self.incoming_mode, self.base_mode
        if content is None:
            mode = None
        elif l is None:
            mode = im or "100644"
        elif i is None:
            mode = lm
        elif lm == im or im == bm:
            mode = lm
        elif lm == bm:
            mode = im
        else:
            return self.conflict("mode", "the file mode is %s locally and %s upstream (base unknown)" % (lm, im))
        self.result, self.result_mode = content, mode
        if content == l and mode == lm:
            self.action = "keep"
        elif l is None:
            self.action = "add"
        elif content is None:
            self.action = "delete"
        elif content == l:
            self.action = "mode"
        else:
            self.action = "merge" if how == "merge" else "update"
        if self.action != "keep" and self.untracked:
            self.conflict("untracked", "a file git does not track (ignored?) is at this path: it is never overwritten")

    @property
    def can_keep(self):
        """--keep settles it: an ordinary file git tracks, or none (deleted)."""
        return self.kind in ("text", "binary", "mode", "tool", "delete-edit", "edit-delete") or self.kind == "occupied" and self.local is not None

    def keep(self):
        """--keep: the local file stays, whatever the merge says."""
        if self.action == "conflict" and not self.can_keep:
            return
        self.action, self.kind, self.message, self.preview, self.kept = "keep", "", "", "", True
        self.result, self.result_mode = self.local, self.local_mode

    @property
    def recorded(self):
        """The new release's file is this path's base from now on."""
        return self.incoming is not None and not (self.kept and self.local is None)

    @property
    def interesting(self):
        return self.action != "keep" or self.local_state != "unchanged" or self.incoming != self.base

    def to_dict(self, full=False):
        d = {"path": self.path, "selection": self.selection, "action": self.action, "local": self.local_state, "notice": self.notice,
             "base_sha256": _h(self.base), "local_sha256": _h(self.local), "incoming_sha256": _h(self.incoming),
             "mode": self.result_mode if self.action != "conflict" else None, "kept": self.kept}
        if self.action == "conflict":
            d.update(kind=self.kind, message=self.message, preview=self.preview)
            if not _binary(self.base, self.local, self.incoming):
                d.update(base=_t(self.base), local_text=_t(self.local), incoming=_t(self.incoming))
        elif full and self.action in ("update", "merge", "add", "delete"):
            d["diff"] = _udiff(self.local, self.result, self.path)
        return d


def _h(b):
    return sha256_bytes(b) if b is not None else None


def _t(b):
    return b.decode("utf-8", "replace") if b is not None else None


def _udiff(a, b, path):
    if _binary(a, b):
        return "binary file %s changes" % path
    return "".join(difflib.unified_diff(_t(a or b"").splitlines(True), _t(b or b"").splitlines(True),
                                        "a/" + path if a is not None else "/dev/null", "b/" + path if b is not None else "/dev/null"))


def _local(root, path):
    """(bytes or None, mode or None, problem or None) of a destination in the working tree."""
    try:
        full = contained(root, path)
    except InputError as e:
        return None, None, str(e)
    if os.path.islink(full) or (os.path.lexists(full) and not os.path.isfile(full)):
        return None, None, "the path is a link or a folder, not a regular file"
    if not os.path.exists(full):
        return None, None, None
    with open(full, "rb") as f:
        data = f.read()
    return data, git_mode(full), None


def _write_file(full, data, mode):
    """Write one file: a temporary file in the same folder, then a rename. mode None keeps the old mode (0644 for a new file)."""
    d = os.path.dirname(full)
    os.makedirs(d, exist_ok=True)
    old = os.stat(full).st_mode & 0o777 if os.path.isfile(full) else None
    perm = 0o755 if mode == "100755" else 0o644 if mode == "100644" else (old or 0o644)
    fd, tmp = tempfile.mkstemp(prefix=".trx64mc-", dir=d)
    try:
        with os.fdopen(fd, "wb") as f:
            f.write(data)
        os.chmod(tmp, perm)
        os.replace(tmp, full)
    except BaseException:
        if os.path.exists(tmp):
            os.unlink(tmp)
        raise


# ---------------------------------------------------------------------------------------------------------------- the plan


def _scope_path(root, scope):
    if not scope:
        return os.path.join(root, sources.NAME)
    check_rel(scope, "scope")
    if "/" in scope:
        raise InputError("scope %r is not a core id" % scope, field="scope")
    return os.path.join(root, "cores", scope, sources.NAME)


def _rel(root, p):
    return os.path.relpath(p, root).replace(os.sep, "/")


def _cores(root):
    d = os.path.join(root, "cores")
    return sorted(c for c in os.listdir(d) if os.path.isdir(os.path.join(d, c))) if os.path.isdir(d) else []


def _consumers(root):
    """The SDK's consumers: the cores, i.e. the folders cores/<id> with a core.toml (cores/common is none)."""
    return [c for c in _cores(root) if os.path.isfile(os.path.join(root, "cores", c, "core.toml"))]


def _prefix_pairs(files):
    """(archive prefix, destination prefix) of each tracked file: what is left after their common trailing path parts."""
    pairs = set()
    for f in files:
        a, b = f.from_.split("/"), f.to.split("/")
        k = 0
        while k < min(len(a), len(b)) and a[-1 - k] == b[-1 - k]:
            k += 1
        if k:
            pairs.add(("/".join(a[:len(a) - k]), "/".join(b[:len(b) - k])))
    return pairs


def _place(pairs, frm):
    """The destination of a new upstream file of a component, from where its tracked files went; None when that is not unique."""
    best, targets = None, set()
    for fp, tp in pairs:
        if fp == "" or frm.startswith(fp + "/"):
            if best is None or len(fp) > len(best):
                best, targets = fp, {tp}
            elif len(fp) == len(best):
                targets.add(tp)
    if best is None or len(targets) != 1:
        return None
    tp = targets.pop()
    rest = frm[len(best) + 1:] if best else frm
    return tp + "/" + rest if tp else rest


class Plan:
    def __init__(self, root, rel, keep=()):
        self.root, self.rel = root, rel
        self.keep, self.options = {check_rel(posixpath.normpath(k), "--keep") for k in keep}, ""
        self.head = _git(root, "rev-parse", "HEAD").stdout.strip()
        self.seen = {}         # the CLI's own files as the plan read them
        for p in [os.path.join(root, PIN), os.path.join(root, sources.NAME)] + [_scope_path(root, c) for c in _cores(root)]:
            self.seen[_rel(root, p)] = _local(root, _rel(root, p))[0]
        self.tracked = _tracked(root)
        self.scopes = sources.load_all(root)
        self.new_scopes = copy.deepcopy(self.scopes)
        self.changed_scopes = set()
        self.owners = {f.to: (p, src.id) for p, s in self.scopes.items() for src in s.sources for f in src.files}
        self.changes, self.blocks, self.notices, self.selections, self.required, self.notes = [], [], [], [], [], []
        self.pin = self.pin_from = self.pin_to = None
        self.ids = []
        self.steps = []         # what the new releases tell the developer to do after the update
        self.sdk_unknown = False
        self.sdk_requirements = None
        self.updated = []       # (KitIndex, Component, its present Component or None) of each updated selection
        self._dest = {}

    # -- bookkeeping
    def block(self, cid, message, path=None):
        self.blocks.append({"id": cid, "message": message, "path": path})

    def notice(self, cid, message, path=None):
        self.notices.append({"id": cid, "message": message, "path": path})

    def tracked_ids(self):
        out = []
        for s in self.scopes.values():
            for src in s.sources:
                if src.id not in out:
                    out.append(src.id)
        return out

    def change(self, path, selection, base, base_mode, incoming, incoming_mode, notice=False, owner=None):
        c = Change(path, selection, base, base_mode, incoming, incoming_mode, notice)
        self.changes.append(c)
        if path in self._dest:
            c.conflict("overlap", "also written by %s (one owner per destination)" % self._dest[path])
            return c
        self._dest[path] = selection
        if _reserved(path):
            c.conflict("reserved", "sdk.pin and the trx64.sources.toml files are written by the update itself, never by a component")
            return c
        if path in self.owners and self.owners[path] != owner:
            c.conflict("owned", "already owned by %s in %s" % (self.owners[path][1], _rel(self.root, self.owners[path][0])))
            return c
        link = _link_on_path(self.root, path)
        if link:
            c.conflict("link", "%s is a symbolic link: an update never writes through a link" % link)
            return c
        c.local, c.local_mode, problem = _local(self.root, path)
        c.raw = c.local
        for pristine in (base, incoming):           # Windows line endings are no change of the developer's: compared without, written back with them
            if c.local is not None and pristine is not None and b"\r\n" not in pristine and _lf(c.local) != c.local:
                c.local, c.crlf = _lf(c.local), True
        if problem:
            c.conflict("occupied", problem)
            return c
        if c.local is not None and self.tracked is not None and path not in self.tracked:
            c.untracked = True
        c.decide()
        if path in self.keep:
            c.keep()
        return c

    def changed_since(self):
        """What is not as it was when the plan was made: [text]. Read right before the first write."""
        out = []
        for c in self.changes:
            raw, mode, problem = _local(self.root, c.path)
            link = _link_on_path(self.root, c.path)
            if problem or link:
                out.append("%s: %s" % (c.path, "%s is a symbolic link now" % link if link else problem))
            elif raw != c.raw:
                out.append("%s was %s" % (c.path, "created" if c.raw is None else "deleted" if raw is None else "changed"))
            elif mode != c.local_mode:
                out.append("the mode of %s was changed" % c.path)
        for p, was in self.seen.items():
            if _local(self.root, p)[0] != was:
                out.append("%s was changed" % p)
        head = _git(self.root, "rev-parse", "HEAD").stdout.strip()
        if head != self.head:
            out.append("another commit is checked out: %s, the plan was made on %s" % (head[:8] or "none", self.head[:8]))
        managed = {p for p, was in self.seen.items() if was is not None} | set(self.owners)
        return out + precondition(self.root, managed)

    @property
    def unresolved(self):
        return [c for c in self.changes if c.action == "conflict"]

    @property
    def blocked(self):
        return bool(self.blocks or self.unresolved)

    @property
    def writes(self):
        return [c for c in self.changes if c.action in ("add", "update", "merge", "delete", "mode")]

    @property
    def empty(self):
        return not self.writes and self.pin is None and not self.changed_scopes

    # -- a tracked selection
    def plan_source(self, scope_p, i, src):
        found = self.rel.newest(src)
        sel = {"id": src.id, "scope": _rel(self.root, scope_p), "from": src.release, "to": src.release, "requested": True}
        self.selections.append(sel)
        if not found:
            self.notice(src.id, "%s is at the newest release in the store (%s)" % (src.id, src.release), _rel(self.root, scope_p))
            return
        idx, comp = found
        sel["to"] = idx.release
        base_idx = self.rel.find(src.release, src.repository, src.archive_sha256)
        archive = base_idx.archive if base_idx else "trx64-%s.tar.gz" % src.release
        try:
            base = _read_archive(self.rel.store, archive, src.archive_sha256, [f.from_ for f in src.files])
        except StoreError as e:
            return self.block("base", "%s: the pristine base %s cannot be verified: %s. Put the matching archive (sha256 %s) into the "
                              "store, or detach the component (trx64mc-cli detach %s)" % (src.id, src.release, e, src.archive_sha256, src.id),
                              e.artifact)
        bad = [f.to for f in src.files if f.from_ not in base or sha256_bytes(base[f.from_]) != f.sha256]
        if bad:
            return self.block("base", "%s: the pristine base %s does not hold the recorded bytes of %s. Offer the matching archive or "
                              "detach the component" % (src.id, src.release, ", ".join(bad)), bad[0])
        try:
            inc = _read_archive(self.rel.store, idx.archive, idx.archive_sha256, [f.path for f in comp.files])
        except StoreError as e:
            return self.block("incoming", "%s: the release %s cannot be verified: %s" % (src.id, idx.release, e), e.artifact)
        bad = [f.path for f in comp.files if f.path not in inc or sha256_bytes(inc[f.path]) != f.sha256]
        if bad:
            return self.block("incoming", "%s: the archive of %s does not match its index at %s" % (src.id, idx.release, ", ".join(bad)))
        new_by_from = {f.path: f for f in comp.files}
        notices = set(comp.licence_files)
        base_comp = base_idx.get(src.id) if base_idx else None
        base_from = {_current(f.path) for f in base_comp.files} if base_comp else {f.from_ for f in src.files}
        if base_comp and base_comp.extra.get("versions"):       # adopted from the history: what the repository lacks was never left out on purpose, but for these
            base_from = {p for p in base_from if _root_place(comp, p) in comp.extra.get("optional", [])}
        owner = (scope_p, src.id)
        new = Source(src.id, idx.release, idx.repository, idx.commit, idx.archive_sha256, [])
        for f in src.files:
            nf = new_by_from.get(_current(f.from_))
            c = self.change(f.to, src.id, base[f.from_], f.mode, inc[nf.path] if nf else None, nf.mode if nf else None,
                            notice=f.from_ in notices, owner=owner)
            if c.recorded:
                new.files.append(SourceFile(nf.path, f.to, nf.sha256, nf.mode))
        tracked_from = {_current(f.from_) for f in src.files}
        known = {v["to"] for v in base_comp.extra.get("versions", [])} if base_comp else set()
        pairs = _prefix_pairs(src.files)
        for nf in comp.files:
            if nf.path in tracked_from or nf.path in base_from:       # tracked, or not imported on purpose: stays as it is
                continue
            dest = _root_place(comp, nf.path) or _place(pairs, nf.path)
            if dest is None:
                self.block("place", "%s: the new upstream file %s has no unique destination; add it by hand" % (src.id, nf.path))
                continue
            if _root_place(comp, nf.path) and self.owners.get(dest, owner) != owner:       # a kit block brought it (tools/vivado_lib.tcl of vivado-build-lib): it stays that one's
                self.notice(src.id, "%s stays with %s, which brought it" % (dest, self.owners[dest][1]), dest)
                continue
            c = self.change(dest, src.id, None, None, inc[nf.path], nf.mode, notice=nf.path in notices, owner=owner)
            c.known = dest in known
            if c.recorded:
                new.files.append(SourceFile(nf.path, dest, nf.sha256, nf.mode))
        self.new_scopes[scope_p].sources[i] = new
        self.changed_scopes.add(scope_p)
        sel["provenance"] = sources.to_dict(Sources([new]))["source"][0]
        self.steps += [n for n in comp.extra.get("notes", []) if n not in self.steps]
        self.updated.append((idx, comp, base_comp))

    def check_together(self):
        """Repository components that need each other's new release (index field requires = ["id@M.m"]): one the project tracks at an older release
        blocks and is offered, like an SDK's provider."""
        now = {src.id: src for s in self.new_scopes.values() for src in s.sources}
        for sel in self.selections:
            idx = self.rel.find(sel["to"], now[sel["id"]].repository, now[sel["id"]].archive_sha256) if sel["id"] in now else None
            comp = idx.get(sel["id"]) if idx and sel["from"] != sel["to"] else None
            for need in comp.extra.get("requires", []) if comp else []:
                cid, _, least = need.partition("@")
                least = tuple(int(x) for x in least.split("."))
                have = _vkey(now[cid].release)[1] if cid in now else ()
                if have[:1] == least[:1] and have >= least:
                    continue
                self.required.append({"id": cid, "release": "%s or later" % ".".join(map(str, least)), "requirement": None, "gap": None,
                                      "reason": "%s %s needs it" % (sel["id"], sel["to"])})
                self.block("requires", "%s %s needs %s %s or later; the project %s: name both in the selection" % (
                    sel["id"], sel["to"], cid, ".".join(map(str, least)), "has " + now[cid].release if cid in now else "does not track it"))

    # -- the SDK
    def plan_sdk(self):
        p = os.path.join(self.root, PIN)
        if not os.path.isfile(p):
            raise InputError("sdk: the project has no sdk.pin", path=PIN)
        with open(p, "rb") as f:
            cur = f.read()
        self.pin_from = _pin_fields(cur).get("sdk_release", "")
        new = self.rel.newer_sdk(self.pin_from)
        sel = {"id": "sdk", "scope": "", "from": self.pin_from, "to": self.pin_from, "requested": True, "consumers": _consumers(self.root)}
        self.selections.append(sel)
        if not new:
            self.notice("sdk", "sdk.pin is at the newest SDK release in the store (%s)" % self.pin_from, PIN)
            return
        data = self.rel.sdks[new]
        if _pin_fields(data).get("sdk_release") != new:
            return self.block("sdk", "the store's %s.sdk.pin names another release" % new, PIN)
        problem = pin_problem(data)
        if problem:
            return self.block("sdk", "the store's %s.sdk.pin does not pass sdk.restore's checks: %s" % (new, problem), PIN)
        if self.tracked is not None and PIN not in self.tracked:
            return self.block("sdk", "sdk.pin is not tracked by git, so git could not restore it", PIN)
        self.pin, self.pin_to, sel["to"] = data, new, new

    # -- requirements and the additions they need
    def visible(self, core):
        """The scope files whose components serve core: the root scope (shared) and, for a core, its own scope."""
        out = {os.path.join(self.root, sources.NAME)}
        if core:
            out.add(_scope_path(self.root, core))
        return out

    def provided(self, core=None):
        """The services core can use after the plan (its own components, the root scope's and the root trx64.toml's; core None: the
        shared ones only), and the ids of those components whose index the store does not hold."""
        out, unknown = [], []
        mine = self.visible(core)
        for p, s in self.new_scopes.items():
            if p not in mine:
                continue
            for src in s.sources:
                idx = self.rel.find(src.release, src.repository, src.archive_sha256)
                c = idx.get(src.id) if idx else None
                if c:
                    out += _parse_provides(c.provides)
                elif src.id not in unknown:
                    unknown.append(src.id)
        cfg = os.path.join(self.root, "trx64.toml")
        if os.path.isfile(cfg):
            out += _config_provides(cfg)
        return out, unknown

    def check_requirements(self, named):
        """The requirements of the new SDK, checked for each SDK consumer (a core; the root alone when there is none) against what that
        core can use after the plan. Candidates are the newest release of every untracked component (an addition goes into the root
        scope, shared) and the newer release of a tracked one that every short core can use. Returns the accepted additions
        [((KitIndex, Component), requirement)] and the named ids they consumed."""
        if self.pin is None:
            return [], set()
        reqs = _requirements(self.rel, self.pin_to)
        self.sdk_requirements = reqs
        if reqs is None:
            self.sdk_unknown = True
            self.notice("sdk-requirements", "%s: compatibility unknown (no requirements metadata), manual review of the services it needs"
                        % self.pin_to)
            return [], set()
        consumers = _consumers(self.root) or [None]
        have = {c: self.provided(c) for c in consumers}
        tracked_in = {}
        for p, s in self.scopes.items():
            for src in s.sources:
                tracked_in.setdefault(src.id, set()).add(p)
        offers = []
        for cid, (k, c) in sorted(self.rel.newest_components().items()):
            if cid in tracked_in:
                found = self.rel.newest(next(src for s in self.scopes.values() for src in s.sources if src.id == cid))
                if not found:
                    continue
                k, c = found
            offers.append((k, c))
        accepted, used, shared = [], set(), []
        for req in reqs:
            short, unsure = {}, []
            for core in consumers:
                gap = _gaps(req, have[core][0] + shared)
                if gap and have[core][1]:
                    unsure.append(core)
                elif gap:
                    short[core] = gap
            if not short and not unsure:
                continue
            cands = [(k, c) for k, c in offers if not _gaps(req, _parse_provides(c.provides))
                     and (c.id not in tracked_in or all(tracked_in[c.id] & self.visible(core) for core in list(short) + unsure))]
            chosen = [kc for kc in cands if kc[1].id in named]
            if len(chosen) == 1:
                accepted.append((chosen[0], req))
                used.add(chosen[0][1].id)
                shared += _parse_provides(chosen[0][1].provides)
                continue
            if unsure:
                self.notice("provider-unknown", "%s requires %s (%s); the store holds no index of %s, so what they provide is unknown: "
                            "review it by hand" % (self.pin_to, _req_text(req), _where(unsure),
                                                   ", ".join(sorted({u for c in unsure for u in have[c][1]}))))
            if not short:
                continue
            gap = [g for c in short for g in short[c]]
            if len(cands) == 1:
                k, c = cands[0]
                what = ("its newer release %s" if c.id in tracked_in else "%s") % k.release
                self.required.append({"id": c.id, "release": k.release, "requirement": req, "gap": gap, "cores": sorted(short),
                                      "reason": "%s provides %s" % (what, _req_text(req))})
                self.block("requires", "%s requires %s for %s; %s (%s) provides it: name it in the selection to accept it"
                           % (self.pin_to, _req_text(req), _where(short), c.id, what))
            elif cands:
                self.block("ambiguous", "%s requires %s for %s; several components provide it: %s. Name one in the selection"
                           % (self.pin_to, _req_text(req), _where(short), ", ".join(c.id for _, c in cands)))
            else:
                self.block("gap", "%s requires %s; %s provides no match, and the store none it could use (%s)"
                           % (self.pin_to, _req_text(req), _where(short), gap))
        return accepted, used

    def plan_addition(self, idx, cid, reason, named):
        """Import cid with what it needs (02's resolve). A needed component the selection does not name is never written: it blocks as
        required, like the direct provider. An ambiguity one named or tracked choice settles is bound to it. Returns the named ids used."""
        from . import gateware
        tracked = set(self.tracked_ids())
        try:
            ip = gateware.resolve(idx, [cid], None, "")
            bind = {}
            for a in ip.ambiguities:
                pick = set(a.get("choices", ())) & (named | tracked) if isinstance(a, dict) else set()
                if len(pick) == 1:
                    bind[a["need"]] = pick.pop()
            if bind:
                ip = gateware.resolve(idx, [cid], bind, "")
        except NotImplementedError:
            self.block("resolve", "%s cannot be planned: gateware.resolve (T342.02) is not delivered" % cid)
            return set()
        except InputError as e:
            self.block("resolve", "%s: %s" % (cid, e))
            return set()
        for a in ip.ambiguities:
            self.block("ambiguous", "%s needs %s; several components provide it: %s. Name one in the selection"
                       % (a.get("component"), a.get("need"), ", ".join(a.get("choices", ()))) if isinstance(a, dict) else "%s: %s" % (cid, a))
        for n in ip.notes:
            self.notes.append(str(n))
        used = set()
        for pc in ip.components:
            if pc.id in tracked:
                continue
            if pc.id != cid:
                if pc.id not in named:
                    self.required.append({"id": pc.id, "release": pc.release, "requirement": None, "gap": None,
                                          "reason": "%s needs it" % cid})
                    self.block("requires", "%s needs %s (%s): name it in the selection to accept it" % (cid, pc.id, pc.release))
                    continue
                used.add(pc.id)
            scope_p = _scope_path(self.root, pc.scope)
            try:
                data = _read_archive(self.rel.store, pc.archive, pc.archive_sha256, [f.from_ for f in pc.files])
            except StoreError as e:
                self.block("incoming", "%s: %s" % (pc.id, e), e.artifact)
                continue
            bad = [f.from_ for f in pc.files if f.from_ not in data or sha256_bytes(data[f.from_]) != f.sha256]
            if bad:
                self.block("incoming", "%s: the archive does not hold the planned bytes of %s" % (pc.id, ", ".join(bad)))
                continue
            src = Source(pc.id, pc.release, pc.repository, pc.commit, pc.archive_sha256,
                         [SourceFile(f.from_, f.to, f.sha256, f.mode) for f in pc.files])
            lic = set(idx.get(pc.id).licence_files) if idx.get(pc.id) else set()
            for f in pc.files:
                c = self.change(f.to, pc.id, None, None, data[f.from_], f.mode, notice=f.from_ in lic, owner=None)
                if not c.recorded:
                    src.files = [x for x in src.files if x.to != f.to]
            self.new_scopes.setdefault(scope_p, Sources()).sources.append(src)
            self.changed_scopes.add(scope_p)
            self.selections.append({"id": pc.id, "scope": _rel(self.root, scope_p), "from": None, "to": pc.release,
                                    "requested": pc.id == cid, "added_for": reason if pc.id == cid else "%s needs it" % cid,
                                    "provenance": sources.to_dict(Sources([src]))["source"][0]})
        return used

    def finish(self):
        """Checks over the whole plan: a destination git ignores would be written and recorded but never committed; a scope file git
        does not track could not be restored."""
        adds = [c for c in self.changes if c.action != "conflict" and c.result is not None and (c.local is None or c.untracked)]
        ignored = _ignored(self.root, [c.path for c in adds])
        for c in adds:
            if c.path in ignored:
                c.conflict("ignored", "git ignores this path: the file would be written and recorded but never committed")
        for p in sorted(self.changed_scopes):
            if os.path.exists(p) and self.tracked is not None and _rel(self.root, p) not in self.tracked:
                self.block("scope", "%s is not tracked by git, so git could not restore it" % _rel(self.root, p), _rel(self.root, p))
        self.check_named()
        self.check_needs()
        self.check_key()

    def check_named(self):
        """A file that goes, but one of the repository's own files names it (a workflow, a script): git cannot see that, so the plan says it."""
        results = {c.path: c.result for c in self.changes if c.action not in ("keep", "conflict")}
        ours = {c.path for c in self.changes if c.incoming is not None and results.get(c.path, c.local) == c.incoming}       # as we deliver them: they know
        for c in self.changes:
            if not (c.action == "delete" or c.kind == "edit-delete") or self.tracked is None:
                continue
            base = posixpath.basename(c.path)
            words = [c.path] + ([base] if base.endswith((".sh", ".py", ".tcl", ".yml", ".yaml")) else [])
            r = _git(self.root, "grep", "-lIFw", "-z", *[x for w in words for x in ("-e", w)], "--", ".", ":(exclude)*.md", ":(exclude)docs", ":(exclude,glob)**/" + sources.NAME)
            by = []
            for p in (x for x in r.stdout.split("\0") if x and x != c.path and x not in ours):
                text = results[p] if p in results else _local(self.root, p)[0]        # None: it goes too
                text = re.sub(rb"(?m)(^|\s)#.*$", b"", text or b"")                   # a comment that names it breaks nothing
                if any(re.search(rb"(?<!\w)" + re.escape(w.encode()) + rb"(?!\w)", text) for w in words):
                    by.append(p)
            if by:
                self.notice("still-named", "%s goes, but %s still name%s it: change %s first or in the same commit%s" % (
                    c.path, ", ".join(sorted(by)), "s" if len(by) == 1 else "", "that" if len(by) == 1 else "them",
                    "" if c.action == "conflict" else ", or keep the file with --keep " + c.path), c.path)

    def check_needs(self):
        """A component whose new release needs a capability the old one did not (large-core-host and its SD block): nothing the project tracks provides it."""
        have = {"block:" + s.id.split("/")[1] for x in self.new_scopes.values() for s in x.sources}
        for x in self.new_scopes.values():
            for s in x.sources:
                idx = self.rel.find(s.release, s.repository, s.archive_sha256)
                have.update(idx.get(s.id).provides if idx and idx.get(s.id) else ())
        for idx, comp, old in self.updated:
            for need in [n for n in comp.needs if old and n not in old.needs and n not in have]:
                who = [c.id for c in idx.components if need in c.provides or need == "block:" + c.id.split("/")[1]]
                self.notice("needs", "%s of %s needs %s, its present release did not. Your project tracks nothing that provides it%s" % (
                    comp.id, idx.release, need, ": " + " or ".join(who) + " does (trx64mc-cli add)" if who else "; wire your own"))

    def check_key(self):
        """Say it when a selection moves a bitstream key: the next build is Vivado's."""
        cost = KeyFiles(self.root)
        for sel in self.selections:
            hit = [c.path for c in self.writes if c.selection == sel["id"] and cost(c.path) and _code(c.path, c.local) != _code(c.path, c.result)]
            if hit:
                self.notice("bitstream-key", "%s %s (%s)" % (sel["id"], cost.cost(hit), ", ".join(hit)))

    # -- output
    def scope_files(self):
        """[(path, Sources, existed)] of the scope files the plan writes."""
        return [(p, self.new_scopes[p], os.path.exists(p)) for p in sorted(self.changed_scopes)]

    def recovery(self):
        restore = sorted(c.path for c in self.writes if c.local is not None)
        remove = sorted(c.path for c in self.writes if c.local is None)
        if self.pin is not None:
            restore.append(PIN)
        for p, _, existed in self.scope_files():
            (restore if existed else remove).append(_rel(self.root, p))
        return {"restore": restore, "remove": remove}

    def to_dict(self, full=False):
        return {"selections": self.selections, "paths": [c.to_dict(full) for c in self.changes if c.interesting],
                "sdk": {"from": self.pin_from, "to": self.pin_to, "requirements_unknown": self.sdk_unknown,
                        "requirements": self.sdk_requirements} if self.pin_from is not None else None,
                "required_additions": self.required, "notes": self.notes, "blocked": self.blocked,
                "unresolved": [c.path for c in self.unresolved] + [b["path"] or b["id"] for b in self.blocks],
                "scope_files": [_rel(self.root, p) for p, _, _ in self.scope_files()], "recovery": self.recovery()}


def _current_sdk(root):
    p = os.path.join(root, PIN)
    if not os.path.isfile(p):
        return None
    with open(p, "rb") as f:
        return _pin_fields(f.read()).get("sdk_release")


def _where(cores):
    return ", ".join("core %s" % c if c else "the project" for c in cores)


def _req_text(req):
    return "%s %s.%s+" % (req.get("id"), req.get("major"), req.get("min_minor", 0)) if req.get("major") is not None else str(req.get("id"))


def make_plan(root, rel, ids, keep=()):
    """The complete plan of a selection; keep: the paths that stay as they are (--keep). Writes nothing."""
    p = Plan(root, rel, keep)
    ids, named = list(dict.fromkeys(ids)), set()         # a selection named twice is one selection
    for sel in ids:
        if sel == "sdk":
            p.plan_sdk()
            continue
        matches = [(sp, i, src) for sp, s in p.scopes.items() for i, src in enumerate(s.sources) if src.id == sel]
        if not matches:
            named.add(sel)
        for sp, i, src in matches:
            p.plan_source(sp, i, src)
    accepted, used = p.check_requirements(named)
    for (idx, comp), req in accepted:
        used |= p.plan_addition(idx, comp.id, "provides %s for %s" % (_req_text(req), p.pin_to), named)
    p.check_together()
    stray = sorted(named - used)
    if stray:
        raise InputError("%s: not tracked by this project and not needed by the plan (import it with `trx64mc-cli add`)" % ", ".join(stray),
                         field="ID")
    lost = sorted(p.keep - {c.path for c in p.changes})
    if lost:
        raise InputError("--keep %s: the update of %s has no such file%s" % (", ".join(lost), " ".join(ids), "" if len(lost) == 1 else "s"), field="--keep", path=lost[0])
    p.finish()
    p.ids = ids
    return p


def _selection_of(root, rel, keep):
    """The ids `update --keep PATH` without an id means: the components of these paths, and those that go together with them."""
    srcs = [(src, rel.newest(src)) for s in sources.load_all(root).values() for src in s.sources]
    ids = []
    for path in keep:
        path = check_rel(posixpath.normpath(path), "--keep")
        own = [src.id for src, _ in srcs if any(f.to == path for f in src.files)]
        own = own or [src.id for src, new in srcs if new and any(_root_place(new[1], f.path) == path for f in new[1].files)]
        if not own:
            raise InputError("--keep %s: no component of this project has this file" % path, field="--keep", path=path)
        ids += own
    tracked = {src.id for src, _ in srcs}
    for src, new in srcs:
        if src.id in ids and new:
            ids += [n.partition("@")[0] for n in new[1].extra.get("requires", []) if n.partition("@")[0] in tracked]
    return [src.id for src, _ in srcs if src.id in ids]


def _render(plan, r, full=False):
    for b in plan.blocks:
        r.check(b["id"], FAILED, b["message"], path=b["path"])
    for n in plan.notices:
        r.check(n["id"], NOTICE, n["message"], path=n["path"])
    for s in plan.selections:
        if s["from"] != s["to"]:
            r.check("selection", OK, "%s: %s -> %s%s%s" % (s["id"], s["from"] or "(new)", s["to"],
                                                          "" if s["requested"] else " (added: %s)" % s.get("added_for", "needed"),
                                                          "; consumers: " + ", ".join(s["consumers"]) if s.get("consumers") else ""),
                    path=s["scope"] or None)
    for c in plan.changes:
        if not c.interesting:
            continue
        what = "%s, local %s%s" % (c.selection, c.local_state, ", notice file" if c.notice else "")
        if c.action == "conflict":
            shown = c.preview or (_udiff(c.local, c.incoming, c.path) if full and c.local is not None and c.incoming is not None else "")
            r.check("conflict", FAILED, "%s: %s%s" % (what, c.message, "\n" + shown if shown else ""), path=c.path, kind=c.kind)
        elif c.action == "keep":
            r.check("keep", OK, "%s: %s" % (what, "kept as it is" if not c.kept else "left out, no later update brings it" if c.local is None else
                                            "yours stays and is no longer managed" if c.incoming is None else
                                            "yours stays, the new version is recorded as its base"), path=c.path)
        else:
            msg = "%s: %s%s" % (what, c.action, " (mode %s)" % c.result_mode if c.action == "mode" else "")
            if c.known and c.action == "add":
                msg += " (you do not have this file; --keep %s leaves it out for good)" % c.path
            if full and c.action != "mode":
                msg += "\n" + _udiff(c.local, c.result, c.path)
            r.check(c.action, OK, msg, path=c.path)
    if plan.pin is not None:
        reqs = plan.sdk_requirements
        r.check("sdk.pin", OK, "%s -> %s (written after the working files); requires: %s" % (
            plan.pin_from, plan.pin_to, "unknown" if reqs is None else ", ".join(_req_text(q) for q in reqs) or "nothing"), path=PIN)
    for n in plan.notes:
        r.check("integration", NOTICE, n)
    r.data["plan"] = plan.to_dict(full)
    for s in plan.steps:
        r.step(s)
    if plan.unresolved:
        _settle_steps(plan, r)
    if plan.required:
        r.step("to accept the required additions: " + _command(plan, plan.ids + [a["id"] for a in plan.required if a["id"] not in plan.ids], plan.keep))


def _command(plan, ids, keep=()):
    """The update command to type, with the options of this one."""
    return "trx64mc-cli update %s%s%s" % (" ".join(ids), plan.options, " --keep " + " ".join(shlex.quote(k) for k in sorted(keep)) if keep else "")


def _settle_steps(plan, r):
    """What to do about each kind of conflict, and the one command that goes on after it."""
    def of(*kinds):
        return ", ".join(c.path for c in plan.unresolved if c.can_keep and c.kind in kinds)
    r.step("nothing was written")
    ids = " or ".join(dict.fromkeys(c.selection for c in plan.unresolved))
    if of("text", "binary", "mode", "tool"):
        r.step("%s: take what you want of the new version into your file by hand and commit it, or leave it as it is" % of("text", "binary", "mode", "tool"))
    if of("occupied"):
        r.step("%s: your file there is not a version of ours. `trx64mc-cli diff %s` shows the difference; take over what you want and commit it, or leave it as it is" % (
            of("occupied"), ids))
    if of("edit-delete"):
        r.step("%s: we dropped it and you changed it. Delete it (git rm, commit) and run the update again, or keep it: then it is yours alone" % of("edit-delete"))
    if of("delete-edit"):
        r.step("%s: you deleted it and we changed it. Kept, it stays out for good" % of("delete-edit"))
    mine, hard = [c.path for c in plan.unresolved if c.can_keep], [c.path for c in plan.unresolved if not c.can_keep]
    if mine:
        r.step("then go on, your files stay and the new versions are recorded as their base: " + _command(plan, plan.ids, set(mine) | plan.keep))
    if hard:
        r.step("%s: --keep cannot settle this. Change what the message names, commit, and run the update again, or detach the component (trx64mc-cli detach ID)" % ", ".join(hard))


def _recovery_steps(r, rec):
    r.data["recovery"] = rec
    r.step("review before staging anything: git status --short && git diff")
    if rec["restore"]:
        r.step("to abandon (or after a failed write) restore the changed tracked paths: git restore --source=HEAD --worktree -- "
               + " ".join(shlex.quote(p) for p in rec["restore"]))
    if rec["remove"]:
        r.step("then remove the files the update created, each checked against the plan first: " + " ".join(shlex.quote(p) for p in rec["remove"]))
    r.step("verify that `git status --short` is empty before retrying; preserve later work before restoring anything")


def _why(e):
    return "you interrupted it (Ctrl-C)" if isinstance(e, KeyboardInterrupt) else str(e)


def _apply(root, plan, r):
    """Working files, then sdk.pin, then the scope files. Stops at the first I/O error and names the path."""
    written, cur = [], None
    try:
        for c in sorted(plan.writes, key=lambda c: c.path):
            cur = c.path
            full = contained(root, c.path)
            if c.result is None:
                os.unlink(full)
            else:
                _write_file(full, c.result.replace(b"\n", b"\r\n") if c.crlf else c.result, c.result_mode)
            written.append(c.path)
        if plan.pin is not None:
            cur = PIN
            _write_file(os.path.join(root, PIN), plan.pin, None)
            written.append(PIN)
        for p, s, _ in plan.scope_files():
            cur = _rel(root, p)
            contained(root, cur)
            sources.write(p, s)
            written.append(cur)
    except (OSError, InputError, KeyboardInterrupt) as e:
        r.check("write", FAILED, "the update stopped at %s: %s. The plan above is what was meant; follow the recovery steps" % (cur, _why(e)), path=cur)
    r.data["written"] = written
    if r.status != FAILED:
        r.check("applied", OK, "%d paths written; review, test and commit yourself (nothing is staged or committed)" % len(written))
    _recovery_steps(r, plan.recovery())


# ---------------------------------------------------------------------------------------------------------------- commands


def _args_root(args):
    root = os.path.abspath(args.root)
    if not os.path.isdir(root):
        raise InputError("no folder %s" % args.root, field="root", path=args.root)
    return root


def _args_store(args):
    return Releases(args.store or os.environ.get("TRX64MC_STORE"))


def _interactive(args):
    return not getattr(args, "non_interactive", False) and sys.stdin.isatty()


def _ask(question):
    say(question)
    try:
        return input().strip()
    except EOFError:
        return ""


def _yes(question):
    return _ask(question + " [y/N]").lower() in ("y", "yes")


def _installed_versions(root, items):
    """{product: [versions]} of the SDK and kit releases the project holds (release names kit-1.2.0; the pin's version)."""
    out = {}
    for it in items:
        if it["id"] == "sdk":
            pin = os.path.join(root, PIN)
            with open(pin, "rb") as f:
                v = _pin_fields(f.read()).get("sdk_version") or ""
            product = "sdk"
        else:
            prefix, nums = _vkey(it["current"])
            product, v = prefix.rstrip("-"), ".".join(str(n) for n in nums)
        if product in ("sdk", "kit") and v not in out.setdefault(product, []):
            out[product].append(v)
    return out


def _advisories(args, root, items, r):
    """The advisories that concern the installed versions (registry.read_advisories and registry.relevant), as notices. Only with
    --advisories: the one network call of outdated. An unreachable channel is a notice."""
    from . import registry
    channel = args.channel or registry.CHANNEL
    try:
        found = registry.read_advisories(registry.GitHub(), channel)
    except registry.GitHubError as e:
        r.check("advisories-unreachable", NOTICE, "the advisories of %s cannot be read, so none are shown: %s" % (channel, e))
        return
    installed, hits, unknown = _installed_versions(root, items), [], set()
    for a in found:
        for v in installed.get(a["product"], []):
            try:
                hit = registry.relevant(a, {a["product"]: v})
            except InputError:              # the installed version cannot be compared: no all-clear for it
                unknown.add((a["product"], v))
                continue
            if hit:
                hits.append(dict(a, installed=v))
                break
    for a in hits:
        aff = a["affected"]
        r.check("advisory-" + a["id"], NOTICE, "%s: %s (%s %s affected: %s; fixed in %s; %s)" % (
            a["id"], a["title"], a["product"], a["installed"], "%s..%s" % (aff.get("min", ""), aff.get("max", "")),
            a.get("fixed_in", "no fixed version yet"), a.get("url") or "no URL"))
    for product, v in sorted(unknown):
        r.check("advisories-unknown", NOTICE, "the installed %s version %r is not x.y.z, so whether the advisories of %s concern it is "
                "unknown: read them by hand (trx64mc-cli advisories)" % (product, v, channel))
    if not hits and not unknown:
        r.check("advisories", OK, "none of the %d advisories of %s concerns the installed versions" % (len(found), channel))
    r.data["advisories"] = hits


def _costs(item):
    return "; " + item["bitstream_key"] if item["bitstream_key"] else ""


def _outdated(args):
    root, rel = _args_root(args), _args_store(args)
    r = Report("outdated")
    items, cost = [], KeyFiles(root)
    owners = {f.to: src.id for s in sources.load_all(root).values() for src in s.sources for f in src.files}
    for scope_p, s in sources.load_all(root).items():
        for src in s.sources:
            found = rel.newest(src)
            diverged = []
            for f in src.files:
                local, _, _ = _local(root, f.to)
                if local is None or f.sha256 not in (sha256_bytes(local), sha256_bytes(_lf(local))):       # Windows line endings are no change
                    diverged.append(f.to)
            item = {"id": src.id, "scope": _rel(root, scope_p), "current": src.release, "latest": src.release, "changed": [],
                    "added": [], "diverged": diverged, "bitstream_key": None, "offer": False}
            if found:
                idx, comp = found
                new = {f.path: (f.sha256, f.mode) for f in comp.files}
                past = bool(PAST.match(src.files[0].from_)) if src.files else False
                base = rel.find(src.release, src.repository, src.archive_sha256)
                known = base.get(src.id) if base else None       # files of the current release the project left out are not new
                item["latest"] = idx.release
                item["changed"] = [f.to for f in src.files if new.get(_current(f.from_)) != (f.sha256, f.mode or "100644")]
                item["added"] = sorted(set(new) - {_current(f.from_) for f in src.files} - (
                    {f.path for f in (known.files if known else ())} if not past else {p for p in new if _root_place(comp, p) in comp.extra.get("optional", [])})
                    - {p for p in new if owners.get(_root_place(comp, p), src.id) != src.id})       # a kit block brought it: the plan leaves it there too
                pairs = _prefix_pairs(src.files)
                item["bitstream_key"] = cost.cost([p for p in item["changed"] if os.path.isfile(os.path.join(root, *p.split("/")))] +
                                                  [p for p in (_root_place(comp, a) or _place(pairs, a) for a in item["added"]) if p])
                texts = set(comp.licence_files) if comp.extra.get("install") == "root" else set()       # a licence text alone is no reason for an update
                item["offer"] = bool(item["changed"] or set(item["added"]) - texts)
            items.append(item)
    pin = os.path.join(root, PIN)
    if os.path.isfile(pin):
        with open(pin, "rb") as f:
            cur = _pin_fields(f.read()).get("sdk_release", "")
        new = rel.newer_sdk(cur)
        items.append({"id": "sdk", "scope": "", "current": cur, "latest": new or cur, "changed": [PIN] if new else [], "added": [],
                      "diverged": [], "bitstream_key": None, "offer": bool(new), "consumers": _consumers(root)})
    for status, message in pinned_requirements(root, rel):        # the installed SDK's own requirements
        r.check("sdk-requirements", status, message, path=PIN)
    for it in items:
        newer = it["latest"] != it["current"]
        if newer and not it["offer"]:
            r.check(it["id"], OK, "%s: its files are the same in %s (%d locally diverged)" % (it["current"], it["latest"], len(it["diverged"])),
                    path=it["scope"] or None)
            continue
        r.check(it["id"], NOTICE if newer else OK,
                "%s -> %s: %d changed upstream, %d new upstream, %d locally diverged%s" % (it["current"], it["latest"], len(it["changed"]),
                                                                                       len(it["added"]), len(it["diverged"]), _costs(it))
                if newer else "%s is the newest (%d locally diverged)" % (it["current"], len(it["diverged"])), path=it["scope"] or None)
    if not any(it["id"] == "repo/tools" for it in items):
        delivery.check_tools(root, r)    # informational: the local tools version against the installed CLI's bundled one, offline
    if not rel.directory:
        r.check("no-store", NOTICE, "no release store (--store DIR or $TRX64MC_STORE): only the releases this CLI carries were compared, no newer SDK or kit")
    if not items:
        r.check("nothing-tracked", NOTICE, "the project tracks no source history and no sdk.pin: nothing can be updated")
    r.data = {"store": rel.directory, "items": items}
    if getattr(args, "advisories", False):
        _advisories(args, root, items, r)
    if any(it["offer"] for it in items):
        r.step("preview one: trx64mc-cli diff ID; apply: trx64mc-cli update ID ... (from a clean git checkout)")
    return r


def _diff(args):
    root, rel = _args_root(args), _args_store(args)
    plan = make_plan(root, rel, [args.id])
    r = Report("diff")
    _render(plan, r, full=True)
    for c in r.checks:                  # a preview: what would fail an update is a notice here
        if c["status"] == FAILED:
            c["status"] = NOTICE
    return r


def _update(args):
    root, rel = _args_root(args), _args_store(args)
    interactive = _interactive(args)
    ids = list(args.ids) or (_selection_of(root, rel, args.keep) if args.keep else [])
    options = "".join(" %s %s" % (o, shlex.quote(v)) for o, v in (("--root", args.root if args.root != "." else None), ("--store", args.store)) if v)
    r = Report("update")
    if not ids:
        choices = [c for c in _outdated(args).data["items"] if c["offer"]]
        r.data["choices"] = choices
        if not choices:
            r.check("up-to-date", OK, "nothing newer in the store")
            return r
        if not interactive:
            for c in choices:
                r.check("choice", NOTICE, "%s: %s -> %s%s" % (c["id"], c["current"], c["latest"], _costs(c)), path=c["scope"] or None)
            r.step("select: trx64mc-cli update ID ... (ids above; also sdk)")
            return r
        for c in choices:
            say("  %s: %s -> %s%s" % (c["id"], c["current"], c["latest"], _costs(c)))
        ids = _ask("Select the updates (ids separated by spaces, empty = none):").split()
        if not ids:
            r.check("nothing-selected", NOTICE, "nothing selected, nothing written")
            return r
    if not args.dry_run:
        probs = precondition(root, _managed(root))
        if probs:
            _precondition_report(r, probs)
            return r
    plan = make_plan(root, rel, ids, args.keep)
    if interactive and plan.required and not args.dry_run:          # one re-plan with what the developer accepts
        take = [a["id"] for a in plan.required if _yes("%s also needs %s (%s). Take it?" % (" ".join(ids), a["id"], a["reason"]))]
        if take:
            plan = make_plan(root, rel, ids + take, args.keep)
    plan.options = options
    _render(plan, r)
    if plan.blocked or args.dry_run:
        if not plan.blocked:
            r.check("dry-run", NOTICE, "nothing written (--dry-run)")
        return r
    if plan.empty:
        r.check("up-to-date", OK, "nothing to change")
        return r
    if not interactive and not args.non_interactive:
        r.check("confirm", NOTICE, "stdin is not a terminal, so nothing was written: rerun with --non-interactive to apply this plan")
        return r
    if interactive:
        for c in r.checks:
            say("%-7s %s%s: %s" % (c["status"], c["id"], " (%s)" % c["path"] if c.get("path") else "", c["message"]))
        if not _yes("Apply this plan?"):
            r.check("declined", NOTICE, "the plan was declined; nothing written")
            return r
    moved = plan.changed_since()
    if moved:
        for m in moved:
            r.check("changed-meanwhile", FAILED, "since the plan was made: " + m)
        r.step("nothing was written: commit or undo that change, then run the update again")
        return r
    _apply(root, plan, r)
    return r


def apply_import(root, plan, store):
    """Write an ImportPlan (plans.py): verify every pristine file against the archive from the store, refuse occupied or escaping
    destinations, write the files, then each scope's trx64.sources.toml last. Returns a report.Report. Interface for T342.01 and
    T342.02 (add); owner T342.04. No git precondition (initial import)."""
    r = Report("import")
    for a in plan.ambiguities:
        r.check("ambiguity", FAILED, str(a))
    for n in plan.notes:
        r.check("integration", NOTICE, str(n))
    scopes = sources.load_all(root)
    owners = {f.to: (p, src.id) for p, s in scopes.items() for src in s.sources for f in src.files}
    seen, writes, new_scopes = {}, [], {}
    for pc in plan.components:
        try:
            scope_p = _scope_path(root, pc.scope)
        except InputError as e:
            r.check("scope", FAILED, "%s: %s" % (pc.id, e), field="scope")
            continue
        existing = scopes.get(scope_p) or Sources()
        if any(src.id == pc.id for src in existing.sources):
            r.check("tracked", FAILED, "%s is already tracked in %s: use update" % (pc.id, _rel(root, scope_p)))
            continue
        try:
            data = _read_archive(store, pc.archive, pc.archive_sha256, [f.from_ for f in pc.files])
        except StoreError as e:
            r.check("store", FAILED, "%s: %s" % (pc.id, e), path=e.artifact)
            continue
        for f in pc.files:
            b = data.get(f.from_)
            if b is None or sha256_bytes(b) != f.sha256:
                r.check("verify", FAILED, "%s: %s in %s does not have the planned sha256" % (pc.id, f.from_, pc.archive), path=f.to)
                continue
            try:
                full = contained(root, f.to, "to")
            except InputError as e:
                r.check("path", FAILED, "%s: %s" % (pc.id, e), path=f.to)
                continue
            link = _link_on_path(root, f.to)
            if f.to in seen:
                r.check("overlap", FAILED, "%s and %s both write %s" % (seen[f.to], pc.id, f.to), path=f.to)
            elif _reserved(f.to):
                r.check("reserved", FAILED, "%s: sdk.pin and the trx64.sources.toml files are never a component's destination" % pc.id,
                        path=f.to)
            elif link:
                r.check("link", FAILED, "%s: %s is a symbolic link; an import never writes through a link" % (pc.id, link), path=f.to)
            elif f.to in owners:
                r.check("owned", FAILED, "%s is already owned by %s" % (f.to, owners[f.to][1]), path=f.to)
            elif os.path.lexists(full):
                r.check("occupied", FAILED, "%s: %s exists; an import never overwrites" % (pc.id, f.to), path=f.to)
            seen[f.to] = pc.id
            writes.append((f.to, full, b, f.mode))
        new_scopes.setdefault(scope_p, copy.deepcopy(existing)).sources.append(
            Source(pc.id, pc.release, pc.repository, pc.commit, pc.archive_sha256, [SourceFile(f.from_, f.to, f.sha256, f.mode) for f in pc.files]))
    for p in sorted(new_scopes) if r.status != FAILED else ():      # validate the provenance before the first write, as sources.write would
        try:
            sources.from_dict(sources.to_dict(new_scopes[p]), where=_rel(root, p))
        except InputError as e:
            r.check("provenance", FAILED, str(e), path=e.path or _rel(root, p))
    r.data = {"plan": [{"id": pc.id, "release": pc.release, "scope": pc.scope, "requested": pc.requested,
                        "files": [f.to for f in pc.files]} for pc in plan.components], "written": []}
    if r.status == FAILED:
        r.step("nothing was written")
        return r
    cur = None
    try:
        for rel_, full, b, mode in sorted(writes):
            cur = rel_
            _write_file(full, b, mode)
            r.data["written"].append(rel_)
        for p in sorted(new_scopes):
            cur = _rel(root, p)
            sources.write(p, new_scopes[p])
            r.data["written"].append(cur)
    except (OSError, InputError, KeyboardInterrupt) as e:
        r.check("write", FAILED, "the import stopped at %s: %s" % (cur, _why(e)), path=cur)
        existed = [_rel(root, p) for p in sorted(new_scopes) if p in scopes]
        r.step("remove the files this import created (data.written; each checked first): " + " ".join(
            shlex.quote(w) for w in r.data["written"] if w not in existed))
        if existed:
            r.step("restore the scope files it changed: git restore --source=HEAD --worktree -- " + " ".join(shlex.quote(w) for w in existed))
        return r
    r.check("imported", OK, "%d components, %d files" % (len(plan.components), len(writes)))
    return r


# ---------------------------------------------------------------------------------------------------------------- adoption

# What adoption breaks in the adopting repository's own legacy tools (their owner is that repository; T342.05's migration replaces them).
LEGACY_TOOLS = (
    ("tools/build_core.sh", "tools/build_core.sh {core} stops (no cores/{core}/blocks.lock): the adopted core needs T342.05's build"),
    ("tools/layer2_ports.py", "tools/layer2_ports.py check {core} stops: it reads contract/layer2_ports.txt through cores/{core}/blocks.lock "
                              "and blocks.pin"),
    ("tools/check_no_copies.py", "tools/check_no_copies.py is red for the whole repository, every core: each adopted file is a byte copy of a "
                                 "foundation block (without blocks.pin it stops)"),
    ("ci/keys.py", "ci/keys.py keys {core} on cores/{core}/ and the build scripts: without blocks.lock no key of {core} covers the adopted "
                   "files outside cores/{core}/"),
    ("ci/lint.sh", "ci/lint.sh: core:{core} runs the stage and the port check above, the tree step check_no_copies.py: red"),
)


def _read_lock(path):
    rows = []
    with open(path, encoding="utf-8") as f:
        for n, line in enumerate(f, 1):
            if not line.strip() or line.startswith("#"):
                continue
            p = line.split()
            if len(p) != 3 or not re.match(r"^[0-9a-f]{64}$", p[2]):
                raise InputError("%s:%d: not `<stage path>  <foundation file>  <sha256>`" % (path, n), path=path)
            check_rel(p[0], "stage path")
            check_rel(p[1], "foundation file")
            rows.append((p[0], p[1], p[2]))
    return rows


def _overrides(root, core, alias):
    """({stage path: full path} of cores/<core>/override/<folder>/<path>, [problems]): a link or a folder blocks.pin does not name is a
    problem, never followed or guessed."""
    out, probs = {}, []
    odir = os.path.join(root, "cores", core, "override")
    for dp, dns, fns in os.walk(odir):
        dns.sort()
        for n in sorted(dns + fns):
            full = os.path.join(dp, n)
            rel = _rel(odir, full)
            if os.path.islink(full):
                probs.append("cores/%s/override/%s is a symbolic link: an override is a regular file" % (core, rel))
            elif n in fns:
                folder, _, rest = rel.partition("/")
                if not isinstance(alias.get(folder), str) or not rest:
                    probs.append("cores/%s/override/%s: %s is no folder of blocks.pin [override_alias]; move it by hand" % (core, rel, folder))
                else:
                    out[alias[folder] + "/" + rest] = full
    return out, probs


def _locked_cores(root):
    return [c for c in _cores(root) if os.path.isfile(os.path.join(root, "cores", c, "blocks.lock"))]


class Adoption:
    """What `adopt --core ID` would do; writes nothing. Destinations are the legacy stage paths unless --map moves one (04 §3 adoption
    sequence: "If old paths collide, request mapping"). A file staged with the same bytes by another still-locked core is shared: it goes
    into the root scope and is reported with its consumers."""

    def __init__(self, root, rel, core, mapping, allow_unmanaged):
        self.root, self.rel, self.core, self.mapping, self.allow_unmanaged = root, rel, core, mapping, allow_unmanaged
        self.failures, self.collisions, self.unmanaged, self.shared, self.inputs, self.data_files = [], [], [], [], [], []
        self.writes, self.removes, self.others, self.taken = [], [], [], set()
        self.core_sources, self.root_sources, self.root_existed = Sources(), None, False
        self.kit, self.under_history = None, 0
        self.stage_map, self.stage_path = {}, "cores/%s/%s" % (core, STAGE_MAP)

    def fail(self, cid, message, path=None):
        self.failures.append({"id": cid, "message": message, "path": path})

    def choose_kit(self, repo, commit, rows):
        """The one kit release of the pinned repository the lock is read from: the one built from blocks.pin's commit, else the one that
        holds most rows (the newest of equals). Returns (KitIndex or None, {(path, sha256): (Component, mode)})."""
        best = None
        for k in self.rel.kits:
            if k.repository != repo:
                continue
            idx = {(f.path, f.sha256): (c, f.mode) for c in k.components for f in c.files}
            n = sum(("blocks/" + ff, sha) in idx for _, ff, sha in rows)
            key = (k.commit == commit, n, _vkey(k.release)[1])
            if n and (best is None or key > best[0]):
                best = (key, k, idx)
        return (best[1], best[2]) if best else (None, {})

    def run(self, tracked):
        root, core = self.root, self.core
        pin = tomlio.load(os.path.join(root, "blocks.pin"))
        repo, commit, alias = pin.get("repository", ""), pin.get("commit", ""), pin.get("override_alias", {})
        if not isinstance(commit, str) or not COMMIT.match(commit):
            raise InputError("blocks.pin: commit must be 40 hex digits", field="commit", path="blocks.pin")
        if not isinstance(alias, dict):
            raise InputError("blocks.pin: override_alias must be a table", field="override_alias", path="blocks.pin")
        rows = _read_lock(os.path.join(root, "cores", core, "blocks.lock"))
        ovr, probs = _overrides(root, core, alias)
        for p in probs:
            self.fail("override", p)
        for stage in self.mapping:
            if stage not in ovr and stage not in {r[0] for r in rows}:
                raise InputError("--map %s: not a stage path of cores/%s" % (stage, core), field="map", path=stage)
        # the pristine bytes of every row: the chosen kit release (its archive read once), else the legacy cache
        self.kit, index = self.choose_kit(repo, commit, rows)
        data = {}
        if self.kit:
            want = [("blocks/" + ff) for _, ff, sha in rows if ("blocks/" + ff, sha) in index]
            try:
                data = _read_archive(self.rel.store, self.kit.archive, self.kit.archive_sha256, want)
            except StoreError as e:
                self.fail("base", "%s cannot be verified: %s" % (self.kit.release, e), e.artifact)
        cache = os.environ.get("TRX_FOUNDATION_CACHE") or os.path.join(root, "build", "foundation")
        effective = {}          # stage path -> [bytes, mode, pristine sha or None, Component or None, foundation file or None]
        for stage, ff, sha in rows:
            frm = "blocks/" + ff
            b, comp, mode = data.get(frm), None, "100644"
            if b is not None and sha256_bytes(b) == sha:
                comp, mode = index[(frm, sha)]
            else:
                b, p = None, os.path.join(cache, commit, "blocks", *ff.split("/"))
                if os.path.isfile(p) and sha256_file(p) == sha:
                    with open(p, "rb") as f:
                        b = f.read()
                if b is None:
                    self.fail("base", "%s (%s, sha256 %s): neither a kit release in the store nor the legacy cache of %s holds it"
                              % (stage, ff, sha, commit), stage)
                    continue
                why = ("a variant file the kit releases in the store do not carry (variants/<tag>/, foundation #7)" if "/variants/" in ff
                       else "no kit release in the store holds the pinned bytes")
                if self.allow_unmanaged:
                    self.unmanaged.append({"path": stage, "reason": "legacy cache only: %s (--allow-unmanaged)" % why})
                else:
                    self.fail("gap", "%s (%s): only the legacy cache holds it, %s, so it would get no history. Publish it in a kit "
                              "release, or accept it unmanaged with --allow-unmanaged" % (stage, ff, why), stage)
            effective[stage] = [b, mode, sha, comp, ff]
        for stage, full in ovr.items():
            with open(full, "rb") as f:
                b = f.read()
            if stage in effective:
                effective[stage][0:2] = [b, git_mode(full)]
            else:
                effective[stage] = [b, git_mode(full), None, None, None]
                self.unmanaged.append({"path": stage, "reason": "an override that adds a file (custom code, kept unmanaged)"})
        # the stages of the other still-locked cores, overrides included
        others = {}
        for o in _locked_cores(root):
            if o != core:
                m = {st: h for st, _, h in _read_lock(os.path.join(root, "cores", o, "blocks.lock"))}
                m.update({st: sha256_file(full) for st, full in _overrides(root, o, alias)[0].items()})
                others[o] = m
        self.others = sorted(others)
        stages = set(effective) | {st for m in others.values() for st in m}
        owners = {f.to: (p, src.id) for p, s in sources.load_all(root).items() for src in s.sources for f in src.files}
        core_files, root_files = {}, {}
        for stage in sorted(effective):
            b, mode, sha, comp, ff = effective[stage]
            h = sha256_bytes(b)
            dest = self.mapping.get(stage, stage)
            self.inputs.append({"stage": stage, "dest": dest, "sha256": h, "pristine_sha256": sha, "source": comp.id if comp else None,
                                "override": stage in ovr})
            suggest = "cores/%s/%s" % (core, stage)
            differ = sorted(o for o, m in others.items() if m.get(stage) not in (None, h))
            same = sorted(o for o, m in others.items() if m.get(stage) == h)
            if dest == stage and differ:
                self.collisions.append({"path": stage, "with": differ, "suggest": suggest,
                                        "message": "%s: core %s stages other bytes there" % (stage, ", ".join(differ))})
                continue
            if dest != stage and (dest in stages or dest in self.taken):
                self.fail("map", "--map %s=%s: %s is a stage path or another destination itself" % (stage, dest, dest), dest)
                continue
            if _reserved(dest):
                self.fail("path", "%s: sdk.pin and the trx64.sources.toml files are never a destination" % dest, dest)
                continue
            try:
                full = contained(root, dest)
            except InputError as e:
                self.fail("path", str(e), dest)
                continue
            link = _link_on_path(root, dest)
            if link:
                self.fail("path", "%s: %s is a symbolic link; adoption never writes through a link" % (dest, link), dest)
                continue
            self.taken.add(dest)
            exists = os.path.lexists(full)
            cur = None
            if exists and os.path.isfile(full):
                with open(full, "rb") as f:
                    cur = f.read()
            owner = owners.get(dest)
            if (owner or exists) and (cur != b or (tracked is not None and dest not in tracked)):
                what = ("owned by %s in %s with other bytes" % (owner[1], _rel(root, owner[0])) if owner
                        else "the repository already has a different or untracked file there")
                if dest == stage:
                    self.collisions.append({"path": stage, "with": [], "suggest": suggest, "message": "%s: %s" % (stage, what)})
                else:
                    self.fail("map", "--map %s=%s: %s" % (stage, dest, what), dest)
                continue
            if not exists:
                self.writes.append((dest, b, mode))
            if owner:                        # the same bytes are under history already: shared with their owner
                self.under_history += 1
                self.shared.append({"path": dest, "consumers": sorted(set(same) | {core}), "scope": _rel(root, owner[0]),
                                    "recorded_by": owner[1]})
                continue
            if sha is None or comp is None:
                continue
            sf = SourceFile("blocks/" + ff, dest, sha, mode)
            if same and dest == stage:
                root_files.setdefault(comp.id, []).append(sf)
                self.shared.append({"path": dest, "consumers": sorted(same + [core]), "scope": sources.NAME, "recorded_by": comp.id})
            else:
                core_files.setdefault(comp.id, []).append(sf)
            self.under_history += 1
        k = self.kit
        for cid in sorted(core_files):
            self.core_sources.sources.append(Source(cid, k.release, k.repository, k.commit, k.archive_sha256, core_files[cid]))
        rp = os.path.join(root, sources.NAME)
        self.root_existed = os.path.exists(rp)
        new_root = sources.load(rp) if self.root_existed else Sources()
        added = False
        for cid in sorted(root_files):
            have = [s for s in new_root.sources if s.id == cid]
            if have and (have[0].release, have[0].commit, have[0].archive_sha256) != (k.release, k.commit, k.archive_sha256):
                for f in root_files[cid]:
                    self.fail("collision", "%s: the root scope tracks %s at %s, this core's shared file is pinned at %s; map it to the core"
                              % (f.to, cid, have[0].release, k.release), f.to)
                continue
            if have:
                have[0].files += root_files[cid]
            else:
                new_root.sources.append(Source(cid, k.release, k.repository, k.commit, k.archive_sha256, root_files[cid]))
            added = True
        if added:
            self.root_sources = new_root
        if not self.under_history:
            self.fail("history", "no file of cores/%s would be under source history: adoption would only lose its lock" % core)
        self.removes = sorted(_rel(root, full) for full in ovr.values()) + ["cores/%s/blocks.lock" % core]
        if not others:
            self.removes.append("blocks.pin")
        ct = os.path.join(root, "cores", core, "core.toml")
        for f in (tomlio.load(ct).get("data_files", []) if os.path.isfile(ct) else []):
            p = os.path.join(root, "cores", core, *str(f).split("/"))
            self.data_files.append({"path": "cores/%s/%s" % (core, f), "stage": "host/" + os.path.basename(str(f)),
                                    "sha256": sha256_file(p) if os.path.isfile(p) else None})
        self.make_stage_map()
        self.preflight(tracked)

    def make_stage_map(self):
        """cores/<id>/stage.toml's [files]: every input's stage path -> its destination; one stage path per destination."""
        by_dest = {}
        for i in self.inputs:
            if i["dest"] in by_dest:
                self.fail("stage-map", "%s and %s would both be staged from %s" % (by_dest[i["dest"]], i["stage"], i["dest"]), i["dest"])
            by_dest[i["dest"]] = i["stage"]
            self.stage_map[i["stage"]] = i["dest"]
        if os.path.lexists(os.path.join(self.root, *self.stage_path.split("/"))):
            self.fail("stage-map", "%s exists already: adoption writes it; move it away by hand" % self.stage_path, self.stage_path)

    def created(self):
        """The paths adoption creates: the written inputs, the stage map, the core's scope file and a new root scope file."""
        out = [w[0] for w in self.writes] + [self.stage_path, "cores/%s/%s" % (self.core, sources.NAME)]
        if self.root_sources and not self.root_existed:
            out.append(sources.NAME)
        return out

    def preflight(self, tracked):
        """git restore must bring back every existing path adoption removes or rewrites: tracked, and not flagged skip-worktree or
        assume-unchanged (their working bytes may differ from the index unseen). No path it creates may be ignored by git: it could never
        be committed."""
        if tracked is None:
            return
        flagged = _flagged(self.root)
        touched = [(p, "removed") for p in self.removes]
        if self.root_sources and self.root_existed:
            touched.append((sources.NAME, "changed"))
        for p, how in touched:
            if p not in tracked:
                self.fail("untracked", "%s would be %s, but git does not track it (ignored?), so git restore could not bring it back: "
                          "commit it, or move it out of the way, then rerun" % (p, how), p)
            elif p in flagged:
                self.fail("flagged", "%s would be %s, but it is flagged skip-worktree or assume-unchanged, so git restore might not "
                          "bring back its bytes: clear the flag (git update-index --no-skip-worktree --no-assume-unchanged) first" % (p, how), p)
        for p in sorted(_ignored(self.root, self.created())):
            self.fail("ignored", "git ignores %s: adoption would write it, but it could never be committed" % p, p)


def _maps(items):
    out = {}
    for m in items or ():
        stage, eq, dest = m.partition("=")
        if not eq:
            raise InputError("--map %s: not STAGE_PATH=DEST" % m, field="map")
        check_rel(stage, "map")
        check_rel(dest, "map")
        out[stage] = dest
    return out


def _lines(b):
    return b.decode("utf-8", "replace").splitlines()


def _own_lines(base, local):
    """The lines of a diff between a pristine version and the local file (added plus removed)."""
    m = difflib.SequenceMatcher(None, base, local, autojunk=False)
    return sum((i2 - i1) + (j2 - j1) for tag, i1, i2, j1, j2 in m.get_opcodes() if tag != "equal")


def recognise(versions, data, local):
    """(version, own changed lines) of a local file among the versions of its place, oldest first: the same bytes (0 lines), else the version with the
    fewest different lines, the newest of equals. (None, lines) when more than half of the file is different: not one of ours."""
    for v in reversed(versions):
        if data[v["from"]] == local:
            return v, 0
    if _binary(local):
        return None, 0
    mine = _lines(local)
    best, n = min(((v, _own_lines(_lines(data[v["from"]]), mine)) for v in reversed(versions)), key=lambda x: x[1])
    return (best, n) if n <= len(mine) else (None, n)


def _adopt_repo(args, root, rel):
    """The repository components (install = "root") under source history; writes the root's trx64.sources.toml and nothing else."""
    r = Report("adopt")
    if not args.dry_run:
        probs = precondition(root)
        if probs:
            _precondition_report(r, probs)
            return r
    if args.map or args.allow_unmanaged:
        raise InputError("--map and --allow-unmanaged belong to adopt --core ID", field="core")
    old = delivery.old_set(root)
    if old:
        r.check("old-scripts", FAILED, "this project has the scripts trx64mc-cli 0.2 or older copied; they have no history to merge with, today's replace them")
        for step in delivery.old_set_steps(old):
            r.step(step)
        return r
    tracked = _tracked(root)
    locked = _locked_cores(root)
    cfg = os.path.join(root, "trx64.toml")
    built = tomlio.load(cfg).get("fork", {}).get("cores") if os.path.isfile(cfg) else None      # the cores the pipeline builds
    ids = [c for c in built or _consumers(root) if not os.path.isfile(os.path.join(root, "cores", str(c), STAGE_MAP))]
    if locked:
        r.check("pin-model", FAILED, "cores %s still build from blocks.pin: their gateware goes under source history first" % ", ".join(locked))
        for c in locked:
            r.step("trx64mc-cli adopt --core %s --store FOLDER && git add -A && git commit -m \"%s: gateware under source history\"" % (c, c))
        r.step("then `trx64mc-cli adopt` again. FOLDER holds the kit releases: for k in kit-0.1.0 kit-0.2.0; do gh release download $k -R trx64-mc/sdk-foundation -D FOLDER -p '*.json' -p '*.tar.gz'; done")
    elif ids:
        r.check("no-stage-map", FAILED, "cores %s have no cores/<id>/%s: today's scripts build from that list" % (", ".join(ids), STAGE_MAP))
        for c in ids:
            r.step("tools/build_core.sh %s --stage-only && trx64mc-cli adopt --stage-map %s   (writes cores/%s/%s from the stage of your present scripts)" % (c, c, c, STAGE_MAP))
        r.step("commit, then `trx64mc-cli adopt` again, then `trx64mc-cli update repo/stage repo/tools repo/pipeline`")
        r.step("a core that only came with the example (cores/example) and that you do not build: take it out of trx64.toml [fork] cores")
    scope = os.path.join(root, sources.NAME)
    s = sources.load(scope) or Sources()
    owners = {f.to: src.id for x in sources.load_all(root).values() for src in x.sources for f in src.files}
    r.data.update(components=[], files=[])
    crlf, absent = 0, []
    for k in rel.kits:
        comp = k.components[0] if len(k.components) == 1 else None
        if not comp or not comp.extra.get("versions"):
            continue
        if any(src.id == comp.id for src in s.sources):
            r.check("tracked", NOTICE, "%s is under source history already" % comp.id)
            continue
        places = {}
        for v in comp.extra["versions"]:
            places.setdefault(v["to"], []).append(v)
        here = [p for p in sorted(places) if (tracked is None or p in tracked) and p not in owners and os.path.isfile(os.path.join(root, p))
                and not _link_on_path(root, p)]
        data = _read_archive(rel.store, k.archive, k.archive_sha256, [v["from"] for p in here for v in places[p]])
        src, same, own = Source(comp.id, k.release, k.repository, k.commit, k.archive_sha256, []), 0, []
        by = {f.path: f for f in comp.files}
        for p in here:
            local = _local(root, p)[0]
            if _lf(local) != local and all(b"\r\n" not in data[v["from"]] for v in places[p]):
                local, crlf = _lf(local), crlf + 1
            v, n = recognise(places[p], data, local)
            row = {"component": comp.id, "path": p, "own_lines": n, "version": {x: v[x] for x in ("repository", "commit", "date")} if v else None}
            r.data["files"].append(row)
            if not v:
                r.check("not-ours", NOTICE, "more than half of it is different from every version we know: it stays yours, without history", path=p)
                continue
            f = by[v["from"]]
            src.files.append(SourceFile(f.path, p, f.sha256, f.mode))
            same += n == 0
            if n:
                own.append(p)
                r.check("own-changes", OK, "%d lines of your own on top of the version of %s (%s %s): they stay, an update merges" % (
                    n, v["date"], v["repository"].split("/")[1], v["commit"][:8]), path=p)
        if src.files:
            s.sources.append(src)
            r.data["components"].append({"id": comp.id, "files": len(src.files), "as_delivered": same, "own_changes": own})
            r.check(comp.id, OK, "%d files recognised, %d as delivered, %d with changes of your own" % (len(src.files), same, len(own)))
            new_comp = rel.newest_components()[comp.id][1]
            lacks = [p for p in sorted(places) if p not in owners and not os.path.lexists(os.path.join(root, p)) and p not in new_comp.extra.get("optional", [])
                     and any(_root_place(new_comp, f.path) == p for f in new_comp.files)]
            r.data["components"][-1]["absent"] = lacks
            if lacks:
                r.check("not-there", NOTICE, "%s: you do not have %s. An update adds %s; `--keep PATH` in that update leaves a file out for good" % (
                    comp.id, ", ".join(lacks), "it" if len(lacks) == 1 else "them"))
        else:
            absent.append(comp.id)
    new = [c["id"] for c in r.data["components"]]
    if crlf:
        r.check("line-endings", NOTICE, "%d files have Windows line endings (git's core.autocrlf, or committed that way): compared without them, and an update writes "
                "them back. A shell script with them does not run on Linux: a .gitattributes with `*.sh text eol=lf` keeps them out" % crlf)
    if absent:
        r.check("absent", NOTICE, "the repository has no file of %s" % ", ".join(absent))
        r.step(" && ".join("trx64mc-cli add " + c for c in absent) + "   (in a commit of its own)")
    if not new and r.status != FAILED:
        r.check("nothing", NOTICE, "no file of the build scripts or the pipeline left to adopt")
        return r
    if r.status == FAILED or args.dry_run:
        r.check("dry-run", NOTICE, "nothing written")
        return r
    existed = os.path.exists(scope)
    if existed and tracked is not None and sources.NAME not in tracked:
        r.check("untracked", FAILED, "%s is not tracked by git" % sources.NAME, path=sources.NAME)
        return r
    sources.write(scope, s)
    r.data["written"] = [sources.NAME]
    r.check("adopted", OK, "%s written; no other file changed" % sources.NAME, path=sources.NAME)
    r.step("commit it: git add %s && git commit" % sources.NAME)
    r.step("trx64mc-cli update repo/tools repo/pipeline   (repo/stage is in the bitstream key: update it only when you want the core built again)")
    return r


def _adopt_stage_map(args, root):
    """cores/<id>/stage.toml from build/<id>/stage, the stage the repository's present scripts made: each staged file and the tracked file with its bytes."""
    r, cid = Report("adopt"), args.stage_map
    check_rel(cid, "core")
    core, rel_ = "cores/%s/" % cid, "cores/%s/%s" % (cid, STAGE_MAP)
    tracked, top = _tracked(root), os.path.join(root, "build", cid, "stage")
    if "/" in cid or not os.path.isfile(os.path.join(root, core + "core.toml")):
        raise InputError("%s is not a core of this repository" % cid, field="stage-map")
    if tracked is None:
        raise InputError("not a git repository", field="root")
    if os.path.exists(os.path.join(root, rel_)):
        r.check("stage-map", NOTICE, "it is there already: nothing to do", path=rel_)
        return r
    if not os.path.isdir(top):
        r.check("stage", FAILED, "no build/%s/stage: make it with your present scripts first" % cid)
        r.step("tools/build_core.sh %s --stage-only && trx64mc-cli adopt --stage-map %s" % (cid, cid))
        return r
    data = {"host/" + os.path.basename(str(f)) for f in tomlio.load(os.path.join(root, core + "core.toml")).get("data_files", [])}
    by = {}
    for p in tracked:
        full = os.path.join(root, *p.split("/"))
        if os.path.isfile(full) and not os.path.islink(full):
            by.setdefault(sha256_file(full), []).append(p)

    def near(a, b):
        a, b = a.split("/")[::-1], b.split("/")[::-1]
        return next((i for i, (x, y) in enumerate(zip(a, b)) if x != y), min(len(a), len(b)))
    files, lost = {}, []
    for dp, dns, fns in os.walk(top):
        dns.sort()
        for fn in sorted(fns):
            st = _rel(top, os.path.join(dp, fn))
            if st in tracked and st.startswith(core) or st in data or st == "tools/build_core.tcl":
                continue                     # the core's own files, core.toml data_files and the script's own Tcl come without a row
            have = by.get(sha256_file(os.path.join(dp, fn)))
            if have:
                files[st] = min(have, key=lambda p: (-near(st, p), len(p), p))
            else:
                lost.append(st)
    for st in lost[:20]:
        r.check("made", FAILED, "no file of the repository has these bytes: your scripts make or change it. Commit it as a file, or take it out of the stage, then again", path=st)
    if lost or not files:
        return r
    if not args.dry_run:
        tomlio.write(contained(root, rel_), {"schema": 1, "files": dict(sorted(files.items()))})
    r.data.update(files=files, written=[] if args.dry_run else [rel_])
    r.check("stage-map", OK, "%d rows%s" % (len(files), " (--dry-run: not written)" if args.dry_run else " written"), path=rel_)
    r.step("commit it, then `trx64mc-cli adopt`. Your scripts do not read it; today's do. The bitstream key is a new one with them, so Vivado builds this core once")
    return r


def _adopt(args):
    root = _args_root(args)
    if args.stage_map:
        return _adopt_stage_map(args, root)
    rel = _args_store(args)
    if not args.core:
        return _adopt_repo(args, root, rel)
    core = args.core
    check_rel(core, "core")
    if "/" in core:
        raise InputError("--core %s is not a core id" % core, field="core")
    mapping = _maps(args.map)
    r = Report("adopt")
    lock = os.path.join(root, "cores", core, "blocks.lock")
    scope = os.path.join(root, "cores", core, sources.NAME)
    if os.path.exists(scope):
        r.check("adopted", NOTICE, "cores/%s is already under source history (%s): nothing to do" % (core, _rel(root, scope)))
        return r
    if not os.path.isfile(lock) or not os.path.isfile(os.path.join(root, "blocks.pin")):
        raise InputError("cores/%s has no blocks.lock or the repository no blocks.pin: not a legacy pin-model core" % core, field="core")
    if not args.dry_run:
        probs = precondition(root)
        if probs:
            _precondition_report(r, probs)
            return r
    tracked = _tracked(root)
    a = Adoption(root, rel, core, mapping, args.allow_unmanaged)
    a.run(tracked)
    if a.collisions and _interactive(args):
        for c in a.collisions:
            ans = _ask("%s. Map %s to (empty: %s; '-': leave it blocked):" % (c["message"], c["path"], c["suggest"]))
            if ans != "-":
                mapping.update(_maps(["%s=%s" % (c["path"], ans or c["suggest"])]))
        a = Adoption(root, rel, core, mapping, args.allow_unmanaged)
        a.run(tracked)
    for f in a.failures:
        r.check(f["id"], FAILED, f["message"], path=f["path"])
    for c in a.collisions:
        r.check("collision", FAILED, "%s; map it: --map %s=%s" % (c["message"], c["path"], c["suggest"]), path=c["path"])
    for s in a.shared:
        r.check("shared", NOTICE, "staged with the same bytes by %s: recorded once, in %s" % (", ".join(s["consumers"]), s["scope"]),
                path=s["path"])
    for stage, dest in sorted(mapping.items()):
        r.check("map", NOTICE, "%s goes to %s; %s maps it back to %s for the build of %s (T342.05)" % (stage, dest, a.stage_path, stage,
                                                                                                  core), path=dest)
    for u in a.unmanaged:
        r.check("unmanaged", NOTICE, u["reason"], path=u["path"] or None)
    broken = [(t, msg.format(core=core)) for t, msg in LEGACY_TOOLS if os.path.isfile(os.path.join(root, t))]
    for t, msg in broken:
        r.check("legacy-tool", NOTICE, msg, path=t)
    head = _git(root, "rev-parse", "HEAD")
    sdk_release = _current_sdk(root)
    consumers = _consumers(root)
    r.data = {"core": core, "old_revision": head.stdout.strip() if head.returncode == 0 else None,
              "kit": a.kit.release if a.kit else None, "sdk": {"release": sdk_release, "consumers": consumers} if sdk_release else None,
              "inputs": a.inputs, "data_files": a.data_files, "stage_map": {"path": a.stage_path, "files": a.stage_map},
              "writes": [w[0] for w in a.writes], "removes": a.removes,
              "under_history": a.under_history, "unmanaged": a.unmanaged, "shared": a.shared, "collisions": a.collisions,
              "mappings": mapping, "legacy_tools": [{"path": t, "breaks": m} for t, m in broken], "blocks_pin_readers": a.others,
              "sources": {_rel(root, scope): sources.to_dict(a.core_sources)}}
    if a.root_sources:
        r.data["sources"][sources.NAME] = sources.to_dict(a.root_sources)
    if r.status == FAILED:
        r.step("nothing was written: settle the paths named above (provide the missing base, map the colliding paths with --map "
               "STAGE_PATH=DEST, accept cache-only files with --allow-unmanaged, commit or move untracked files), then rerun")
        return r
    if args.dry_run:
        r.check("dry-run", NOTICE, "nothing written (--dry-run)")
        return r
    done, created, cur = [], [], None
    try:
        for dest, b, mode in a.writes:
            cur = dest
            _write_file(contained(root, dest), b, mode)
            created.append(dest)
        for p in a.removes:
            cur = p
            os.unlink(contained(root, p))
            done.append(p)
        odir = os.path.join(root, "cores", core, "override")
        for d in sorted((dp for dp, _, _ in os.walk(odir)), key=lambda p: p.count(os.sep), reverse=True):
            if not os.listdir(d):
                os.rmdir(d)
        cur = a.stage_path
        tomlio.write(contained(root, cur), {"schema": 1, "files": dict(sorted(a.stage_map.items()))})
        created.append(cur)
        cur = _rel(root, scope)
        sources.write(scope, a.core_sources)
        created.append(cur)
        if a.root_sources:
            cur = sources.NAME
            sources.write(os.path.join(root, sources.NAME), a.root_sources)
            (done if a.root_existed else created).append(cur)
    except (OSError, InputError, KeyboardInterrupt) as e:
        r.check("write", FAILED, "adoption stopped at %s: %s; follow the recovery steps" % (cur, _why(e)), path=cur)
    r.data["written"] = created + done
    if r.status != FAILED:
        r.check("adopted", OK, "cores/%s: %d files under source history, %d written, %d unmanaged; removed %s"
                % (core, a.under_history, len(a.writes), len(a.unmanaged), ", ".join(a.removes)))
        if a.others:
            r.step("blocks.pin stays: cores %s still build from it" % ", ".join(a.others))
        if not os.path.isfile(os.path.join(root, "tools", "stage_core.py")):
            r.step("the build from %s comes with the scripts: `trx64mc-cli adopt`, then `trx64mc-cli update repo/stage repo/tools repo/pipeline`" % a.stage_path)
        r.step("review with git status and git diff, then commit the adoption as one commit: it is the rollback boundary "
               "(git revert <commit> on a test branch returns to the legacy build)")
    _recovery_steps(r, {"restore": sorted(done), "remove": sorted(created)})
    return r
