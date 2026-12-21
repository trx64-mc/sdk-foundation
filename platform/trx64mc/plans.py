# SPDX-License-Identifier: GPL-3.0-or-later
"""The import plan, the hand-over between selecting components and writing them (framework).

T342.02 (gateware.resolve) makes an ImportPlan from a kit index, the requested ids and local bindings; T342.04 (updates.apply_import)
verifies the pristine bytes and writes them with their source history; T342.01 (init) does both in a row. A plan names everything that
will be written, transitive additions marked, before anything is written (T342.02 §3, T342.04 plan step 5).
"""
from dataclasses import dataclass, field


@dataclass
class PlannedFile:
    from_: str          # path inside the release archive
    to: str             # repository-relative destination
    sha256: str         # pristine upstream bytes
    mode: str = "100644"


@dataclass
class PlannedComponent:
    id: str             # group/name, or template:<group>
    release: str
    repository: str
    commit: str
    archive: str        # asset name of the archive in the release
    archive_sha256: str
    scope: str          # "" = the root's trx64.sources.toml, else the core id (cores/<id>/trx64.sources.toml)
    files: list = field(default_factory=list)
    requested: bool = True      # False: added because a requested component needs it


@dataclass
class ImportPlan:
    components: list = field(default_factory=list)
    ambiguities: list = field(default_factory=list)   # unresolved choices: the plan must not be applied while any is left
    notes: list = field(default_factory=list)         # integration steps the person has to do (wiring, build list), shown before writing

    def destinations(self):
        return [f.to for c in self.components for f in c.files]
