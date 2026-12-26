# SPDX-FileCopyrightText: 2026 Alex Indigo
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Tests what docs/examples/t1000_client.py does without a T1000."""
import os
from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "docs/examples"))
from t1000_client import runtime_directory  # noqa: E402


class RuntimeDirectoryTest(unittest.TestCase):
    def test_is_where_t1000_puts_its_socket(self):
        """As RuntimeDirectory() in src/api/access.cc."""
        usual = f"/run/user/{os.getuid()}"
        self.assertEqual(runtime_directory({"XDG_RUNTIME_DIR": "/a/b"}), "/a/b")
        self.assertEqual(runtime_directory({}), usual)
        for useless in ("", "a/b", "."):
            self.assertEqual(runtime_directory({"XDG_RUNTIME_DIR": useless}), usual)


if __name__ == "__main__":
    unittest.main()
