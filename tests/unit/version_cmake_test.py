# SPDX-FileCopyrightText: 2026 Alex Indigo
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Tests how cmake/Version.cmake finds the version. $CMAKE names the CMake program."""
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

SOURCE = Path(__file__).resolve().parents[2]
SCRIPT = """include("${SOURCE}/cmake/Version.cmake")
t1000_read_version("${MANIFEST}" found)
message("found=${found}")
"""


def read_version(manifest):
    with tempfile.TemporaryDirectory() as directory:
        script, file = Path(directory) / "test.cmake", Path(directory) / "Cargo.toml"
        script.write_text(SCRIPT)
        file.write_text(manifest)
        run = subprocess.run([os.environ["CMAKE"], f"-DSOURCE={SOURCE}",
                              f"-DMANIFEST={file}", "-P", script], text=True,
                             stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    print(run.stdout, flush=True)
    return run.returncode, " ".join(run.stdout.split())  # CMake breaks lines.


class ReadVersionTest(unittest.TestCase):
    def test_reads_the_version_of_the_workspace(self):
        self.assertEqual(
            read_version('[workspace]\nresolver = "3"\n[workspace.package]\nversion = "1.20.3"\n'),
            (0, "found=1.20.3"))

    def test_refuses_to_guess(self):
        for manifest in ("", 'version = "1.2"\n', 'version = "1.2.3"\nversion = "1.2.4"\n'):
            with self.subTest(manifest):
                code, said = read_version(manifest)
                self.assertNotEqual(code, 0)
                self.assertIn("must have one line like", said)


if __name__ == "__main__":
    unittest.main()
