# SPDX-FileCopyrightText: 2026 Alex Indigo
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Uses the public API of `t1000 serve` with the client from docs/examples.

For the variables see serve_test.py.
"""
import json
import os
from pathlib import Path
import re
import signal
import socket
import struct
import subprocess
import sys
import threading
import time
import unittest

import hints
import serve_test
from check_test import HANG_SECONDS, TITLE
from mcp_client import McpAgent

EXAMPLES = Path(__file__).parents[2] / "docs/examples"
sys.path.insert(0, str(EXAMPLES))
from t1000_client import Client, LocalSocket, T1000Error  # noqa: E402
from web_client import Refused, WebSocket  # noqa: E402

EXAMPLE = [sys.executable, "-B", str(EXAMPLES / "t1000_client.py")]
AS_ROOT = ["sudo", "-n"]
CODE_MODE_EXAMPLE = (
    "const {session} = await tools.t1000.session_open({}); "
    "const {tab} = await tools.t1000.tab_open({session}); "
    "return await tools.t1000.tab_goto({tab, url, read: true});")


def can_be_root():
    try:
        return subprocess.run([*AS_ROOT, "true"], capture_output=True).returncode == 0
    except FileNotFoundError:
        return False


def sockets_of(pid):
    """The sockets that this process has open, or None if it has gone."""
    try:
        links = list(Path(f"/proc/{pid}/fd").iterdir())
    except (FileNotFoundError, ProcessLookupError):
        return None
    sockets = set()
    for link in links:
        try:
            target = os.readlink(link)
        except (FileNotFoundError, ProcessLookupError):
            continue  # It has been closed meanwhile.
        if target.startswith("socket:"):
            sockets.add(target)
    return sockets


class ApiTestCase(serve_test.ServiceTestCase):
    """Serves the public API and connects to it."""

    def api_socket(self):
        return self.runtime / "t1000/api.sock"

    def serve_api(self, **config):
        service = self.serve("--config", self.write_config({"mcp": {"enabled": False},
                                                            **config}))
        service.wait_for(serve_test.READY)
        return service

    def connect(self, name="test", kind="agent"):
        carrier = LocalSocket(str(self.api_socket()))
        carrier.socket.settimeout(HANG_SECONDS)
        client = Client(carrier, name, kind)
        self.addCleanup(client.close)
        return client

    def web_access(self):
        return json.loads((self.runtime / "t1000/api.json").read_text())

    def connect_web(self, name="web", **headers):
        access = self.web_access()
        client = Client(WebSocket(access["url"], HANG_SECONDS, **headers), name, "person",
                        token=access["token"])
        self.addCleanup(client.close)
        return client

    def open_tab(self, client):
        session = client.call("session.open")["session"]
        return session, client.call("tab.open", session=session)["tab"]

    def assert_fails(self, code, call, *arguments, **parameters):
        with self.assertRaises(T1000Error) as raised:
            call(*arguments, **parameters)
        self.assertEqual(raised.exception.code, code)

    def assert_closed(self, client):
        with self.assertRaises(ConnectionError):
            client.carrier.receive()


class ApiTest(ApiTestCase):
    def test_stopping_with_a_first_session_still_starting_leaves_no_guest(self):
        service = self.serve_api()
        client = self.connect()
        watcher = self.connect("watcher")
        client.start("session.open")
        # This round trip is behind session.open on the core, but does not wait
        # for its guest or the private trial to finish.
        self.assertEqual(len(watcher.call("session.list")["sessions"]), 1)
        self.assert_stops(service)

    def test_first_sessions_wait_for_a_private_card_trial(self):
        service = self.serve_api(api={"websocket": {"enabled": True}})
        viewer = self.connect_web()
        viewer.call("events.subscribe", prefixes=["session.", "tab."])
        self.assertEqual(viewer.call("session.list"), {"sessions": []})
        clients = [self.connect(f"first-{n}") for n in range(3)]
        for client in clients:
            client.start("session.open")
        sessions = [client.finish()["session"] for client in clients]
        self.assertEqual({item["session"] for item in
                          viewer.call("session.list")["sessions"]}, set(sessions))
        for client, session in zip(clients, sessions):
            tab = client.call("tab.open", session=session)["tab"]
            self.assertEqual(client.call("tab.goto", tab=tab, url=self.server.url("/")),
                             {"status": 200, "title": TITLE})
            self.assertTrue(client.call("page.screenshot", tab=tab))
            client.call("session.close", session=session)
        self.assertEqual(viewer.call("session.list"), {"sessions": []})
        for event in viewer.events:
            if "session" in event["data"]:
                self.assertIn(event["data"]["session"], sessions)
        if serve_test.WITH_RECORDER:
            self.assertEqual(clients[0].call("recording.list")["recordings"], [])
        self.assertEqual(self.guests(), {}, "the private trial left a guest")
        self.assert_stops(service)

    def events_until_the_end(self, client):
        events = [client.next_event()]
        while events[-1]["name"] != "session.ended":
            events.append(client.next_event())
        return events

    def test_a_program_uses_a_session(self):
        service = self.serve_api()
        client = self.connect("program")
        self.assertEqual(client.hello["version"], 0)
        self.assertEqual(client.hello["caller"], "program #1")
        person = self.connect("viewer", "person")
        for one in (client, person):
            one.call("events.subscribe", prefixes=["session.ended", "tab."])
        session, tab = self.open_tab(client)
        self.assertEqual(client.call("tab.goto", tab=tab, url=self.server.url("/")),
                         {"status": 200, "title": TITLE})
        self.assert_fails("unknown-tab", client.call, "tab.close", tab="none")
        self.assert_fails("bad-parameters", client.call, "tab.close")
        self.assert_fails("unknown-command", client.call, "tab.fly")
        self.assertEqual(client.call("session.close", session=session), {"forced": False})
        events = self.events_until_the_end(client)
        self.assertEqual([event["name"] for event in events[:-1]],
                         ["tab.opened", "tab.address", "tab.title", "tab.address"])
        for event, asked in ((events[1], True), (events[3], False)):
            self.assertEqual(event["data"], {"session": session, "tab": tab,
                                             "url": self.server.url("/"), "asked": asked})
        # A person also hears which page it is, as soon as T1000 knows that.
        addresses = [event["data"] for event in self.events_until_the_end(person)
                     if event["name"] == "tab.address"]
        self.assertNotIn("document", addresses[0])
        self.assertEqual({address["url"] for address in addresses}, {self.server.url("/")})
        self.assertEqual(len({address["document"] for address in addresses[1:]
                              if "document" in address}), 1)
        event = events[-1]
        self.assertEqual(event["data"]["session"], session)
        self.assertEqual(event["data"]["reason"], "closed")
        self.assert_stops(service)

    def test_default_parts_join_to_one_complete_read(self):
        self.server.pages["/parts"] = "<!doctype html><title>Parts</title>" + "".join(
            (f"<h2>Section {i}</h2>" if i % 40 == 0 else "") +
            f"<p>Paragraph {i}: {'tea ' * 20}</p>" for i in range(400))
        service = self.serve_api()
        client = self.connect()
        session, tab = self.open_tab(client)
        client.call("tab.goto", tab=tab, url=self.server.url("/parts"))

        def lines(text):
            return [line for line in text.splitlines() if re.match(r"^\s*- ", line)]

        whole = lines(client.call("page.read", tab=tab, full=True,
                                  characters=1_000_000)["text"])
        answer = client.call("page.read", tab=tab, full=True)
        joined, previous, parts = [], 0, 0
        while True:
            parts += 1
            self.assertNotIn("changes", answer)
            joined.extend(lines(answer["text"]))
            hint = re.search(r"from: (\d+)", answer.get("read_on", ""))
            if not hint:
                break
            following = int(hint[1])
            self.assertGreater(following, previous)
            previous = following
            answer = client.call("page.read", **{"tab": tab, "from": following})
        self.assertGreater(parts, 1)
        self.assertEqual(joined, whole)
        client.call("session.close", session=session)
        self.assert_stops(service)

    def test_continuation_uses_protocol_names_without_changing_page_words(self):
        self.server.pages["/words"] = (
            "<!doctype html><title>Words</title><p>page.read session.open</p>" +
            "".join(f"<p>Paragraph {i}</p>" for i in range(30)) +
            "<h2>page.read session.open</h2><p>Last</p>")
        service = self.serve_api()
        client = self.connect()
        session, tab = self.open_tab(client)
        client.call("tab.goto", tab=tab, url=self.server.url("/words"))
        answer = client.call("page.read", tab=tab, characters=60)
        self.assertGreaterEqual(answer["text"].count("page.read session.open"), 2)
        self.assertNotIn("Read on with", answer["text"])
        hint = answer["read_on"]
        following = re.search(r"from: (\d+)", hint)
        self.assertIsNotNone(following, hint)
        self.assertEqual(int(following[1]), 3)
        self.assertIn(f'page.read({{tab: "{tab}", from: {following[1]}}})', hint)
        self.assertNotIn("page_read", hint)
        continued = client.call("page.read", **{
            "tab": tab, "from": int(following[1]), "characters": 60})
        self.assertIn("- text: Paragraph 1", continued["text"])
        whole = client.call("page.read", tab=tab, full=True, characters=10000)
        self.assertNotIn("read_on", whole)
        self.assertIn("page.read session.open", whole["text"])
        client.call("session.close", session=session)
        self.assert_stops(service)

    def test_old_references_explain_history_and_reload(self):
        self.server.pages["/before"] = "<!doctype html><title>Before</title><button>Before</button>"
        self.server.pages["/after"] = "<!doctype html><title>After</title><button>After</button>"
        service = self.serve_api()
        client = self.connect()
        session, tab = self.open_tab(client)
        client.call("tab.goto", tab=tab, url=self.server.url("/before"))
        client.call("page.read", tab=tab)
        client.call("tab.goto", tab=tab, url=self.server.url("/after"))
        for command, why in (("tab.back", "another page and back"),
                             ("tab.forward", "gone forward"),
                             ("tab.reload", "reloaded")):
            text = client.call("page.read", tab=tab, full=True)["text"]
            ref = re.search(r'button "[^"]+" \[ref=(e\d+)\]', text)[1]
            moved = client.call(command, tab=tab)
            self.assertIn("references from before", moved["note"])
            with self.assertRaises(T1000Error) as raised:
                client.call("page.act", tab=tab, ref=ref, action="press")
            self.assertEqual(raised.exception.code, "stale-reference")
            self.assertIn(why, str(raised.exception))
        client.call("session.close", session=session)
        self.assert_stops(service)

    def test_a_navigation_hint_and_wait_without_a_tab(self):
        self.server.pages["/link"] = """<!doctype html><title>Before</title>
<a href="/held">Next</a>"""
        self.server.pages["/held"] = "<!doctype html><title>After</title><p>Arrived</p>"
        service = self.serve_api()
        client = self.connect()
        session, tab = self.open_tab(client)
        text = client.call("tab.goto", tab=tab, url=self.server.url("/link"),
                           read=True)["text"]
        ref = re.search(r'link "Next" \[ref=(e\d+)\]', text)[1]
        pressed = client.call("page.act", tab=tab, ref=ref, action="press")
        self.assertTrue(self.server.held.wait(HANG_SECONDS))
        self.assertEqual(pressed["note"], 'The tab is loading another page. '
                         'Use wait with until "loaded", then page.read.')
        self.assertNotIn("Arrived", client.call("page.read", tab=tab)["text"])
        self.assert_fails("timeout", client.call, "wait", until="loaded", seconds=0)
        client.start("wait", until="loaded")
        # A following call on the same connection is a barrier, not a delay:
        # the held load must not answer the wait before this call answers.
        client.start("session.list")
        barrier = client.last_id
        while not client.answers:
            client.receive()
        self.assertEqual(client.answers[0]["id"], barrier)
        self.assertEqual(client.finish()["sessions"][0]["session"], session)
        self.assertFalse(client.answers)
        self.assertFalse(self.server.release.is_set())
        self.server.release.set()
        self.assertEqual(client.finish()["loaded"], True)
        self.assertIn("Arrived", client.call("page.read", tab=tab)["text"])
        client.call("session.close", session=session)
        self.assert_stops(service)

    def test_private_help_hides_before_the_request_and_waits_for_give_back(self):
        self.server.pages["/private-help"] = """<!doctype html><title>Private</title>
<label>Name <input></label>"""
        self.server.pages["/done"] = "<!doctype html><title>Done</title><p>Finished</p>"
        service = self.serve_api()
        agent = self.connect("agent")
        person = self.connect("person", "person")
        watcher = self.connect("watcher")
        person.call("events.subscribe", prefixes=["help.asked"])
        session, tab = self.open_tab(agent)
        agent.call("tab.goto", tab=tab, url=self.server.url("/private-help"))
        agent.start("help.ask", session=session, reason="Enter your name.",
                    private=True)
        self.assertEqual(person.next_event()["name"], "help.asked")
        self.assertTrue(person.call("session.list")["sessions"][0]["blindfold"])
        person.call("control.take", session=session)
        text = person.call("page.read", tab=tab)["text"]
        ref = re.search(r'textbox "Name" \[ref=(e\d+)\]', text)[1]
        secret = "private-name-not-for-the-agent"
        person.call("page.act", tab=tab, ref=ref, action="set-value", value=secret)
        self.assert_fails("blindfolded", watcher.call, "page.read", tab=tab)
        person.call("tab.goto", tab=tab, url=self.server.url("/done"))
        person.call("control.give", session=session)
        given = agent.finish()
        self.assertEqual(given["state"], "given")
        self.assertNotIn("actions", given)
        self.assertNotIn(secret, json.dumps(given))
        self.assertIn("Finished", agent.call("page.read", tab=tab)["text"])
        agent.call("session.close", session=session)
        self.assert_stops(service)

    def test_a_read_after_an_action_has_what_the_action_brings(self):
        self.server.pages["/asks"] = """<!doctype html><title>asks</title><p>Before</p>
<button onclick="fetch('/held').then(answer => answer.text()).then(() => {
  document.querySelector('p').textContent = 'Arrived' })">Ask</button>"""
        service = self.serve_api()
        client = self.connect()
        _, tab = self.open_tab(client)
        text = client.call("tab.goto", tab=tab, url=self.server.url("/asks"), read=True)["text"]
        ref = re.search(r'button "Ask" \[ref=(e\d+)\]', text)[1]

        def answer():
            self.server.held.wait(HANG_SECONDS)
            time.sleep(.6)  # A page that is quiet for so long seems to have ended.
            self.server.release.set()

        threading.Thread(target=answer, daemon=True).start()
        read = client.call("page.act", tab=tab, ref=ref, action="press", read=True)
        self.assertIn("Arrived", read["text"])
        # Whoever looks at the requests after that still gets all there is.
        client.call("network.list", tab=tab)
        client.call("tab.reload", tab=tab)
        page = client.call("network.list", tab=tab)["requests"][0]["request"]
        body = client.call("network.read", tab=tab, request=page, part="received")
        self.assertIn("Before", body["text"])
        self.assert_stops(service)

    def test_a_frame_that_clears_its_site_ends_nothing(self):
        # Up to Alloy 0.3.8 it ended the session, as on most pages of MDN.
        self.server.files["/clears"] = ("text/html", b"<!doctype html><p>It is clean",
                                        {"Clear-Site-Data": '"*"'})
        other = self.server.url("/clears").replace("localhost", "127.0.0.1")
        self.server.pages["/around"] = (
            f"<!doctype html><title>around</title><p>Around<iframe src='{other}'></iframe>")
        service = self.serve_api()
        client = self.connect()
        session = client.call("session.open")["session"]
        tab = client.call("tab.open", session=session)["tab"]
        for _ in range(3):
            client.call("tab.goto", tab=tab, url=self.server.url("/around"))
            client.call("wait", tab=tab, until="element", text="It is clean")
        self.assertEqual(client.call("session.list")["sessions"][0]["state"], "open")
        self.assertIn("Around", client.call("page.read", tab=tab, full=True)["text"])
        self.assert_stops(service)

    def test_the_example_hears_why_it_was_refused(self):
        path = str(self.home / "refusing.sock")
        with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as listening:
            listening.bind(path)
            listening.listen()
            carrier = LocalSocket(path)
            self.addCleanup(carrier.close)
            refusal = json.dumps({"id": None, "error": {
                "code": -32000, "message": "No.", "data": {"code": "wrong-user"}}}).encode()
            connection, _ = listening.accept()
            connection.sendall(struct.pack(">I", len(refusal)) + refusal)
            connection.close()  # Before the client has said anything.
        self.assert_fails("wrong-user", Client, carrier)

    def test_the_example_keeps_an_answer_that_comes_before_an_event(self):
        service = self.serve_api()
        client = self.connect()
        client.call("events.subscribe", prefixes=["caller."])
        client.start("session.list")
        other = self.connect("other")
        # The answer has come by now, and has to be read before the event.
        other.close()
        self.assertEqual(client.next_event()["data"]["label"], other.hello["caller"])
        self.assertEqual(client.finish(), {"sessions": []})
        self.assert_stops(service)

    def test_the_document_names_every_command(self):
        service = self.serve_api()
        document = (EXAMPLES.parent / "PUBLIC-API.md").read_text()
        for command in self.connect().call("command.list")["commands"]:
            self.assertIn(f"| `{command['name']}` |", document)
        self.assert_stops(service)

    def test_hints_name_only_what_exists(self):
        service = self.serve_api()
        commands = self.connect().call("command.list")["commands"]
        self.assert_stops(service)
        self.assert_core_hints(commands)

    def assert_core_hints(self, commands):
        """The same complete native corpus/uses contract for both private fixtures."""
        uses = 0
        document = (EXAMPLES.parent / "PUBLIC-API.md").read_text()
        sentences = list(hints.sentences())
        self.assertGreater(len(sentences), 100)
        for file, text in sentences:
            with self.subTest(file=file, text=text):
                hints.check_core(text, commands, document)
                uses += len(list(hints.uses_in(text, [command["name"] for command in commands])))
        self.assertGreater(uses, 5)
        return len(sentences), uses

    def assert_page_text_result(self, result, tab):
        """Page content stays text even when a separate JSON metadata block precedes it."""
        self.assertFalse(result.get("isError", False), result)
        self.assertNotIn("structuredContent", result)
        texts = [part["text"] for part in result["content"] if part["type"] == "text"]
        self.assertTrue(texts)
        for metadata in texts[:-1]:
            self.assertTrue(metadata.startswith("{"), metadata)
            self.assertIsInstance(json.loads(metadata), dict)
        page = texts[-1]
        self.assertTrue(page.startswith(f"Page: {json.dumps(TITLE, ensure_ascii=False)}\n"), page)
        self.assertIn(f"Tab: {tab}, viewport ", page)
        self.assertIn("Hello", page)
        with self.assertRaises(json.JSONDecodeError):
            json.loads("\n".join(texts))

    @unittest.skipUnless(serve_test.WITH_RUST, "built without the Rust MCP plugin")
    def test_code_mode_guidance_matches_real_result_shapes(self):
        service = self.serve_api(mcp={"enabled": True})
        agent = McpAgent(json.loads(self.access_file().read_text()))
        opened = agent.send("tools/call", name="session_open", arguments={})
        self.assertFalse(opened.get("isError", False), opened)
        session = opened["structuredContent"]["session"]
        self.assertTrue(session.startswith("s-"), session)
        try:
            opened = agent.send("tools/call", name="tab_open", arguments={"session": session})
            self.assertFalse(opened.get("isError", False), opened)
            tab = opened["structuredContent"]["tab"]
            self.assertTrue(tab.startswith("t-"), tab)
            url = self.server.url("/")
            opened = agent.send("tools/call", name="tab_open",
                                arguments={"session": session, "url": url, "read": True})
            metadata = json.loads(opened["content"][0]["text"])
            self.assertEqual(metadata["status"], 200)
            self.assert_page_text_result(opened, metadata["tab"])
            went = agent.send("tools/call", name="tab_goto",
                              arguments={"tab": tab, "url": url, "read": True})
            metadata = json.loads(went["content"][0]["text"])
            self.assertEqual(metadata["status"], 200)
            self.assert_page_text_result(went, tab)
            read = agent.send("tools/call", name="page_read",
                              arguments={"tab": tab, "full": True})
            self.assert_page_text_result(read, tab)
            # Both saved handles remain usable after the page-text calls.
            self.assertEqual(agent.result("session_list")["sessions"][0]["session"], session)
            self.assertFalse(agent.send("tools/call", name="tab_close",
                                        arguments={"tab": tab}).get("isError", False))
            print("Five real Code Mode response contracts observed; saved handles reused",
                  flush=True)
            instructions = agent.initialized["instructions"]
            self.assertEqual(instructions, (hints.SOURCES / hints.INSTRUCTIONS).read_text())
            guide = (EXAMPLES.parent / "AGENTS-GUIDE.md").read_text()
            for document, text in (("instructions.txt", instructions), ("AGENTS-GUIDE.md", guide)):
                with self.subTest(document=document):
                    self.assertFalse("Code Mode: results are objects" in text
                                     or "Code Mode results are objects" in text,
                                     f"{document}: false blanket object advice")
                    self.assertTrue(CODE_MODE_EXAMPLE in text, f"{document}: safe example missing")
                    self.assertIn("page text, not an object", text)
                    self.assertIn("handles", text)
                    self.assertIn("variables", text)
                    self.assertIn("do not survive", text)
        finally:
            agent.result("session_close", session=session)
            self.assertEqual(agent.result("session_list"), {"sessions": []})
            self.assertEqual(service.stop(), 0)

    @unittest.skipUnless(serve_test.WITH_RUST, "built without the Rust MCP plugin")
    def test_mcp_guidance_matches_the_live_catalog(self):
        service = self.serve_api(mcp={"enabled": True})
        agent = McpAgent(json.loads(self.access_file().read_text()))
        tools = hints.listed_tools(agent)
        core = self.connect("guidance-core")
        commands = core.call("command.list")["commands"]
        sentences, uses = self.assert_core_hints(commands)
        print(f"Core guidance: {sentences} sentences, {uses} command uses", flush=True)
        hidden = hints.hidden_aliases(commands, tools)
        self.assertIn("page_click", hidden)
        checker = hints.McpGuidance(tools, hints.resolver_fields(agent, tools), hidden)
        instructions = agent.initialized["instructions"]
        self.assertEqual(instructions, (hints.SOURCES / hints.INSTRUCTIONS).read_text())
        guide = (EXAMPLES.parent / "AGENTS-GUIDE.md").read_text()
        for document, text in (("instructions.txt", instructions), ("AGENTS-GUIDE.md", guide)):
            with self.subTest(document=document):
                checker.check(text, document)
                self.assertIn(CODE_MODE_EXAMPLE, text)
                self.assertEqual(list(hints.object_calls(CODE_MODE_EXAMPLE)), [
                    ("session_open", {}),
                    ("tab_open", {"session": None}),
                    # The checker represents non-string literals as False.
                    ("tab_goto", {"tab": None, "url": None, "read": False})])
                checker.check(CODE_MODE_EXAMPLE, document)
            for invalid, reason in (
                    ("invented_tool({tab})", "unknown tool"),
                    ("Use `invented_tool`.", "unknown tool"),
                    ("page_click({tab, x: 1, y: 2})", "unknown tool"),
                    ("Use `page_click`.", "unknown tool"),
                    ('page_inspect({tab, what: "press"})', "what"),
                    ('`page_inspect` what "press".', "what"),
                    ('help({session, action: "read"})', "action"),
                    ('page_inspect({tab, what: "measure", request: "r1"})', "fields"),
                    ('page_act({tab, action, ref, text})', "fields"),
                    ('tab_emulate({tab, width: 800})', "fields"),
                    ('page_act({tab, action: "press", value: "tea"})', "fields"),
                    ('Use page_act with "missing-action".', "action"),
                    ('Use page_act and "measure".', "action"),
                    ('Use page_inspect and "read".', "what"),
                    ('Use page_act with "action": "missing-action".', "action"),
                    ('tools.t1000.invented()', "unknown tool"),
                    ('Call `tab`.', "unknown tool"),
                    ('Call `largest_paint`.', "unknown tool"),
                    ('page_act({tab, ref, action: "missing-action" + ""})',
                     "unsupported selector expression"),
                    ('page_run({tab, script: "page_click"})', "hidden alias"),
                    ('page_run({tab, args: [{name: "page_click"}], script: "42"})',
                     "hidden alias")):
                with self.subTest(document=document, invalid=invalid):
                    with self.assertRaisesRegex(AssertionError, reason):
                        checker.check(text + "\n" + invalid, document)
        for valid in ('page_act({tab, ref, action, read: true})',
                      'page_act({tab, action: "set-value", ref, value: "tea"})',
                      'tab_emulate({tab})',
                      'tab_emulate({tab, action: "resize", width: 800})',
                      'Use page_act with "press" and "focus".',
                      'Use page_act and "ref".',
                      'page_inspect with "request".',
                      'tools.t1000.page_act()',
                      'page_act({tab, ref, action: selected.action})',
                      'The parameter `tab` names a tab. The result has `largest_paint`.',
                      'document.querySelectorAll("li").length; '
                      'Object.assign({}, {arbitrary_key: "data"});',
                      'page_run({tab, script: "application_function({x: 1}); '
                      'tools.t1000.invented(); not_page_click_suffix"})'):
            for document in ("instructions.txt", "AGENTS-GUIDE.md"):
                with self.subTest(document=document, positive=valid):
                    checker.check(valid, document)
        self.assertEqual(core.call("session.list"), {"sessions": []})
        self.assertEqual(service.stop(), 0)

    def test_names_in_hints_are_found(self):
        for text, names in {
                "Raise max_characters, or stop.": {"max_characters"},
                "Pass its reference as root.": {"root"},
                'With a larger "characters" there is more.': {"characters"},
                'Wait with until "gone".': {"until", "gone"},
                "Call it with read: true.": {"read"},
                "Without it: 1. Nothing here.": set()}.items():
            self.assertEqual(hints.names_in(text), (names, set()))
        self.assertEqual(hints.names_in("See page.read."), (set(), {"page.read"}))

    def test_mcp_guidance_rejects_names_values_and_cross_action_fields(self):
        tools = [{
            "name": "page_inspect", "inputSchema": {"properties": {
                "tab": {}, "what": {"enum": ["measure", "network-read"]}, "request": {}}}},
            {"name": "page_act", "inputSchema": {"properties": {
                "tab": {}, "action": {"enum": ["press", "focus", "set-value", "type"]},
                "ref": {}, "value": {}, "text": {}}}}]
        branches = {
            "page_inspect": {"measure": {"tab", "what"},
                             "network-read": {"tab", "what", "request"}},
            "page_act": {"press": {"tab", "action", "ref"},
                         "focus": {"tab", "action", "ref"},
                         "set-value": {"tab", "action", "ref", "value"},
                         "type": {"tab", "action", "text"}}}
        checker = hints.McpGuidance(tools, branches)
        for document in ("instructions.txt", "AGENTS-GUIDE.md"):
            for text, reason in (
                    ("Call invented_tool({tab}).", "unknown tool"),
                    ("Use `invented_tool` next.", "unknown tool"),
                    ("Use `invented` next.", "unknown tool"),
                    ("Use `page.read` next.", "unknown tool"),
                    ("Call page_click({tab, x: 1, y: 2}).", "unknown tool"),
                    ("Use `page_click` next.", "unknown tool"),
                    ('page_inspect({tab, what: "press"})', "what"),
                    ('`page_inspect` with what "press".', "what"),
                    ('page_inspect({tab, what: "measure", request: "r1"})', "fields"),
                    ('page_inspect({tab, what, request, ref})', "fields"),
                    ('page_act({tab, action: "press", value: "tea"})', "fields"),
                    ('page_act({tab, action, ref, text})', "fields"),
                    ('page_act({tab, action: 42})', "action"),
                    ('page_act({tab, action: null})', "action"),
                    ('page_inspect({tab, action: "measure"})', "fields"),
                    ('`page_act` action "measure".', "action"),
                    ('`page_inspect` what "measure"; what "missing".', "what"),
                    ('Use page_act with "missing-action".', "action"),
                    ('Use page_act and "measure".', "action"),
                    ('tools.t1000.invented()', "unknown tool"),
                    ('tools.t1000.page_click()', "unknown tool"),
                    ('Call `tab`.', "unknown tool"),
                    ('Call `largest_paint`.', "unknown tool"),
                    ('page_act({tab, ref, action: "missing-action" + ""})',
                     "unsupported selector expression"),
                    ('page_act({tab, ref, action: selected || "press"})',
                     "unsupported selector expression"),
                    ('page_act({tab, ref, action: `press`})',
                     "unsupported selector expression")):
                with self.subTest(document=document, text=text):
                    with self.assertRaisesRegex(AssertionError, reason):
                        checker.check(text, document)
            for text in ('Use page_act with "press" and "focus".',
                         'Use page_act and "ref".',
                         'page_inspect with "request".',
                         'tools.t1000.page_act()',
                         'page_act({tab, ref, action: selected.action})',
                         'page_act({tab, ref, action})',
                         'The parameter `tab` names a tab. The result has `largest_paint`.',
                         '`page_inspect` and "read": true are ways to observe a page.',
                         '`page_act` with action "press".\n'
                         '```\nRead the page with "full" to get all of it.\n```',
                         'document.querySelectorAll("li").length; '
                         'Object.assign({}, {arbitrary_key: "data"});'):
                with self.subTest(document=document, positive=text):
                    checker.check(text, document)

    def test_mcp_guidance_parses_nested_strings_shorthand_and_prose(self):
        tools = [{"name": "page_inspect", "inputSchema": {"properties": {
            "tab": {}, "what": {"enum": ["measure", "network-read"]}, "request": {}}}},
            {"name": "page_run", "inputSchema": {"properties": {
                "tab": {}, "script": {}, "args": {}}}}]
        checker = hints.McpGuidance(tools, {
            "page_inspect": {"measure": {"tab", "what"},
                             "network-read": {"tab", "what", "request"}}})
        text = """`page_inspect` with what "measure".
        tools.t1000.page_inspect({tab, what, request});
        page_run({tab, script: "const x = {bad: 'a,b'}; page_fake({nope}); tools.t1000.invented(); x",
                  args: [{nested: [1, {other: "x:y,z"}]}]});
        Results have `output_key`, not a tool. The parameter `request` is a handle."""
        # Output fields are explicitly distinguished from operational tool references.
        checker.check(text, "AGENTS-GUIDE.md", output_keys={"output_key"})
        self.assertEqual(list(hints.object_calls(text)), [
            ("page_inspect", {"tab": None, "what": None, "request": None}),
            ("page_run", {"tab": None,
                          "script": "const x = {bad: 'a,b'}; page_fake({nope}); tools.t1000.invented(); x",
                          "args": hints.EXPRESSION})])
        checker.check('page_inspect({"tab": tab, "what": "network-read", request,})',
                      "instructions.txt")
        with self.assertRaisesRegex(AssertionError, "needs resolver branch fields"):
            hints.McpGuidance(tools, {})
        checker.check('Use the parameter `request`, the output `output_key`, and mcp.token_file.',
                      "AGENTS-GUIDE.md", output_keys={"output_key"})
        checker.check('page_run({tab, script: `application_function({x: 1}); '
                      'tools.t1000.invented()`})', "AGENTS-GUIDE.md")
        checker.check('page_run({tab, script: buildScript()})', "AGENTS-GUIDE.md")
        for text in ('page_run({tab, script: "unterminated})',
                     'page_run({tab, args: [1, 2})',
                     'page_run({tab, tab})'):
            with self.subTest(text=text):
                with self.assertRaises(AssertionError):
                    checker.check(text, "instructions.txt")

    def test_mcp_guidance_lists_pages_and_requires_exact_probe_refusals(self):
        class Agent:
            def __init__(self):
                self.calls = []

            def send(self, method, **parameters):
                self.calls.append((method, parameters))
                if parameters:
                    return {"tools": [{"name": "second"}]}
                return {"tools": [{"name": "first"}], "nextCursor": "next"}

            def call(self, name, **arguments):
                self.calls.append((name, arguments))
                selector = hints.MERGED[name]
                allowed = {"tab", selector}
                extras = sorted(arguments.keys() - allowed)
                fields = ["tab"] if selector == "action" else ["tab", selector]
                return (f'{name} "choice" does not take {", ".join(extras)}; '
                        f'takes {", ".join(fields)}. (error: bad-parameters)', True)

        agent = Agent()
        self.assertEqual(hints.listed_tools(agent), [{"name": "first"}, {"name": "second"}])
        self.assertEqual(agent.calls, [
            ("tools/list", {}), ("tools/list", {"cursor": "next"})])
        tools = [{"name": name, "inputSchema": {"properties": {
            "tab": {}, selector: {"enum": ["choice"]}, "foreign": {}}}}
                 for name, selector in hints.MERGED.items()]
        branches = hints.resolver_fields(agent, tools)
        for name, arguments in agent.calls[2:]:
            selector = hints.MERGED[name]
            self.assertEqual(arguments, {"tab": None, "foreign": None,
                                         selector: "choice", hints.PROBE: None})
            self.assertEqual(branches[name], {"choice": {"tab", selector}})
        for result in (("not a resolver refusal", True), ("ok", False),
                       ('page_mouse "choice" needs tab. (error: bad-parameters)', True)):
            agent.call = lambda name, **arguments: result
            with self.subTest(result=result):
                with self.assertRaisesRegex(AssertionError, "unexpected resolver refusal"):
                    hints.resolver_fields(agent, tools)
        for answer, reason in (({"tools": [], "nextCursor": "loop"}, "repeated"),
                               ({"tools": [{"name": "same"}, {"name": "same"}]}, "duplicate")):
            agent.send = lambda method, **parameters: answer
            with self.subTest(answer=answer):
                with self.assertRaisesRegex(AssertionError, reason):
                    hints.listed_tools(agent)

    def test_mcp_guidance_hidden_aliases_precede_script_masking(self):
        tools = [{"name": "page_run", "inputSchema": {"properties": {
            "tab": {}, "script": {}, "args": {}}}}]
        commands = [{"name": "page.run", "audience": "agent"},
                    {"name": "page.click", "audience": "agent"},
                    {"name": "person.secret", "audience": "person"}]
        hidden = hints.hidden_aliases(commands, tools)
        self.assertEqual(hidden, {"page_click"})
        checker = hints.McpGuidance(tools, {}, hidden)
        for document in ("instructions.txt", "AGENTS-GUIDE.md"):
            for text in ('page_run({tab, script: "page_click"})',
                         'page_run({tab, args: [{name: "page_click"}], script: "42"})',
                         'Older `page_click` remains accepted.',
                         'The quoted name "page_click" is hidden.'):
                with self.subTest(document=document, text=text):
                    with self.assertRaisesRegex(AssertionError, "hidden alias"):
                        checker.check(text, document)
            checker.check('page_run({tab, script: "page_fake({nope}); '
                          'tools.t1000.invented(); not_page_click_suffix"})', document)

    def test_core_guidance_owns_dotted_commands_not_mcp_names(self):
        commands = [{"name": "page.read", "schema": {"properties": {"tab": {}}}},
                    {"name": "wait", "schema": {"properties": {"until": {
                        "enum": ["loaded"]}}}}]
        hints.check_core('Use page.read with "tab". Ask for help, or wait.', commands, "")
        hints.check_core('wait({until: "loaded"})', commands, "")
        hints.check_core('Read on with page.read({tab: ', commands, "")
        for text in ("Use page_read.", "Call help({session}).", "Use `help` next.",
                     'Use page.read with "until".', "See page.fly."):
            with self.subTest(text=text):
                with self.assertRaises(AssertionError):
                    hints.check_core(text, commands, "")

    def test_core_guidance_distinguishes_operational_references_from_data(self):
        for name, native in {"wait": True, "page.read": True, "page_read": True,
                             "page.set-value": True, "help": True, "until": True,
                             "Symbol.for": False, "Reflect.get": False,
                             "document.querySelector": False}.items():
            with self.subTest(name=name):
                self.assertEqual(hints.is_native_word(name), native)
        commands = [{"name": "wait", "schema": {"properties": {"until": {
            "enum": ["loaded"]}}}}]
        for text in ("Call help().", "Call `until`."):
            with self.subTest(text=text):
                with self.assertRaisesRegex(AssertionError, "not a native command"):
                    hints.check_core(text, commands, "")
        for text in ("Ask for help. The `until` parameter names the condition.",
                     'Call wait().', 'Use `wait` with until "loaded".',
                     'Read on with wait({until: ',
                     'delete globalThis[Symbol.for(',
                     'const entry = Reflect.get(',
                     'Call document.querySelector().'):
            with self.subTest(text=text):
                hints.check_core(text, commands, "")

    def test_what_a_hint_says_to_use_with_a_command_is_found(self):
        for text, uses in {
                'Go there with tab.goto.': [],
                'Wait until it ends: wait with until "event" and event "download.ended".':
                    [("wait", {"until", "event"})],
                'page.act with "press" is one step; tab_goto with read: true, too.':
                    [("page.act", {"press"}), ("tab_goto", {"read"})],
                'Use page.act and "focus".': [("page.act", {"focus"})]}.items():
            commands = ["page.act", "tab.goto", "tab_goto", "wait"]
            self.assertEqual(list(hints.uses_in(text, commands)), uses, text)

    def test_only_comments_are_no_hints(self):
        code = """a("Like \\"http://a/b\\"."); // Not "this".\nb('"'); // Nor "this"."""
        self.assertEqual(hints.without_comments(code),
                         """a("Like \\"http://a/b\\"."); \nb('"'); """)

    def test_the_example_opens_a_page(self):
        service = self.serve_api()
        example = subprocess.run([*EXAMPLE, self.server.url("/")], env=self.environment,
                                 capture_output=True, text=True, timeout=HANG_SECONDS)
        self.assertEqual((example.stdout, example.stderr), (f"200 {TITLE}\n", ""))
        self.assertEqual(self.connect().call("session.list"), {"sessions": []})
        self.assert_stops(service)

    def test_two_clients_share_the_sessions(self):
        service = self.serve_api()
        agent = self.connect("agent")
        person = self.connect("person", "person")
        person.call("events.subscribe", prefixes=["call.started", "caller."])
        session, tab = self.open_tab(agent)
        agent.start("tab.goto", tab=tab, url=self.server.url("/held"))
        self.assertTrue(self.server.held.wait(HANG_SECONDS))
        # The first one still waits.
        sessions = person.call("session.list")["sessions"]
        self.assertEqual([known["session"] for known in sessions], [session])
        self.assertEqual(person.next_event()["data"]["caller"],
                         {"label": agent.hello["caller"], "kind": "agent"})
        agent.close()
        while (event := person.next_event())["name"] != "caller.gone":
            pass
        self.assertEqual(event["data"], {"label": agent.hello["caller"], "kind": "agent"})
        # What it has opened stays.
        self.assertEqual(person.call("session.close", session=session), {"forced": False})
        self.assert_stops(service)

    def test_a_blindfold_hides_from_agents_but_not_from_people(self):
        service = self.serve_api()
        agent = self.connect("agent")
        watcher = self.connect("watcher", "person")
        helper = self.connect("helper", "person")
        session, tab = self.open_tab(agent)
        agent.call("blindfold.on", session=session)
        agent.call("help.ask", session=session, reason="Log in.", seconds=0)
        for client in (agent, watcher):
            client.call("events.subscribe", prefixes=[""])
        helper.call("control.take", session=session)
        self.assertEqual(helper.call("tab.goto", tab=tab, url=self.server.url("/"))["title"],
                         TITLE)
        self.assert_fails("not-in-control", agent.call, "tab.goto", tab=tab, url="http://a/")
        # Who helped is gone, so somebody else can take the request.
        helper.close()

        def events_until_gone(client):
            events = []
            while not {"caller.gone", "control.left"} <= {event["name"] for event in events}:
                events.append(client.next_event())
            return events

        seen = events_until_gone(watcher)
        self.assertIn("page.loaded", [event["name"] for event in seen])
        self.assertIn(json.dumps(TITLE), json.dumps(seen))
        self.assertNotIn("hidden", json.dumps(seen))
        hidden = events_until_gone(agent)
        self.assertNotIn("page.loaded", [event["name"] for event in hidden])
        self.assertNotIn(json.dumps(TITLE), json.dumps(hidden))
        self.assertNotIn(self.server.url("/"), json.dumps(hidden))
        self.assertEqual(watcher.call("control.take", session=session)["state"], "taken")
        self.assertEqual(watcher.call("control.give", session=session)["state"], "given")
        self.assert_stops(service)

    def test_no_title_from_under_a_blindfold_comes_late(self):
        # The first of two is over at once. Both have the clock of this machine.
        self.server.pages["/clock"] = """<!doctype html><title>0</title><p>Tick<script>
            setInterval(() => {
              const now = Date.now();
              document.title = "a " + now;
              document.title = "b " + now;
            }, 4)</script>"""
        service = self.serve_api()
        agent = self.connect("agent")
        person = self.connect("person", "person")
        session, tab = self.open_tab(agent)
        agent.call("tab.goto", tab=tab, url=self.server.url("/clock"))
        for client in (agent, person):
            client.call("events.subscribe", prefixes=["tab.title", "blindfold."])

        def next_title(client):
            while (event := client.next_event())["name"] != "tab.title":
                pass
            return event["data"]["title"]

        for _ in range(30):
            agent.call("blindfold.on", session=session)
            time.sleep(0.03)
            before = int(time.time() * 1000)
            agent.call("blindfold.off", session=session)
            while agent.next_event()["name"] != "blindfold.off":
                pass
            told = next_title(agent)
            while next_title(person) != told:
                pass
            # The page still had it after the blindfold: another one followed only then.
            while (following := next_title(person)) == told:
                pass
            self.assertGreaterEqual(int(following[2:]), before, f"{told} was over already")
        self.assert_stops(service)

    def test_a_process_that_has_gone_has_no_sockets(self):
        process = subprocess.Popen(["true"])
        process.wait(HANG_SECONDS)
        self.assertIsNone(sockets_of(process.pid))
        self.assertIsNotNone(sockets_of(os.getpid()))

    def test_guests_do_not_get_the_connections(self):
        service = self.serve_api()
        client = self.connect()
        self.open_tab(client)
        own = sockets_of(service.process.pid)
        guests = self.guests()
        self.assertTrue(own and guests)
        listening = {f"socket:[{line.split()[6]}]"
                     for line in Path("/proc/net/unix").read_text().splitlines()
                     if line.endswith(str(self.api_socket()))}
        # The one that listens, and this client's.
        self.assertEqual(len(listening & own), 2)
        # One that has ended meanwhile holds nothing.
        found = {pid: sockets for pid in guests if (sockets := sockets_of(pid)) is not None}
        self.assertTrue(found, "no guest was there to look at")
        for pid, sockets in found.items():
            self.assertFalse(listening & sockets, guests[pid])
        self.assert_stops(service)

    @unittest.skipIf(os.geteuid() == 0, "NOT TESTED: root runs the tests, and is no other user")
    @unittest.skipUnless(can_be_root(), "NOT TESTED: needs sudo without a password")
    def test_refuses_another_user(self):
        service = self.serve_api()
        example = subprocess.run(
            [*AS_ROOT, "env", f"XDG_RUNTIME_DIR={self.runtime}", *EXAMPLE],
            capture_output=True, text=True, timeout=HANG_SECONDS)
        self.assertEqual(example.returncode, 1)
        self.assertIn("Only the user who runs T1000", example.stderr)
        service.wait_for("[api] refused a client of another user")
        self.assertEqual(self.connect().hello["caller"], "test #1")
        self.assert_stops(service)

    def test_stops_during_a_call(self):
        service = self.serve_api()
        client = self.connect()
        _, tab = self.open_tab(client)
        client.start("tab.goto", tab=tab, url=self.server.url("/held"))
        self.assertTrue(self.server.held.wait(HANG_SECONDS))
        service.process.send_signal(signal.SIGTERM)
        self.assert_fails("shutting-down", client.finish)
        self.assert_closed(client)
        self.assertEqual(service.finish(), 0)
        self.assertEqual(self.guests(), {}, "guest processes left running")
        self.assertFalse(self.api_socket().exists())

    def test_the_websocket_is_off_by_default(self):
        service = self.serve_api()
        self.assertEqual({file.name for file in (self.runtime / "t1000").iterdir()},
                         {"api.lock", "api.sock"})
        self.assert_stops(service)

    def test_a_person_joins_over_the_websocket(self):
        service = self.serve_api(api={"websocket": {"enabled": True}})
        agent = self.connect("agent")
        session, tab = self.open_tab(agent)
        person = self.connect_web()
        person.call("events.subscribe", prefixes=["session."])
        self.assert_fails("not-in-control", person.call, "tab.goto", tab=tab, url="http://a/")
        person.call("control.take", session=session)
        self.assertEqual(person.call("tab.goto", tab=tab, url=self.server.url("/")),
                         {"status": 200, "title": TITLE})
        agent.call("session.close", session=session)
        self.assertEqual(person.next_event()["data"]["session"], session)
        self.assert_stops(service)
        self.assertFalse((self.runtime / "t1000/api.json").exists())

    def test_the_websocket_refuses_strangers(self):
        service = self.serve_api(api={"websocket": {"enabled": True}})
        access = self.web_access()
        with self.assertRaises(T1000Error) as raised:
            Client(WebSocket(access["url"], HANG_SECONDS), token="wrong")
        self.assertEqual(raised.exception.code, "wrong-token")
        right = {"Authorization": f"Bearer {access['token']}"}
        for status, headers in ((401, {"Authorization": "Bearer wrong"}),
                                (403, {**right, "Origin": "https://evil.example"}),
                                (403, {**right, "Host": "evil.example"})):
            with self.assertRaises(Refused) as refused:
                WebSocket(access["url"], HANG_SECONDS, **headers)
            self.assertEqual(refused.exception.status, status, headers)
        self.connect_web()
        self.assert_stops(service)

    def test_the_websocket_ends_with_the_service(self):
        service = self.serve_api(api={"websocket": {"enabled": True}})
        person = self.connect_web()
        session, tab = self.open_tab(person)
        person.call("control.take", session=session)
        person.start("tab.goto", tab=tab, url=self.server.url("/held"))
        self.assertTrue(self.server.held.wait(HANG_SECONDS))
        service.process.send_signal(signal.SIGTERM)
        self.assert_fails("shutting-down", person.finish)
        self.assert_closed(person)
        self.assertEqual(person.carrier.close_code, 1001)
        self.assertEqual(service.finish(), 0)

    def test_only_one_service_has_the_socket(self):
        first = self.serve_api()
        config = {"mcp": {"enabled": False}}
        self.assert_refuses(self.serve("--config", self.write_config(config)), 1,
                            "Cannot offer the public API: another T1000")
        off = self.serve_api(api={"socket": {"enabled": False}})
        self.connect()
        first.process.kill()  # This one cannot remove its socket.
        first.finish()
        second = self.serve_api()
        self.connect()
        self.assert_stops(second)
        self.assert_stops(off)


if __name__ == "__main__":
    unittest.main()
