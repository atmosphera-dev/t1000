# SPDX-FileCopyrightText: 2026 Alex Indigo
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Tests packaging/make-archive with a small build that only looks like one."""
import hashlib
import importlib.machinery
import importlib.util
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

PACKAGING = Path(__file__).resolve().parents[2] / "packaging"
sys.path.insert(0, str(PACKAGING))
import rust_notices  # noqa: E402

loader = importlib.machinery.SourceFileLoader("make_archive", str(PACKAGING / "make-archive"))
make_archive = importlib.util.module_from_spec(
    importlib.util.spec_from_loader(loader.name, loader))
loader.exec_module(make_archive)

NAME = "t1000-1.2.3-linux-x64"
A_PROGRAM = shutil.which("true")  # Something that can be stripped.


def write(path, text=""):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text)


def package(name, directory, source="registry", dependencies=()):
    """A package and its node, as Cargo tells them. |dependencies| are (name, kind) pairs."""
    write(directory / name / "Cargo.toml")
    return ({"id": name, "name": name, "version": "1.0.0", "license": "MIT", "source": source,
             "repository": None, "manifest_path": str(directory / name / "Cargo.toml")},
            {"id": name, "deps": [{"pkg": other, "dep_kinds": [{"kind": kind}]}
                                  for other, kind in dependencies]})


def metadata(directory):
    packages = [
        package("t1000-mcp", directory, None, [("web", None), ("checks", "dev")]),
        package("web", directory, dependencies=[("bytes", None), ("maker", "build")]),
        package("bytes", directory), package("checks", directory), package("maker", directory)]
    write(directory / "web/LICENSE-MIT", "The license of web")
    return {"packages": [one for one, _ in packages],
            "resolve": {"nodes": [node for _, node in packages]}}


class RustNoticesTest(unittest.TestCase):
    def test_names_what_is_in_the_programs_and_nothing_else(self):
        with tempfile.TemporaryDirectory() as directory:
            known = metadata(Path(directory))
            self.assertEqual([one["name"] for one in rust_notices.shipped_packages(known)],
                             ["bytes", "web"])
            text = rust_notices.notices(known)
        self.assertIn("web 1.0.0  MIT", text)
        self.assertIn("--- LICENSE-MIT\nThe license of web", text)
        self.assertIn("bytes 1.0.0", text)
        self.assertIn("(The package has no license file of its own.)", text)


class MakeArchiveTest(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.work = Path(directory.name)
        self.root, self.build = self.work / "root", self.work / "root/build"
        for name in ("README.md", "CHANGELOG.md", "LICENSE", "docs/A.md", "include/t1000/a.h",
                     "LICENSES/T1000.txt", "packaging/t1000.service",
                     "packaging/icons/hicolor/16x16/apps/t1000.png", "sdk/LICENSES/alloy.txt",
                     "build/dist/Resources/icudtl.dat", "build/dist/packaging/guest.in",
                     "build/dist/lib/lists/NOTICES.md", "build/dist/lib/chrome-sandbox",
                     "build/dist/lib/t1000_session_tests"):
            write(self.root / name, name)
        for name in ("dist/lib/t1000", "dist/lib/plugins/t1000-mcp.so",
                     "dist/lib/plugins/t1000-recorder.so", "rust/release/t1000-mcp-stdio"):
            (self.build / name).parent.mkdir(parents=True, exist_ok=True)
            shutil.copy(A_PROGRAM, self.build / name)
        (self.build / "dist/lib/icudtl.dat").symlink_to("../Resources/icudtl.dat")
        write(self.work / "usr/share/doc/libboost1.83-dev/copyright", "Boost")
        write(self.work / "usr/share/licenses/nlohmann-json/LICENSE.MIT", "nlohmann")
        for patch in (mock.patch.object(make_archive, "read_version", return_value="1.2.3"),
                      mock.patch.object(rust_notices, "read_metadata",
                                        return_value=metadata(self.work / "cargo"))):
            patch.start()
            self.addCleanup(patch.stop)

    def make(self, recorder=None):
        return make_archive.make_archive(self.root, self.build, self.root / "sdk", recorder,
                                         self.work / "usr", self.work / "out")

    def test_has_all_that_a_user_needs(self):
        archive = self.make()
        self.assertEqual(archive.name, f"{NAME}.tar.zst")
        digest, name = Path(f"{archive}.sha256").read_text().split()
        self.assertEqual(name, archive.name)
        self.assertEqual(digest, hashlib.sha256(archive.read_bytes()).hexdigest())
        unpacked = self.work / "unpacked"
        unpacked.mkdir()
        subprocess.run(["tar", "-xf", archive, "-C", unpacked], check=True)
        files = {str(file.relative_to(unpacked / NAME)) for file in unpacked.rglob("*")
                 if not file.is_dir()}
        self.assertEqual(files, {
            "README.md", "CHANGELOG.md", "LICENSE", "docs/A.md", "include/t1000/a.h",
            "LICENSES/T1000.txt", "LICENSES/alloy/alloy.txt", "LICENSES/boost.txt",
            "LICENSES/nlohmann-json.txt", "LICENSES/rust-packages.txt",
            "Resources/icudtl.dat", "lib/icudtl.dat", "lib/lists/NOTICES.md", "lib/t1000",
            "lib/plugins/t1000-mcp.so", "lib/plugins/t1000-recorder.so",
            "packaging/guest.in", "packaging/t1000.service",
            "packaging/icons/hicolor/16x16/apps/t1000.png", "t1000-mcp-stdio"})
        self.assertEqual(os.readlink(unpacked / NAME / "lib/icudtl.dat"),
                         "../Resources/icudtl.dat")
        self.assertTrue(os.access(unpacked / NAME / "t1000-mcp-stdio", os.X_OK))

    def test_takes_the_recorder_of_another_system(self):
        other = shutil.which("false")
        self.make(recorder=other)
        made = self.work / "out" / NAME / "lib/plugins/t1000-recorder.so"
        self.assertEqual(subprocess.run([made]).returncode, 1)

    def test_does_not_make_half_an_archive(self):
        for missing, words in (("lib/lists/NOTICES.md", "no filter lists"),
                               ("lib/plugins/t1000-mcp.so", "no t1000-mcp.so")):
            with self.subTest(missing):
                shutil.rmtree(self.work / "out", ignore_errors=True)
                (self.build / "dist" / missing).unlink()
                with self.assertRaisesRegex(make_archive.ArchiveError, words):
                    self.make()
                self.assertEqual(list((self.work / "out").glob("*.zst")), [])
                self.setUp()

    def test_never_mixes_two_archives(self):
        self.make()
        with self.assertRaisesRegex(make_archive.ArchiveError, "exists already"):
            self.make()

    def test_says_which_license_is_missing(self):
        with self.assertRaisesRegex(make_archive.ArchiveError, "license of boost"):
            make_archive.find_license("boost", self.work / "nowhere")


class ReadVersionTest(unittest.TestCase):
    def test_asks_the_program(self):
        with tempfile.TemporaryDirectory() as directory:
            program = Path(directory) / "t1000"
            for said, version in (("t1000 0.1.0", "0.1.0"), ("something else 1", None)):
                with self.subTest(said):
                    program.write_text(f"#!/bin/sh\necho '{said}'\n")
                    program.chmod(0o755)
                    if version:
                        self.assertEqual(make_archive.read_version(program), version)
                    else:
                        with self.assertRaises(make_archive.ArchiveError):
                            make_archive.read_version(program)


if __name__ == "__main__":
    unittest.main()
