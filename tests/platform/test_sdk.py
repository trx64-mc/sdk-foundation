# SPDX-License-Identifier: GPL-3.0-or-later
import io
import json
from pathlib import Path
import unittest
from unittest.mock import patch

import support
from trx64mc import paths, sdk
from trx64mc.report import InputError
from trx64mc.store import StoreError


class Sdk(unittest.TestCase):
    def setUp(self):
        self.root = Path(support.tempdir(self))
        self.archive = self.root / "archive.tar.gz"
        self.pin = self.root / "sdk.pin"
        self.make_release()

    def make_release(self, version="1.0.0", extra=None):
        base = "trx64-sdk-" + version
        values = dict(sdk=version, base_api="4.5", abi_major="4", api_headers_sha256="b" * 64,
                      commit="12345678", base_archive_sha256=paths.sha256_bytes(b"base"))
        entries = {base + "/VERSION": "".join(f"{k} {v}\n" for k, v in values.items()).encode(),
                   base + "/lib/libtrxbase.a": b"base"}
        self.archive.write_bytes(support._tar_gz(dict(entries, **(extra or {}))))
        pin = {sdk.FIELDS[k]: v for k, v in values.items()}
        pin.update(sdk_release="sdk-" + version, sdk_repository="test/repo", sdk_tarball=base + ".tar.gz",
                   sdk_tarball_sha256=paths.sha256_file(self.archive))
        self.pin.write_text("".join(f"{k}={v}\n" for k, v in pin.items()))

    def test_s01_exact(self):
        before = self.pin.read_bytes()
        with patch.object(sdk, "urlopen", return_value=io.BytesIO(self.archive.read_bytes())) as fetch:
            first = sdk.restore(self.root)
            self.assertEqual(first, sdk.restore(self.root, offline=True))
            self.assertIn("/sdk-1.0.0/trx64-sdk-1.0.0.tar.gz", fetch.call_args.args[0])
            self.assertEqual(fetch.call_count, 1)
        self.assertEqual(before, self.pin.read_bytes())
        self.archive.write_bytes(b"corrupt")
        with self.assertRaises(StoreError):
            sdk.restore(self.root, archive=self.archive)
        self.assertTrue(first.exists())

    def test_s02_archive(self):
        for args, code in [([], 1), (["--archive", str(self.archive)], 0), ([], 0)]:
            rc, out, err = support.run_cli(["restore", "--offline", "--json", *args], cwd=self.root)
            self.assertEqual(rc, code, err + out)
            self.assertIn("restore", json.loads(out)["command"])
        self.make_release("2.0.0", {"trx64-sdk-2.0.0/../unexpected": b"bad"})
        with self.assertRaises(InputError):
            sdk.restore(self.root, archive=self.archive)

    def test_s02_reject_external_downloads(self):
        cache = self.root / ".sdk"
        cache.mkdir()
        (cache / "downloads").symlink_to(support.tempdir(self))
        with patch.object(sdk, "urlopen") as fetch, self.assertRaises(InputError):
            sdk.restore(self.root)
        fetch.assert_not_called()
        self.pin.write_text("invalid line")
        rc, out, err = support.run_cli(["restore", "--json"], cwd=self.root)
        self.assertEqual(rc, 2, err)
        self.assertTrue(json.loads(out)["checks"][0]["path"].endswith("sdk.pin"))

    def test_s03_missing(self):
        required = sdk.requirements({"schema": 1, "requires": [{"id": "test", "major": 2, "min_minor": 1}]})
        for have in [[], [{"id": "test"}], [{"id": "test", "major": 1, "minor": 9}]]:
            self.assertEqual(sdk.check(required, have)[0]["id"], "test")
        with self.assertRaises(InputError):
            sdk.requirements(self.root)

    def test_s04_local(self):
        support.write(self.root, "requirements.toml", 'schema=1\n[[requires]]\nid="video"\nmajor=2\nmin_minor=1\n')
        required = sdk.requirements(self.root)
        self.assertFalse(sdk.check(required, [dict(id="video", major=2, minor=2)]))
        self.assertTrue(sdk.check(required, [dict(id="video", major=2, minor=0)]))
        self.assertFalse(sdk.check([dict(id="clock")], [dict(id="clock")]))
