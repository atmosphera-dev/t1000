# SPDX-FileCopyrightText: 2026 Alex Indigo
# SPDX-License-Identifier: AGPL-3.0-or-later
import importlib.util
from pathlib import Path
import subprocess
import tempfile
import unittest
from unittest import mock

FILE = Path(__file__).resolve().parents[2] / "packaging/release_metadata.py"
spec = importlib.util.spec_from_file_location("release_metadata", FILE)
release = importlib.util.module_from_spec(spec)
spec.loader.exec_module(release)
CHANGELOG = "# Changelog\n\n## Unreleased\n\nNot released.\n\n## 1.2.3 - 2027-01-02\n\n- New.\n\n## 1.2.2\n\n- Old.\n"


class ReleaseMetadataTest(unittest.TestCase):
    def test_branch_pushes_are_artifacts_only(self):
        for ref in ("refs/heads/try/release-pipeline", "refs/heads/main"):
            self.assertFalse(release.validate("push", ref, "1.2.3", False, True))
            self.assertTrue(release.artifacts_only("push", ref))
        self.assertFalse(release.artifacts_only("push", "refs/tags/v1.2.3"))
        self.assertFalse(release.artifacts_only("pull_request", "refs/heads/feature"))

    def test_tag_and_publication_guards(self):
        self.assertTrue(release.validate("push", "refs/tags/v1.2.3", "1.2.3", True, False))
        for event, ref, main, exists in (
                ("push", "refs/tags/v1.2.4", True, False),
                ("push", "refs/pull/1/merge", True, False),
                ("push", "refs/tags/v1.2.3", False, False),
                ("push", "refs/tags/v1.2.3", True, True),
                ("pull_request", "refs/tags/v1.2.3", True, False)):
            with self.subTest(event=event, ref=ref, main=main, exists=exists):
                with self.assertRaises(release.ReleaseError):
                    release.validate(event, ref, "1.2.3", main, exists)
        for ref in ("refs/heads/feature", "refs/tags/v1.2.3"):
            self.assertFalse(release.validate("workflow_dispatch", ref, "1.2.3", False, True))
        with self.assertRaises(release.ReleaseError):
            release.validate("push", "refs/tags/vbad\npublish=true", "bad\npublish=true",
                             True, False)

    def test_notes_keep_release_structure_and_only_the_requested_version(self):
        text = release.notes(CHANGELOG, "1.2.3", "owner/project")
        self.assertTrue(text.startswith("- New.\n"))
        self.assertNotIn("Not released", text)
        self.assertNotIn("- Old.", text)
        self.assertIn("### Known limits\n\nAs for [1.2.2]", text)
        self.assertIn("/releases/tag/v1.2.2", text)
        self.assertIn("### Install or update", text)
        self.assertIn("/blob/v1.2.3/docs/INSTALL.md", text)
        self.assertIn("systemctl --user restart t1000", text)
        own_limits = CHANGELOG.replace("- New.", "- New.\n\n### Known limits\n\nA limit.")
        self.assertEqual(release.notes(own_limits, "1.2.3", "o/r").count("### Known limits"), 1)
        for source, version in ((CHANGELOG, "9.9.9"), ("## 1.2.3\n\n## 1.2.2\nold", "1.2.3")):
            with self.assertRaises(release.ReleaseError):
                release.section(source, version)

    def test_existing_release_query_fails_closed(self):
        for code, error, expected in ((0, "", True), (1, "gh: Not Found (HTTP 404)", False)):
            with mock.patch.object(release.subprocess, "run", return_value=
                                   subprocess.CompletedProcess([], code, "", error)):
                self.assertEqual(release.exists("o/r", "v1.2.3"), expected)
        with mock.patch.object(release.subprocess, "run", return_value=
                               subprocess.CompletedProcess([], 1, "", "HTTP 403")):
            with self.assertRaises(release.ReleaseError):
                release.exists("o/r", "v1.2.3")

    def test_artifact_metadata_never_checks_or_publishes_an_existing_release(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            (root / "rust").mkdir()
            (root / "rust/Cargo.toml").write_text('[workspace.package]\nversion="1.2.3"\n')
            (root / "CHANGELOG.md").write_text(CHANGELOG)
            for event in ("workflow_dispatch", "push"):
                with mock.patch.object(release.subprocess, "check_output",
                                       side_effect=["abcdef\n", "1700000000\n"]), \
                        mock.patch.object(release, "exists") as query:
                    release.metadata(root, event, "refs/heads/test", "o/r",
                                     root / f"output-{event}", root / "notes")
                query.assert_not_called()
                self.assertIn("publish=false\n", (root / f"output-{event}").read_text())
                self.assertIn("epoch=1700000000\n", (root / f"output-{event}").read_text())
                self.assertIn("### Install or update", (root / "notes").read_text())


if __name__ == "__main__":
    unittest.main()
