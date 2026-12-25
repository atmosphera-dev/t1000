#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Alex Indigo
# SPDX-License-Identifier: AGPL-3.0-or-later
"""A small client for T1000's public API, which ../PUBLIC-API.md describes.

    t1000_client.py        list the sessions
    t1000_client.py URL    open the page in a new session and print its title
"""
import json
import os
import socket
import struct
import sys


class T1000Error(Exception):
    """An error that T1000 answered with."""

    def __init__(self, error):
        super().__init__(error["message"])
        self.code = error["data"]["code"]
        self.details = error["data"].get("details")


class LocalSocket:
    """Carries messages over T1000's Unix socket."""

    def __init__(self, path=None):
        runtime = os.environ.get("XDG_RUNTIME_DIR") or f"/run/user/{os.getuid()}"
        self.socket = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        self.socket.connect(path or os.path.join(runtime, "t1000", "api.sock"))
        self.stream = self.socket.makefile("rb")

    def send(self, text):
        data = text.encode()
        try:
            self.socket.sendall(struct.pack(">I", len(data)) + data)
        except BrokenPipeError:
            pass  # T1000 has closed the connection. Receiving tells why.

    def receive(self):
        (size,) = struct.unpack(">I", self.read(4))
        return self.read(size).decode()

    def read(self, size):
        data = self.stream.read(size)
        if len(data) < size:
            raise ConnectionError("T1000 has closed the connection")
        return data

    def close(self):
        self.stream.close()
        self.socket.close()


class Client:
    """Makes one call at a time and keeps the events that come meanwhile."""

    def __init__(self, carrier, name="example", kind="agent", **hello):
        self.carrier = carrier
        self.last_id = 0
        self.answers = []
        self.events = []
        self.hello = self.call("hello", versions=[0], name=name, kind=kind, **hello)

    def call(self, method, **params):
        """The result of a command."""
        self.start(method, **params)
        return self.finish()

    def start(self, method, **params):
        self.last_id += 1
        self.carrier.send(json.dumps({"jsonrpc": "2.0", "id": self.last_id,
                                      "method": method, "params": params}))

    def finish(self):
        """The result of the call that was started."""
        while not self.answers:
            self.receive()
        answer = self.answers.pop(0)
        if "error" in answer:
            raise T1000Error(answer["error"])
        return answer["result"]

    def next_event(self):
        """The oldest event that was not looked at yet; waits for one if needed."""
        while not self.events:
            self.receive()
        return self.events.pop(0)

    def receive(self):
        """Waits for the next message, and keeps it."""
        message = json.loads(self.carrier.receive())
        if message.get("method") == "event":
            self.events.append(message["params"])
        elif "id" in message:
            self.answers.append(message)

    def close(self):
        self.carrier.close()


def main(arguments):
    client = Client(LocalSocket())
    if not arguments:
        for session in client.call("session.list")["sessions"]:
            print(session["session"], session["state"], session["name"])
        return
    session = client.call("session.open", name="example")["session"]
    try:
        tab = client.call("tab.open", session=session)["tab"]
        page = client.call("tab.goto", tab=tab, url=arguments[0])
        print(page["status"], page["title"])
    finally:
        client.call("session.close", session=session)


if __name__ == "__main__":
    try:
        main(sys.argv[1:])
    except (T1000Error, OSError) as error:
        sys.exit(f"t1000_client: {error}")
