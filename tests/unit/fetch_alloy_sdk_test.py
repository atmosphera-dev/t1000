# SPDX-FileCopyrightText: 2026 Alex Indigo
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Tests scripts/fetch-alloy-sdk with a small archive made on the spot."""
from importlib.machinery import SourceFileLoader
from importlib.util import module_from_spec, spec_from_loader
import json
from pathlib import Path
import subprocess
import tarfile
import tempfile
import unittest

SCRIPT = Path(__file__).resolve().parents[2] / "scripts/fetch-alloy-sdk"


def load_script():
    loader = SourceFileLoader("fetch_alloy_sdk", str(SCRIPT))
    module = module_from_spec(spec_from_loader(loader.name, loader))
    loader.exec_module(module)
    return module


fetch = load_script()


class FetchAlloySdkTest(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.work = Path(directory.name)
        self.destination = self.work / "sdk"
        self.pin = {"version": "1.2.3", "api_hash": "abc", "url": "unused:"}
        self.archive = self.make_archive(self.pin)

    def make_archive(self, contents):
        """Archive an SDK that says it is |contents|, and pin its sha256."""
        root = self.work / "source" / fetch.sdk_name(self.pin)
        (root / "lib").mkdir(parents=True, exist_ok=True)
        (root / "VERSION.json").write_text(json.dumps({
            "alloy": contents["version"],
            "linux_x64_experimental_api_hash": contents["api_hash"],
        }))
        program = root / "lib/program"
        program.write_text("#!/bin/sh\n")
        program.chmod(0o755)
        link = root / "lib/link"
        link.unlink(missing_ok=True)
        link.symlink_to("../VERSION.json")
        tar = self.work / "sdk.tar"
        with tarfile.open(tar, "w") as stream:
            stream.add(root, root.name)
        archive = self.work / "sdk.tar.zst"
        subprocess.run(["zstd", "-q", "-f", tar, "-o", archive], check=True)
        self.pin["sha256"] = fetch.file_sha256(archive)
        return archive

    def assert_nothing_installed(self):
        self.assertEqual(list(self.destination.glob("*")), [])
        self.assertEqual(list(self.destination.glob(".*")), [])

    def test_unpacks_a_good_archive(self):
        sdk = fetch.install(self.pin, self.destination, self.archive)
        self.assertEqual(sdk, self.destination / "alloy-1.2.3-linux-x64")
        self.assertTrue(fetch.is_pinned_sdk(sdk, self.pin))
        self.assertTrue((sdk / "lib/program").stat().st_mode & 0o100)
        self.assertTrue((sdk / "lib/link").is_symlink())
        self.assertEqual([path.name for path in self.destination.iterdir()], [sdk.name])

    def test_downloads_without_an_archive(self):
        self.pin["url"] = self.archive.as_uri()
        sdk = fetch.install(self.pin, self.destination)
        self.assertTrue(fetch.is_pinned_sdk(sdk, self.pin))

    def test_keeps_an_sdk_that_is_already_there(self):
        first = fetch.install(self.pin, self.destination, self.archive)
        missing = self.work / "missing.tar.zst"
        self.assertEqual(fetch.install(self.pin, self.destination, missing), first)

    def test_refuses_a_wrong_sha256(self):
        self.pin["sha256"] = "0" * 64
        with self.assertRaisesRegex(fetch.FetchError, "sha256"):
            fetch.install(self.pin, self.destination, self.archive)
        self.assert_nothing_installed()

    def test_refuses_an_archive_of_another_version(self):
        archive = self.make_archive({"version": "1.2.4", "api_hash": "abc"})
        with self.assertRaisesRegex(fetch.FetchError, "does not hold"):
            fetch.install(self.pin, self.destination, archive)
        self.assert_nothing_installed()

    def assert_replaced(self, target):
        """Install over |target|, which holds a file that must go away."""
        (target / "old").touch()
        sdk = fetch.install(self.pin, self.destination, self.archive)
        self.assertEqual(sdk, target)
        self.assertFalse((sdk / "old").exists())
        self.assertEqual((sdk / "ARCHIVE.sha256").read_text().strip(), self.pin["sha256"])
        self.assertEqual([path.name for path in self.destination.iterdir()], [sdk.name])

    def test_replaces_an_sdk_without_a_recorded_archive(self):
        sdk = fetch.install(self.pin, self.destination, self.archive)
        (sdk / "ARCHIVE.sha256").unlink(missing_ok=True)
        self.assert_replaced(sdk)

    def test_replaces_an_sdk_from_another_archive_of_the_same_version(self):
        sdk = fetch.install(self.pin, self.destination, self.archive)
        (sdk / "ARCHIVE.sha256").write_text("0" * 64 + "\n")
        self.assert_replaced(sdk)

    def test_replaces_a_directory_that_is_not_an_sdk(self):
        target = self.destination / fetch.sdk_name(self.pin)
        target.mkdir(parents=True)
        self.assert_replaced(target)

    def test_keeps_the_old_sdk_when_the_new_archive_is_refused(self):
        sdk = fetch.install(self.pin, self.destination, self.archive)
        self.pin["sha256"] = "0" * 64
        with self.assertRaisesRegex(fetch.FetchError, "sha256"):
            fetch.install(self.pin, self.destination, self.archive)
        self.assertTrue((sdk / "lib/program").exists())

    def test_puts_the_old_sdk_back_when_the_new_one_cannot_move_in(self):
        target = self.work / "target"
        target.mkdir()
        (target / "old").touch()
        with self.assertRaises(FileNotFoundError):
            fetch.put_in_place(self.work / "missing", target, self.work)
        self.assertTrue((target / "old").exists())

    def test_the_repository_pin_is_complete(self):
        pin = fetch.read_pin(fetch.ROOT / "alloy-sdk.json")
        self.assertEqual(set(pin), {"version", "url", "sha256", "api_hash"})
        self.assertIn(fetch.sdk_name(pin), pin["url"])
        self.assertEqual(len(pin["sha256"]), 64)


if __name__ == "__main__":
    unittest.main()
