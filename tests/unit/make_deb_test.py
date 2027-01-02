# SPDX-FileCopyrightText: 2026 Alex Indigo
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Debian packaging contracts, using a tiny archive rather than Chromium."""
import hashlib
import gzip
import importlib.machinery
import importlib.util
import json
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
import debian_dependencies  # noqa: E402
loader = importlib.machinery.SourceFileLoader("make_deb", str(PACKAGING / "make-deb"))
deb = importlib.util.module_from_spec(importlib.util.spec_from_loader(loader.name, loader))
loader.exec_module(deb)


def write(path, text):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text)


class MakeDebTest(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.work = Path(temporary.name)
        self.archive = self.work / "t1000-1.2.3-linux-x64"
        for name in ("lib/t1000", "lib/libcef.so", "t1000-mcp-stdio", deb.RECORDER):
            path = self.archive / name
            path.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(shutil.which("true"), path)
        for name in ("README.md", "CHANGELOG.md", "LICENSE", "LICENSES/dependency.txt",
                     "docs/INSTALL.md", "include/t1000/plugin.h", "Resources/a.dat",
                     "packaging/t1000.service", "packaging/icons/hicolor/icon.png"):
            write(self.archive / name, name)
        (self.archive / "lib/a.dat").symlink_to("../Resources/a.dat")
        write(self.archive / "packaging/alloy-guest.apparmor.in",
              "@@PROFILE@@\n@@APP@@\n@@BOOTSTRAP@@\n@@ENGINE@@\n")
        self.recorder = self.work / "recorder.so"
        shutil.copy2(shutil.which("false"), self.recorder)

    def fake_dependencies(self, stage, app, work, browser_report=None):
        return "libc6 (>= 2.34), fonts-liberation", "libavcodec61", {"source": "test"}

    def make(self, output):
        with mock.patch.object(deb, "dependencies", side_effect=self.fake_dependencies):
            return deb.make_deb(self.archive, self.recorder, output, 1700000000)

    def test_payload_metadata_and_reproducible_bytes(self):
        first = self.make(self.work / "first")
        for path in self.archive.rglob("*"):
            os.utime(path, (1800000000, 1800000000), follow_symlinks=False)
        second = self.make(self.work / "second")
        self.assertEqual(first.read_bytes(), second.read_bytes())
        digest = hashlib.sha256(first.read_bytes()).hexdigest()
        self.assertEqual(Path(f"{first}.sha256").read_text(),
                         f"{digest}  t1000_1.2.3-1_amd64.deb\n")
        self.assertEqual(json.loads(Path(f"{first}.dependencies.json").read_text()),
                         {"source": "test"})
        unpacked = self.work / "unpacked"
        subprocess.run(["dpkg-deb", "-R", first, unpacked], check=True)
        self.assertEqual(os.readlink(unpacked / "usr/bin/t1000"),
                         "/usr/lib/t1000/lib/t1000")
        self.assertEqual(os.readlink(unpacked / "usr/lib/t1000/lib/a.dat"),
                         "../Resources/a.dat")
        self.assertEqual((unpacked / f"usr/lib/t1000/{deb.RECORDER}").read_bytes(),
                         self.recorder.read_bytes())
        self.assertTrue(os.access(unpacked / "usr/bin/t1000-mcp-stdio", os.X_OK))
        self.assertIn("Version: 1.2.3-1", (unpacked / "DEBIAN/control").read_text())
        self.assertIn("Recommends: libavcodec61", (unpacked / "DEBIAN/control").read_text())
        self.assertFalse((unpacked / "DEBIAN/conffiles").exists())
        self.assertEqual(os.readlink(unpacked / "etc/apparmor.d/t1000"),
                         "/usr/share/t1000/apparmor")
        self.assertIn("/usr/lib/t1000/lib/alloy_guest_engine",
                      (unpacked / "usr/share/t1000/apparmor").read_text())
        self.assertIn("copyright-format/1.0",
                      (unpacked / "usr/share/doc/t1000/copyright").read_text())
        changelog = (unpacked / "usr/share/doc/t1000/changelog.Debian.gz").read_bytes()
        self.assertEqual(changelog, deb.debian_changelog("1.2.3", 1700000000))
        self.assertIn(b"t1000 (1.2.3-1)", gzip.decompress(changelog))
        # dpkg-parsechangelog wants plain text, not gzip.
        plain = self.work / "changelog"
        plain.write_bytes(gzip.decompress(changelog))
        parsed = subprocess.run(["dpkg-parsechangelog", "-l", plain], check=True,
                                text=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        self.assertEqual(parsed.stderr, "")
        self.assertIn("Version: 1.2.3-1", parsed.stdout)
        self.assertIn("License: AGPL-3.0-or-later\n LICENSE",
                      deb.copyright_text(self.archive))
        for name in ("postinst", "prerm", "postrm"):
            self.assertTrue(os.access(unpacked / "DEBIAN" / name, os.X_OK))
        self.assertEqual(deb.elf_files(unpacked / "usr/lib/t1000"),
                         sorted(unpacked / f"usr/lib/t1000/{name}"
                                for name in (deb.RECORDER, "lib/libcef.so", "lib/t1000")))

    def test_version_missing_input_and_overwrite_refusal(self):
        self.assertEqual(deb.read_version(self.archive), "1.2.3")
        with self.assertRaisesRegex(deb.DebError, "named"):
            deb.read_version(self.work)
        with self.assertRaisesRegex(deb.DebError, "nonnegative"):
            deb.make_deb(self.archive, self.recorder, self.work / "out", -1)
        self.make(self.work / "out")
        with self.assertRaisesRegex(deb.DebError, "exists already"):
            self.make(self.work / "out")
        (self.archive / "lib/libcef.so").unlink()
        with self.assertRaisesRegex(deb.DebError, "no lib/libcef"):
            deb.read_version(self.archive)

    def test_profile_paths_and_unknown_placeholder(self):
        profile = deb.render_profile("@@PROFILE@@ @@APP@@ @@BOOTSTRAP@@ @@ENGINE@@")
        self.assertEqual(profile, "t1000 /usr/lib/t1000/lib/t1000 "
                         "/usr/lib/t1000/lib/alloy_guest_host "
                         "/usr/lib/t1000/lib/alloy_guest_engine")
        with self.assertRaisesRegex(deb.DebError, "unknown placeholder"):
            deb.render_profile("@@NEW@@")

    def test_recorder_dependencies_are_optional_and_runtime_has_provenance(self):
        stage = self.work / "stage"
        app = deb.copy_payload(self.archive, self.recorder, stage)
        work = self.work / "deps"
        work.mkdir()
        with mock.patch.object(deb, "shlibdeps", side_effect=[
                ("libc6 (>= 2.34), libstdc++6, libgbm1 (>= 21)", {"kind": "browser"}),
                ("libavcodec61 (>= 7), libc6 (>= 2.34)", {"kind": "recorder"})]) as run:
            required, optional, receipt = deb.dependencies(stage, app, work)
        self.assertNotIn("libavcodec", required)
        self.assertEqual(required.count("libgbm1"), 1)
        self.assertEqual(optional, "libavcodec61 (>= 7)")
        self.assertNotIn(app / deb.RECORDER, run.call_args_list[0].args[0])
        self.assertEqual(run.call_args_list[1].args[0], [app / deb.RECORDER])
        for package, source in deb.RUNTIME.items():
            self.assertIn(package, required)
            self.assertIn(":", source)
        self.assertEqual(receipt["browser"], {"kind": "browser"})
        self.assertEqual(deb.package_name("libc6 (>= 2.34)"), "libc6")

    def test_shlibdeps_preserves_evidence_and_fails_closed(self):
        completed = subprocess.CompletedProcess([], 0, "shlibs:Depends=libc6\n", "diagnostic")
        with mock.patch.object(deb.subprocess, "run", return_value=completed) as run:
            result, receipt = deb.shlibdeps(
                [Path("/program")], Path("/private/lib"), self.work, "Depends")
            self.assertEqual(result, "libc6")
            self.assertIn("-e/program", run.call_args.args[0])
            self.assertNotIn("--ignore-missing-info", run.call_args.args[0])
            self.assertTrue(run.call_args.kwargs["check"])
            self.assertEqual(receipt["stderr"], "diagnostic")
        with mock.patch.object(deb.subprocess, "run",
                               side_effect=subprocess.CalledProcessError(1, "dpkg-shlibdeps")):
            with self.assertRaises(subprocess.CalledProcessError):
                deb.shlibdeps([], Path("/private/lib"), self.work, "Depends")
        with mock.patch.object(deb.subprocess, "run", return_value=
                               subprocess.CompletedProcess([], 0, "", "")):
            with self.assertRaisesRegex(deb.DebError, "did not produce"):
                deb.shlibdeps([], Path("/private/lib"), self.work, "Depends")

    def test_browser_receipt_tracks_the_elf_bytes_and_dpkg_output(self):
        report = self.work / "browser.json"
        debian_dependencies.make_report(self.archive, report)
        stage = self.work / "receipt-stage"
        app = deb.copy_payload(self.archive, self.recorder, stage)
        files = debian_dependencies.browser_files(stage / "usr")
        required, evidence = debian_dependencies.read_report(report, files, stage / "usr")
        self.assertIn("libc6", required)
        self.assertEqual(evidence["command"][0], "dpkg-shlibdeps")
        work = self.work / "receipt-work"
        work.mkdir()
        with mock.patch.object(deb, "shlibdeps", return_value=
                               ("libavcodec61, libc6", {"kind": "recorder"})) as run:
            required, optional, _ = deb.dependencies(stage, app, work, report)
        self.assertEqual(run.call_count, 1)
        self.assertEqual(optional, "libavcodec61")
        changed = json.loads(report.read_text())
        changed["dependencies"] = "by-hand"
        report.write_text(json.dumps(changed))
        with self.assertRaisesRegex(deb.DebError, "invalid dpkg"):
            debian_dependencies.read_report(report, files, stage / "usr")
        debian_dependencies.make_report(self.archive, report)
        (app / "lib/t1000").write_bytes(b"\x7fELFchanged")
        with self.assertRaisesRegex(deb.DebError, "does not match"):
            debian_dependencies.read_report(report, files, stage / "usr")


class MaintainerScriptsTest(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.work = Path(temporary.name)
        self.bin = self.work / "bin"
        self.bin.mkdir()
        parser = self.bin / "apparmor_parser"
        parser.write_text('#!/bin/sh\nprintf "%s\\n" "$*" >> "$PARSER_LOG"\n'
                          'if test "$1" = --preprocess; then exit "$OLD_PARSER"; fi\n')
        parser.chmod(0o755)
        self.env = {**os.environ, "PATH": f"{self.bin}:{os.environ['PATH']}",
                    "PARSER_LOG": str(self.work / "parser.log"), "OLD_PARSER": "0"}
        write(self.work / "security/features/namespaces/mask", "userns_create\n")
        write(self.work / "security/profiles", "t1000-app (unconfined)\n")
        write(self.work / "etc/t1000", "profile")

    def run_script(self, name, *args):
        source = (PACKAGING / "debian" / name).read_text()
        for before, after in (("/sys/kernel/security/apparmor", str(self.work / "security")),
                              ("/etc/apparmor.d", str(self.work / "etc")),
                              ("/var/cache/apparmor", str(self.work / "cache"))):
            source = source.replace(before, after)
        return subprocess.run(["sh", "-c", source, name, *args], env=self.env,
                              check=True, text=True, stdout=subprocess.PIPE).stdout

    def test_install_update_old_kernel_and_old_parser(self):
        self.assertEqual(self.run_script("postinst", "configure"), "")
        self.assertEqual(self.run_script("postinst", "configure", "1.2.3-1").count(
            "systemctl --user restart t1000"), 1)
        log = self.work / "parser.log"
        self.assertEqual(log.read_text().count("-r "), 2)
        log.unlink()
        self.env["OLD_PARSER"] = "1"
        self.run_script("postinst", "configure")
        self.assertNotIn("-r ", log.read_text())
        log.unlink()
        (self.work / "security/features/namespaces/mask").unlink()
        self.run_script("postinst", "configure")
        self.assertFalse(log.exists())

    def test_remove_unloads_and_purge_cleans_only_our_cache(self):
        self.run_script("prerm", "upgrade")
        self.assertFalse((self.work / "parser.log").exists())
        self.run_script("prerm", "remove")
        self.assertIn("-R ", (self.work / "parser.log").read_text())
        write(self.work / "cache/abi/t1000", "cache")
        write(self.work / "cache/abi/other", "keep")
        self.run_script("postrm", "upgrade")
        self.assertTrue((self.work / "cache/abi/t1000").exists())
        self.run_script("postrm", "remove")
        self.assertFalse((self.work / "cache/abi/t1000").exists())
        self.assertTrue((self.work / "cache/abi/other").exists())
        write(self.work / "cache/abi/t1000", "cache")
        self.run_script("postrm", "purge")
        self.assertFalse((self.work / "cache/abi/t1000").exists())


if __name__ == "__main__":
    unittest.main()
