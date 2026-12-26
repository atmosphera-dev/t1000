#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Alex Indigo
# SPDX-License-Identifier: AGPL-3.0-or-later
"""A small client for T1000's public API, which ../PUBLIC-API.md describes.

    t1000_client.py        list the sessions
    t1000_client.py URL    open the page in a new session and print its title
"""
import json
import mmap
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


def runtime_directory(environment):
    """Where T1000 has its socket. A path that is not absolute does not count."""
    path = environment.get("XDG_RUNTIME_DIR", "")
    return path if os.path.isabs(path) else f"/run/user/{os.getuid()}"


class LocalSocket:
    """Carries messages over T1000's Unix socket."""

    def __init__(self, path=None):
        self.socket = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        self.socket.connect(path or os.path.join(runtime_directory(os.environ),
                                                 "t1000", "api.sock"))
        self.buffer = b""
        self.files = []  # Descriptors that came along, the oldest first.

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
        while len(self.buffer) < size:
            data, files, _, _ = socket.recv_fds(self.socket, 65536, 16)
            self.files += files
            if not data:
                raise ConnectionError("T1000 has closed the connection")
            self.buffer += data
        data, self.buffer = self.buffer[:size], self.buffer[size:]
        return data

    def take_picture(self, about):
        """The bytes of the picture that this description came with."""
        file = self.files.pop(0)
        try:
            with mmap.mmap(file, about["size"], prot=mmap.PROT_READ) as shared:
                return shared[:]
        finally:
            os.close(file)

    def close(self):
        for file in self.files:
            os.close(file)
        self.files = []
        self.socket.close()


class Client:
    """Makes one call at a time and keeps the events that come meanwhile."""

    def __init__(self, carrier, name="example", kind="agent", **hello):
        self.carrier = carrier
        self.last_id = 0
        self.answers = []
        self.events = []
        self.others = []
        self.failures = []  # Of input that could not be passed on.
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
        elif message.get("method") == "input.failed":
            self.failures.append(message["params"])
        else:  # About live pictures.
            self.others.append(message)

    def notify(self, method, **params):
        """Sends something that has no answer."""
        self.carrier.send(json.dumps({"jsonrpc": "2.0", "method": method,
                                      "params": params}))

    def next_picture(self):
        """The description and the bytes of the next live picture. Asks for one more."""
        while True:
            while not self.others:
                self.receive()
            message = self.others.pop(0)
            if message["method"] == "pictures.ended":
                raise ConnectionError("the tab is gone")
            if message["method"] == "picture":
                break
        about = message["params"]
        pixels = self.carrier.take_picture(about)
        which = {"subscription": about["subscription"]}
        self.notify("pictures.release", picture=about["picture"], **which)
        self.notify("pictures.next", **which)
        return about, pixels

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
