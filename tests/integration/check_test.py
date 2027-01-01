# SPDX-FileCopyrightText: 2026 Alex Indigo
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Runs `t1000 check` with real guests. $T1000 names the program."""
import base64
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
import os
from pathlib import Path
import shutil
import socket
import struct
import subprocess
import tempfile
import threading
import time
import unittest
import zlib

T1000 = os.environ["T1000"]
GUEST_PROGRAMS = ("alloy_guest_host", "alloy_guest_engine")
TITLE = 'T1000 "check" caf\u00e9'
PAGE = f"<!doctype html><meta charset=utf-8><title>{TITLE}</title><p>Hello"
COLOR = (200, 30, 60)
COLOR_PAGE = f"<!doctype html><title>color</title><style>body{{background:rgb{COLOR}}}</style>"
ASKING_PAGE = """<!doctype html><script>alert("Hi");
document.title = confirm("Sure?") + " " + prompt("Name?", "Ann")</script>"""
# Only a stuck run gets this far; t1000's own timeout is 60 seconds.
HANG_SECONDS = 150


def process_names(directory):
    """The names a /proc directory gives for its process, empty if it is gone."""
    try:
        # The kernel cuts comm to 15 characters. A sandboxed process may hide
        # its exe link, but not these two files.
        comm = (directory / "comm").read_text(errors="replace").strip()
        command = (directory / "cmdline").read_bytes().split(b"\0")[0]
    except OSError:
        return set()
    return {comm, os.path.basename(command.decode(errors="replace"))}


def guest_processes():
    """Map the process ID of every running guest program to its name."""
    found = {}
    for directory in Path("/proc").iterdir():
        if directory.name.isdigit():
            names = process_names(directory)
            for program in GUEST_PROGRAMS:
                if names & {program, program[:15]}:
                    found[int(directory.name)] = program
    return found


def read_png(path):
    """The width, height and first row of colors of an RGB PNG file."""
    data = path.read_bytes()
    if data[:8] != b"\x89PNG\r\n\x1a\n":
        raise ValueError("no PNG")
    chunks, position = {}, 8
    while position < len(data):
        size, kind = struct.unpack_from(">I4s", data, position)
        body = data[position + 8:position + 8 + size]
        if zlib.crc32(kind + body) != struct.unpack_from(">I", data, position + 8 + size)[0]:
            raise ValueError(f"damaged {kind}")
        chunks[kind] = chunks.get(kind, b"") + body
        position += size + 12
    width, height, *form = struct.unpack(">IIBBBBB", chunks[b"IHDR"])
    rows = zlib.decompress(chunks[b"IDAT"])
    if form != [8, 2, 0, 0, 0] or len(rows) != height * (3 * width + 1) or b"IEND" not in chunks:
        raise ValueError("no complete RGB picture")
    # There is nothing above the first row, so the filters only look left.
    row = bytearray(rows[1:3 * width + 1])
    for i in range(3, len(row)):
        left = {0: 0, 1: row[i - 3], 2: 0, 3: row[i - 3] // 2, 4: row[i - 3]}[rows[0]]
        row[i] = (row[i] + left) % 256
    return width, height, [tuple(row[i:i + 3]) for i in range(0, len(row), 3)]


def without_ffmpeg(directory):
    """A T1000 in |directory| whose recorder needs a library that is not there. Returns its
    program, which T1000 looks beside for everything else."""
    ours = Path(T1000).resolve().parent
    (directory / "Resources").symlink_to(ours.parent / "Resources")
    lib = directory / "lib"
    (lib / "plugins").mkdir(parents=True)
    for file in [*ours.iterdir(), *(ours / "plugins").iterdir()]:
        copy = lib / file.relative_to(ours)
        if file.name not in ("t1000", "plugins", "t1000-recorder.so"):
            copy.symlink_to(file)
    shutil.copy(ours / "t1000", lib)
    shutil.copy(Path(os.environ["T1000_TEST_PLUGINS"]) / "broken_library.so",
                lib / "plugins/t1000-recorder.so")
    return str(lib / "t1000")


class Page(BaseHTTPRequestHandler):
    def do_GET(self):
        self.server.requests.append(self.path)
        if self.path == "/held":
            self.server.held.set()
            self.server.release.wait(HANG_SECONDS)
        if self.path == "/nothing":  # The browser stays where it is.
            self.send_response(204)
            self.end_headers()
            return
        if self.path in self.server.redirects:
            self.send_response(302)
            self.send_header("Location", self.server.redirects[self.path])
            self.send_header("Content-Length", "0")
            self.end_headers()
            return
        realm, login = self.server.logins.get(self.path, ("", ""))
        given = self.headers.get("Authorization", "").removeprefix("Basic ")
        if login and login != base64.b64decode(given).decode():
            self.send_response(401)
            self.send_header("WWW-Authenticate", f'Basic realm="{realm}"')
            self.send_header("Content-Length", "0")
            self.end_headers()
            return
        if self.path in self.server.files:
            return self.send_file(*self.server.files[self.path])
        body = self.server.pages.get(self.path, PAGE).encode()
        try:
            self.send_response(404 if self.path == "/missing" else 200)
            self.send_header("Content-Type", "text/html; charset=utf-8")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)
        except ConnectionError:
            pass  # The browser left while the page was held.

    def send_file(self, kind, content, headers):
        self.send_response(200)
        for name, value in {"Content-Type": kind, "Content-Length": len(content),
                            **headers}.items():
            self.send_header(name, str(value))
        self.end_headers()
        try:
            self.wfile.write(content)
        except ConnectionError:
            pass  # The browser did not want all of it.

    def log_message(self, *arguments):
        pass


class Server(ThreadingHTTPServer):
    daemon_threads = True

    def __init__(self):
        super().__init__(("127.0.0.1", 0), Page)
        self.requests = []
        self.pages = {"/color": COLOR_PAGE, "/asks": ASKING_PAGE}  # All others are PAGE.
        self.files = {}  # By path: type, content and more headers.
        self.redirects = {}  # From one path to another.
        self.logins = {}  # By path: the realm, and "name:password".
        self.held = threading.Event()
        self.release = threading.Event()

    def url(self, path):
        return f"http://localhost:{self.server_port}{path}"


class CheckTest(unittest.TestCase):
    def setUp(self):
        self.already_running = guest_processes()
        self.environment = self.make_environment({"enabled": False})
        self.server = Server()
        threading.Thread(target=self.server.serve_forever, daemon=True).start()
        self.addCleanup(self.server.server_close)
        self.addCleanup(self.server.shutdown)
        self.addCleanup(self.server.release.set)

    def make_environment(self, ad_blocking):
        """With a usual configuration that says this."""
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        file = Path(directory.name) / "t1000/config.json"
        file.parent.mkdir()
        file.write_text(json.dumps({"adblock": ad_blocking}))
        return {**os.environ, "XDG_CONFIG_HOME": directory.name}

    def tearDown(self):
        # t1000 ends only after Alloy has reaped the guest, so there is nothing
        # to wait for here.
        left = {pid: name for pid, name in guest_processes().items()
                if pid not in self.already_running}
        self.assertEqual(left, {}, "guest processes left running")

    def check(self, *options):
        """Run `t1000 check --json`; return its exit code and report."""
        run = subprocess.run([T1000, "check", "--json", *options], env=self.environment,
                             stdout=subprocess.PIPE, timeout=HANG_SECONDS)
        return run.returncode, self.show_report(run.returncode, run.stdout)

    def show_report(self, code, output):
        """Print what t1000 said, so that a failed case explains itself."""
        print(f"exit {code}: {output.decode(errors='replace')}", flush=True)
        return json.loads(output)

    def wait_for_held_page(self, run):
        """Wait until the browser asked for /held, or |run| ended without it."""
        deadline = time.monotonic() + HANG_SECONDS
        while not self.server.held.wait(0.1) and run.poll() is None:
            self.assertLess(time.monotonic(), deadline, "t1000 hangs")

    def assert_worked(self, code, report):
        self.assertEqual((code, report["ok"], report["failure"]), (0, True, None))
        self.assertEqual(report["session"]["close_reason"], "closed")

    def assert_failed(self, code, report, reason):
        self.assertEqual((code, report["ok"]), (1, False))
        self.assertEqual(report["failure"]["reason"], reason)

    def test_session_is_protected_by_default(self):
        code, report = self.check()
        self.assert_worked(code, report)
        self.assertEqual(report["protection"]["filesystem"], "data-writes-denied")
        self.assertIsNone(report["navigation"])

    def test_opens_a_page(self):
        code, report = self.check("--url", self.server.url("/"))
        self.assert_worked(code, report)
        self.assertEqual(report["navigation"]["status"], 200)
        self.assertEqual(report["navigation"]["title"], TITLE)
        self.assertIn("/", self.server.requests)

    def test_says_whether_it_blocks_advertisements(self):
        own = Path(T1000).resolve().parent / "lists"
        for settings, words in (
                ({}, f"ad blocking with the filter lists in {own}"),
                ({"enabled": False}, "no ad blocking: adblock.enabled is false")):
            with self.subTest(settings):
                report = subprocess.run([T1000, "check"], env=self.make_environment(settings),
                                        text=True, stdout=subprocess.PIPE, timeout=HANG_SECONDS)
                self.assertIn(f"\nAdvertisements: {words}\n", report.stdout)
                self.assertEqual(report.returncode, 0)

    @unittest.skipUnless(os.environ.get("T1000_RECORDER") == "1", "built without the recorder")
    def test_says_whether_it_can_record(self):
        with tempfile.TemporaryDirectory() as directory:
            for program, line, why in (
                    (T1000, "Recording is on", None),
                    (without_ffmpeg(Path(directory)),
                     "Recording is off: libabsent.so.63 is not there",
                     "libabsent.so.63 is not there")):
                with self.subTest(line):
                    # Whether a session works depends on where a program is, on Ubuntu.
                    said = [subprocess.run([program, "check", *form], env=self.environment,
                                           text=True, stdout=subprocess.PIPE,
                                           timeout=HANG_SECONDS).stdout
                            for form in ([], ["--json"])]
                    self.assertIn(f"\n{line}\n", said[0])
                    self.assertEqual(json.loads(said[1])["recording"],
                                     {"on": False, "why": why} if why else {"on": True})

    def test_opens_a_page_with_dialogs(self):
        code, report = self.check("--url", self.server.url("/asks"))
        self.assert_worked(code, report)
        self.assertEqual(report["navigation"]["title"], "false null")

    def test_reports_an_http_error(self):
        code, report = self.check("--url", self.server.url("/missing"))
        self.assert_failed(code, report, "http-error")
        self.assertEqual(report["navigation"]["status"], 404)
        self.assertIn("/missing", self.server.requests)

    def test_reports_a_refused_connection(self):
        # Bound but not listening: connections are refused, and nobody else can
        # take the port meanwhile.
        with socket.socket() as unused:
            unused.bind(("127.0.0.1", 0))
            port = unused.getsockname()[1]
            code, report = self.check("--url", f"http://localhost:{port}/")
        self.assert_failed(code, report, "network-error")
        self.assertLess(report["navigation"]["status"], 0)

    def test_runs_unprotected_when_asked(self):
        code, report = self.check("--allow-unprotected")
        self.assert_worked(code, report)
        self.assertEqual(report["protection"]["filesystem"], "unavailable")

    def test_gives_up_at_the_timeout(self):
        code, report = self.check("--url", self.server.url("/held"),
                                  "--timeout", "10")
        self.assert_failed(code, report, "timeout")
        self.assertIsNone(report["navigation"]["status"])
        self.assertIsNotNone(report["session"]["close_reason"])

    def test_takes_a_screenshot(self):
        with tempfile.TemporaryDirectory() as directory:
            file = Path(directory, "color.png")
            code, report = self.check("--url", self.server.url("/color"),
                                      "--screenshot", str(file))
            self.assert_worked(code, report)
            width, height, first_row = read_png(file)
        self.assertEqual((width, height), (1280, 800))
        self.assertEqual(set(first_row), {COLOR})

    def test_reports_a_screenshot_that_cannot_be_written(self):
        code, report = self.check("--url", self.server.url("/color"),
                                  "--screenshot", "/nowhere/color.png")
        self.assert_failed(code, report, "screenshot-failed")
        self.assertIn("No such file or directory", report["failure"]["message"])

    def test_guest_processes_are_visible_while_running(self):
        """Without this, tearDown could pass because it never sees anything."""
        with subprocess.Popen(
                [T1000, "check", "--json", "--url", self.server.url("/held")],
                env=self.environment, stdout=subprocess.PIPE) as run:
            try:
                self.wait_for_held_page(run)
                running = guest_processes().items() - self.already_running.items()
                self.server.release.set()
                output, _ = run.communicate(timeout=HANG_SECONDS)
            except BaseException:
                run.kill()
                raise
        report = self.show_report(run.returncode, output)
        self.assert_worked(run.returncode, report)
        self.assertEqual({name for _, name in running}, set(GUEST_PROGRAMS))


if __name__ == "__main__":
    unittest.main()
