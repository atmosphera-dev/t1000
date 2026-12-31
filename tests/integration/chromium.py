# SPDX-FileCopyrightText: 2026 Alex Indigo
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Drives a headless Chromium over its DevTools protocol.

$T1000_CHROMIUM names the program.
"""
import json
import os
from pathlib import Path
import queue
import subprocess
import tempfile
import threading
import time
import urllib.request

from check_test import HANG_SECONDS
from web_client import WebSocket

# Bits of "modifiers" in key events.
CONTROL = 2


class Chromium:
    """A browser with one page."""

    def __init__(self, timeout):
        self.directory = tempfile.TemporaryDirectory()
        profile = Path(self.directory.name)
        self.process = subprocess.Popen(
            [os.environ["T1000_CHROMIUM"], "--headless=new", "--remote-debugging-port=0",
             f"--user-data-dir={profile}", "--no-first-run", "--disable-gpu",
             "--window-size=1000,900", "about:blank"],
            stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, text=True)
        self.lines = queue.Queue()
        self.reader = threading.Thread(target=self.read_lines, daemon=True)
        self.socket = None
        self.last_id = 0
        self.errors = []  # Of the page.
        try:
            self.reader.start()
            self.connect(timeout)
        except BaseException:
            self.close()  # Nobody else can.
            raise

    def connect(self, timeout):
        port = self.wait_for_port(timeout)
        with urllib.request.urlopen(f"http://127.0.0.1:{port}/json/list",
                                    timeout=timeout) as answer:
            (page,) = [target for target in json.load(answer) if target["type"] == "page"]
        self.socket = WebSocket(page["webSocketDebuggerUrl"], timeout)
        self.call("Runtime.enable")
        self.call("Page.enable")

    def read_lines(self):
        """Until the end, because its processes must not wait for a reader."""
        for line in self.process.stderr:
            self.lines.put(line)
        self.lines.put(None)

    def wait_for_port(self, timeout):
        deadline = time.monotonic() + timeout
        said = []
        while True:
            try:
                line = self.lines.get(timeout=max(0, deadline - time.monotonic()))
            except queue.Empty:
                line = None
            if line is None:
                raise AssertionError("Chromium did not start:\n" + "".join(said))
            said.append(line)
            if line.startswith("DevTools listening on "):
                return line.split(":")[2].split("/")[0]

    def call(self, method, **params):
        self.last_id += 1
        self.socket.send(json.dumps({"id": self.last_id, "method": method, "params": params}))
        while True:
            message = json.loads(self.socket.receive())
            if message.get("method") == "Runtime.exceptionThrown":
                self.errors.append(message["params"]["exceptionDetails"])
            if message.get("id") == self.last_id:
                if "error" in message:
                    raise AssertionError(f"{method}: {message['error']}")
                return message["result"]

    def run(self, script):
        """What this JavaScript gives, also if it is a promise."""
        answer = self.call("Runtime.evaluate", expression=script, awaitPromise=True,
                           returnByValue=True)
        if "exceptionDetails" in answer:
            raise AssertionError(f"{script}: {answer['exceptionDetails']}")
        return answer["result"].get("value")

    def go_back(self):
        """Returns once the page before is there, so that what runs next runs in it."""
        history = self.call("Page.getNavigationHistory")
        before = history["currentIndex"] - 1
        self.call("Page.navigateToHistoryEntry", entryId=history["entries"][before]["id"])
        deadline = time.monotonic() + HANG_SECONDS
        while self.call("Page.getNavigationHistory")["currentIndex"] != before:
            if time.monotonic() > deadline:
                raise AssertionError("The page before did not come")
            time.sleep(0.02)

    def mouse(self, kind, x, y, **more):
        self.call("Input.dispatchMouseEvent", type=kind, x=x, y=y, **more)

    def click(self, x, y, count=1):
        self.mouse("mouseMoved", x, y)
        for clicks in range(1, count + 1):
            for kind in ("mousePressed", "mouseReleased"):
                self.mouse(kind, x, y, button="left", clickCount=clicks)

    def click_on(self, element):
        """On the element with this ID."""
        place = self.run(f"""(() => {{
            const box = document.getElementById({json.dumps(element)}).getBoundingClientRect();
            return {{x: box.x + box.width / 2, y: box.y + box.height / 2}};
        }})()""")
        self.click(place["x"], place["y"])

    def key(self, key, code, text="", **more):
        for kind in ("keyDown", "keyUp"):
            typed = {"text": text} if text and kind == "keyDown" else {}
            self.call("Input.dispatchKeyEvent", type=kind, key=key, code=code, **typed, **more)

    def compose(self, text):
        """As an input method does it: first a part, then all of it."""
        self.call("Input.imeSetComposition", text=text[:1], selectionStart=1, selectionEnd=1)
        self.call("Input.insertText", text=text)

    def paste(self, text):
        self.call("Browser.grantPermissions",
                  permissions=["clipboardReadWrite", "clipboardSanitizedWrite"])
        self.run(f"navigator.clipboard.writeText({json.dumps(text)})")
        control = {"key": "Control", "code": "ControlLeft"}
        self.call("Input.dispatchKeyEvent", type="rawKeyDown", modifiers=CONTROL, **control)
        self.call("Input.dispatchKeyEvent", type="rawKeyDown", modifiers=CONTROL, key="v",
                  code="KeyV", commands=["paste"])
        self.call("Input.dispatchKeyEvent", type="keyUp", modifiers=CONTROL, key="v",
                  code="KeyV")
        self.call("Input.dispatchKeyEvent", type="keyUp", **control)

    def close(self):
        if self.socket:
            self.socket.close()
        self.process.terminate()
        self.process.wait()
        if self.reader.ident is not None:  # Or there was no thread to be had.
            # Ends with the last process that has the pipe. Until then they may still
            # write to the directory.
            self.reader.join()
        self.process.stderr.close()
        self.directory.cleanup()
