# SPDX-FileCopyrightText: 2026 Alex Indigo
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Runs `t1000 check` with real guests. $T1000 names the program."""
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
import os
from pathlib import Path
import socket
import subprocess
import threading
import time
import unittest

T1000 = os.environ["T1000"]
GUEST_PROGRAMS = ("alloy_guest_host", "alloy_guest_engine")
TITLE = 'T1000 "check" caf\u00e9'
PAGE = f"<!doctype html><meta charset=utf-8><title>{TITLE}</title><p>Hello"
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


class Page(BaseHTTPRequestHandler):
    def do_GET(self):
        self.server.requests.append(self.path)
        if self.path == "/held":
            self.server.held.set()
            self.server.release.wait(HANG_SECONDS)
        body = PAGE.encode()
        try:
            self.send_response(404 if self.path == "/missing" else 200)
            self.send_header("Content-Type", "text/html; charset=utf-8")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)
        except ConnectionError:
            pass  # The browser left while the page was held.

    def log_message(self, *arguments):
        pass


class Server(ThreadingHTTPServer):
    daemon_threads = True

    def __init__(self):
        super().__init__(("127.0.0.1", 0), Page)
        self.requests = []
        self.held = threading.Event()
        self.release = threading.Event()

    def url(self, path):
        return f"http://localhost:{self.server_port}{path}"


class CheckTest(unittest.TestCase):
    def setUp(self):
        self.already_running = guest_processes()
        self.server = Server()
        threading.Thread(target=self.server.serve_forever, daemon=True).start()
        self.addCleanup(self.server.server_close)
        self.addCleanup(self.server.shutdown)
        self.addCleanup(self.server.release.set)

    def tearDown(self):
        # t1000 ends only after Alloy has reaped the guest, so there is nothing
        # to wait for here.
        left = {pid: name for pid, name in guest_processes().items()
                if pid not in self.already_running}
        self.assertEqual(left, {}, "guest processes left running")

    def check(self, *options):
        """Run `t1000 check --json`; return its exit code and report."""
        run = subprocess.run([T1000, "check", "--json", *options],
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

    def test_guest_processes_are_visible_while_running(self):
        """Without this, tearDown could pass because it never sees anything."""
        with subprocess.Popen(
                [T1000, "check", "--json", "--url", self.server.url("/held")],
                stdout=subprocess.PIPE) as run:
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
