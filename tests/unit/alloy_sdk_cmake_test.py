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
RUNTIME_FILES = ("lib/libcef.so", "Resources/icudtl.dat", "Resources/locales/en.pak",
                 "packaging/alloy-guest.apparmor.in")
PROJECT = """cmake_minimum_required(VERSION 3.25)
project(test NONE)
include(cmake/AlloySdk.cmake)
t1000_add_alloy_sdk()
message(STATUS "using ${T1000_ALLOY_SDK}")
add_custom_target(program)
t1000_use_runtime_layout(program)
"""
# With a real program, whose place it writes down for each configuration.
PROGRAM_PROJECT = PROJECT.replace("NONE", "C").replace(
    "add_custom_target(program)", "add_executable(program main.c)") + """
file(GENERATE OUTPUT place-$<CONFIG>.txt CONTENT "$<TARGET_FILE:program>")
"""


# The same for every stand-in SDK, as in archives made with fixed file dates.
FILE_TIME = 1_700_000_000


def write_sdk(directory, version="1.2.3", api_hash="abc", archive=None, text="A"):
    """Make an SDK whose runtime files hold |text|."""
    for name in ("lib", "Resources", "packaging"):
        (directory / name).mkdir(parents=True)
    (directory / "CMakeLists.txt").touch()
    (directory / "VERSION.json").write_text(json.dumps(
        {"alloy": version, "linux_x64_experimental_api_hash": api_hash}))
    (directory / "Resources/locales").mkdir()
    for name in RUNTIME_FILES:
        (directory / name).write_text(text)
        os.utime(directory / name, (FILE_TIME, FILE_TIME))
    (directory / "lib/libcef.so").chmod(0o755)
    (directory / "lib/icudtl.dat").symlink_to("../Resources/icudtl.dat")
    (directory / "lib/locales").symlink_to("../Resources/locales")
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
        (self.project / "cmake").symlink_to(SOURCE / "cmake")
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


    def build(self):
        self.assertEqual(self.cmake("--build", self.work / "build")[0], 0)

    def test_a_build_stages_a_changed_profile_template(self):
        write_sdk(self.default, archive=PIN["sha256"])
        self.assertEqual(self.configure()[0], 0)
        self.build()
        name = "packaging/alloy-guest.apparmor.in"
        staged = self.work / "build/dist" / name
        self.assertEqual(staged.read_text(), "A")
        template = self.default / name
        template.write_text("B")
        # The build may have ended in the same tick of the kernel's file clock.
        # An equal date would not count as a change.
        later = template.stat().st_mtime + 1
        os.utime(template, (later, later))
        self.build()
        self.assertEqual(staged.read_text(), "B")

    def staged_files(self):
        dist = self.work / "build/dist"
        return {str(path.relative_to(dist)): path.read_text()
                for path in dist.rglob("*") if path.is_file()}

    def test_a_build_stages_whatever_changed_in_an_own_sdk(self):
        write_sdk(self.other)
        self.assertEqual(self.configure(f"-DALLOY_SDK_DIR={self.other}")[0], 0)
        self.build()
        staged = self.staged_files()

        pack = self.other / "Resources/locales/en.pak"
        pack.write_text("B")
        later = pack.stat().st_mtime + 1  # As above.
        os.utime(pack, (later, later))
        self.build()
        staged["Resources/locales/en.pak"] = "B"
        self.assertEqual(self.staged_files(), staged)

        # One with an old date, as archives have it.
        added = self.other / "Resources/locales/de.pak"
        added.write_text("A")
        os.utime(added, (FILE_TIME, FILE_TIME))
        self.build()
        staged["Resources/locales/de.pak"] = "A"
        self.assertEqual(self.staged_files(), staged)

        added.unlink()
        self.build()
        del staged["Resources/locales/de.pak"]
        self.assertEqual(self.staged_files(), staged)

    def test_a_build_without_a_change_stages_nothing(self):
        write_sdk(self.other)
        self.assertEqual(self.configure(f"-DALLOY_SDK_DIR={self.other}")[0], 0)
        self.build()
        staged = self.work / "build/dist/lib/libcef.so"
        staged.write_text("not copied again")
        self.build()
        self.assertEqual(staged.read_text(), "not copied again")

    def test_a_program_is_beside_the_runtime_in_every_configuration(self):
        write_sdk(self.default, archive=PIN["sha256"])
        (self.project / "CMakeLists.txt").write_text(PROGRAM_PROJECT)
        (self.project / "main.c").write_text("int main(void) { return 0; }\n")
        build = self.work / "build"
        code, _ = self.cmake("-S", self.project, "-B", build,
                             "-G", "Ninja Multi-Config")
        self.assertEqual(code, 0)
        for configuration in ("Debug", "Release"):
            place = (build / f"place-{configuration}.txt").read_text()
            self.assertEqual(place, str(build / "dist/lib/program"))


class StageAlloyRuntimeTest(CMakeTest):
    def setUp(self):
        super().setUp()
        self.sdk = write_sdk(self.work / "sdk")
        self.dist = self.work / "dist"

    def stage(self, sdk=None):
        return self.cmake(f"-DSDK={sdk or self.sdk}", f"-DDIST={self.dist}",
                          "-P", SOURCE / "cmake/StageAlloyRuntime.cmake")

    def assert_staged(self, text):
        for name in RUNTIME_FILES:
            self.assertEqual((self.dist / name).read_text(), text, name)
        self.assertEqual((self.dist / "lib/libcef.so").stat().st_mode & 0o777, 0o755)
        for name in ("icudtl.dat", "locales"):
            self.assertEqual(os.readlink(self.dist / "lib" / name), f"../Resources/{name}")

    def test_copies_the_runtime_and_the_profile_template(self):
        self.assertEqual(self.stage()[0], 0)
        self.assert_staged("A")

    def test_another_sdk_replaces_files_of_the_same_size_and_date(self):
        self.assertEqual(self.stage()[0], 0)
        program = self.dist / "lib/t1000"
        program.write_text("ours")
        other = write_sdk(self.work / "other", text="B")
        (self.dist / "Resources/gone.pak").touch()
        self.assertEqual(self.stage(other)[0], 0)
        self.assert_staged("B")
        self.assertFalse((self.dist / "Resources/gone.pak").exists())
        self.assertEqual(program.read_text(), "ours")
        self.assertEqual((self.sdk / "lib/libcef.so").read_text(), "A")

    def test_needs_both_directories(self):
        script = SOURCE / "cmake/StageAlloyRuntime.cmake"
        code, output = self.cmake(f"-DSDK={self.sdk}", "-P", script)
        self.assertNotEqual(code, 0)
        self.assertIn("Pass -DSDK", output)

    def test_needs_the_profile_template(self):
        (self.sdk / "packaging/alloy-guest.apparmor.in").unlink()
        code, output = self.stage()
        self.assertNotEqual(code, 0)
        self.assertIn("alloy-guest.apparmor.in", output)


if __name__ == "__main__":
    unittest.main()
