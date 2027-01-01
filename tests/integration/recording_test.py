# SPDX-FileCopyrightText: 2026 Alex Indigo
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Records what pages say, with real guests. For the variables see serve_test.py."""
import re
import time
import unittest

from api_test import ApiTestCase, T1000Error
from check_test import without_ffmpeg
from serve_test import PLUGINS, READY, WITH_RECORDER

# "Flood" says more than the developer tools can stand, and then something wrong.
PAGE = """<!doctype html><title>Shop</title>
<button onclick="console.error('No tea')">Buy</button>
<button onclick="console.log('x'.repeat(70 << 20)); console.error('Unheard')">Flood</button>"""


@unittest.skipUnless(WITH_RECORDER, "built without the recorder")
class RecordingTest(ApiTestCase):
    def setUp(self):
        super().setUp()
        self.server.pages["/shop"] = PAGE
        self.service = self.serve_api()
        self.client = self.connect()
        self.session, self.tab = self.open_tab(self.client)

    def show(self):
        self.client.call("tab.goto", tab=self.tab, url=self.server.url("/shop"))

    def press(self, name):
        text = self.client.call("page.read", tab=self.tab)["text"]
        ref = re.search(rf'button "{name}" \[ref=(e\d+)\]', text)[1]
        self.client.call("page.act", tab=self.tab, ref=ref, action="press")

    def pressed(self, recording):
        steps = self.client.call("recording.steps", recording=recording)["steps"]
        return [step for step in steps if step.get("command") == "page.act"]

    def record(self, *buttons):
        """Presses each on a page of its own, and waits until the recording says something
        about that. Returns the answer to the end, and the steps."""
        recording = self.client.call("recording.start", session=self.session)["recording"]
        for count, name in enumerate(buttons, 1):
            self.show()
            self.press(name)
            # A step is written once the picture after it is there.
            while len([step for step in self.pressed(recording) if "notes" in step]) < count:
                time.sleep(.1)
        ended = self.client.call("recording.stop", session=self.session)
        return ended, self.pressed(recording)

    def test_a_silent_page_is_not_one_that_nobody_hears(self):
        ended, pressed = self.record("Flood", "Buy")
        self.assertEqual(len(ended["problems"]), 1, ended)
        self.assertIn(f"did not hear tab {self.tab} from", ended["problems"][0])
        self.assertIn("not listened to", pressed[0]["notes"])
        # The next page is heard again.
        self.assertEqual(pressed[1]["notes"], "1 error")

        again, pressed = self.record("Buy")
        self.assertNotIn("problems", again)
        self.assertEqual(pressed[0]["notes"], "1 error")

        silent, _ = self.record()
        self.assertNotIn("problems", silent)

        def compare(first, second):
            return self.client.call("recording.compare", recording=first["recording"],
                                    **{"with": second["recording"]})

        new = compare(silent, again)
        self.assertEqual(new["new"]["console"][0]["text"], "No tea")
        self.assertNotIn("cannot_tell", new)
        # It has the same error, so there is nothing new, but nobody knows about the rest.
        new = compare(ended, again)
        self.assertEqual(new["new"], {})
        self.assertIn("First: T1000 did not hear", new["missing"][0])


@unittest.skipUnless(WITH_RECORDER, "built without the recorder")
class WithoutFfmpegTest(ApiTestCase):
    """The recorder needs a library that this machine does not have."""
    WHY = "recording is off: libabsent.so.63 is not there"

    def serve_without_ffmpeg(self, **config):
        file = self.write_config({"mcp": {"enabled": False}, **config})
        return self.serve("--config", file, program=without_ffmpeg(self.home / "copy"))

    def setUp(self):
        super().setUp()
        (self.home / "copy").mkdir()

    def start_command(self):
        """What T1000 says of the command that starts a recording."""
        return next(command for command in self.connect().call("command.list")["commands"]
                    if command["name"] == "recording.start")

    def test_everything_else_works(self):
        service = self.serve_without_ffmpeg()
        self.assertIn("(plugins: 0,", service.wait_for(READY))
        self.assertEqual(service.lines.count(self.WHY), 1, service.lines)
        with self.assertRaises(T1000Error) as raised:
            self.connect().call("recording.start", session="s-any", name="Tea", video=False)
        self.assertEqual(raised.exception.code, "recording-off")
        self.assertIn("libabsent.so.63 is not there", str(raised.exception))
        without = self.start_command()
        self.assertIn("libabsent.so.63 is not there", without["description"])
        self.assert_stops(service)
        # Whoever knows the command can call it in the same way.
        service = self.serve_api()
        self.assertEqual(without["schema"], self.start_command()["schema"])
        self.assert_stops(service)

    def test_a_plugin_that_somebody_wants_has_to_work(self):
        broken = str(PLUGINS / "broken_library.so")
        self.assert_refuses(self.serve_without_ffmpeg(plugins=[{"path": broken}]), 1,
                            broken, "libabsent.so.63: cannot open shared object file")


if __name__ == "__main__":
    unittest.main()
