# SPDX-FileCopyrightText: 2026 Alex Indigo
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Watches the tabs of `t1000 serve` as a viewer does, over both connections.

For the variables see serve_test.py.
"""
import array
import base64
import os
import re
import statistics
import sys
import time
import unittest
from pathlib import Path

import api_test
from api_test import T1000Error
from check_test import COLOR
from serve_test import WITH_RECORDER

# A button that colors the page, and a field that colors it when the right text is in.
FORM = """<!doctype html><title>form</title><style>
html { background: rgb(1, 2, 3) }
button, input { position: absolute; left: 200px; width: 400px; height: 40px }
button { top: 100px } input { top: 200px }
</style><button>Press</button><input><script>
const color = value => document.documentElement.style.background = value;
document.querySelector("button").onclick = event => color(event.detail == 2 ? "yellow" : "blue");
document.querySelector("input").oninput = event => {
  if (event.target.value == "H\u00e9llo W\u00f6rld") color("lime");
};
document.querySelector("input").onkeydown = event => {
  if (event.key == "Enter") color("red");
};
</script>"""


def color_at(about, pixels, x, y):
    """Red, green and blue of a pixel of a "bgra" picture."""
    start = (y * about["width"] + x) * 4
    blue, green, red, _ = pixels[start:start + 4]
    return red, green, blue


# A page with its own buttons for the history. Each puts a new number into the text when it had
# time to work, and the last goes one step on in the frame, of which the tab's address and its
# buttons show nothing.
STEPS = """<!doctype html><title>NAME</title><p>This is NAME</p><p id=turn></p>
<iframe srcdoc="<p id=here>frame 0"></iframe>
<button onclick="go(() => history.back())">Back</button>
<button onclick="go(() => history.go(-2))">Far back</button>
<button onclick="go(() => history.forward())">Forward</button>
<button onclick="step()">Step</button><script>
let turn = 0, frame = 0;
const done = () => document.getElementById("turn").textContent = "turn " + ++turn;
const go = move => { move(); setTimeout(done, 500) };
const step = () => {
  const inside = frames[0];
  inside.history.pushState(++frame, "");
  const show = () => inside.document.getElementById("here").textContent =
      "frame " + (inside.history.state || 0);
  inside.onpopstate = show;
  show();
  done();
};
</script>"""


# How often a page arrives at another moment around the end of a blindfold.
ARRIVALS = int(os.environ.get("T1000_ARRIVALS", 10))


class ViewerTestCase(api_test.ApiTestCase):
    def serve_web(self):
        return self.serve_api(api={"websocket": {"enabled": True}})

    def show(self, client, path):
        """Open a page in a new tab."""
        session, tab = self.open_tab(client)
        self.go(client, tab, path)
        return session, tab

    def go(self, client, tab, path):
        """Until a viewer that comes now sees this page. When a page has loaded, the tab
        may still show the one before, and nobody can click on that any more."""
        client.call("tab.goto", tab=tab, url=self.server.url(path))
        client.call("page.screenshot", tab=tab)

    def watch(self, viewer, tab, **wishes):
        return viewer.call("pictures.subscribe", tab=tab, **wishes)["subscription"]

    def blindfold(self, person, session):
        person.call("control.take", session=session)
        person.call("blindfold.on", session=session)

    def picture_with(self, viewer, x, y, color):
        """Look at pictures until one has this color there."""
        while True:
            about, pixels = viewer.next_picture()
            if color_at(about, pixels, x, y) == color:
                return about


class WatchTest(ViewerTestCase):
    def test_shows_the_pixels_of_a_still_page(self):
        service = self.serve_api()
        agent = self.connect("agent")
        _, tab = self.show(agent, "/color")
        # The second one comes long after the page has drawn itself.
        for name in ("one", "two"):
            viewer = self.connect(name, "person")
            self.watch(viewer, tab)
            about = self.picture_with(viewer, 640, 400, COLOR)
            self.assertEqual((about["width"], about["height"], about["format"]),
                             (1280, 800, "bgra"))
            self.assertEqual((about["page_width"], about["page_height"]), (1280, 800))
        self.assert_stops(service)

    def test_shows_images_over_the_websocket(self):
        service = self.serve_web()
        agent = self.connect("agent")
        _, tab = self.show(agent, "/color")
        viewer = self.connect_web()
        self.watch(viewer, tab, max_width=640)
        about, image = viewer.next_picture()
        self.assertEqual((about["width"], about["height"], about["format"]),
                         (640, 400, "jpeg"))
        self.assertTrue(image.startswith(b"\xff\xd8\xff") and image.endswith(b"\xff\xd9"))
        self.assert_stops(service)

    def test_follows_changes_of_the_tab(self):
        service = self.serve_api()
        agent = self.connect("agent")
        _, tab = self.show(agent, "/")
        viewer = self.connect("viewer", "person")
        self.watch(viewer, tab)
        viewer.next_picture()
        agent.call("tab.goto", tab=tab, url=self.server.url("/color"))
        self.picture_with(viewer, 640, 400, COLOR)
        agent.call("tab.resize", tab=tab, width=400, height=300, scale=2)
        while (about := viewer.next_picture()[0])["page_width"] != 400:
            pass
        self.assertEqual((about["width"], about["height"], about["page_height"]),
                         (800, 600, 300))
        agent.call("tab.close", tab=tab)
        with self.assertRaisesRegex(ConnectionError, "the tab is gone"):
            while True:
                viewer.next_picture()
        self.assert_stops(service)

    def test_a_blindfold_is_for_agents(self):
        service = self.serve_api()
        agent = self.connect("agent")
        session, tab = self.show(agent, "/")
        viewer = self.connect("viewer", "person")
        self.watch(viewer, tab)
        self.watch(agent, tab)
        self.blindfold(viewer, session)
        viewer.call("tab.goto", tab=tab, url=self.server.url("/color"))
        self.picture_with(viewer, 640, 400, COLOR)
        self.assert_fails("blindfolded", agent.call, "pictures.subscribe", tab=tab)
        # What the agent has got until now is from before.
        while agent.others:
            message = agent.others.pop(0)
            if message["method"] == "picture":
                about = message["params"]
                pixels = agent.carrier.take_picture(about)
                self.assertNotEqual(color_at(about, pixels, 640, 400), COLOR)
        self.assert_stops(service)

    def test_agents_see_a_still_page_again_after_a_blindfold(self):
        service = self.serve_web()
        agent = self.connect("agent")
        session, tab = self.show(agent, "/color")
        self.watch(agent, tab)
        self.picture_with(agent, 640, 400, COLOR)
        for _ in range(3):
            agent.call("blindfold.on", session=session)
            agent.call("blindfold.off", session=session)
            # The page draws nothing by itself. This one watches from now on only.
            late = self.connect("late")
            self.watch(late, tab)
            for client in (agent, late):
                self.picture_with(client, 640, 400, COLOR)
            picture = agent.call("page.screenshot", tab=tab)
            self.assertEqual(picture["pixels"], "1280x800")
            late.close()
        self.assert_stops(service)


# Plays 1000 Hz from a click on, on the left only.
TONE = """<!doctype html><title>tone</title><script>
onclick = () => {
  const context = new AudioContext();
  const tone = context.createOscillator();
  tone.frequency.value = 1000;
  tone.connect(new StereoPannerNode(context, { pan: -1 })).connect(context.destination);
  tone.start();
};
</script>"""


class ListenTest(ViewerTestCase):
    def next_sound(self, client):
        while not client.others:
            client.receive()
        message = client.others.pop(0)
        self.assertEqual(message["method"], "sound")
        return message["params"]

    def test_hears_what_a_tab_plays(self):
        self.server.pages["/tone"] = TONE
        service = self.serve_api()
        agent = self.connect("agent")
        _, tab = self.show(agent, "/tone")
        listener = self.connect("listener")
        subscription = listener.call("sound.subscribe", tab=tab)["subscription"]
        agent.call("page.click", tab=tab, x=640, y=400)
        # The first ones may still get louder.
        pieces = [self.next_sound(listener) for _ in range(70)][20:]
        steps, lengths, loudest, waves = [], [], [], []
        for before, piece in zip([None, *pieces], pieces):
            self.assertEqual((piece["subscription"], piece["rate"], piece["channels"],
                              piece["missing"]), (subscription, 48000, 2, 0))
            length = piece["frames"] * 1_000_000 / piece["rate"]
            if before:
                self.assertEqual(piece["sound"], before["sound"] + 1)
                steps.append(piece["time_us"] - before["time_us"])
                # They may lie apart, but not over each other.
                self.assertGreater(steps[-1], lengths[-1] / 2)
            lengths.append(length)
            samples = array.array("h")
            samples.frombytes(base64.b64decode(piece["samples"]))
            if sys.byteorder == "big":
                samples.byteswap()
            left, right = samples[::2], samples[1::2]
            self.assertFalse(any(right))
            loudest.append(max(left))
            waves.append(sum(a < 0 <= b for a, b in zip(left, left[1:])) / length * 1_000_000)
        # On a busy machine the browser leaves out some of the sound, without a word, and
        # plays what follows a little faster. So this asks what most of the pieces are like.
        self.assertAlmostEqual(statistics.median(steps), statistics.median(lengths), delta=100)
        self.assertGreater(statistics.median(loudest), 20000)
        self.assertAlmostEqual(statistics.median(waves), 1000, delta=100)

        agent.call("tab.close", tab=tab)
        while True:
            message = listener.others.pop(0) if listener.others else None
            if message is None:
                listener.receive()
            elif message["method"] == "sound.ended":
                break
        self.assert_stops(service)


MEDIA = Path(__file__).parent / "media"
LINKS = """<!doctype html><title>links</title><style>a { position: absolute; left: 0; width: 100%%;
height: 100px }</style><a href="%s" style="top: 0">open</a>"""


class MediaTest(ViewerTestCase):
    """Links straight to a film or a sound file, see src/session/aborted_load.h."""

    def setUp(self):
        super().setUp()
        for name, kind in (("film.webm", "video/webm"), ("film.mp4", "video/mp4"),
                           ("sound.mp3", "audio/mpeg")):
            content = (MEDIA / name).read_bytes()
            self.server.files["/" + name] = (kind, content, {})
            self.server.files["/saved/" + name] = (
                kind, content, {"Content-Disposition": f'attachment; filename="{name}"'})

    def check_player(self, agent, tab, name):
        """The page with the player is there, is seen, plays and is heard."""
        page = agent.call("page.read", tab=tab, full=True)["text"]
        self.assertIn("- video", page)
        self.assertNotIn("Still loading.", page)
        self.assertTrue(agent.call("page.run", tab=tab, script="""new Promise(done => {
            const player = document.querySelector("video");
            const look = () => player.currentTime > 0.2 ? done(true) : setTimeout(look, 20);
            look();
        })""")["value"])
        listener = self.connect("listener")
        if name.startswith("film"):
            self.watch(listener, tab)
            while True:
                about, pixels = listener.next_picture()
                red, green, blue = color_at(about, pixels, 640, 400)
                if red < 30 and green > 220 and blue < 30:
                    break
            listener.close()
            listener = self.connect("listener")
        listener.call("sound.subscribe", tab=tab)
        while not listener.others:
            listener.receive()
        self.assertEqual(listener.others[0]["method"], "sound")
        listener.close()

    def test_opens_a_page_with_a_player(self):
        service = self.serve_api()
        agent = self.connect("agent")
        agent.call("events.subscribe", prefixes=["page.", "download."])
        for name in ("film.webm", "film.mp4", "sound.mp3"):
            with self.subTest(name):
                _, tab = self.open_tab(agent)
                url = self.server.url("/" + name)
                self.assertEqual(agent.call("tab.goto", tab=tab, url=url)["status"], 200)
                event = agent.next_event()
                self.assertEqual((event["name"], event["data"]["status"]), ("page.loaded", 200))
                self.check_player(agent, tab, name)
                # The same address once more, in both ways.
                self.assertEqual(agent.call("tab.reload", tab=tab)["status"], 200)
                self.assertEqual(agent.call("tab.goto", tab=tab, url=url)["status"], 200)
                self.check_player(agent, tab, name)
                # A link to it.
                self.server.pages["/links"] = LINKS % name
                agent.call("tab.goto", tab=tab, url=self.server.url("/links"))
                agent.events.clear()
                agent.call("page.click", tab=tab, x=100, y=50)
                event = agent.next_event()
                self.assertEqual((event["name"], event["data"]["status"]), ("page.loaded", 200))
                self.check_player(agent, tab, name)
                agent.call("tab.close", tab=tab)
                agent.events.clear()
        self.assert_stops(service)

    def test_an_attachment_stays_a_download(self):
        service = self.serve_api()
        agent = self.connect("agent")
        agent.call("events.subscribe", prefixes=["page.", "download."])
        _, tab = self.open_tab(agent)
        for number, name in enumerate(("film.webm", "film.mp4", "sound.mp3"), 1):
            with self.subTest(name):
                # Also from a page with a player.
                self.assert_fails("aborted", agent.call, "tab.goto", tab=tab,
                                  url=self.server.url("/saved/" + name))
                while (event := agent.next_event())["name"] != "download.ended":
                    self.assertEqual(event["name"], "download.started")
                self.assertEqual((event["data"]["name"], event["data"]["state"]),
                                 (name, "complete"))
                agent.call("tab.goto", tab=tab, url=self.server.url("/" + name))
                self.assertEqual(agent.next_event()["name"], "page.loaded")
        self.assert_stops(service)


class Person:
    """The smallest viewer: shows one tab, and passes on what a person does there."""

    def __init__(self, test, client, tab, **wishes):
        self.test = test
        self.client = client
        self.subscription = test.watch(client, tab, **wishes)
        self.about, _ = client.next_picture()

    def pointer(self, action, x, y, **more):
        """At a place of the page, given as it is without any scaling."""
        scale = self.about["width"] / self.about["page_width"]
        self.client.notify("input.pointer", subscription=self.subscription, action=action,
                           picture=self.about["picture"], x=x * scale, y=y * scale, **more)

    def click(self, x, y, **more):
        for action in ("move", "down", "up"):
            self.pointer(action, x, y, **more)

    def key(self, key, code):
        for action in ("down", "up"):
            self.client.notify("input.key", subscription=self.subscription, action=action,
                               key=key, code=code)

    def text(self, method, text):
        self.client.notify(f"input.{method}", subscription=self.subscription, text=text)

    def wait_for(self, color):
        self.about = self.test.picture_with(self.client, 20, 20, color)


class HelpTest(ViewerTestCase):
    def setUp(self):
        super().setUp()
        self.server.pages["/form"] = FORM

    def test_a_person_helps(self):
        service = self.serve_api()
        agent = self.connect("agent")
        session, _ = self.show(agent, "/form")
        agent.call("help.ask", session=session, reason="Greet the world.", seconds=0)

        # A viewer that starts now finds what there is, and where it is needed.
        viewer = self.connect("viewer", "person")
        viewer.call("events.subscribe",
                    prefixes=["session.", "tab.", "control.", "blindfold.", "input."])
        (known,) = viewer.call("session.list")["sessions"]
        (tab,) = known["tabs"]
        self.assertEqual((tab["title"], tab["url"]), ("form", self.server.url("/form")))
        self.assertEqual(known["control"]["reason"], "Greet the world.")
        self.assertFalse(known["blindfold"])

        person = Person(self, viewer, tab["tab"])
        viewer.call("control.take", session=session)
        person.click(400, 120)
        person.wait_for((0, 0, 255))
        person.click(400, 220)
        person.key("H", "KeyH")
        person.key("\u00e9", "Digit2")
        person.key("l", "KeyL")
        person.key("l", "KeyL")
        person.text("text", "o ")
        person.text("paste", "W\u00f6rld")
        person.wait_for((0, 255, 0))
        person.key("Enter", "Enter")
        # Right behind the last key: it has to arrive before the session is given back.
        viewer.call("control.give", session=session)
        person.wait_for((255, 0, 0))

        help_given = agent.call("help.status", session=session)
        self.assertEqual(help_given["state"], "given")
        done = [(action["event"], action.get("text") or action.get("keys"))
                for action in help_given["actions"] if action["event"].startswith("input.")]
        self.assertEqual(done, [("input.click", None), ("input.click", None),
                                ("input.type", "H\u00e9llo "), ("input.paste", "W\u00f6rld"),
                                ("input.press", "Enter")])
        self.assert_stops(service)

    def test_a_person_types_under_a_blindfold(self):
        service = self.serve_web()
        agent = self.connect("agent")
        session, tab = self.show(agent, "/form")
        agent.call("events.subscribe", prefixes=[""])
        agent.call("help.ask", session=session, reason="Log in.", seconds=0)
        viewer = self.connect_web()
        watcher = self.connect("watcher", "person")
        self.watch(watcher, tab)
        person = Person(self, viewer, tab, max_width=640)
        self.assertEqual(person.about["width"], 640)
        viewer.call("control.take", session=session)
        viewer.call("blindfold.on", session=session)
        person.click(400, 220)
        person.text("text", "H\u00e9llo W\u00f6rld")
        self.picture_with(watcher, 20, 20, (0, 255, 0))
        viewer.call("control.give", session=session)
        self.assertTrue(agent.call("help.status", session=session)["note"].endswith(
            "A blindfold hides some or all of what the person did."))
        self.assertNotIn("llo", str(agent.events))
        self.assert_stops(service)

    def test_people_get_what_a_blindfold_hides(self):
        self.server.pages["/bank"] = FORM.replace("rgb(1, 2, 3)", "rgb(7, 8, 9)").replace(
            "</button>", """</button>
            <a style="position: absolute; left: 200px; top: 300px; font-size: 30px"
               href="data:text/plain,moss" download="statement.txt">Statement</a>""")
        service = self.serve_api()
        agent = self.connect("agent")
        session, tab = self.show(agent, "/form")
        agent.call("events.subscribe", prefixes=[""])
        viewer = self.connect("viewer", "person")
        viewer.call("events.subscribe", prefixes=["tab.", "input.", "clipboard.", "download."])
        person = Person(self, viewer, tab)

        self.blindfold(viewer, session)
        address = self.server.url("/bank")
        viewer.call("tab.goto", tab=tab, url=address)
        person.wait_for((7, 8, 9))
        person.click(400, 220)
        person.text("paste", "H\u00e9llo W\u00f6rld")
        person.wait_for((0, 255, 0))
        self.assertEqual(viewer.call("clipboard.read", session=session)["text"],
                         "H\u00e9llo W\u00f6rld")
        person.click(220, 315)
        heard = {}
        while "download.ended" not in heard:
            event = viewer.next_event()
            heard[event["name"]] = event["data"]
        self.assertEqual(heard["tab.address"]["url"], address)
        self.assertEqual(heard["download.ended"]["name"], "statement.txt")
        self.assertEqual(viewer.call("session.list")["sessions"][0]["tabs"][0]["url"], address)
        # Agents may see the page that is there afterwards, and its address.
        there = self.server.url("/form")
        viewer.call("tab.goto", tab=tab, url=there)
        viewer.call("control.give", session=session)

        # People find all of it afterwards but the clipboard, and agents nothing.
        (download,) = viewer.call("download.list", session=session)["downloads"]
        self.assertEqual(viewer.call("download.read", session=session,
                                     download=download["download"])["text"], "moss")
        self.assertEqual(viewer.call("session.list")["sessions"][0]["tabs"][0]["url"], there)
        self.assertEqual(viewer.call("clipboard.read", session=session), {"empty": True})
        agent.call("page.read", tab=tab)
        (seen,) = agent.call("session.list")["sessions"][0]["tabs"]
        self.assertEqual((seen["url"], seen["asked"]), (there, False))
        found = [agent.call("session.list"), agent.call("download.list", session=session),
                 agent.call("clipboard.read", session=session),
                 agent.call("events.read", session=session), agent.events]
        # None of them can be in the name of a tab, which has only a to f.
        for secret in ("/bank", "statement", "moss", "llo W"):
            self.assertNotIn(secret, str(found))
        # The connection of the person goes on as before.
        person.wait_for((1, 2, 3))
        viewer.call("control.take", session=session)
        viewer.events.clear()
        person.click(400, 220)
        while viewer.next_event()["name"] != "input.click":
            pass
        self.assert_stops(service)

    def serve_steps(self):
        for name in ("start", "before", "secret-one", "secret-two", "open", "after"):
            self.server.pages["/" + name] = STEPS.replace("NAME", name)
        self.serve_api()
        agent = self.connect("agent")
        agent.call("events.subscribe", prefixes=[""])
        person = self.connect("viewer", "person")
        session, tab = self.show(agent, "/start")
        self.open(agent, tab, "before")
        return agent, person, session, tab

    def open(self, client, tab, name):
        client.call("tab.goto", tab=tab, url=self.server.url("/" + name))

    def give_meanwhile(self, person, session):
        """While another call of that person has no answer yet."""
        person.start("control.give", session=session)
        self.assertEqual(person.finish(), {"state": "given"})

    def press(self, client, tab, name, turn):
        """Press a button of STEPS, and return the page when it had time to work."""
        text = client.call("page.read", tab=tab, full=True)["text"]
        (line,) = [line for line in text.splitlines() if f'button "{name}"' in line]
        client.call("page.act", tab=tab, ref=re.search(r"\be\d+\b", line)[0], action="press")
        client.call("wait", tab=tab, until="element", text=f"turn {turn}", seconds=20)
        return client.call("page.read", tab=tab, full=True)["text"]

    def assert_leads_nowhere(self, agent, tab, name):
        """Try everything an agent has to get to another page."""
        self.assertIn(f"This is {name}", agent.call("page.read", tab=tab, full=True)["text"])
        for command in ("tab.back", "tab.forward"):
            self.assert_fails("no-such-page", agent.call, command, tab=tab)
        for turn, button in enumerate(("Back", "Far back", "Forward"), 1):
            self.assertIn(f"This is {name}", self.press(agent, tab, button, turn))
        self.assertNotIn("secret", str([agent.events, agent.call("session.list")]))

    def test_nobody_goes_back_to_what_a_blindfold_hid(self):
        agent, person, session, tab = self.serve_steps()
        with self.subTest("the person went on"):
            self.blindfold(person, session)
            for name in ("secret-one", "secret-two", "after"):
                self.open(person, tab, name)
            person.call("control.give", session=session)
            # Right away, before the browser has answered.
            self.assert_fails("no-such-page", agent.call, "tab.back", tab=tab)
            self.assert_leads_nowhere(agent, tab, "after")
        with self.subTest("the person went back"):
            self.open(agent, tab, "before")
            self.blindfold(person, session)
            for name in ("secret-one", "secret-two"):
                self.open(person, tab, name)
            for _ in range(2):
                person.call("tab.back", tab=tab)
            person.call("control.give", session=session)
            self.assert_fails("no-such-page", agent.call, "tab.forward", tab=tab)
            self.assert_leads_nowhere(agent, tab, "before")

    def test_a_step_in_a_frame_is_private_too(self):
        agent, person, session, tab = self.serve_steps()
        self.blindfold(person, session)
        for turn in (1, 2):
            self.press(person, tab, "Step", turn)
        person.call("control.give", session=session)
        self.assert_fails("no-such-page", agent.call, "tab.back", tab=tab)
        self.assertIn("frame 2", self.press(agent, tab, "Back", 3))

    def test_a_blindfold_ends_the_history_of_every_tab(self):
        agent, person, session, tab = self.serve_steps()
        self.blindfold(person, session)
        person.call("control.give", session=session)
        self.assert_leads_nowhere(agent, tab, "before")

    def test_a_page_that_arrives_later_comes_on_top(self):
        agent, person, session, tab = self.serve_steps()
        self.blindfold(person, session)
        self.open(person, tab, "secret-one")
        self.open(person, tab, "open")
        person.start("tab.goto", tab=tab, url=self.server.url("/held"))
        self.assertTrue(self.server.held.wait(60))
        self.give_meanwhile(person, session)
        # Nobody waits for the page that hangs. Alloy does not describe the one before
        # any more.
        self.assertIn("Still loading.", agent.call("page.read", tab=tab)["text"])
        self.assertNotIn("held", str([agent.events, agent.call("session.list")]))
        self.server.release.set()
        person.finish()
        self.assertEqual(agent.call("tab.back", tab=tab)["title"], "open")
        self.assert_fails("no-such-page", agent.call, "tab.back", tab=tab)
        self.assertIn("This is open", self.press(agent, tab, "Back", 1))
        self.assertNotIn("secret", str([agent.events, agent.call("session.list")]))

    def test_agents_hear_of_popups_again_when_the_next_page_is_there(self):
        agent, person, session, tab = self.serve_steps()
        self.server.pages["/held"] = """<!doctype html><title>held</title>
            <button onclick="window.open('/start')">Open</button>"""
        self.blindfold(person, session)
        person.start("tab.goto", tab=tab, url=self.server.url("/held"))
        self.assertTrue(self.server.held.wait(60))
        self.give_meanwhile(person, session)
        agent.call("page.read", tab=tab)
        self.server.release.set()
        person.finish()
        text = agent.call("page.read", tab=tab, full=True)["text"]
        agent.call("page.act", tab=tab, ref=re.search(r"\be\d+\b", text)[0], action="press")
        heard = agent.call("wait", tab=tab, until="event", event="popup.offered", seconds=20)
        self.assertEqual(heard["url"], self.server.url("/start"))

    def test_a_page_may_arrive_at_any_moment(self):
        agent, person, session, tab = self.serve_steps()
        ways_back = []
        for number in range(ARRIVALS):
            self.blindfold(person, session)
            self.open(person, tab, "secret-one")
            self.open(person, tab, "open")
            # It takes some hundredths of a second, so the lift comes before, at the
            # same moment, and after that.
            person.start("tab.goto", tab=tab, url=self.server.url("/after"))
            time.sleep(number * 0.1 / ARRIVALS)
            person.start("control.give", session=session)
            for _ in range(2):
                person.finish()
            agent.call("page.read", tab=tab)
            behind = []
            while True:
                try:
                    behind.append(agent.call("tab.back", tab=tab)["title"])
                except T1000Error as error:
                    self.assertEqual(error.code, "no-such-page")
                    break
            # Without a way back, "after" was there first, and is the open one.
            self.assertIn(behind, ([], ["open"]))
            text = agent.call("page.read", tab=tab, full=True)["text"]
            self.assertIn("This is " + (behind or ["after"])[0], text)
            ways_back.append(len(behind))
        print("ways back:", *ways_back)
        self.assertNotIn("secret", str([agent.events, agent.call("session.list")]))

    def test_a_person_goes_back_and_hands_over_at_once(self):
        agent, person, session, tab = self.serve_steps()
        self.blindfold(person, session)
        self.open(person, tab, "secret-one")
        person.start("tab.back", tab=tab)
        person.start("control.give", session=session)
        for _ in range(2):
            person.finish()
        self.assert_leads_nowhere(agent, tab, "before")

    def test_a_private_paste_arrives_before_control_is_given(self):
        service = self.serve_api()
        agent = self.connect("agent")
        session, tab = self.show(agent, "/form")
        for _ in range(5):
            self.go(agent, tab, "/form")
            agent.call("help.ask", session=session, reason="Log in.", seconds=0)
            viewer = self.connect("viewer", "person")
            person = Person(self, viewer, tab)
            viewer.call("control.take", session=session)
            viewer.call("blindfold.on", session=session)
            person.click(400, 220)
            person.text("paste", "H\u00e9llo W\u00f6rld")
            # This empties the clipboard.
            viewer.call("control.give", session=session)
            person.wait_for((0, 255, 0))
            viewer.close()
        self.assert_stops(service)

    def test_a_click_is_for_the_page_that_the_person_saw(self):
        self.server.pages["/other"] = FORM.replace("rgb(1, 2, 3)", "rgb(7, 8, 9)")
        service = self.serve_api()
        agent = self.connect("agent")
        session, tab = self.show(agent, "/form")
        viewer = self.connect("viewer", "person")
        person = Person(self, viewer, tab)
        agent.call("tab.goto", tab=tab, url=self.server.url("/other"))
        self.assert_fails("not-in-control", viewer.call, "input.text", text="x",
                          subscription=person.subscription)
        viewer.call("control.take", session=session)
        # The button is at the same place there, but the person has not seen that.
        self.assert_fails("page-changed", viewer.call, "input.pointer", action="down",
                          subscription=person.subscription, picture=person.about["picture"],
                          x=400, y=120)
        person.wait_for((7, 8, 9))
        person.click(400, 120)
        person.wait_for((0, 0, 255))
        self.assert_stops(service)

    def test_what_is_held_goes_up_when_the_viewer_leaves(self):
        service = self.serve_api()
        agent = self.connect("agent")
        self.server.pages["/button"] = FORM.replace("</script>", """
            document.onmousedown = () => color("blue");
            document.onmouseup = () => color("lime");
            </script>""")
        session, tab = self.show(agent, "/button")
        self.watch(agent, tab)
        viewer = self.connect("viewer", "person")
        person = Person(self, viewer, tab)
        viewer.call("control.take", session=session)
        person.pointer("down", 700, 500)
        self.picture_with(agent, 20, 20, (0, 0, 255))
        viewer.close()
        self.picture_with(agent, 20, 20, (0, 255, 0))
        self.assert_stops(service)


@unittest.skipUnless(WITH_RECORDER, "built without the recorder")
class RecordingTest(ViewerTestCase):
    def test_a_recording_has_only_what_agents_may_see_of_a_viewer(self):
        self.server.pages["/bank"] = FORM
        service = self.serve_api()
        agent = self.connect("agent")
        session, tab = self.show(agent, "/")
        agent.call("tab.open", session=session)
        viewer = self.connect("viewer", "person")
        recording = agent.call("recording.start", session=session)
        # Before the page changes: a still one may give no second picture.
        person = Person(self, viewer, tab)
        agent.call("tab.goto", tab=tab, url=self.server.url("/color"))
        person.about = self.picture_with(viewer, 640, 400, COLOR)
        viewer.call("control.take", session=session)
        person.click(20, 20)

        viewer.call("blindfold.on", session=session)
        viewer.call("tab.goto", tab=tab, url=self.server.url("/bank"))
        person.wait_for((1, 2, 3))
        person.click(400, 220)
        person.text("paste", "H\u00e9llo W\u00f6rld")
        person.wait_for((0, 255, 0))
        # What is still there would be seen by all.
        viewer.call("tab.goto", tab=tab, url=self.server.url("/color"))
        viewer.call("blindfold.off", session=session)

        viewer.call("session.list")
        person.about = self.picture_with(viewer, 640, 400, COLOR)
        agent.call("page.read", tab=tab)
        viewer.call("events.subscribe", prefixes=["input."])
        person.click(30, 30)
        viewer.next_event()
        viewer.call("control.give", session=session)
        agent.call("page.press", tab=tab, keys="Tab")
        stopped = agent.call("recording.stop", session=session)
        self.assertNotIn("problems", stopped)
        files = {file: file.read_bytes() for file in Path(recording["folder"]).rglob("*")
                 if file.is_file()}
        self.assertGreaterEqual(len(files), 4)
        for secret in ("/bank", "llo W"):
            for file, content in files.items():
                self.assertNotIn(secret.encode(), content, file)
        lines = agent.call("recording.steps", recording=stopped["recording"])["steps"]
        told = [line.get("command") or line.get("type") or line["kind"] for line in lines]
        self.assertEqual([line for line in told if not line.startswith("page.loaded")],
                         ["tab.goto", "control.taken", "control.take", "input.click", "paused",
                          "blindfold.on", "resumed", "page.read", "input.click", "control.given",
                          "control.give", "page.press"])
        # The page that is there after the blindfold is for all.
        color = self.server.url("/color")
        self.assertEqual([line.get("page", {}).get("url") for line in lines if "step" in line],
                         [color, None, None, color, None, color])
        self.assert_stops(service)


if __name__ == "__main__":
    unittest.main()
