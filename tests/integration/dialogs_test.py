# SPDX-FileCopyrightText: 2026 Alex Indigo
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Answers the dialogs of pages, with real guests. For the variables see serve_test.py."""
import re
import time
import unittest

from api_test import ApiTestCase
from serve_test import WITH_RECORDER

# Each button writes down what it got as an answer. The page asks before it is left.
PAGE = """<!doctype html><title>Dialogs</title>
<button onclick="say(confirm('Delete it?'))">Delete</button>
<button onclick="say(prompt('<b>Name?</b>', 'Ann'))">Name</button>
<button onclick="for (const n of [1, 2, 3]) alert('Number ' + n); say('told')">Many</button>
<button onclick="setTimeout(() => say(confirm('Still there?')), 300)">Later</button>
<button onclick="onbeforeunload = event => event.preventDefault(); say('guarded')">Guard</button>
<p id="said">nothing</p>
<script>const say = text => { document.querySelector("#said").textContent = "Said: " + text }
</script>"""


# "Down" asks when the button goes down, and "Over" when the mouse comes in. "log" has what
# happened. "Cover" lies over "Under".
MOUSE = """<!doctype html><title>Mouse</title><style>
* { margin: 0 } body { height: 700px }
button { position: absolute; left: 100px; width: 200px; height: 30px }
</style>
<button style="top: 100px" id=down>Down</button><button style="top: 200px" id=over>Over</button>
<button style="top: 300px" id=far>Far</button><button style="top: 400px" id=under>Under</button>
<div style="position: absolute; top: 390px; left: 90px; width: 220px; height: 50px"
 id=cover>Cover</div><script>
const log = [];
for (const kind of ["mousedown", "mouseup", "click", "dblclick"])
  down.addEventListener(kind, () => log.push(kind));
down.addEventListener("mousedown", () => alert("Down"));
over.addEventListener("mouseenter", () => { log.push("over"); alert("Over") }, {once: true});
far.onmouseenter = () => log.push("far");
cover.onclick = () => alert("Cover");
</script>"""


class DialogsTest(ApiTestCase):
    def setUp(self):
        super().setUp()
        self.server.pages["/dialogs"] = PAGE
        self.server.pages["/next"] = "<!doctype html><title>Next</title><p>Here"
        self.service = self.serve_api()
        self.client = self.connect()
        self.session, self.tab = self.open_tab(self.client)

    def show(self, path="/dialogs"):
        return self.on_tab("tab.goto", url=self.server.url(path))

    def on_tab(self, command, **parameters):
        return self.client.call(command, tab=self.tab, **parameters)

    def press(self, button, action="press"):
        text = self.on_tab("page.read", full=True)["text"]
        ref = re.search(rf'button "{button}" \[ref=(e\d+)\]', text)[1]
        return self.on_tab("page.act", ref=ref, action=action)

    def assert_said(self, answer):
        self.on_tab("wait", until="element", text=f"Said: {answer}")

    def assert_dialog(self, result, kind, text, **more):
        dialog = result["dialog"]
        origin = self.server.url("")
        self.assertEqual({key: dialog[key] for key in ("kind", "text", "origin", *more)},
                         {"kind": kind, "text": text, "origin": origin, **more})
        return dialog

    def test_the_page_gets_the_answer(self):
        self.show()
        for accept, said in ((True, "true"), (False, "false")):
            dialog = self.assert_dialog(self.press("Delete"), "confirm", "Delete it?")
            self.assert_fails("dialog-open", self.on_tab, "page.read")
            result = self.on_tab("dialog.answer", accept=accept, dialog=dialog["dialog"])
            self.assertEqual(result["answer"], "ok" if accept else "cancel")
            self.assert_said(said)
        for answer, said in (({"accept": True, "text": "B\u00f6b"}, "B\u00f6b"),
                             ({"accept": True}, "Ann"), ({"accept": False}, "null")):
            self.assert_dialog(self.press("Name"), "prompt", "<b>Name?</b>", suggestion="Ann")
            self.on_tab("dialog.answer", **answer)
            self.assert_said(said)
        self.assert_fails("no-dialog", self.on_tab, "dialog.answer", accept=True)
        self.assert_stops(self.service)

    def test_the_mouse_stops_at_a_dialog(self):
        self.server.pages["/mouse"] = MOUSE
        self.show("/mouse")

        def answer_and_log():
            self.assert_fails("dialog-open", self.on_tab, "page.move", x=5, y=5)
            self.on_tab("dialog.answer", accept=True)
            self.on_tab("page.move", x=500, y=5)  # Behind what still went up.
            return self.on_tab("page.run", script="log.splice(0)")["value"]

        for use in (lambda: self.on_tab("page.click", x=200, y=115),
                    lambda: self.on_tab("page.click", x=200, y=115, count=2),
                    lambda: self.press("Down", "click"),
                    lambda: self.press("Down", "double-click")):
            self.assert_dialog(use(), "alert", "Down")
            log = answer_and_log()
            self.assertEqual(log[:2], ["mousedown", "mouseup"], log)
            self.assertEqual((log.count("mousedown"), log.count("dblclick")), (1, 0), log)

        # It takes a moment until T1000 hears of the dialog, longer on a busy machine, and
        # what has been sent by then cannot be taken back. So the way goes on for long.
        way = [{"x": x, "y": 215} for x in (1200, 5) * 100] + [{"x": 200, "y": 315}]
        self.assert_dialog(self.on_tab("page.move", path=way), "alert", "Over")
        self.assertEqual(answer_and_log(), ["over"])

        # The next clicks say again what they have hit.
        self.assertNotIn("note", self.press("Far", "click"))
        self.assert_dialog(self.press("Under", "click"), "alert", "Cover")
        self.on_tab("dialog.answer", accept=True)
        self.on_tab("page.run", script="cover.onclick = null")
        note = self.press("Under", "click")["note"]
        self.assertTrue(note.startswith('<div id="cover"> "Cover" got the click'), note)

    def test_one_dialog_after_the_other(self):
        self.show()
        result = self.press("Many")
        for number in (1, 2, 3):
            self.assert_dialog(result, "alert", f"Number {number}")
            result = self.on_tab("dialog.answer", accept=True)
        self.assertEqual(result["answer"], "ok")
        self.assert_said("told")

    def test_a_dialog_that_nobody_has_caused(self):
        self.show()
        self.press("Later")
        event = self.on_tab("wait", until="event", event="dialog.opened")
        self.assertEqual(event["text"], "Still there?")
        self.on_tab("dialog.answer", accept=True)
        self.assert_said("true")

    def test_a_script_and_a_load_can_lead_to_one(self):
        self.show()
        self.assert_dialog(self.on_tab("page.run", script="confirm('Really?')"), "confirm",
                           "Really?")
        self.on_tab("dialog.answer", accept=True)
        self.assertEqual(self.on_tab("page.run", script="1 + 1")["value"], 2)
        self.server.pages["/greets"] = ("<!doctype html><title>Greets</title><script>"
                                        "alert('Hello')</script><p>Come in")
        self.assert_dialog(self.show("/greets"), "alert", "Hello")
        self.on_tab("dialog.answer", accept=True)
        self.on_tab("wait", until="loaded")
        self.assertIn("Come in", self.on_tab("page.read")["text"])

    def test_a_page_asks_before_it_is_left(self):
        self.show()
        self.press("Guard")
        self.assert_said("guarded")
        self.assert_dialog(self.show("/next"), "leave", "")
        self.assertEqual(self.on_tab("dialog.answer", accept=False)["answer"], "stay")
        self.assert_said("guarded")
        self.assert_dialog(self.on_tab("tab.reload"), "leave", "")
        self.on_tab("dialog.answer", accept=False)
        self.assert_dialog(self.show("/next"), "leave", "")
        self.assertEqual(self.on_tab("dialog.answer", accept=True)["answer"], "leave")
        self.on_tab("wait", until="element", text="Here")

    def test_closing_a_tab_asks_as_well(self):
        self.show()
        self.press("Guard")
        self.assert_said("guarded")
        self.assert_dialog(self.on_tab("tab.close"), "leave", "")
        self.on_tab("dialog.answer", accept=False)
        self.assert_said("guarded")
        self.assert_dialog(self.on_tab("tab.close"), "leave", "")
        self.on_tab("dialog.answer", accept=True)
        self.on_tab("tab.close")  # At the latest now.
        self.assert_fails("closed", self.on_tab, "page.read")

        self.tab = self.client.call("tab.open", session=self.session)["tab"]
        self.show()
        self.press("Guard")
        self.assert_dialog(self.on_tab("tab.close"), "leave", "")
        self.assertFalse(self.on_tab("tab.close")["forced"])
        # Without a question it just closes, and nobody hears of the way there.
        self.tab = self.client.call("tab.open", session=self.session)["tab"]
        self.show()
        self.press("Delete")
        self.on_tab("dialog.answer", accept=True)
        self.client.call("events.subscribe", prefixes=["tab.", "page."])
        self.assertFalse(self.on_tab("tab.close")["forced"])
        self.assertEqual([event["name"] for event in self.client.events], ["tab.ended"])

    def test_a_tab_closes_while_its_page_is_leaving(self):
        """The browser forgets a view that is to close if another page arrives just then."""
        other = self.connect("other")
        for wait in (0, 0.02, 0.04, 0.06, 0.08, 0.1):
            self.show()
            self.press("Guard")
            self.assert_dialog(self.on_tab("tab.close"), "leave", "")
            self.client.start("dialog.answer", tab=self.tab, accept=True)
            time.sleep(wait)
            self.assertEqual(other.call("tab.close", tab=self.tab)["forced"], False)
            self.assertEqual(self.client.finish()["answer"], "leave")
            self.tab = self.client.call("tab.open", session=self.session)["tab"]

    def test_a_page_is_asked_also_after_a_load_that_led_nowhere(self):
        self.show()
        self.press("Guard")
        self.assert_said("guarded")
        self.assert_dialog(self.show("/nothing"), "leave", "")
        self.on_tab("dialog.answer", accept=True)
        self.on_tab("wait", until="loaded")
        self.assert_said("guarded")
        self.assert_dialog(self.on_tab("tab.close"), "leave", "")
        self.on_tab("dialog.answer", accept=False)
        self.assert_said("guarded")

    def test_a_page_that_hangs_or_has_crashed_closes(self):
        self.server.pages["/hangs"] = ("<!doctype html><button onmousedown='setTimeout(() => "
                                       "{ for (;;); })'>Hang</button>")
        self.server.pages["/holds"] = ("<!doctype html><button onmousedown='onbeforeunload = "
                                       "() => { for (;;); }'>Hold</button>")
        for path in ("/holds", "/hangs"):
            self.show(path)
            self.on_tab("page.click", x=20, y=20)
            self.assertEqual(self.on_tab("tab.close"), {"forced": False})
            self.tab = self.client.call("tab.open", session=self.session)["tab"]
        self.tab = self.client.call("tab.open", session=self.session)["tab"]
        self.show()
        self.press("Guard")
        self.on_tab("wait", until="loaded")
        self.end_renderers(self.service)
        self.on_tab("wait", until="event", event="tab.crashed")
        self.assertNotIn("dialog", self.on_tab("tab.close"))

    def test_other_tabs_go_on_and_everything_closes(self):
        self.show()
        self.press("Delete")
        other = self.client.call("tab.open", session=self.session)["tab"]
        first, self.tab = self.tab, other
        self.show()
        self.press("Guard")
        self.on_tab("page.click", x=600, y=500)
        self.assert_said("guarded")
        self.press("Name")
        self.client.call("tab.close", tab=first)
        closed = self.client.call("session.close", session=self.session)
        self.assertFalse(closed["forced"])
        self.assert_stops(self.service)

    def test_an_accepted_popup_can_open_one_at_once(self):
        self.server.pages["/opener"] = ("<!doctype html><title>Opener</title><button "
                                        "onclick=\"window.open('/greets')\">Open</button>")
        self.server.pages["/greets"] = "<!doctype html><script>alert('Hello')</script><p>Come in"
        self.show("/opener")
        self.press("Open")
        popup = self.on_tab("wait", until="event", event="popup.offered")["popup"]
        self.tab = self.client.call("popup.accept", popup=popup)["tab"]
        page = self.client.call("session.list")["sessions"][0]["tabs"][1]
        if "dialog" in page:  # The popup may have run before it was accepted.
            self.on_tab("dialog.answer", accept=True)
        self.on_tab("wait", until="element", text="Come in")

    def test_a_blindfold_leaves_it_to_people(self):
        self.show()
        person = self.connect("Ann", "person")
        person.call("control.take", session=self.session)
        person.call("blindfold.on", session=self.session)
        person.call("page.click", tab=self.tab, x=20, y=20)  # On "Delete".
        while "dialog" not in (tab := person.call("session.list")["sessions"][0]["tabs"][0]):
            time.sleep(0.05)
        self.assertEqual(tab["dialog"]["text"], "Delete it?")
        person.call("control.give", session=self.session)
        self.assert_fails("dialog-open", self.on_tab, "page.read")
        self.assert_fails("dialog-open", self.on_tab, "dialog.answer", accept=True)
        self.assertNotIn("Delete it?", str(self.client.call("session.list")))
        self.assert_fails("not-in-control", person.call, "dialog.answer", tab=self.tab, accept=True)
        person.call("control.take", session=self.session)
        person.call("dialog.answer", tab=self.tab, accept=True)
        person.call("control.give", session=self.session)
        self.assert_said("true")

    @unittest.skipUnless(WITH_RECORDER, "without the recorder")
    def test_a_dialog_is_part_of_the_step_that_led_to_it(self):
        self.show()
        recording = self.client.call("recording.start", session=self.session,
                                     video=False)["recording"]
        self.press("Delete")
        self.on_tab("dialog.answer", accept=True)
        self.assert_said("true")
        self.client.call("recording.stop", session=self.session)
        steps = [self.client.call("recording.step", recording=recording, step=number)
                 for number in (2, 3)]  # After page.read.
        self.assertEqual([step["command"] for step in steps], ["page.act", "dialog.answer"])
        self.assertEqual(steps[0]["result"]["dialog"]["text"], "Delete it?")
        self.assertEqual(steps[1]["result"]["answer"], "ok")

    def test_a_frame_of_another_site_says_so(self):
        self.server.pages["/frame"] = ("<!doctype html><script>onload = () => setTimeout(() => "
                                       "alert('From inside'), 200)</script>")
        inside = self.server.url("/frame").replace("localhost", "127.0.0.1")
        self.server.pages["/outside"] = f"<!doctype html><iframe src='{inside}'></iframe>"
        self.show("/outside")
        event = self.on_tab("wait", until="event", event="dialog.opened")
        self.assertEqual(event["text"], "From inside")
        self.assertEqual(event["origin"], inside.removesuffix("/frame"))


if __name__ == "__main__":
    unittest.main()
