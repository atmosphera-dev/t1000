#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Alex Indigo
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Plays an agent, to try the viewer without one. T1000 must run.

    try-it.py URL [REASON]    opens a page and asks for help with it
    try-it.py tour            shows a dialog, a login and a recording, on pages of its own
"""
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import sys
import threading

from t1000_client import Client, LocalSocket, T1000Error

SHOP = """<!doctype html><title>Tea shop</title><style>
body { font: 24px system-ui; margin: 80px; color: #222; background: #f7f5f1 }
button { font: inherit; padding: 16px 28px; margin: 40px 40px 0 0 } </style>
<h1>Tea shop</h1><p id="said">Nothing ordered yet.</p>
<button onclick="said.textContent = confirm('Order one pot of tea?') ? 'Ordered.' : 'No tea.'">
Order</button><button onclick="milk.pour()">Add milk</button>"""
ORDERS = "<!doctype html><title>Your orders</title><h1>One pot of tea</h1>"


class Shop(BaseHTTPRequestHandler):
    def do_GET(self):
        needs_login = self.path == "/orders" and "Authorization" not in self.headers
        body = (ORDERS if self.path == "/orders" else SHOP).encode()
        self.send_response(401 if needs_login else 200)
        if needs_login:
            self.send_header("WWW-Authenticate", 'Basic realm="Tea shop, any name will do"')
        self.send_header("Content-Type", "text/html")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def log_message(self, *arguments):
        pass


def wait_for_person(agent, session):
    """Until they have given control, and what the agent knows of it."""
    while (turn := agent.call("help.status", session=session))["state"] in ("waiting", "taken"):
        try:
            agent.call("wait", session=session, until="help-ended", seconds=60)
        except T1000Error as error:
            if error.code != "timeout":
                raise
    return turn


def ask_for_help(agent, session, url, reason):
    tab = agent.call("tab.open", session=session)["tab"]
    print("Opened:", agent.call("tab.goto", tab=tab, url=url)["title"], flush=True)
    while True:
        agent.call("help.ask", session=session, reason=reason)
        print("Asked for help. Take control in the viewer and click around in the page.", flush=True)
        turn = wait_for_person(agent, session)
        print("The agent has control again. What it knows of your turn:")
        for action in turn.get("actions", []):
            print("  ", action)
        print("  ", turn.get("note", ""))
        input("Enter asks again, Ctrl+C ends the session. ")


def wait_for_event(agent, name):
    while (event := agent.next_event())["name"] != name:
        pass
    return event["data"]


def press(agent, tab, name):
    """Moves the mouse to the button with this name and clicks."""
    page = agent.call("page.read", tab=tab)["text"]
    (line,) = [line for line in page.splitlines() if f'button "{name}"' in line]
    ref = line.partition("[ref=")[2].partition("]")[0]
    return agent.call("page.act", tab=tab, ref=ref, action="click")


def start_recording(agent, session):
    """The recording, or None where T1000 cannot record."""
    try:
        return agent.call("recording.start", session=session, name="Tour")["recording"]
    except T1000Error as error:
        if error.code != "recording-off":
            raise
        print(error, flush=True)
        return None


def show_tour(agent, session):
    server = ThreadingHTTPServer(("127.0.0.1", 0), Shop)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    shop = f"http://localhost:{server.server_port}/"
    agent.call("events.subscribe", prefixes=["dialog.answered", "input.login"])
    recording = start_recording(agent, session)
    tab = agent.call("tab.open", session=session)["tab"]
    agent.call("tab.goto", tab=tab, url=shop)

    print("1. The mouse goes to a button, and the page asks something.", flush=True)
    question = press(agent, tab, "Order")["dialog"]
    print(f'   Take control in the viewer, answer "{question["text"]}", and give control.', flush=True)
    agent.call("help.ask", session=session, reason="Answer the question, then press Give control.")
    answer = wait_for_event(agent, "dialog.answered")
    wait_for_person(agent, session)
    print(f'   {answer["by"]} said: {answer["answer"]}. The page now says:',
          agent.call("page.run", tab=tab, script="said.textContent")["value"], flush=True)

    print("2. A page of the shop wants a login.", flush=True)
    try:
        agent.call("tab.goto", tab=tab, url=shop + "orders")
    except T1000Error as error:
        if error.code != "login-needed":
            raise
    print("   Take control, sign in with any name and password, and give control.", flush=True)
    agent.call("help.ask", session=session,
               reason="Sign in with any name and password, then press Give control.")
    wait_for_event(agent, "input.login")
    wait_for_person(agent, session)
    print("   The agent is in, and never saw them:",
          agent.call("page.run", tab=tab, script="document.title")["value"], flush=True)

    print("3. A button is broken.", flush=True)
    agent.call("tab.goto", tab=tab, url=shop)
    press(agent, tab, "Add milk")
    for message in agent.call("console.read", tab=tab, level="error")["messages"]:
        print("   Console:", message["text"], flush=True)
    if recording:
        show_recording(agent, session, recording)
    input("Enter ends the session. ")


def show_recording(agent, session, recording):
    stopped = agent.call("recording.stop", session=session)
    print("   The recording knows at which step:", flush=True)
    for found in agent.call("recording.search", recording=recording, what="console")["found"]:
        print(f'   Step {found["step"]}: {found["text"]}', flush=True)
    print("   Video and history are in", stopped["folder"], flush=True)


def main(what, reason="This is a test. Click around in the page, "
         "then press Give control."):
    agent = Client(LocalSocket(), "try-it", "agent")
    session = agent.call("session.open", name="Try it", pointer="natural")["session"]
    try:
        if what == "tour":
            show_tour(agent, session)
        else:
            ask_for_help(agent, session, what, reason)
    finally:
        agent.call("session.close", session=session)


if __name__ == "__main__":
    if len(sys.argv) not in (2, 3):
        sys.exit(__doc__)
    try:
        main(*sys.argv[1:])
    except (KeyboardInterrupt, EOFError):
        print()
    except (T1000Error, OSError) as error:
        sys.exit(f"try-it: {error}")
