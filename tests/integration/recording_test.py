# SPDX-FileCopyrightText: 2026 Alex Indigo
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Records what pages say, with real guests. For the variables see serve_test.py."""
import re
import time
import unittest

from api_test import ApiTestCase
from serve_test import WITH_RECORDER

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


if __name__ == "__main__":
    unittest.main()
