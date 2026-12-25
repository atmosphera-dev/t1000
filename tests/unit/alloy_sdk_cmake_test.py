# SPDX-FileCopyrightText: 2026 Alex Indigo
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Tests cmake/AlloySdk.cmake and StageAlloyRuntime.cmake with a stand-in SDK.

$CMAKE and $GENERATOR name the CMake program and generator to use.
"""
import json
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

SOURCE = Path(__file__).resolve().parents[2]
PIN = {"version": "1.2.3", "api_hash": "abc", "sha256": "a" * 64}
PROJECT = f"""cmake_minimum_required(VERSION 3.25)
project(test NONE)
include("{SOURCE}/cmake/AlloySdk.cmake")
t1000_add_alloy_sdk()
message(STATUS "using ${{T1000_ALLOY_SDK}}")
"""


def write_sdk(directory, version="1.2.3", api_hash="abc", archive=None):
    for name in ("lib", "Resources", "packaging"):
        (directory / name).mkdir(parents=True)
    (directory / "CMakeLists.txt").touch()
    (directory / "VERSION.json").write_text(json.dumps(
        {"alloy": version, "linux_x64_experimental_api_hash": api_hash}))
    (directory / "lib/libcef.so").write_text("library")
    (directory / "packaging/alloy-guest.apparmor.in").write_text("profile")
    if archive:
        (directory / "ARCHIVE.sha256").write_text(archive + "\n")
    return directory


class CMakeTest(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.work = Path(directory.name).resolve()

    def cmake(self, *arguments):
        """Run CMake; return its exit code and its output on one line."""
        run = subprocess.run([os.environ["CMAKE"], *arguments], text=True,
                             stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        print(run.stdout, flush=True)
        return run.returncode, " ".join(run.stdout.split())


class AlloySdkTest(CMakeTest):
    def setUp(self):
        super().setUp()
        self.project = self.work / "project"
        self.project.mkdir()
        (self.project / "CMakeLists.txt").write_text(PROJECT)
        (self.project / "alloy-sdk.json").write_text(json.dumps(PIN))
        self.default = self.project / "sdk/alloy-1.2.3-linux-x64"
        self.other = self.work / "other"

    def configure(self, *options):
        return self.cmake("-S", self.project, "-B", self.work / "build",
                          "-G", os.environ["GENERATOR"], *options)

    def assert_uses(self, sdk, *options):
        code, output = self.configure(*options)
        self.assertEqual(code, 0)
        self.assertIn(f"using {sdk}", output)

    def assert_refuses(self, message, *options):
        code, output = self.configure(*options)
        self.assertNotEqual(code, 0)
        self.assertIn(message, output)
        self.assertIn("scripts/fetch-alloy-sdk", output)

    def test_uses_the_pinned_sdk(self):
        write_sdk(self.default, archive=PIN["sha256"])
        self.assert_uses(self.default)

    def test_needs_an_sdk(self):
        self.assert_refuses("No Alloy SDK in")

    def test_refuses_another_version(self):
        write_sdk(self.default, version="1.2.4", archive=PIN["sha256"])
        self.assert_refuses("version 1.2.4")

    def test_refuses_another_api_hash(self):
        write_sdk(self.default, api_hash="abd", archive=PIN["sha256"])
        self.assert_refuses("API hash abd")

    def test_refuses_another_archive_of_the_same_version(self):
        write_sdk(self.default, archive="b" * 64)
        self.assert_refuses("archive sha256 " + "b" * 64)

    def test_default_sdk_must_name_its_archive(self):
        write_sdk(self.default)
        self.assert_refuses("ARCHIVE.sha256")

    def test_own_sdk_need_not_name_its_archive(self):
        write_sdk(self.other)
        self.assert_uses(self.other, f"-DALLOY_SDK_DIR={self.other}")

    def test_own_sdk_must_not_name_another_archive(self):
        write_sdk(self.other, archive="b" * 64)
        self.assert_refuses("archive sha256 " + "b" * 64,
                            f"-DALLOY_SDK_DIR={self.other}")


class StageAlloyRuntimeTest(CMakeTest):
    def setUp(self):
        super().setUp()
        self.sdk = write_sdk(self.work / "sdk")
        self.dist = self.work / "dist"

    def stage(self):
        return self.cmake(f"-DSDK={self.sdk}", f"-DDIST={self.dist}",
                          "-P", SOURCE / "cmake/StageAlloyRuntime.cmake")

    def test_copies_the_runtime_and_the_profile_template(self):
        self.assertEqual(self.stage()[0], 0)
        self.assertEqual((self.dist / "lib/libcef.so").read_text(), "library")
        self.assertTrue((self.dist / "Resources").is_dir())
        self.assertEqual(
            (self.dist / "packaging/alloy-guest.apparmor.in").read_text(), "profile")

    def test_needs_the_profile_template(self):
        (self.sdk / "packaging/alloy-guest.apparmor.in").unlink()
        code, output = self.stage()
        self.assertNotEqual(code, 0)
        self.assertIn("alloy-guest.apparmor.in", output)


if __name__ == "__main__":
    unittest.main()
