# SPDX-FileCopyrightText: 2026 Alex Indigo
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Release workflow security/scheduling contracts; GitHub validates the YAML too."""
from pathlib import Path
import re
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]


def jobs(text):
    body = text.split("\njobs:\n", 1)[1]
    headings = list(re.finditer(r"^  ([a-z-]+):\n", body, re.MULTILINE))
    return {heading[1]: body[heading.end():headings[index + 1].start()
                             if index + 1 < len(headings) else len(body)]
            for index, heading in enumerate(headings)}


class ReleaseWorkflowTest(unittest.TestCase):
    def setUp(self):
        self.text = (ROOT / ".github/workflows/release.yml").read_text()
        self.jobs = jobs(self.text)

    def test_only_the_final_job_has_write_permission_and_runs_no_build_code(self):
        self.assertEqual(set(self.jobs), {"metadata", "packages", "publish"})
        self.assertIn("permissions:\n  contents: read\n", self.text)
        self.assertEqual(self.text.count("contents: write"), 1)
        publish = self.jobs["publish"]
        self.assertIn("contents: write", publish)
        self.assertNotIn("actions/checkout@", publish)
        self.assertNotIn("python3", publish)
        self.assertNotIn("packaging/", publish)
        self.assertIn("gh release create", publish)
        self.assertIn("--verify-tag", publish)
        self.assertNotIn("secrets.", self.text)

    def test_manual_runs_and_failed_trials_cannot_reach_publication(self):
        publish = self.jobs["publish"]
        self.assertIn("needs: [metadata, packages]", publish)
        self.assertIn("github.event_name == 'push'", publish)
        self.assertIn("startsWith(github.ref, 'refs/tags/v')", publish)
        self.assertIn("needs.metadata.outputs.publish == 'true'", publish)
        self.assertNotIn("always()", publish)
        self.assertNotRegex(self.text, r"(?m)^  pull_request(?:_target)?:")
        self.assertIn("workflow_dispatch:", self.text)
        self.assertIn("tags: ['v*']", self.text)

    def test_ubuntu_proves_live_package_profiles_without_ci_removal(self):
        script = r'''
source "$1"
work=/unused
source=/source
TMPDIR=/disk/tmp
VERSION=0.1.3
id() { echo 1000; }
sysctl() { echo 1; }
sudo() { printf 'sudo %s\n' "$*"; }
timeout() { printf 'timeout %s\n' "$*"; }
trial_ubuntu
'''
        result = subprocess.run(
            ["bash", "-euc", script, "bash", str(ROOT / "packaging/release-trial")],
            capture_output=True, text=True)
        self.assertEqual(result.returncode, 0, result.stderr)
        events = result.stdout.splitlines()
        trials = [line for line in events if line.startswith("timeout ")]
        self.assertEqual(len(trials), 1, trials)
        self.assertIn("--package-profiles", trials[0])
        self.assertIn("--output /unused/ubuntu-with-profile", trials[0])
        install = next(i for i, line in enumerate(events) if "apt-get install" in line)
        purge = next(i for i, line in enumerate(events) if "apt-get purge" in line)
        self.assertLess(install, events.index(trials[0]))
        self.assertLess(events.index(trials[0]), purge)
        self.assertNotIn("apparmor_parser", result.stdout)
        self.assertNotIn("--expect-check-failure", result.stdout)
        self.assertIn("sudo sysctl -w kernel.apparmor_restrict_unprivileged_userns=1", result.stdout)
        self.assertIn("assert_removed", events[-1])
        self.assertIn("- name: Try Ubuntu and verify live package profiles", self.jobs["packages"])
        evidence = self.jobs["packages"].split(
            "- name: Preserve trial and dependency evidence\n", 1)[1]
        self.assertTrue(evidence.startswith("        if: always()\n"))
        archived = evidence.split("- uses:", 1)[0]
        self.assertIn("ubuntu-with-profile", archived)
        for canceled in ("ubuntu-without-profile", "ubuntu-reloaded", "ubuntu-policy-"):
            self.assertNotIn(canceled, archived)

    def test_every_action_is_pinned(self):
        uses = re.findall(r"uses: (\S+)", self.text)
        self.assertTrue(uses)
        for action in uses:
            self.assertRegex(action, r"^[A-Za-z0-9_/-]+@[0-9a-f]{40}$")
        self.assertIn("persist-credentials: false", self.jobs["packages"])

    def test_release_browser_keeps_recorder_discovery_and_distribution_plugins(self):
        packages = self.jobs["packages"]
        self.assertNotRegex(
            packages, r"(?i)-DT1000_RECORDER(?::BOOL)?=(?:OFF|FALSE|NO|0)(?:\s|$)")
        ubuntu_tools = packages.split(
            "- name: Install Ubuntu build tools and runtime libraries\n", 1)[1].split(
                "\n      - name:", 1)[0]
        for package in ("libavcodec-dev", "libavformat-dev", "libavutil-dev",
                        "libswresample-dev", "libswscale-dev"):
            with self.subTest(package=package):
                self.assertIn(package, ubuntu_tools)
        self.assertIn(
            'packaging/make-archive --recorder "$RELEASE_WORK/recorder-arch/t1000-recorder.so"',
            packages)
        self.assertIn("debian:13 bash /src/packaging/package-deb-container", packages)
        deb_recipe = (ROOT / "packaging/package-deb-container").read_text()
        self.assertIn("python3 -B /src/packaging/make-deb", deb_recipe)
        self.assertIn("--recorder /work/recorder-debian/t1000-recorder.so", deb_recipe)

    def test_container_recipes_parse_and_keep_scratch_on_disk(self):
        for name in ("build-recorder", "package-deb-container", "release-trial"):
            path = ROOT / "packaging" / name
            subprocess.run(["bash", "-n", path], check=True)
            self.assertIn("TMPDIR=", path.read_text())
            self.assertNotRegex(path.read_text(), r"""(?:^|[\s"'=])/tmp(?:/|[\s"'])""")

    def test_removal_checks_files_and_loaded_profiles(self):
        with tempfile.TemporaryDirectory() as directory:
            work = Path(directory)
            for name in ("usr", "etc"):
                (work / name).mkdir()
            script = (ROOT / "packaging/release-trial").read_text()
            script = script.replace("(/usr /etc)", f"({work}/usr {work}/etc)")
            script = script.replace("/var/cache/apparmor", f"{work}/cache")
            script = script.replace("/sys/kernel/security/apparmor/profiles", f"{work}/profiles")
            recipe = work / "trial"
            recipe.write_text(script)

            def check():
                return subprocess.run(["bash", "-c", 'source "$1"; assert_removed', "bash",
                                       str(recipe)], capture_output=True).returncode

            self.assertEqual(check(), 0)
            (work / "usr/t1000").touch()
            self.assertNotEqual(check(), 0)
            (work / "usr/t1000").unlink()
            (work / "profiles").write_text("t1000-engine (unconfined)\n")
            self.assertNotEqual(check(), 0)
            (work / "profiles").write_text("other (enforce)\n")
            self.assertEqual(check(), 0)


if __name__ == "__main__":
    unittest.main()
