# SPDX-License-Identifier: GPL-3.0-or-later
"""Where verified release files come from (framework interface; the release download and the cache: owner T342.03).

fetch(name, sha256) returns the path of a local file whose bytes have that sha256, or raises StoreError naming the missing artifact and how
to restore it. Nothing unverified is ever returned. LocalStore serves a folder (tests, a developer's own archive, an offline copy).
"""
import os

from .paths import sha256_file


class StoreError(Exception):
    def __init__(self, message, artifact=None):
        super().__init__(message)
        self.artifact = artifact


class Store:
    def fetch(self, name, sha256):
        raise NotImplementedError


class LocalStore(Store):
    def __init__(self, directory):
        self.directory = directory

    def fetch(self, name, sha256):
        p = os.path.join(self.directory, name)
        if os.path.basename(name) != name:
            raise StoreError("not a plain file name: %s" % name, artifact=name)
        if not os.path.isfile(p):
            raise StoreError("%s is not in %s" % (name, self.directory), artifact=name)
        got = sha256_file(p)
        if got != sha256:
            raise StoreError("%s in %s has sha256 %s, expected %s" % (name, self.directory, got, sha256), artifact=name)
        return p


class Stores(Store):
    """Several folders as one store: the first that holds the file with the wanted bytes serves it; none: the first one's answer."""

    def __init__(self, stores):
        self.stores = list(stores)

    def fetch(self, name, sha256):
        errors = []
        for s in self.stores:
            try:
                return s.fetch(name, sha256)
            except StoreError as e:
                errors.append(e)
        raise errors[0]
