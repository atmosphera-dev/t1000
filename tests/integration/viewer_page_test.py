# SPDX-FileCopyrightText: 2026 Alex Indigo
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Uses the modules of the viewer in a real browser, with a real T1000.

The page is tests/viewer/page. For the variables see serve_test.py and chromium.py.
"""
from http.server import SimpleHTTPRequestHandler, ThreadingHTTPServer
import json
import os
from pathlib import Path
import socket
import subprocess
import threading
import unittest
from urllib.parse import quote

from check_test import HANG_SECONDS
from chromium import Chromium
from viewer_test import FORM, ViewerTestCase

ROOT = Path(__file__).parents[2]
FOLDERS = {"viewer": ROOT / "viewer", "tests": ROOT / "tests/viewer"}
# What the viewer can do without: anything from elsewhere, and scripts in the page.
POLICY = "default-src 'none'; script-src 'self'; style-src 'self'; connect-src ws:"
BLACK, BLUE, LIME, RED, YELLOW = (1, 2, 3), (0, 0, 255), (0, 255, 0), (255, 0, 0), (255, 255, 0)


class Files(SimpleHTTPRequestHandler):
    extensions_map = {".html": "text/html", ".css": "text/css", ".js": "text/javascript",
                      ".mjs": "text/javascript"}

    def translate_path(self, path):
        folder, _, rest = path.partition("?")[0].lstrip("/").partition("/")
        return str(FOLDERS.get(folder, ROOT / "missing") / rest)

    def end_headers(self):
        self.send_header("Content-Security-Policy", POLICY)
        super().end_headers()

    def log_message(self, *arguments):
        pass


def free_port():
    with socket.socket() as probe:
        probe.bind(("127.0.0.1", 0))
        return probe.getsockname()[1]


class ViewerPageTest(ViewerTestCase):
    def setUp(self):
        super().setUp()
        self.files = ThreadingHTTPServer(("127.0.0.1", 0), Files)
        threading.Thread(target=self.files.serve_forever, daemon=True).start()
        self.addCleanup(self.files.server_close)
        self.addCleanup(self.files.shutdown)
        self.origin = f"http://localhost:{self.files.server_port}"
        self.server.pages["/form?next=%2Fhome%3Fa%3D1&empty="] = FORM

    def serve_viewer(self, **more):
        return self.serve_api(api={"websocket": {"enabled": True, "origins": [self.origin],
                                                 **more}})

    def open_viewer(self):
        access = self.web_access()
        self.browser = Chromium(HANG_SECONDS)
        self.addCleanup(self.browser.close)
        self.browser.call("Page.navigate", url=f"{self.origin}/tests/page/index.html"
                          f"?api={quote(access['url'])}#token={quote(access['token'], safe='')}")
        self.browser.run("""new Promise(resolve => {
            if (window.viewer) resolve(); else addEventListener("load", () => resolve());
        })""")

    def wait(self, test):
        """Until this JavaScript is true of the page's |viewer|."""
        self.assertTrue(self.browser.run(f"viewer.until(viewer => {test})"))

    def wait_for_color(self, color, x=20, y=20):
        # A JPEG is not exact.
        self.wait(f"""viewer.shown && {json.dumps(color)}.every(
            (part, i) => Math.abs(part - viewer.colorAt({x}, {y})[i]) < 12)""")

    def place(self, x, y):
        """Where the browser shows this place of the watched page, once it shows that."""
        self.wait("viewer.shown")
        place = self.browser.run(f"viewer.placeOf({x}, {y})")
        return place["x"], place["y"]

    def lines(self, element):
        return self.browser.run(
            f"[...document.getElementById('{element}').children].map(e => e.textContent)")

    def ask(self, path, reason):
        """An agent who wants help with this page."""
        agent = self.connect("agent")
        session, tab = self.show(agent, path)
        agent.call("help.ask", session=session, reason=reason, seconds=0)
        return agent, session, tab

    def take(self):
        self.browser.click_on("take")
        self.wait("viewer.state.sessions[0].control.isMine")

    def assert_no_errors(self):
        # Asking brings the errors that are still on their way.
        self.assertEqual(self.browser.run("viewer.failures"), [])
        self.assertEqual(self.browser.errors, [])

    def test_a_person_takes_control(self):
        service = self.serve_viewer()
        agent, session, _ = self.ask("/form?next=%2Fhome%3Fa%3D1&empty=",
                                     "<b>Greet</b> the world.")
        self.open_viewer()
        self.wait("viewer.state.isKnown")
        self.assertEqual(self.browser.run("location.hash"), "")
        self.assertEqual(self.lines("sessions"), [": <b>Greet</b> the world."])
        self.assertEqual(self.lines("address"),
                         ["localhost", "/form", "next = %2Fhome%3Fa%3D1", "empty = "])
        self.wait_for_color(BLACK)

        # Without the request, nothing is passed on.
        self.browser.click(*self.place(400, 120))
        self.take()
        self.assertEqual(agent.call("help.status", session=session)["state"], "taken")
        self.browser.click(*self.place(400, 120))
        self.wait_for_color(BLUE)
        self.browser.click(*self.place(400, 120), count=2)
        self.wait_for_color(YELLOW)
        self.browser.click(*self.place(590, 230))
        self.browser.key("H", "KeyH", "H")
        self.browser.key("\u00e9", "Digit2", "\u00e9")
        self.browser.compose("llo ")
        self.browser.paste("W\u00f6rld")
        self.wait_for_color(LIME)
        self.browser.key("Enter", "Enter", "\r")
        self.browser.click_on("give")
        self.wait("viewer.state.sessions[0].control === null")
        self.wait_for_color(RED)

        given = agent.call("help.status", session=session)
        self.assertEqual(given["state"], "given")
        done = [(action["event"], action.get("text") or action.get("keys") or
                 action.get("count")) for action in given["actions"]
                if action["event"].startswith("input.")]
        self.assertEqual(done, [
            ("input.click", None), ("input.click", None), ("input.click", "2"),
            ("input.click", None), ("input.type", "H\u00e9llo "),
            ("input.paste", "W\u00f6rld"), ("input.press", "Enter")])
        self.assert_no_errors()
        self.assert_stops(service)

    def test_a_blindfold_ends_when_control_is_given(self):
        service = self.serve_viewer()
        self.server.pages["/form"] = FORM
        agent, _, tab = self.ask("/form", "Log in.")
        self.open_viewer()
        self.wait("viewer.state.isKnown")
        self.take()
        for turn, expected in (("on", "true"), ("off", "false"), ("on", "true")):
            self.browser.click_on(f"blindfold-{turn}")
            self.wait(f"viewer.state.sessions[0].blindfold === {expected}")
        self.assert_fails("blindfolded", agent.call, "page.read", tab=tab)
        self.browser.click(*self.place(400, 120))
        self.wait_for_color(BLUE)
        self.browser.click_on("give")
        self.wait("!viewer.state.sessions[0].blindfold && !viewer.state.sessions[0].control")
        agent.call("page.read", tab=tab)
        self.assert_no_errors()
        self.assert_stops(service)

    def test_scrolls_and_lets_go(self):
        self.server.pages["/tall"] = """<!doctype html><style>
            html { background: rgb(1, 2, 3) } body { height: 5000px }
            </style><script>
            const color = value => document.documentElement.style.background = value;
            onmousedown = () => color("blue");
            onmouseup = () => color("lime");
            onscroll = () => { if (scrollY == 400) color("red"); };
            </script>"""
        service = self.serve_viewer()
        self.ask("/tall", "Look around.")
        self.open_viewer()
        self.wait("viewer.state.isKnown")
        self.take()
        self.wait_for_color(BLACK)
        # The browser shows 1280 pixels of the page on 480.
        self.browser.mouse("mouseWheel", *self.place(640, 400), deltaX=0, deltaY=150)
        self.wait_for_color(RED)
        x, y = self.place(640, 400)
        self.browser.mouse("mousePressed", x, y, button="left", clickCount=1)
        self.wait_for_color(BLUE)
        self.browser.run("document.activeElement.blur()")
        self.wait_for_color(LIME)
        self.assert_no_errors()
        self.assert_stops(service)

    def test_follows_the_tab_to_its_end(self):
        service = self.serve_viewer()
        agent = self.connect("agent")
        session, tab = self.show(agent, "/color")
        self.open_viewer()
        self.wait("viewer.shown")
        agent.call("tab.resize", tab=tab, width=400, height=800)
        self.wait("viewer.shown.pageWidth === 400 && viewer.shown.pageHeight === 800")
        self.assertEqual(self.browser.run("[surface.width, surface.height]"), [400, 800])
        # The page is still, and comes again all the same.
        self.browser.run("viewer.setLimits({ maxHeight: 200 })")
        self.wait("viewer.shown.width === 100 && viewer.shown.height === 200")
        self.assertEqual(self.browser.run("viewer.shown.pageHeight"), 800)
        agent.call("tab.close", tab=tab)
        self.wait("viewer.ended.length && viewer.state.sessions[0].tabs.length === 0")
        self.assertEqual(self.browser.run("viewer.ended"), [tab])
        agent.call("session.close", session=session)
        self.wait("viewer.state.sessions.length === 0")
        self.assert_no_errors()
        self.assert_stops(service)

    def test_comes_back_after_t1000_was_gone(self):
        token = self.home / "token"
        token.write_text("some+secret%20&more\n")
        fixed = {"port": free_port(), "token_file": str(token)}
        service = self.serve_viewer(**fixed)
        self.show(self.connect("agent"), "/color")
        self.open_viewer()
        self.wait("viewer.shown")
        self.assert_stops(service)
        self.wait("viewer.state.connection === 'lost'")
        self.assertEqual(self.browser.run("viewer.state.sessions.length"), 1)

        service = self.serve_viewer(**fixed)
        self.wait("viewer.state.isKnown && viewer.state.sessions.length === 0")
        self.browser.run("viewer.shown = null")
        self.show(self.connect("agent"), "/color")
        self.wait("viewer.shown")
        self.assert_no_errors()
        self.assert_stops(service)

    def test_t1000_serves_the_viewer(self):
        # Without the origin of the test's own server.
        service = self.serve_api(api={"websocket": {"enabled": True}})
        link = subprocess.run([os.environ["T1000"], "viewer"], env=self.environment, text=True,
                              capture_output=True, timeout=HANG_SECONDS, check=True).stdout.strip()
        access = self.web_access()
        origin = access["url"].replace("ws:", "http:").removesuffix("/api")
        self.assertEqual(link, f"{origin}/#token={access['token']}")
        browser = Chromium(HANG_SECONDS)
        self.addCleanup(browser.close)

        def load(url):
            browser.call("Page.navigate", url=url)
            browser.run("""new Promise(resolve => {
                if (document.readyState === "complete") resolve();
                else addEventListener("load", () => resolve());
            })""")

        load(link)
        self.assertEqual(browser.run("document.querySelectorAll('#panel, #page').length"), 2)
        # Its icons, by the rules that T1000 gives the page, with the sizes that it names.
        icons = browser.run("""Promise.all([...document.querySelectorAll("link[rel=icon]")]
            .map(async link => {
                const image = new Image();
                image.src = link.href;
                await image.decode();
                return [link.sizes.value, `${image.naturalWidth}x${image.naturalHeight}`];
            }))""")
        self.assertEqual(icons, [[size, size] for size in ("16x16", "32x32", "192x192")])
        # Every module there is, by the same rules.
        names = sorted(path.name for path in (ROOT / "viewer").glob("*.js"))
        browser.run(f"""Promise.all({json.dumps(names)}.map(name => import("/" + name)))
            .then(() => null)""")
        connect = """(async () => {
            const { Connection, takeToken } = await import("/connection.js");
            const { readSuffixes, registrableDomain } = await import("/suffixes.js");
            const list = await (await fetch("/public_suffix_list.dat")).text();
            const connection = new Connection({
              url: `ws://${location.host}/api`,
              token: takeToken(location, history, sessionStorage),
              name: "viewer",
            });
            connection.open();
            const state = await new Promise(resolve => {
              connection.listen({ changed: resolve });
            });
            connection.close();
            return [state, location.hash,
                    registrableDomain("www.example.co.uk", readSuffixes(list))];
        })()"""
        self.assertEqual(browser.run(connect), ["open", "", "example.co.uk"])
        # Loaded again, it still knows the token. Another tab does not.
        load(f"{origin}/")
        self.assertEqual(browser.run(connect), ["open", "", "example.co.uk"])
        browser.run("sessionStorage.clear()")
        self.assertEqual(browser.run(connect), ["refused", "", "example.co.uk"])
        self.assertEqual(browser.errors, [])
        self.assert_stops(service)

    def test_says_that_the_token_is_wrong(self):
        service = self.serve_viewer()
        access = self.web_access()
        self.web_access = lambda: {**access, "token": "wrong"}
        self.open_viewer()
        self.wait("viewer.state.connection === 'refused'")
        self.assertEqual(self.browser.run("viewer.state.problem.code"), "wrong-token")
        self.assert_no_errors()
        self.assert_stops(service)


if __name__ == "__main__":
    unittest.main()
