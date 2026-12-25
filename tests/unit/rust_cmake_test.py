# SPDX-FileCopyrightText: 2026 Alex Indigo
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Tests where cmake/Rust.cmake looks for Cargo. $CMAKE names the CMake program."""
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

SOURCE = Path(__file__).resolve().parents[2]
SCRIPT = """include("${SOURCE}/cmake/Rust.cmake")
t1000_get_cargo_directories(found)
message("found=${found}")
"""


def cargo_directories(**variables):
    environment = {name: value for name, value in os.environ.items()
                   if name not in ("CARGO_HOME", "HOME")}
    with tempfile.TemporaryDirectory() as directory:
        script = Path(directory) / "test.cmake"
        script.write_text(SCRIPT)
        run = subprocess.run(
            [os.environ["CMAKE"], f"-DSOURCE={SOURCE}", "-P", script],
            env={**environment, **variables}, text=True,
            stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    print(run.stdout, flush=True)
    return run.stdout.strip()


class CargoDirectoriesTest(unittest.TestCase):
    def test_cargo_home_comes_first(self):
        self.assertEqual(cargo_directories(CARGO_HOME="/cargo", HOME="/home/a"),
                         "found=/cargo/bin;/home/a/.cargo/bin")

    def test_never_looks_in_bin_for_a_missing_variable(self):
        """/bin may hold the distribution's Cargo, which is often too old."""
        self.assertEqual(cargo_directories(HOME="/home/a"),
                         "found=/home/a/.cargo/bin")
        self.assertEqual(cargo_directories(CARGO_HOME="", HOME="/home/a"),
                         "found=/home/a/.cargo/bin")
        self.assertEqual(cargo_directories(), "found=")


if __name__ == "__main__":
    unittest.main()
