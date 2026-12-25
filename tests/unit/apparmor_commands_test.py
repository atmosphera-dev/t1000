# SPDX-FileCopyrightText: 2026 Alex Indigo
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Runs the commands of docs/DEVELOPMENT.md that make an AppArmor profile."""
import os
from pathlib import Path
import re
import subprocess
import tempfile
import unittest

GUIDE = Path(__file__).resolve().parents[2] / "docs/DEVELOPMENT.md"
TEMPLATE = "@@PROFILE@@\n@@APP@@\n@@BOOTSTRAP@@\n@@ENGINE@@\n"


def profile_commands():
    """The block of shell commands that fills in the template."""
    blocks = re.findall(r"^```sh\n(.*?)^```$", GUIDE.read_text(encoding="utf-8"),
                        re.MULTILINE | re.DOTALL)
    (commands,) = [block for block in blocks if "@@APP@@" in block]
    return commands


class ProfileCommandsTest(unittest.TestCase):
    def profile_of(self, name):
        """The build directory |name|/build, and the profile made in |name|."""
        with tempfile.TemporaryDirectory() as directory:
            work = Path(directory).resolve()
            # Nothing is installed.
            programs = work / "programs"
            programs.mkdir()
            (programs / "sudo").symlink_to("/bin/true")
            tree = work / name
            packaging = tree / "build/dist/packaging"
            packaging.mkdir(parents=True)
            (packaging / "alloy-guest.apparmor.in").write_text(TEMPLATE)
            subprocess.run(
                ["bash", "-ec", profile_commands()], cwd=tree, check=True,
                env={**os.environ, "PATH": f"{programs}:{os.environ['PATH']}"})
            return tree / "build", (tree / "build/t1000-dev-alloy-guest").read_text()

    def test_names_the_programs_of_this_build(self):
        for name in ("plain", "with space", "a&b", "a|b", "a\\b", "a\\&|b"):
            with self.subTest(name):
                build, profile = self.profile_of(name)
                lib = build / "dist/lib"
                self.assertEqual(profile.splitlines(), [
                    "t1000-dev", f"{lib}/{{t1000,t1000_session_tests}}",
                    f"{lib}/alloy_guest_host", f"{lib}/alloy_guest_engine"])


if __name__ == "__main__":
    unittest.main()
