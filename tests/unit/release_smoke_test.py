# SPDX-FileCopyrightText: 2026 Alex Indigo
# SPDX-License-Identifier: AGPL-3.0-or-later
import importlib.util
import json
from pathlib import Path
import subprocess
import tempfile
import unittest
from unittest import mock

FILE = Path(__file__).resolve().parents[2] / "packaging/release_smoke.py"
spec = importlib.util.spec_from_file_location("release_smoke", FILE)
smoke = importlib.util.module_from_spec(spec)
spec.loader.exec_module(smoke)
profile_spec = importlib.util.spec_from_file_location(
    "release_profiles", FILE.with_name("release_profiles.py"))
profiles = importlib.util.module_from_spec(profile_spec)
profile_spec.loader.exec_module(profiles)


class ReleaseProfilesTest(unittest.TestCase):
    def setUp(self):
        self.directory = tempfile.TemporaryDirectory()
        self.addCleanup(self.directory.cleanup)
        self.proc = Path(self.directory.name)
        self.process(100, 1, "t1000", "t1000-app (unconfined)\n")
        self.process(101, 100, "wrapper", "unconfined\n")
        self.process(102, 101, "alloy_guest_host", "t1000-bootstrap (unconfined)\n")
        self.process(103, 102, "alloy_guest_engine", "t1000-engine (unconfined)\n")

    def process(self, pid, ppid, name, label, base="/usr/lib/t1000/lib"):
        entry = self.proc / str(pid)
        (entry / "attr").mkdir(parents=True, exist_ok=True)
        (entry / "status").write_text(f"Name:\tmisleading-name\nPPid:\t{ppid}\n")
        (entry / "exe").symlink_to(f"{base}/{name}")
        (entry / "attr/current").write_text(label)

    def test_collects_service_descendants_through_intermediate_processes(self):
        self.process(200, 1, "alloy_guest_engine", "wrong\n")
        (self.proc / "999").mkdir()  # Unrelated process vanished before status was read.
        report = profiles.profile_report(100, self.proc)
        self.assertTrue(report["ok"], report)
        self.assertEqual(report["service_pid"], 100)
        self.assertEqual(report["processes"], [
            {"pid": 100, "ppid": 1, "exe": "/usr/lib/t1000/lib/t1000",
             "label": "t1000-app (unconfined)\n"},
            {"pid": 102, "ppid": 101, "exe": "/usr/lib/t1000/lib/alloy_guest_host",
             "label": "t1000-bootstrap (unconfined)\n"},
            {"pid": 103, "ppid": 102, "exe": "/usr/lib/t1000/lib/alloy_guest_engine",
             "label": "t1000-engine (unconfined)\n"}])

    def test_unrelated_process_and_similarly_named_paths_cannot_supply_a_role(self):
        for base in ("/somewhere/else", "/usr/lib/t1000/lib/subdir"):
            with self.subTest(base=base):
                (self.proc / "103/exe").unlink(missing_ok=True)
                (self.proc / "103/exe").symlink_to(f"{base}/alloy_guest_engine")
                if not (self.proc / "200").exists():
                    self.process(200, 1, "alloy_guest_engine", "t1000-engine (unconfined)\n")
                report = profiles.profile_report(100, self.proc)
                self.assertFalse(report["ok"], report)
                self.assertIn("missing role: t1000-engine", report["errors"])

    def test_every_matching_process_needs_its_exact_label(self):
        for label in ("unconfined\n", "wrong (unconfined)\n", "t1000-app\n",
                      "t1000-engine-other (unconfined)\n",
                      "t1000-engine//other (unconfined)\n"):
            with self.subTest(label=label):
                (self.proc / "104").mkdir(exist_ok=True)
                if not (self.proc / "104/exe").is_symlink():
                    self.process(104, 102, "alloy_guest_engine", label)
                (self.proc / "104/attr/current").write_text(label)
                report = profiles.profile_report(100, self.proc)
                self.assertFalse(report["ok"], report)
                self.assertEqual(report["processes"][-1]["label"], label)
                self.assertTrue(any("104" in error for error in report["errors"]))

    def test_expected_labels_allow_a_mode_or_no_mode(self):
        for mode in ("", " (enforce)", " (unconfined)"):
            with self.subTest(mode=mode):
                (self.proc / "103/attr/current").write_text(f"t1000-engine{mode}\n")
                self.assertTrue(profiles.profile_report(100, self.proc)["ok"])

    def test_missing_service_and_unreadable_or_vanished_descendants_fail(self):
        with self.assertRaises(ValueError):
            profiles.profile_report(300, self.proc)
        with mock.patch.object(Path, "read_text", side_effect=PermissionError("denied")):
            with self.assertRaises(PermissionError):
                profiles.profile_report(100, self.proc)
        (self.proc / "103/attr/current").unlink()
        with self.assertRaises(FileNotFoundError):
            profiles.profile_report(100, self.proc)

    def test_invalid_or_changed_ancestry_cannot_provide_proof(self):
        (self.proc / "103/status").write_text("Name:\tengine\n")
        with self.assertRaises(ValueError):
            profiles.profile_report(100, self.proc)
        (self.proc / "103/status").write_text("PPid:\t102\n")
        original = profiles.read_parent

        def reparented(entry):
            if entry.name == "103" and (entry / "changed").exists():
                return 1
            if entry.name == "103":
                (entry / "changed").touch()
            return original(entry)

        with mock.patch.object(profiles, "read_parent", side_effect=reparented):
            with self.assertRaisesRegex(ValueError, "ancestry changed"):
                profiles.profile_report(100, self.proc)

    def test_main_writes_raw_evidence_and_returns_failure_for_bad_labels(self):
        (self.proc / "103/attr/current").write_text("unconfined\n")
        output = self.proc / "profiles.json"
        with mock.patch.object(profiles, "profile_report",
                               return_value=profiles.profile_report(100, self.proc)):
            with mock.patch("sys.argv", ["release_profiles.py", "--service-pid", "100",
                                         "--output", str(output)]):
                self.assertEqual(profiles.main(), 1)
        report = json.loads(output.read_text())
        self.assertFalse(report["ok"])
        self.assertEqual(report["processes"][-1]["label"], "unconfined\n")

    def test_main_records_read_failures_without_claiming_proof(self):
        output = self.proc / "profiles.json"
        with mock.patch.object(profiles, "profile_report", side_effect=PermissionError("denied")):
            with mock.patch("sys.argv", ["release_profiles.py", "--service-pid", "100",
                                         "--output", str(output)]):
                self.assertEqual(profiles.main(), 1)
        report = json.loads(output.read_text())
        self.assertFalse(report["ok"])
        self.assertEqual(report["processes"], [])
        self.assertIn("denied", report["errors"][0])


class ReleaseSmokeTest(unittest.TestCase):
    def test_cli_forwards_profile_option_and_rejects_negative_combination(self):
        with mock.patch.object(smoke, "smoke") as trial:
            with mock.patch("sys.argv", ["release_smoke.py", "--output", "/proof",
                                         "--package-profiles"]):
                smoke.main()
            trial.assert_called_once_with(
                "t1000", "t1000-mcp-stdio", Path("/proof"), "any", False, True)
            with mock.patch("sys.argv", ["release_smoke.py", "--output", "/proof",
                                         "--package-profiles", "--expect-check-failure"]):
                with self.assertRaises(SystemExit) as ended:
                    smoke.main()
            self.assertEqual(ended.exception.code, 2)

    def test_smoke_forwards_profiles_only_after_a_successful_check(self):
        report = {"ok": True, "failure": None, "protection": {"filesystem": "data-writes-denied"},
                  "navigation": {"title": "Release package trial"}, "recording": {"on": False}}
        with tempfile.TemporaryDirectory() as directory, mock.patch.dict(smoke.os.environ):
            with mock.patch.object(smoke.os, "getuid", return_value=1000), \
                    mock.patch.object(smoke.http.server, "ThreadingHTTPServer") as pages, \
                    mock.patch.object(smoke.threading, "Thread"), \
                    mock.patch.object(smoke, "run", return_value=
                                      subprocess.CompletedProcess([], 0, json.dumps(report))), \
                    mock.patch.object(smoke, "mcp_trial") as trial:
                pages.return_value.server_port = 1234
                output = Path(directory)
                smoke.smoke("browser", "stdio", output, "any", False, True)
                trial.assert_called_once_with(
                    "browser", "stdio", output, "http://localhost:1234/", False, True)
                self.assertEqual(json.loads((output / "check.json").read_text()), report)
                pages.return_value.shutdown.assert_called_once()

    def test_package_observer_is_separate_read_only_helper_and_failure_is_fatal(self):
        with mock.patch.dict(smoke.os.environ, {"TMPDIR": "/disk/tmp"}):
            with mock.patch.object(smoke, "run", return_value=subprocess.CompletedProcess([], 0)):
                smoke.observe_package_profiles(123, Path("/proof"))
                smoke.run.assert_called_once_with([
                    "sudo", "env", "TMPDIR=/disk/tmp", "python3", "-B",
                    str(FILE.with_name("release_profiles.py")), "--service-pid", "123",
                    "--output", "/proof/profiles.json"])
            with mock.patch.object(smoke, "run", return_value=subprocess.CompletedProcess([], 1)):
                with self.assertRaises(AssertionError):
                    smoke.observe_package_profiles(123, Path("/proof"))

    def test_optional_profile_observation_runs_after_tab_open_before_session_close(self):
        for enabled in (False, True):
            with self.subTest(enabled=enabled):
                events = []

                def call(which, **arguments):
                    events.append(which)
                    return {"session_open": '{"session":"s-1"}',
                            "tab_open": 'Release package trial t-' + 'a' * 32 +
                                        ' button "Order" [ref=button1]',
                            "page_act": "Ordered", "session_close": ""}[which]

                with mock.patch.object(smoke, "Service") as service:
                    with mock.patch.object(smoke, "Agent") as agent:
                        with mock.patch.object(smoke, "observe_package_profiles",
                                               side_effect=lambda *args: events.append("profiles")) as observe:
                            agent.return_value.call.side_effect = call
                            agent.return_value.ask.return_value = {
                                "tools": [{"name": name} for name in smoke.required_tools(False)]}
                            smoke.mcp_trial("browser", "stdio", Path("/proof"), "url", False,
                                            package_profiles=enabled)
                            if enabled:
                                observe.assert_called_once_with(
                                    service.return_value.process.pid, Path("/proof"))
                            else:
                                observe.assert_not_called()
                            agent.return_value.close.assert_called_once()
                            service.return_value.close.assert_called_once()
                self.assertEqual(events, ["session_open", "tab_open"] +
                                 (["profiles"] if enabled else []) + ["page_act", "session_close"])

    def test_inventory_requires_the_tools_that_the_trial_uses(self):
        self.assertEqual(smoke.required_tools(False),
                         {"session_open", "session_close", "tab_open", "page_act"})
        self.assertEqual(smoke.required_tools(True), smoke.required_tools(False) |
                         {"recording_start", "recording_stop"})

    def test_notifications_cannot_extend_the_response_deadline(self):
        with mock.patch.object(smoke.time, "monotonic", return_value=10):
            self.assertEqual(smoke.remaining(15), 5)
            with self.assertRaises(TimeoutError):
                smoke.remaining(10)

    def test_check_requires_the_consumer_outcomes(self):
        report = {"ok": True, "failure": None, "protection": {"filesystem": "data-writes-denied"},
                  "navigation": {"title": "Release package trial"}, "recording": {"on": True}}
        smoke.validate_check(0, report, "on")
        for changed in (
                {**report, "ok": False}, {**report, "recording": {"on": False}},
                {**report, "protection": {"filesystem": "unprotected"}},
                {**report, "navigation": {"title": "Wrong"}}):
            with self.assertRaises(AssertionError):
                smoke.validate_check(0, changed, "on")
        smoke.validate_check(1, {"ok": False, "failure": {"reason": "guest-crashed"}},
                             "any", negative=True)
        with self.assertRaises(AssertionError):
            smoke.validate_check(0, report, "any", negative=True)

    def test_named_tool_arguments_do_not_collide_with_the_tool_name(self):
        agent = smoke.Agent.__new__(smoke.Agent)
        agent.ask = mock.Mock(return_value={"content": [{"type": "text", "text": "answer"}]})
        self.assertEqual(agent.call("session_open", name="Release"), "answer")
        agent.ask.assert_called_once_with("tools/call", name="session_open",
                                          arguments={"name": "Release"})

    def test_a_video_must_decode_real_frames(self):
        for frames, valid in (("3", True), ("0", False)):
            probe = subprocess.CompletedProcess([], 0, json.dumps(
                {"streams": [{"codec_name": "vp9", "nb_read_frames": frames}]}), "")
            with mock.patch.object(smoke, "run", side_effect=[
                    probe, subprocess.CompletedProcess([], 0, "", "")]):
                if valid:
                    smoke.playable(Path("film.webm"))
                else:
                    with self.assertRaises(AssertionError):
                        smoke.playable(Path("film.webm"))


if __name__ == "__main__":
    unittest.main()
