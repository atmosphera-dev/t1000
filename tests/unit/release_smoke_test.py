# SPDX-FileCopyrightText: 2026 Alex Indigo
# SPDX-License-Identifier: AGPL-3.0-or-later
import importlib.util
import json
from pathlib import Path
import subprocess
import unittest
from unittest import mock

FILE = Path(__file__).resolve().parents[2] / "packaging/release_smoke.py"
spec = importlib.util.spec_from_file_location("release_smoke", FILE)
smoke = importlib.util.module_from_spec(spec)
spec.loader.exec_module(smoke)


class ReleaseSmokeTest(unittest.TestCase):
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
