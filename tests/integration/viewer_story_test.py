# SPDX-FileCopyrightText: 2026 Alex Indigo
# SPDX-License-Identifier: AGPL-3.0-or-later
"""A person uses the viewer that T1000 serves, in a real browser.

For the variables see serve_test.py and chromium.py.
"""
import json
import os
from pathlib import Path
import subprocess
import threading
import unittest

from api_test import T1000Error
from certificates_test import SecureServer, make_certificate
from check_test import HANG_SECONDS
from chromium import Chromium
from viewer_page_test import free_port
from viewer_test import ViewerTestCase

PASSWORD = "larch-moss"
REASON = "Please enter the password for this shop. I will go on with the order afterwards."

SHOP = """<!doctype html><meta charset="utf-8"><title>Sign in</title><style>
* { box-sizing: border-box; margin: 0 }
body { height: 100vh; font: 22px/1.5 system-ui, sans-serif; color: #222; background: #f7f5f1;
  display: grid; grid-template-rows: 80px 1fr }
header { background: #2f4a3c; color: #fff; padding: 0 40px; line-height: 80px; font-weight: 600 }
form { place-self: center; width: 460px; background: #fff; padding: 38px; border-radius: 12px;
  border: 1px solid #e2ddd3; display: grid; gap: 14px }
input { font: inherit; padding: 13px 16px; border: 1px solid #bbb; border-radius: 7px }
button { font: inherit; background: #2f4a3c; color: #fff; padding: 14px; border: 0;
  border-radius: 7px }
</style><header>Larch and Lace</header>"""
SIGN_IN = SHOP + """<form onsubmit="event.preventDefault(); send()"><b>Sign in</b>
<label for="email">Email</label><input id="email" value="sam@example.com">
<label for="password">Password</label><input id="password" type="password">
<button>Sign in</button></form><script>
const send = () => {
  if (document.querySelector("#password").value == "%s") location.href = "/review";
};
</script>""" % PASSWORD
REVIEW = SHOP.replace("Sign in", "Review your order") + "<form><b>Welcome back, Sam</b></form>"

# Shows by its color what the keyboard has done to it: blue once the first field has an
# "a", lime when the second one gets the keyboard, and red when the first one does after that.
KEYS = """<!doctype html><title>keys</title><style>html { background: #fff }</style>
<input id="one"><input id="two"><script>
const [one, two] = document.querySelectorAll("input");
const color = value => document.documentElement.style.background = value;
one.focus();
one.oninput = () => { if (one.value == "a") color("blue"); };
two.onfocus = () => {
  color("lime");
  one.onfocus = () => color("red");
};
</script>"""

BUTTON = """<!doctype html><title>button</title>
<button style="position: absolute; inset: 0" onmousedown="textContent = 'pressed'">
not pressed</button>"""

# Counts what gets to it, and is blue after the first click.
COUNTS = """<!doctype html><title>counts</title>
<style>html { height: 100%; background: #fff }</style><script>
window.counts = { downs: 0, ups: 0, keys: "" };
onmousedown = () => { ++counts.downs; document.documentElement.style.background = "blue"; };
onmouseup = () => { ++counts.ups; };
onkeydown = event => { counts.keys += event.key; };
</script>"""

# Plays the tone that its address names, from a click on.
TONE = """<!doctype html><title>TONE</title>
<style>html { height: 100%%; background: #fff }</style><script>
onclick = () => {
  const context = new AudioContext();
  const tone = context.createOscillator();
  tone.frequency.value = %d;
  tone.connect(context.destination);
  tone.start();
  document.documentElement.style.background = "blue";
};
</script>"""

# Waits in the page until something is so, looking before each frame.
HELPERS = """window.until = test => new Promise(resolve => {
  const look = () => document.readyState !== "loading" && test()
    ? resolve(true) : requestAnimationFrame(look);
  look();
});
window.boxOf = selector => {
  const { x, y, width, height } = document.querySelector(selector).getBoundingClientRect();
  return { x, y, width, height };
};
// Keeps the messages of T1000 from the page for which |test| is true, until letGo().
window.hold = test => { window.isHeld = test; };
window.letGo = () => {
  window.isHeld = () => false;
  for (const hear of window.held.splice(0)) hear();
};
window.held = [];
window.isHeld = () => false;
window.WebSocket = class extends WebSocket {
  set onmessage(hear) {
    window.say = message => hear({ data: JSON.stringify(message) });
    super.onmessage = event => isHeld(event.data) ? held.push(() => hear(event)) : hear(event);
  }
};
window.isSeen = selector => {
  const element = document.querySelector(selector);
  return element.checkVisibility({ visibilityProperty: true });
};
// Hears what the viewer plays.
window.ear = null;
const connect = AudioNode.prototype.connect;
AudioNode.prototype.connect = function (target, ...more) {
  if (target instanceof AudioDestinationNode) {
    window.ear = new AnalyserNode(this.context, { fftSize: 8192, smoothingTimeConstant: 0 });
    connect.call(this, ear);
  }
  return connect.call(this, target, ...more);
};
// The loudest tone in Hz, or 0 in silence.
window.tone = () => {
  if (!ear || ear.context.state !== "running") return 0;
  const samples = new Float32Array(ear.fftSize);
  ear.getFloatTimeDomainData(samples);
  if (samples.every(sample => sample === 0)) return 0;
  const levels = new Float32Array(ear.frequencyBinCount);
  ear.getFloatFrequencyData(levels);
  return levels.indexOf(Math.max(...levels)) * ear.context.sampleRate / ear.fftSize;
};"""


class ViewerStoryTestCase(ViewerTestCase):
    def setUp(self):
        super().setUp()
        self.address = ("/account/sign-in?return_to=%2Fcheckout%2Freview%3Fcart%3D8841-2207"
                        "&step=2&utm_campaign=winter-boots-2026#password")
        self.server.pages[self.address.partition("#")[0]] = SIGN_IN
        self.server.pages["/review"] = REVIEW
        self.server.pages["/keys"] = KEYS
        self.server.pages["/button"] = BUTTON
        self.server.pages["/counts"] = COUNTS
        for tone in (440, 880):
            self.server.pages[f"/tone-{tone}"] = TONE % tone

    def serve_viewer(self, **more):
        return self.serve_api(api={"websocket": {"enabled": True, **more}})

    def link(self):
        return subprocess.run([os.environ["T1000"], "viewer"], env=self.environment, text=True,
                              capture_output=True, timeout=HANG_SECONDS,
                              check=True).stdout.strip()

    def open_viewer(self, link=None, size=(1280, 800), scheme="dark"):
        self.browser = Chromium(HANG_SECONDS)
        self.addCleanup(self.browser.close)
        self.resize(*size)
        self.browser.call("Emulation.setEmulatedMedia",
                          features=[{"name": "prefers-color-scheme", "value": scheme}])
        self.browser.call("Page.addScriptToEvaluateOnNewDocument", source=HELPERS)
        self.browser.call("Page.navigate", url=link or self.link())

    def resize(self, width, height):
        self.browser.call("Emulation.setDeviceMetricsOverride", width=width, height=height,
                          deviceScaleFactor=1, mobile=False)

    def until(self, test):
        self.assertTrue(self.browser.run(f"until(() => {test})"))

    def until_title(self, title):
        """The heading of the panel."""
        self.until(f"document.querySelector('#status h1')?.textContent === {json.dumps(title)}")

    def until_failure(self, start):
        self.until("document.querySelector('.failure').textContent"
                   f".startsWith({json.dumps(start)})")

    def text(self, selector):
        return self.browser.run(f"document.querySelector({json.dumps(selector)}).textContent")

    def seen(self, selector):
        return self.browser.run(f"isSeen({json.dumps(selector)})")

    def box(self, selector):
        return self.browser.run(f"boxOf({json.dumps(selector)})")

    def click_on(self, selector, count=1):
        box = self.box(selector)
        self.browser.click(box["x"] + box["width"] / 2, box["y"] + box["height"] / 2, count)

    def in_page(self, x, y):
        """Where the browser shows this place of the watched page, which is 1280x800."""
        box = self.box("canvas")
        return box["x"] + x * box["width"] / 1280, box["y"] + y * box["height"] / 800

    def click_in_page(self, x, y):
        self.browser.click(*self.in_page(x, y))

    def until_drawn(self, x, y, color):
        self.until(f"""(() => {{
            const canvas = document.querySelector("canvas");
            const at = [{x} * canvas.width / 1280, {y} * canvas.height / 800];
            const found = canvas.getContext("2d").getImageData(...at, 1, 1).data;
            return {list(color)}.every((part, i) => Math.abs(part - found[i]) < 12);
        }})()""")

    def type(self, text):
        for letter in text:
            self.browser.key(letter, "", letter)

    def focused(self):
        return self.browser.run("document.activeElement.className || "
                                "document.activeElement.id || document.activeElement.tagName")

    def visit(self, path, name=""):
        """An agent with this page in a session of this name."""
        agent = self.connect("agent")
        session = agent.call("session.open", name=name)["session"]
        tab = agent.call("tab.open", session=session)["tab"]
        agent.call("tab.goto", tab=tab, url=self.server.url(path))
        return agent, session, tab

    def assert_no_errors(self):
        # Asking brings the errors that are still on their way.
        self.assertEqual(self.text(".failure"), "")
        self.assertEqual(self.browser.errors, [])


GREEN = (47, 74, 60)
CHANGING = "Changing: not the address of this page"


class ViewerStoryTest(ViewerStoryTestCase):
    def test_a_person_types_a_password_that_the_agent_never_sees(self):
        service = self.serve_viewer()
        agent, session, tab = self.visit(self.address, "Order boots")
        agent.call("events.subscribe", prefixes=[""])
        self.open_viewer()
        self.until_title("The agent is working")
        self.assertEqual(self.browser.run("location.hash"), "")
        self.assertEqual(self.text("#menu option"), "Order boots / Sign in")
        self.until_drawn(20, 20, GREEN)
        self.assertEqual(self.browser.run("document.title"), "T1000")

        agent.call("help.ask", session=session, reason=REASON)
        self.until_title("The agent needs your help")
        self.assertEqual(self.browser.run("document.title"), "Help: Order boots - T1000")
        self.assertEqual(self.text("#status blockquote"), REASON)
        self.click_on(".help")
        self.until_title("You are helping")
        self.assertEqual(self.browser.run("document.title"), "T1000")
        self.assertFalse(self.browser.run("document.querySelector('.blindfold input').checked"))
        self.click_on(".blindfold")
        self.until("document.querySelector('.blindfold input').checked")
        self.assertEqual(self.text("#status .text"),
                         "The agent waits and sees nothing until you give back.")
        self.assert_fails("blindfolded", agent.call, "page.read", tab=tab)

        self.click_in_page(640, 493)
        self.until("isSeen('.hint')")
        self.type(PASSWORD)
        self.browser.key("Enter", "Enter", "\r")
        self.until("document.querySelector('#menu').textContent.includes('Review your order')")
        self.click_on(".give-back")
        self.until_title("The agent is working")

        self.assertEqual(agent.call("help.status", session=session)["state"], "given-back")
        page = agent.call("page.read", tab=tab)["text"]
        self.assertIn("Welcome back, Sam", page)
        known = json.dumps([page, agent.events, agent.call("events.read", session=session),
                            agent.call("help.status", session=session)])
        self.assertNotIn("moss", known)
        self.assertNotIn("larch-", known)
        self.assert_no_errors()
        self.assert_stops(service)

    def ask_for_help(self, path, reason="Click."):
        """An agent that waits, and a viewer that shows it."""
        agent, session, tab = self.visit(path, "Shop")
        agent.call("help.ask", session=session, reason=reason)
        self.open_viewer()
        self.until_title("The agent needs your help")
        return agent, session, tab

    def give_back(self, agent, session):
        self.click_on(".give-back")
        self.until_title("The agent is working")
        status = agent.call("help.status", session=session)
        self.assertEqual(status["state"], "given-back")
        return [action["event"] for action in status.get("actions", [])]

    def counts(self, agent, tab):
        return agent.call("page.run", tab=tab, script="counts")["value"]

    def test_the_buttons_say_who_helps_whom(self):
        service = self.serve_viewer()
        agent, session, _ = self.ask_for_help("/counts")
        self.assertEqual(self.text(".help"), "Help the agent")
        self.click_on(".help")
        self.until_title("You are helping")
        self.assertEqual(self.text(".give-back").strip(), "Give back to the agent")
        self.assertEqual(self.give_back(agent, session), [])
        self.assert_no_errors()
        self.assert_stops(service)

    def test_whoever_clicks_in_the_page_is_helping(self):
        service = self.serve_viewer()
        agent, session, tab = self.ask_for_help("/counts")
        self.until_drawn(640, 400, (255, 255, 255))
        # Looking around is no help.
        self.browser.mouse("mouseMoved", *self.in_page(300, 300))
        self.browser.mouse("mouseWheel", *self.in_page(300, 300), deltaX=0, deltaY=50)
        self.press("ControlLeft", "AltLeft", "ShiftLeft")
        self.assertEqual(agent.call("help.status", session=session)["state"], "waiting")
        self.assertFalse(self.seen(".give-back"))

        self.click_in_page(640, 400)
        self.until_title("You are helping")
        self.assertTrue(self.seen(".give-back"))
        self.assertFalse(self.seen(".help"))
        self.until_drawn(640, 400, (0, 0, 255))
        self.type("ab")
        self.assertEqual(self.give_back(agent, session), ["input.click", "input.type"])
        self.assertEqual(self.counts(agent, tab), {"downs": 1, "ups": 1, "keys": "ab"})
        self.assert_no_errors()

        # Without a request, they only use the page.
        self.click_in_page(640, 400)
        self.assertEqual(self.text("#status h1"), "The agent is working")
        self.assert_no_errors()
        self.assert_stops(service)

    def test_whoever_types_into_the_page_is_helping(self):
        service = self.serve_viewer()
        agent, session, tab = self.ask_for_help("/counts", "Type.")
        self.until_drawn(640, 400, (255, 255, 255))
        for part in ("menu", "help", "TEXTAREA"):
            self.press("Tab")
            self.assertEqual(self.focused(), part)
        self.assertEqual(agent.call("help.status", session=session)["state"], "waiting")
        self.type("abc")
        self.until_title("You are helping")
        self.assertEqual(self.focused(), "TEXTAREA")
        self.type("d")
        self.assertEqual(self.give_back(agent, session), ["input.type"])
        self.assertEqual(self.counts(agent, tab), {"downs": 0, "ups": 0, "keys": "abcd"})
        self.assert_no_errors()
        self.assert_stops(service)

    def test_only_the_first_of_two_people_helps(self):
        service = self.serve_viewer()
        agent, session, tab = self.ask_for_help("/counts")
        first = self.browser
        self.open_viewer(self.link())
        second = self.browser
        self.until_title("The agent needs your help")
        self.until_drawn(640, 400, (255, 255, 255))
        # The second one does not know yet that the first one has clicked.
        self.browser.run("hold(data => typeof data === 'string' && data.includes('help.taken'))")
        self.browser = first
        self.until_drawn(640, 400, (255, 255, 255))
        self.click_in_page(640, 400)
        self.until_title("You are helping")
        self.browser = second
        self.click_in_page(640, 400)
        self.until("document.querySelector('.help').ariaDisabled === 'false'")
        self.browser.run("letGo()")
        self.until_title("Somebody else is helping")
        self.assertTrue(self.browser.run("document.querySelector('textarea').disabled"))
        self.assertFalse(self.seen(".give-back"))
        self.assert_no_errors()
        self.browser = first
        self.assertEqual(self.text("#status h1"), "You are helping")
        self.give_back(agent, session)
        # Two people clicked, and each click got there once.
        self.assertEqual(self.counts(agent, tab)["downs"], 2)
        self.assert_no_errors()
        self.assert_stops(service)

    def test_a_click_arrives_when_the_request_has_just_been_withdrawn(self):
        service = self.serve_viewer()
        agent, session, tab = self.ask_for_help("/counts")
        self.until_drawn(640, 400, (255, 255, 255))
        self.browser.run(
            "hold(data => typeof data === 'string' && data.includes('help.withdrawn'))")
        agent.call("help.withdraw", session=session)
        self.click_in_page(640, 400)
        self.until_drawn(640, 400, (0, 0, 255))
        self.browser.run("letGo()")
        self.until_title("The agent no longer needs help")
        self.assertFalse(self.seen(".give-back"))
        self.assertEqual(self.counts(agent, tab), {"downs": 1, "ups": 1, "keys": ""})
        self.assert_no_errors()
        self.assert_stops(service)

    def test_shows_the_address_in_parts(self):
        service = self.serve_viewer()
        self.visit(self.address)
        self.open_viewer()
        self.until("isSeen('#address')")
        lines = self.browser.run("""[...document.querySelectorAll("dt")].map(
            name => [name.textContent, name.nextElementSibling.textContent])""")
        self.assertEqual(lines, [
            ["scheme", "http://"], ["host", "localhost"], ["domain", "none"],
            ["port", str(self.server.server_port)], ["path", "/account/sign-in"],
            ["query", "return_to=%2Fcheckout%2Freview%3Fcart%3D8841-2207"], ["", "step=2"],
            ["", "utm_campaign=winter-boots-2026"], ["fragment", "password"]])
        self.assertEqual(self.text("#address p"), "Address")
        self.assert_no_errors()
        self.assert_stops(service)

    def until_heard(self, tone):
        """Until this tone is all that is heard. 0: nothing."""
        self.until(f"Math.abs(tone() - {tone}) < 8")

    def assert_silent(self):
        """For much longer than it takes until something is heard."""
        self.assertTrue(self.browser.run("""(async () => {
            for (let i = 0; i < 60; ++i) {
              await new Promise(done => requestAnimationFrame(done));
              if (tone() !== 0) return false;
            }
            return true;
        })()"""))

    def is_sound_on(self):
        return self.browser.run("document.querySelector('#sound input').checked")

    def test_a_person_hears_the_tab_that_they_see(self):
        service = self.serve_viewer()
        agent, session, tab = self.visit("/tone-440", "Music")
        other = agent.call("tab.open", session=session)["tab"]
        agent.call("tab.goto", tab=other, url=self.server.url("/tone-880"))
        self.open_viewer()
        self.until_drawn(640, 400, (255, 255, 255))
        self.assertFalse(self.seen("#sound"))
        agent.call("page.click", tab=tab, x=640, y=400)
        agent.call("page.click", tab=other, x=640, y=400)
        self.until("isSeen('#sound')")
        self.assertTrue(self.is_sound_on())
        switch, label = self.box("#sound input"), self.box("#sound")
        self.assertEqual(label["x"], self.box("#menu")["x"])
        self.assertAlmostEqual(switch["y"] + switch["height"] / 2,
                               label["y"] + label["height"] / 2, delta=0.5)
        # Browsers want a click first. Any will do.
        self.assertEqual(self.browser.run("tone()"), 0)
        self.click_on("#status h1")
        self.until_heard(440)

        self.choose(other)
        self.until_heard(880)
        self.choose(tab)
        self.until_heard(440)
        self.click_on("#sound")
        self.until_heard(0)
        self.assertFalse(self.is_sound_on())
        self.click_on("#sound")
        self.until_heard(440)

        # What the person has chosen is kept.
        self.click_on("#sound")
        self.browser.call("Page.reload")
        self.until("isSeen('#sound')")
        self.assertFalse(self.is_sound_on())
        self.click_on("#status h1")
        self.assert_silent()
        self.click_on("#sound")
        self.until_heard(440)
        agent.call("tab.goto", tab=tab, url=self.server.url("/review"))
        self.until_heard(0)
        self.assertTrue(self.seen("#sound"))
        self.assert_no_errors()
        self.assert_stops(service)

    def press(self, *keys):
        """All of them together, and lets go of them."""
        bits = {"AltLeft": 1, "ControlLeft": 2, "ShiftLeft": 8}
        held = 0
        for kind, order in (("rawKeyDown", keys), ("keyUp", keys[::-1])):
            for code in order:
                held ^= bits.get(code, 0)
                self.browser.call("Input.dispatchKeyEvent", type=kind, code=code,
                                  key=code.removesuffix("Left"), modifiers=held)

    def test_the_keyboard_is_enough(self):
        service = self.serve_viewer()
        agent, session, tab = self.visit("/keys", "Keys")
        self.open_viewer()
        self.until_title("The agent is working")
        self.until_drawn(640, 600, (255, 255, 255))
        agent.call("help.ask", session=session, reason="Type.")
        self.until_title("The agent needs your help")
        self.press("Tab")
        self.assertEqual(self.focused(), "menu")
        self.press("Tab")
        self.assertEqual(self.focused(), "help")
        self.browser.key("Enter", "Enter", "\r")
        self.until_title("You are helping")
        # The button is gone, so the heading has the keyboard.
        self.assertEqual(self.focused(), "H1")
        self.press("Tab")
        self.browser.key(" ", "Space", " ")
        self.until("document.querySelector('.blindfold input').checked")
        self.browser.key(" ", "Space", " ")
        self.until("!document.querySelector('.blindfold input').checked")
        self.press("Tab")
        self.assertEqual(self.focused(), "give-back")
        self.assertFalse(self.seen(".hint"))
        self.press("Tab")
        self.assertEqual(self.focused(), "TEXTAREA")
        self.assertTrue(self.seen(".hint"))

        # Now Tab is for the page, and so is a shortcut with the same keys.
        self.type("a")
        self.until_drawn(640, 600, (0, 0, 255))
        self.press("Tab")
        self.until_drawn(640, 600, (0, 255, 0))
        self.press("ControlLeft", "AltLeft", "ShiftLeft", "KeyB")
        self.assertEqual(self.focused(), "TEXTAREA")
        self.press("ControlLeft", "AltLeft", "ShiftLeft")
        self.assertEqual(self.focused(), "H1")
        self.assertFalse(self.seen(".hint"))
        # A click beside the fields, so Tab begins again with the first one. If anything
        # were still held, it would do something else.
        self.click_in_page(640, 600)
        self.press("Tab")
        self.until_drawn(640, 600, (255, 0, 0))
        self.assert_no_errors()
        self.assert_stops(service)

    def test_says_when_there_is_no_session(self):
        service = self.serve_viewer()
        self.open_viewer()
        self.until_title("No session yet")
        self.assertFalse(self.seen("#menu"))
        self.assertFalse(self.seen("#address"))
        _, session, _ = self.visit("/review", "Late")
        self.until_title("The agent is working")
        self.connect("other").call("session.close", session=session)
        self.until_title("No session yet")
        self.assert_no_errors()
        self.assert_stops(service)

    def test_comes_back_after_the_connection_was_lost(self):
        token = self.home / "token"
        token.write_text("some+secret%20&more\n")
        service = self.serve_viewer(token_file=str(token))
        port = int(self.web_access()["url"].split(":")[2].split("/")[0])
        self.visit("/review", "Before")
        self.open_viewer()
        self.until_title("The agent is working")
        self.assert_stops(service)
        self.until_title("The connection is lost")
        self.assertTrue(self.browser.run("document.querySelector('textarea').disabled"))
        service = self.serve_viewer(token_file=str(token), port=port)
        self.until_title("No session yet")
        self.visit("/review", "After")
        self.until("document.querySelector('#menu').textContent.startsWith('After')")
        self.until_drawn(20, 20, GREEN)
        self.assert_no_errors()
        self.assert_stops(service)

    def test_shows_nothing_old_after_a_refusal(self):
        service = self.serve_viewer()
        port = int(self.web_access()["url"].split(":")[2].split("/")[0])
        self.visit(self.address, "Before")
        self.open_viewer()
        self.until_title("The agent is working")
        self.until_drawn(20, 20, GREEN)
        self.assert_stops(service)
        service = self.serve_viewer(port=port)  # With another token.
        self.until_title("This link does not work")
        self.assertFalse(self.seen("#menu") or self.seen("#address"))
        self.until_drawn(20, 20, (0, 0, 0, 0))
        self.assert_no_errors()
        self.assert_stops(service)

    def test_says_how_to_get_a_link_that_works(self):
        service = self.serve_viewer()
        page = self.link().partition("#")[0]
        for link in (page, page + "#token=wrong"):
            with self.subTest(link):
                self.open_viewer(link)
                self.until_title("This link does not work")
                self.assertEqual(self.text(".command").split(),
                                 "Run t1000 viewer and open the link it prints.".split())
                self.assertTrue(self.seen(".command"))
                self.assert_no_errors()
        self.assert_stops(service)

    def test_says_who_else_helps_and_when_nobody_has_to(self):
        service = self.serve_viewer()
        agent, session, _ = self.visit("/review", "Shared")
        agent.call("help.ask", session=session, reason="Look.")
        self.open_viewer()
        self.until_title("The agent needs your help")
        other = self.connect("other", "person")
        other.call("help.take", session=session)
        self.until_title("Somebody else is helping")
        self.assertTrue(self.browser.run("document.querySelector('textarea').disabled"))
        self.assertFalse(self.seen(".give-back"))
        other.close()
        self.until_title("The agent needs your help")
        self.click_on(".help")
        self.until_title("You are helping")
        agent.call("help.withdraw", session=session)
        self.until_title("The agent no longer needs help")
        self.assert_no_errors()
        self.assert_stops(service)

    def test_says_when_the_page_has_crashed(self):
        service = self.serve_viewer()
        agent, _, tab = self.visit("/review", "Broken")
        self.open_viewer()
        self.until_title("The agent is working")
        self.until_drawn(20, 20, GREEN)
        self.assertFalse(self.seen(".message"))
        self.crash(service, agent, tab)
        self.until("isSeen('.message')")
        self.assertEqual(self.text(".message h2"), "This page has crashed")
        self.assertFalse(self.seen("canvas"))
        agent.call("tab.goto", tab=tab, url=self.server.url("/review"))
        self.until("!isSeen('.message')")
        self.assert_no_errors()
        self.assert_stops(service)

    def crash(self, service, agent, tab):
        """T1000 only hears of a crash while the page loads something."""
        # Alloy 0.1.0 has another name for some of them, see docs/DEVELOPMENT.md, and T1000
        # then tells nobody.
        for _ in range(20):
            self.server.held.clear()
            agent.start("tab.goto", tab=tab, url=self.server.url("/held"))
            self.assertTrue(self.server.held.wait(HANG_SECONDS))
            self.end_renderers(service)
            with self.assertRaises(T1000Error) as raised:
                agent.finish()
            if raised.exception.code == "crashed":
                return
            self.assertEqual(raised.exception.code, "aborted")
        self.fail("every crash was called aborted")

    def test_shows_what_happened_before_it_came(self):
        service = self.serve_viewer()
        agent, _, tab = self.visit("/review", "Broken")
        self.crash(service, agent, tab)
        self.open_viewer()
        self.until("isSeen('.message')")
        with self.assertRaises(T1000Error):
            agent.call("tab.goto", tab=tab, url=f"http://localhost:{free_port()}/")
        self.until("!isSeen('.message')")
        self.until("document.querySelector('.text').textContent"
                   ".startsWith('The last address did not load.')")
        # Once the picture of the page about it is there.
        self.until("document.querySelector('#address > p').textContent"
                   " === 'Last address asked for'")
        self.assert_no_errors()
        self.assert_stops(service)

    def stop_drawing(self):
        """The next pictures never get to the screen."""
        self.browser.run("window.createImageBitmap = () => new Promise(() => {}); null")

    def test_does_not_give_back_when_input_got_lost(self):
        service = self.serve_viewer()
        agent, session, tab = self.visit("/keys", "Quick")
        agent.call("help.ask", session=session, reason="Click.")
        self.open_viewer()
        self.until_title("The agent needs your help")
        self.until_drawn(640, 600, (255, 255, 255))
        self.click_on(".help")
        self.until_title("You are helping")
        self.stop_drawing()
        self.connect("other", "person").call("tab.goto", tab=tab, url=self.server.url("/review"))
        self.click_in_page(640, 400)
        # Nobody has read anything between the two halves of a double-click.
        self.click_on(".give-back", count=2)
        self.until_failure("Not given back. The page changed at that moment")
        self.assertEqual(self.text("#status h1"), "You are helping")
        self.assertEqual(agent.call("help.status", session=session)["state"], "taken")
        # Now they know, and it is up to them.
        self.click_on(".give-back")
        self.until_title("The agent is working")
        self.assertEqual(agent.call("help.status", session=session)["state"], "given-back")
        self.assert_no_errors()
        self.assert_stops(service)

    def test_does_not_give_back_when_the_tab_was_gone(self):
        service = self.serve_viewer()
        agent, session, tab = self.visit("/keys", "Quick")
        agent.call("help.ask", session=session, reason="Click.")
        self.open_viewer()
        self.until_title("The agent needs your help")
        self.until_drawn(640, 600, (255, 255, 255))
        self.click_on(".help")
        self.until_title("You are helping")
        # The person clicks before they see that the tab is gone.
        self.browser.run("hold(() => true)")
        self.connect("other", "person").call("tab.close", tab=tab)
        self.click_in_page(640, 400)
        self.click_on(".give-back")
        self.browser.run("letGo()")
        self.until_failure("Not given back. The page was not there at that moment")
        self.assertEqual(agent.call("help.status", session=session)["state"], "taken")
        self.click_on(".give-back")
        self.until_title("The agent is working")
        self.assertEqual(agent.call("help.status", session=session)["state"], "given-back")
        self.assert_no_errors()
        self.assert_stops(service)

    def test_giving_back_one_request_does_not_end_the_next(self):
        service = self.serve_viewer()
        agent, session, _ = self.visit("/review", "Again")
        agent.call("help.ask", session=session, reason="First.")
        self.open_viewer()
        self.until_title("The agent needs your help")
        self.click_on(".help")
        self.until_title("You are helping")
        # Only the answers are late, so the page still waits for its first question.
        self.browser.run("hold(data => typeof data === 'string' && 'id' in JSON.parse(data))")
        self.click_on(".give-back")
        self.until("document.querySelector('.give-back').ariaDisabled === 'true'")
        agent.call("help.withdraw", session=session)
        agent.call("blindfold.on", session=session)
        agent.call("help.ask", session=session, reason="Second.")
        self.until("document.querySelector('blockquote').textContent === 'Second.'")
        self.click_on(".help")
        self.browser.run("letGo()")
        self.until("document.querySelector('.help').ariaDisabled === 'false'")
        status = agent.call("help.status", session=session)
        self.assertEqual((status["state"], status["request"]), ("waiting", 2))
        self.assertEqual(agent.call("session.list")["sessions"][0]["blindfold"], True)
        self.click_on(".help")
        self.until_title("You are helping")
        self.click_on(".give-back")
        self.until_title("The agent is working")
        self.assertEqual(agent.call("help.status", session=session)["state"], "given-back")
        self.assert_no_errors()
        self.assert_stops(service)

    def until_address(self, path, title="Address"):
        self.until(f"""[...document.querySelectorAll("dt")].some(name =>
            name.textContent === "path" && name.nextElementSibling.textContent
                === {json.dumps(path)})
            && document.querySelector("#address > p").textContent === {json.dumps(title)}""")

    def test_says_when_the_address_is_not_that_of_the_picture(self):
        service = self.serve_viewer()
        agent, _, tab = self.visit("/review")
        self.open_viewer()
        self.until_drawn(20, 20, GREEN)
        self.until_address("/review")
        # The new picture is late.
        self.browser.run("hold(data => typeof data !== 'string')")
        agent.call("tab.goto", tab=tab, url=self.server.url("/keys"))
        self.until_address("/keys", CHANGING)
        self.browser.run("getSelection().selectAllChildren(document.querySelector('dd'))")
        self.browser.run("letGo()")
        self.until_address("/keys")
        self.assertEqual(self.browser.run("String(getSelection())"), "http://")
        # The new address is late.
        self.browser.run("hold(data => typeof data === 'string')")
        agent.call("tab.goto", tab=tab, url=self.server.url("/review"))
        self.until_drawn(20, 20, GREEN)
        self.until_address("/keys", CHANGING)
        self.browser.run("letGo()")
        self.until_address("/review")
        # Some news are lost, until there is another list.
        self.browser.run("hold(data => typeof data === 'string')")
        self.browser.run("""say({ jsonrpc: "2.0", method: "event",
            params: { name: "events.dropped", data: { count: 1 } } })""")
        self.until_address("/review", CHANGING)
        self.assertFalse(self.browser.run("document.querySelector('textarea').disabled"))
        self.browser.run("letGo()")
        self.until_address("/review")
        self.assert_no_errors()
        self.assert_stops(service)

    def test_knows_the_address_behind_a_link(self):
        self.server.pages["/link"] = """<!doctype html><title>link</title>
            <a href="/keys" style="position: absolute; inset: 0">Go</a>"""
        service = self.serve_viewer()
        _, _, tab = self.visit("/link")
        self.open_viewer()
        self.until_address("/link")
        self.until_drawn(640, 600, (255, 255, 255))
        self.browser.run("hold(data => typeof data !== 'string')")
        self.click_in_page(640, 400)
        self.until_address("/keys", CHANGING)
        self.browser.run("letGo()")
        self.until_address("/keys")
        # And the way back.
        self.connect("other", "person").call("tab.back", tab=tab)
        self.until_address("/link")
        self.assert_no_errors()
        self.assert_stops(service)

    def test_knows_the_address_behind_a_redirect(self):
        self.server.redirects = {"/old": "/older", "/older": "/review"}
        service = self.serve_viewer()
        agent, _, tab = self.visit("/keys")
        self.open_viewer()
        self.until_address("/keys")
        agent.call("tab.goto", tab=tab, url=self.server.url("/old"))
        self.until_address("/review")
        self.until_drawn(20, 20, GREEN)
        self.assert_no_errors()
        self.assert_stops(service)

    def test_knows_the_address_while_the_page_still_loads(self):
        self.server.pages["/slow"] = """<!doctype html><title>slow</title>
            <style>html { background: #2f4a3c }</style><img src="/held">"""
        self.server.redirects = {"/old": "/slow"}
        service = self.serve_viewer()
        agent, _, tab = self.visit("/keys")
        self.open_viewer()
        self.until_address("/keys")
        # What is there after a redirect is told when it has loaded.
        for path, title in (("/slow", "Last address asked for"), ("/old", CHANGING)):
            with self.subTest(path):
                self.server.held.clear()
                self.server.release.clear()
                agent.start("tab.goto", tab=tab, url=self.server.url(path))
                self.assertTrue(self.server.held.wait(HANG_SECONDS))
                self.until_drawn(20, 20, GREEN)
                self.until_address(path, title)
                self.server.release.set()
                agent.finish()
                self.until_address("/slow")
                agent.call("tab.goto", tab=tab, url=self.server.url("/keys"))
                self.until_address("/keys")
        self.assert_no_errors()
        self.assert_stops(service)

    def test_does_not_click_on_a_page_that_nobody_has_seen(self):
        service = self.serve_viewer()
        agent, _, tab = self.visit("/keys", "Quick")
        self.open_viewer()
        self.until_title("The agent is working")
        self.until_drawn(640, 600, (255, 255, 255))
        self.stop_drawing()
        agent.call("tab.goto", tab=tab, url=self.server.url("/button"))
        self.until("document.querySelector('#menu').textContent.includes('button')")
        # Without letting go, which would fail for itself.
        x, y = self.in_page(640, 400)
        self.browser.mouse("mousePressed", x, y, button="left", clickCount=1)
        self.until_failure("The page changed at that moment")
        self.assertIn("not pressed", agent.call("page.read", tab=tab)["text"])
        # Who goes on has seen it.
        self.type("a")
        self.assertEqual(self.text(".failure"), "")
        self.assert_no_errors()
        self.assert_stops(service)

    def test_shows_an_address_in_one_piece_without_the_list(self):
        service = self.serve_viewer()
        self.visit("/review")
        self.open_viewer()
        # As if the list had not come at first.
        self.browser.call("Page.addScriptToEvaluateOnNewDocument", source="""
            const real = window.fetch;
            window.fetch = () => Promise.reject(new TypeError("Failed to fetch"));
            window.repair = () => { window.fetch = real; };""")
        self.browser.call("Page.reload")
        address = self.server.url("/review")
        self.until("document.querySelector('dt')?.textContent === 'address'")
        self.assertEqual(self.text("dd"), address)
        self.browser.run("repair()")
        self.until("document.querySelector('dt').textContent === 'scheme'")
        self.assert_no_errors()
        self.assert_stops(service)

    def test_forgets_the_picture_when_another_session_is_chosen_without_a_connection(self):
        service = self.serve_viewer()
        self.visit("/review", "First")
        _, _, tab = self.visit("/keys", "Second")
        self.open_viewer()
        self.until_title("The agent is working")
        self.until_drawn(20, 20, GREEN)
        self.assert_stops(service)
        self.until_title("The connection is lost")
        self.choose(tab)
        self.until_drawn(20, 20, (0, 0, 0, 0))
        self.assert_no_errors()

    def choose(self, tab):
        self.browser.run(f"""(() => {{
            const menu = document.querySelector("#menu");
            menu.value = {json.dumps(tab)};
            menu.dispatchEvent(new Event("change"));
        }})()""")

    def test_offers_other_sessions(self):
        service = self.serve_viewer()
        self.visit("/review", "First")
        self.open_viewer()
        self.until_title("The agent is working")
        agent, session, tab = self.visit("/keys", "Second")
        agent.call("help.ask", session=session, reason="Type.")
        self.until("document.title === 'Help: Second - T1000'")
        self.until("document.querySelector('#elsewhere').textContent"
                   " === 'Help is wanted in: Second'")
        self.assertEqual(self.text("#status h1"), "The agent is working")
        self.choose(tab)
        self.until_title("The agent needs your help")
        self.until_drawn(640, 600, (255, 255, 255))
        self.assertEqual(self.text("#elsewhere"), "")
        self.assert_no_errors()
        self.assert_stops(service)


# Whether the dialog itself has the keyboard, and no button or field in it.
IN_DIALOG = "document.activeElement.matches('[role=alertdialog]')"


class DialogStoryTest(ViewerStoryTestCase):
    def test_a_person_answers_what_the_page_asks(self):
        self.server.pages["/asks"] = """<!doctype html><title>asks</title>
<button style="position: absolute; inset: 0; width: 100%; height: 100%;
background: blue; border: 0" onclick="const name = prompt(
'<img src=x onerror=alert(1)>\\nYour name?', 'Ann');
document.documentElement.style.background = name == 'Ann B' ? 'lime' : 'red'; this.remove()">Ask"""
        self.serve_viewer()
        agent, _, tab = self.visit("/asks", "shop")
        self.open_viewer()
        self.until_title("The agent is working")
        self.assertFalse(self.seen("#dialog"))
        self.until_drawn(100, 100, (0, 0, 255))
        self.click_in_page(640, 400)
        self.until("isSeen('#dialog')")
        self.assertEqual(self.text("#dialog h2"), f"{self.server.url('')} says")
        self.assertEqual(self.text("#dialog .text"),
                         "<img src=x onerror=alert(1)>\nYour name?")
        self.assertEqual(self.browser.run("document.querySelectorAll('#dialog img').length"), 0)
        self.assertEqual(self.browser.run("document.querySelector('#dialog input').value"),
                         "Ann")
        self.assert_fails("dialog-open", agent.call, "page.read", tab=tab)
        self.assertTrue(self.browser.run(IN_DIALOG))
        self.click_on("#dialog input")
        self.browser.key("End", "End")
        self.type(" B")
        self.click_on("#dialog .yes")
        self.until("!isSeen('#dialog')")
        self.assertEqual(self.focused(), "TEXTAREA")
        self.until_drawn(640, 400, (0, 255, 0))
        self.assert_no_errors()

        # A viewer that comes later sees it, too. Here the agent answers.
        asked = agent.call("page.run", tab=tab, script="confirm('Sure?')")
        self.assertEqual(asked["dialog"]["text"], "Sure?")
        self.open_viewer()
        self.until("isSeen('#dialog .no')")
        self.assertFalse(self.seen("#dialog input"))
        agent.call("dialog.answer", tab=tab, accept=False)
        self.until("!isSeen('#dialog')")
        self.assert_no_errors()

    def test_whoever_answers_the_page_is_helping(self):
        self.serve_viewer()
        agent, session, tab = self.visit("/button", "shop")
        agent.call("page.run", tab=tab, script="window.said = confirm('Sure?')")
        agent.call("help.ask", session=session, reason="Answer it.")
        self.open_viewer()
        self.until("isSeen('#dialog')")
        self.until_title("The agent needs your help")
        self.click_on("#dialog .yes")
        self.until_title("You are helping")
        self.until("!isSeen('#dialog')")
        self.click_on(".give-back")
        self.until_title("The agent is working")
        self.assertEqual(agent.call("help.status", session=session)["state"], "given-back")
        self.assertTrue(agent.call("page.run", tab=tab, script="said")["value"])
        self.assert_no_errors()

    def test_does_not_give_back_when_a_dialog_got_what_was_typed(self):
        self.server.pages["/login"] = """<!doctype html><title>login</title>
<style>* { margin: 0 } input { width: 100vw; height: 100vh; border: 0; background: blue }</style>
<input type=password oninput="if (value === 'abc') setTimeout(() => alert('Update now!'))">"""
        self.serve_viewer()
        agent, session, tab = self.visit("/login", "shop")
        agent.call("help.ask", session=session, reason="Log in.")
        self.open_viewer()
        self.until_title("The agent needs your help")
        self.until_drawn(640, 400, (0, 0, 255))
        self.click_on(".help")
        self.until_title("You are helping")
        self.click_in_page(640, 400)
        self.type("abc")
        self.until("isSeen('#dialog')")
        self.assertTrue(self.browser.run(IN_DIALOG))
        self.type("def")
        self.until_failure("The page opened a dialog")
        self.click_on("#dialog .yes")
        self.until("!isSeen('#dialog')")
        self.click_on(".give-back")
        self.until_failure("Not given back. The page opened a dialog")
        self.assertIsNotNone(agent.call("session.list")["sessions"][0]["help"])
        self.click_on(".give-back")
        self.until_title("The agent is working")


    def test_an_answer_is_for_what_the_person_saw(self):
        self.serve_viewer()
        agent, _, tab = self.visit("/button", "shop")
        self.open_viewer()
        self.until_title("The agent is working")
        self.browser.run("document.querySelector('#menu').focus()")
        first = agent.call("page.run", tab=tab, script="window.said = [confirm('One?'), "
                           "confirm('Two?'), prompt('Three?', 'x'.repeat(100000))]")["dialog"]
        self.until("isSeen('#dialog')")
        self.assertEqual(self.focused(), "menu")
        # The next dialog comes while the button is down.
        box = self.box("#dialog .yes")
        middle = box["x"] + box["width"] / 2, box["y"] + box["height"] / 2
        self.browser.mouse("mousePressed", *middle, button="left", clickCount=1)
        agent.call("dialog.answer", tab=tab, dialog=first["dialog"], accept=False)
        self.until("document.querySelector('#dialog .text').textContent === 'Two?'")
        self.browser.mouse("mouseReleased", *middle, button="left", clickCount=1)
        self.assertEqual(self.text("#dialog .text"), "Two?")
        self.click_on("#dialog .yes")
        self.until("document.querySelector('#dialog .text').textContent === 'Three?'")
        self.click_on("#dialog .yes")
        self.until("!isSeen('#dialog')")
        self.assertEqual(self.focused(), "menu")
        said = agent.call("page.run", tab=tab, script="[...said.slice(0, 2), said[2].length]")
        self.assertEqual(said["value"], [False, True, 100000])
        self.assert_no_errors()


# Says which keys have reached it.
PRIVATE = """<!doctype html><title>Orders</title><h1>Orders of Ann</h1><p id=keys>no keys</p>
<script>onkeydown = event => { keys.textContent = `got ${event.key}`; }</script>"""
# Whether the login box itself has the keyboard, and no button or field in it.
IN_LOGIN = "document.activeElement.matches('#login > [role=dialog]')"
FIELDS = "[...document.querySelectorAll('#login input')].map(({ value }) => value)"


class LoginStoryTest(ViewerStoryTestCase):
    def setUp(self):
        super().setUp()
        self.server.pages["/orders"] = PRIVATE
        self.server.logins["/orders"] = ("Shop", "ann-larch:hunter2moss")

    def sign_in(self, user, password):
        self.click_on("#login .user")
        self.type(user)
        self.browser.key("Enter", "Enter", "\r")
        self.type(password)
        self.browser.key("Enter", "Enter", "\r")

    def test_a_person_signs_in_for_an_agent(self):
        self.serve_viewer()
        agent, session, tab = self.visit("/button", "shop")
        agent.call("events.subscribe", prefixes=[""])
        self.open_viewer()
        self.until_title("The agent is working")
        self.assertFalse(self.seen("#login"))
        self.assert_fails("login-needed", agent.call, "tab.goto", tab=tab,
                          url=self.server.url("/orders"))
        agent.call("help.ask", session=session, reason="Sign in to the shop.")
        self.until("isSeen('#login')")
        self.assertEqual(self.text("#login h2"),
                         f"{self.server.url('')} wants a user name and a password")
        self.assertEqual(self.text("#login .text"), 'It calls this place "Shop".')
        self.assertEqual(self.text("#login .warning"), "")
        self.assertEqual(self.browser.run("document.querySelector('#login .password').type"),
                         "password")
        self.until_title("The agent needs your help")
        self.click_on(".help")
        self.until_title("You are helping")

        self.sign_in("ann-larch", "wrong-moss")
        self.until("document.querySelector('#login .wrong').textContent.includes('Try again')")
        self.assertTrue(self.seen("#login"))
        self.assertEqual(self.browser.run(FIELDS), ["ann-larch", ""])
        self.assertEqual(self.text(".failure"), "")
        self.type("hunter2moss")
        self.click_on("#login .yes")
        self.until("!isSeen('#login')")
        # Whoever types on does not type into the page.
        self.assertNotEqual(self.focused(), "TEXTAREA")
        self.type("moss")
        self.assertEqual(self.browser.run(FIELDS), ["", ""])
        self.until("document.querySelector('#menu').textContent.includes('Orders')")
        self.assertNotIn("hunter2moss", self.browser.run("document.documentElement.outerHTML"))
        self.click_on(".give-back")
        self.until_title("The agent is working")

        page = agent.call("page.read", tab=tab)["text"]
        self.assertIn("Orders of Ann", page)
        self.assertIn("no keys", page)
        events = agent.call("events.read", session=session)
        self.assertIn("input.login", json.dumps(events))
        known = json.dumps([page, agent.events, events, agent.call("session.list"),
                            agent.call("help.status", session=session)])
        self.assertNotIn("moss", known)
        self.assertNotIn("larch", known)
        self.assert_no_errors()

    def test_whoever_signs_in_is_helping(self):
        self.serve_viewer()
        agent, session, tab = self.visit("/counts", "shop")
        self.assert_fails("login-needed", agent.call, "tab.goto", tab=tab,
                          url=self.server.url("/orders"))
        self.open_viewer()
        self.until("isSeen('#login')")
        self.until_drawn(20, 20, (255, 255, 255))
        self.click_on("#login .no")
        self.until("!isSeen('#login')")
        agent.call("help.ask", session=session, reason="Sign in.")
        self.until_title("The agent needs your help")
        # They have cancelled it before. Who begins to help gets another chance.
        self.click_in_page(640, 400)
        self.until_title("You are helping")
        self.until("isSeen('#login')")
        self.click_on(".give-back")
        self.until_title("The agent is working")

        agent.call("help.ask", session=session, reason="Sign in now.")
        self.until_title("The agent needs your help")
        self.assertTrue(self.seen("#login"))
        self.sign_in("ann-larch", "hunter2moss")
        self.until_title("You are helping")
        self.until("document.querySelector('#menu').textContent.includes('Orders')")
        self.click_on(".give-back")
        self.until_title("The agent is working")
        self.assertIn("Orders of Ann", agent.call("page.read", tab=tab)["text"])
        self.assert_no_errors()

    def test_what_was_typed_for_the_page_does_not_get_into_it(self):
        self.server.pages["/search"] = """<!doctype html><title>search</title>
<style>* { margin: 0 } input { width: 100vw; height: 100vh; border: 0; background: blue }</style>
<input oninput="if (value === 'abc') setTimeout(() => location.href = '/orders')">"""
        self.serve_viewer()
        self.visit("/search", "shop")
        self.open_viewer()
        self.until_title("The agent is working")
        self.until_drawn(640, 400, (0, 0, 255))
        self.click_in_page(640, 400)
        self.type("abc")
        self.until("isSeen('#login')")
        self.assertTrue(self.browser.run(IN_LOGIN))
        self.assertFalse(self.seen(".hint"), "keys do not go to the page")
        self.type("def")
        self.assertEqual(self.browser.run(FIELDS), ["", ""])
        self.until_failure("The page wanted a login")

    def test_a_person_may_cancel_and_come_back_to_it(self):
        self.serve_viewer()
        agent, session, tab = self.visit("/button", "shop")
        self.assert_fails("login-needed", agent.call, "tab.goto", tab=tab,
                          url=self.server.url("/orders"))
        self.open_viewer()
        self.until("isSeen('#login')")
        self.click_on("#login .password")
        self.type("half")
        self.click_on("#login .no")
        self.until("!isSeen('#login')")
        self.assertEqual(self.browser.run(FIELDS), ["", ""])
        self.assertFalse(self.browser.run("document.querySelector('#page textarea').disabled"))
        agent.call("help.ask", session=session, reason="Sign in.")
        self.until_title("The agent needs your help")
        self.assertFalse(self.seen("#login"))
        # The box does not wait for T1000 to say that they are helping.
        # Pictures come as bytes.
        self.browser.run("hold(data => typeof data === 'string' && data.includes('help.taken'))")
        self.click_on(".help")
        self.until("isSeen('#login')")
        self.assertFalse(self.seen(".give-back"))
        self.browser.run("letGo()")
        self.until_title("You are helping")
        self.assertTrue(self.seen("#login"))
        # The agent goes elsewhere once it has the page again, and nothing is left.
        self.click_on(".give-back")
        self.until_title("The agent is working")
        agent.call("tab.goto", tab=tab, url=self.server.url("/button"))
        self.until("!isSeen('#login')")
        self.assert_no_errors()


class CertificateStoryTest(ViewerStoryTestCase):
    def test_a_person_sees_that_a_certificate_is_not_trusted(self):
        file, _ = make_certificate(self.home / "certificate", "localhost")
        secure = SecureServer(file)
        threading.Thread(target=secure.serve_forever, daemon=True).start()
        self.addCleanup(secure.server_close)
        self.addCleanup(secure.shutdown)
        # For a moment the picture can still be that of the page before, and then there is none.
        note = "Certificate not trusted, accepted by the rule localhost"
        shows_note = ("isSeen('#address .certificate') && document.querySelector("
                      f"'#address .certificate').textContent === {json.dumps(note)}")
        self.serve_viewer()
        agent, _, tab = self.visit("/review", "shop")
        self.open_viewer()
        self.until("isSeen('#address')")
        self.assertFalse(self.seen("#address .certificate"))
        agent.call("tab.goto", tab=tab, url=secure.url("localhost"))
        self.until(shows_note)
        self.assert_no_errors()
        self.open_viewer()  # Another one, which has missed that.
        self.until(shows_note)
        agent.call("tab.goto", tab=tab, url=self.server.url("/review"))
        self.until("!isSeen('#address .certificate')")
        self.assert_no_errors()


class LayoutTest(ViewerStoryTestCase):
    def check_layout(self):
        # Without the bar for scrolling.
        width = self.browser.run("document.documentElement.clientWidth")
        page, frame, panel, hint = (self.box(name) for name in
                                    ("#page", ".frame", "#panel", ".hint"))
        # Everything is in the window, and nothing scrolls sideways.
        self.assertEqual(self.browser.run("document.documentElement.scrollWidth"), width)
        for box in (page, frame, panel, hint):
            self.assertGreaterEqual(box["x"], 0)
            self.assertLessEqual(box["x"] + box["width"], width + 0.5)
        # The picture has the shape of the page, and fills the frame.
        self.assertAlmostEqual(frame["width"] / frame["height"], 1280 / 800, delta=0.01)
        self.assertEqual(self.box("canvas"), frame)
        # In the middle, with the line of text right below it.
        middle = page["x"] + page["width"] / 2
        self.assertAlmostEqual(frame["x"] + frame["width"] / 2, middle, delta=0.5)
        self.assertAlmostEqual(hint["x"] + hint["width"] / 2, middle, delta=0.5)
        self.assertAlmostEqual(frame["y"] + frame["height"] / 2,
                               page["y"] + page["height"] / 2, delta=0.5)
        self.assertAlmostEqual(hint["y"], frame["y"] + frame["height"], delta=0.5)
        self.assertLessEqual(hint["y"] + hint["height"], page["y"] + page["height"])
        return page, frame, panel

    def test_uses_the_window(self):
        service = self.serve_viewer()
        agent, session, tab = self.visit(self.address, "Order boots")
        agent.call("help.ask", session=session, reason=REASON)
        self.open_viewer()
        self.until_title("The agent needs your help")
        self.until_drawn(20, 20, GREEN)
        for size in ((1280, 800), (1920, 1080), (1100, 420)):
            with self.subTest(size):
                self.resize(*size)
                self.until_sharp()
                page, frame, panel = self.check_layout()
                self.assertEqual((panel["width"], panel["height"]), (356, size[1]))
                self.assertEqual(page["width"] + panel["width"], size[0])
                # As large as fits: to the edge in one direction.
                room = (page["width"] - 40, page["height"] - 40 - 64)
                self.assertTrue(abs(frame["width"] - room[0]) < 1 or
                                abs(frame["height"] - room[1]) < 1, (frame, room))
        self.resize(420, 800)
        page, frame, panel = self.check_layout()
        self.assertAlmostEqual(frame["width"], page["width"] - 40, delta=0.5)
        self.assertEqual((panel["x"], panel["width"]), (0, page["width"]))
        self.assertAlmostEqual(panel["y"], page["y"] + page["height"], delta=0.5)
        # What needs the person is there without scrolling.
        button = self.box(".help")
        self.assertLessEqual(button["y"] + button["height"], 800)
        self.assert_no_errors()
        self.assert_stops(service)

    def until_sharp(self):
        """Until the picture on the screen has the size it is shown in."""
        self.until("""Math.abs(document.querySelector("canvas").width - Math.min(1280,
            document.querySelector(".frame").clientWidth * devicePixelRatio)) <= 1""")

    def test_a_still_page_is_sharp_at_every_size(self):
        service = self.serve_viewer()
        self.visit("/review")  # Nothing moves there, not even a cursor.
        self.open_viewer(size=(420, 800))
        self.until_title("The agent is working")
        self.until_drawn(20, 20, GREEN)
        self.until_sharp()
        for sizes in ([(1920, 1080)], [(420, 800)], [(1920, 1080)],
                      # Each while the picture for the one before is still on its way.
                      [(420, 800), (900, 700), (1280, 800), (500, 800), (1920, 1080)],
                      [(1920, 1080), (1000, 700), (1920, 1080), (700, 900)]):
            for size in sizes:
                self.resize(*size)
                self.browser.run("new Promise(done => requestAnimationFrame(() => done()))")
            self.until_sharp()
        # Other screens. Only together with another size: the browser does not tell the
        # page when nothing but this setting changes.
        for density, width in ((1.5, 710), (1, 700), (1.25, 640)):
            self.browser.call("Emulation.setDeviceMetricsOverride", width=width, height=900,
                              deviceScaleFactor=density, mobile=False)
            self.until(f"devicePixelRatio === {density}")
            self.until_sharp()
        self.assert_no_errors()
        self.assert_stops(service)

    def test_the_parts_of_the_panel_line_up(self):
        service = self.serve_viewer()
        agent, session, _ = self.visit(self.address, "Order boots")
        agent.call("help.ask", session=session, reason=REASON)
        self.open_viewer()
        self.until_title("The agent needs your help")
        self.click_on(".help")
        self.until_title("You are helping")
        self.until("isSeen('#address')")
        # One left and one right edge for all.
        for part in ("#menu", "blockquote", ".give-back", "#address"):
            box = self.box(part)
            self.assertEqual((box["x"], box["width"]), (943, 319), part)
        edges = self.browser.run("""[...document.querySelectorAll("dt")].map(name => [
            name.getBoundingClientRect().right,
            name.nextElementSibling.getBoundingClientRect().left,
            name.getBoundingClientRect().top - name.nextElementSibling.getBoundingClientRect().top,
        ])""")
        self.assertEqual(edges, [[1005, 1017, 0]] * 9)
        switch, label = self.box(".blindfold input"), self.box(".blindfold")
        self.assertAlmostEqual(switch["y"] + switch["height"] / 2,
                               label["y"] + label["height"] / 2, delta=0.5)
        self.assert_no_errors()
        self.assert_stops(service)

    def test_takes_the_shape_of_the_page(self):
        service = self.serve_viewer()
        agent, _, tab = self.visit("/review")
        agent.call("tab.resize", tab=tab, width=400, height=800)
        self.open_viewer()
        self.until("boxOf('.frame').width < boxOf('.frame').height")
        for size in ((1280, 800), (420, 800)):
            self.resize(*size)
            frame, page = self.box(".frame"), self.box("#page")
            self.assertAlmostEqual(frame["width"] / frame["height"], 0.5, delta=0.01)
            self.assertLessEqual(frame["height"], page["height"])
        self.assert_no_errors()
        self.assert_stops(service)

    def test_follows_the_colors_of_the_system(self):
        service = self.serve_viewer()
        self.open_viewer()
        self.until_title("No session yet")
        for scheme, color in (("dark", "rgb(21, 24, 23)"), ("light", "rgb(233, 236, 238)")):
            self.browser.call("Emulation.setEmulatedMedia",
                              features=[{"name": "prefers-color-scheme", "value": scheme}])
            self.assertEqual(self.browser.run("getComputedStyle(document.body).backgroundColor"),
                             color)
        self.assert_no_errors()
        self.assert_stops(service)


if __name__ == "__main__":
    unittest.main()
