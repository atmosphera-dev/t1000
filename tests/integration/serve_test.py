# SPDX-FileCopyrightText: 2026 Alex Indigo
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Runs `t1000 serve` with real plugins and guests.

$T1000 names the program and $T1000_TEST_PLUGINS the directory of the plugins.
$T1000_RUST is 1 if the Rust plugin is there.
"""
import json
import os
from pathlib import Path
import pty
import re
import signal
import subprocess
import tempfile
import threading
import unittest
import urllib.request

from check_test import (HANG_SECONDS, Server, T1000, TITLE, guest_processes,
                        without_ffmpeg)

PLUGINS = Path(os.environ["T1000_TEST_PLUGINS"])
WITH_RUST = os.environ["T1000_RUST"] == "1"
WITH_RECORDER = os.environ["T1000_RECORDER"] == "1"
OWN_PLUGINS = WITH_RUST + WITH_RECORDER
READY = "t1000 is ready"


class Service:
    """A running `t1000 serve` whose output can be waited for."""

    def __init__(self, arguments, environment, program=T1000):
        self.process = subprocess.Popen([program, "serve", *arguments], text=True,
                                        env=environment, stdout=subprocess.PIPE,
                                        stderr=subprocess.PIPE)
        self.lines = []
        self.changed = threading.Condition()
        self.open_streams = 2
        self.readers = [threading.Thread(target=self.read, args=(stream,), daemon=True)
                        for stream in (self.process.stdout, self.process.stderr)]
        for reader in self.readers:
            reader.start()

    def read(self, stream):
        for line in stream:
            print(line, end="", flush=True)
            with self.changed:
                self.lines.append(line.rstrip("\n"))
                self.changed.notify_all()
        with self.changed:
            self.open_streams -= 1
            self.changed.notify_all()

    def find(self, start):
        return next((line for line in self.lines if line.startswith(start)), None)

    def wait_for(self, start):
        """The first line that starts like this; fails if the program ends first."""
        with self.changed:
            self.changed.wait_for(lambda: self.find(start) or not self.open_streams,
                                  HANG_SECONDS)
            line = self.find(start)
        if line is None:
            raise AssertionError(f"no line {start!r}")
        return line

    def finish(self):
        """Wait for the end; return the exit code."""
        code = self.process.wait(HANG_SECONDS)
        for reader in self.readers:
            reader.join(HANG_SECONDS)
        return code

    def stop(self, number=signal.SIGTERM):
        self.process.send_signal(number)
        return self.finish()


class ServiceTestCase(unittest.TestCase):
    """Starts services, with a page server for them, and checks how they end."""

    def setUp(self):
        self.already_running = guest_processes()
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.home = Path(directory.name)
        self.runtime = self.home / "run"
        self.runtime.mkdir()
        self.write_config({}, "t1000/config.json")  # The usual one.
        self.environment = {**os.environ, "XDG_CONFIG_HOME": str(self.home),
                            "XDG_DATA_HOME": str(self.home),
                            "XDG_RUNTIME_DIR": str(self.runtime)}
        self.server = Server()
        threading.Thread(target=self.server.serve_forever, daemon=True).start()
        self.addCleanup(self.server.server_close)
        self.addCleanup(self.server.shutdown)
        self.addCleanup(self.server.release.set)

    def guests(self):
        return {pid: name for pid, name in guest_processes().items()
                if pid not in self.already_running}

    def write_config(self, config, path="own.json"):
        """Without the filter lists, if |config| says nothing of them: they take time, and
        their rules are those of others."""
        if not isinstance(config, str):
            config = json.dumps({"adblock": {"enabled": False}, **config})
        file = self.home / path
        file.parent.mkdir(exist_ok=True)
        file.write_text(config)
        return str(file)

    def access_file(self):
        return self.runtime / "t1000/mcp.json"

    def serve(self, *arguments, program=T1000):
        service = Service(arguments, self.environment, program)

        def clean_up():
            if service.process.poll() is None:
                service.process.kill()
            service.finish()
            service.process.stdout.close()
            service.process.stderr.close()

        self.addCleanup(clean_up)
        return service

    def serve_plugins(self, *plugins):
        """Serve with (name, config) pairs of test plugins."""
        return self.serve("--config", self.write_config(
            {"plugins": [{"path": str(PLUGINS / f"{name}.so"), "config": config}
                         for name, config in plugins]}))

    def end_renderers(self, service):
        """Ends the processes that draw pages, as KillRenderers() in processes.cc does it."""
        children, commands = {}, {}
        for directory in Path("/proc").iterdir():
            if directory.name.isdigit():
                try:
                    stat = (directory / "stat").read_text(errors="replace")
                    commands[int(directory.name)] = (directory / "cmdline").read_bytes()
                except OSError:
                    continue
                parent = int(stat.rpartition(")")[2].split()[1])
                children.setdefault(parent, []).append(int(directory.name))
        below, found = [service.process.pid], []
        while below:
            for child in children.get(below.pop(), []):
                below.append(child)
                command = commands[child]
                if (b"--type=zygote" in command and b"--no-zygote-sandbox" not in command
                        and child not in children):
                    found.append(child)
        self.assertNotEqual(found, [])
        for process in found:
            os.kill(process, signal.SIGKILL)

    def assert_stops(self, service, number=signal.SIGTERM):
        self.assertEqual(service.stop(number), 0)
        self.assertEqual(self.guests(), {}, "guest processes left running")

    def assert_visited(self, service, plugin):
        """Check what a visit at the start has logged."""
        line = service.wait_for(f"[{plugin}] visited: ")
        self.assertEqual(json.loads(line.partition("visited: result ")[2]),
                         {"status": 200, "title": TITLE})
        event = service.wait_for(f"[{plugin}] event: session.ended ")
        self.assertEqual(json.loads(event.partition("session.ended ")[2])["reason"],
                         "closed")

    def assert_refuses(self, service, code, *parts):
        self.assertEqual(service.finish(), code)
        output = "\n".join(service.lines)
        for part in parts:
            self.assertIn(part, output)
        self.assertNotIn(READY, output)


class ServeTest(ServiceTestCase):
    def test_runs_without_a_configuration(self):
        (self.home / "t1000/config.json").unlink()
        service = self.serve()
        self.assertEqual(service.wait_for(READY),
                         f"{READY} (plugins: {OWN_PLUGINS}, configuration: none)")
        self.assertEqual(self.access_file().exists(), WITH_RUST)
        self.assert_stops(service, signal.SIGINT)
        self.assertFalse(self.access_file().exists())

    def viewer_link(self):
        """What `t1000 viewer` says."""
        return subprocess.run([T1000, "viewer"], env=self.environment, text=True,
                              capture_output=True, timeout=HANG_SECONDS)

    def assert_shows_the_viewer(self, link):
        self.assertRegex(link, r"^http://127\.0\.0\.1:\d+/#token=\w+$")
        with urllib.request.urlopen(link, timeout=HANG_SECONDS) as page:
            self.assertIn("viewer.js", page.read().decode())

    def test_the_viewer_needs_no_configuration(self):
        (self.home / "t1000/config.json").unlink()
        service = self.serve("--viewer")
        said = service.wait_for("The viewer is on")
        self.assertTrue(service.find(READY))
        link = self.viewer_link().stdout.strip()
        self.assert_shows_the_viewer(link)
        self.assertNotIn(link.partition("token=")[2], "\n".join(service.lines), said)
        self.assert_stops(service)

    def test_a_terminal_gets_the_link_of_the_viewer(self):
        ours, theirs = pty.openpty()
        self.addCleanup(os.close, ours)
        process = subprocess.Popen([T1000, "serve", "--viewer"], env=self.environment,
                                   stdout=theirs, stderr=subprocess.DEVNULL)
        os.close(theirs)
        self.addCleanup(process.wait, HANG_SECONDS)
        self.addCleanup(process.kill)
        said = ""
        while not (found := re.search(r"take control: (\S+)\s", said)):
            said += os.read(ours, 4096).decode()  # Fails if the program ends first.
        self.assertIn(READY, said)
        self.assert_shows_the_viewer(found[1])
        self.assertEqual(found[1], self.viewer_link().stdout.strip())
        process.send_signal(signal.SIGTERM)
        self.assertEqual(process.wait(HANG_SECONDS), 0)

    def test_there_is_no_viewer_unless_somebody_asks(self):
        service = self.serve()
        service.wait_for(READY)
        self.assertIn("t1000 serve --viewer", self.viewer_link().stderr)
        self.assert_stops(service)

    def test_mcp_can_be_turned_off(self):
        service = self.serve("--config", self.write_config({"mcp": {"enabled": False}}))
        self.assertIn(f"(plugins: {int(WITH_RECORDER)},", service.wait_for(READY))
        self.assertFalse(self.access_file().exists())
        self.assert_stops(service)

    def test_the_recorder_can_be_turned_off(self):
        service = self.serve("--config",
                             self.write_config({"recorder": {"enabled": False}}))
        self.assertIn(f"(plugins: {int(WITH_RUST)},", service.wait_for(READY))
        self.assert_stops(service)

    @unittest.skipUnless(WITH_RUST, "built without the Rust parts")
    def test_only_one_service_offers_mcp(self):
        first = self.serve()
        first.wait_for(READY)
        access = self.access_file().read_text()
        self.assert_refuses(self.serve(), 1, "t1000-mcp.so", "another T1000",
                            '"mcp": {"enabled": false}')
        self.assertEqual(self.access_file().read_text(), access)
        first.process.kill()  # This one cannot remove its file.
        first.finish()
        self.assertEqual(self.access_file().read_text(), access)
        second = self.serve()
        second.wait_for(READY)
        self.assertNotEqual(self.access_file().read_text(), access)
        self.assert_stops(second)

    def test_reads_the_usual_configuration_file(self):
        file = self.write_config(
            {"plugins": [{"path": os.path.relpath(PLUGINS / "visit_c.so",
                                                  self.home / "t1000")}]},
            "t1000/config.json")
        service = self.serve()
        self.assertEqual(service.wait_for(READY),
                         f"{READY} (plugins: {1 + OWN_PLUGINS}, configuration: {file})")
        self.assert_stops(service)
        self.assertIn("[visit-c] stopped", service.lines)

    def check_visit(self, name):
        service = self.serve_plugins((name, {"url": self.server.url("/")}))
        self.assert_visited(service, name.replace("_", "-"))
        self.assert_stops(service)
        self.assertEqual(self.server.requests.count("/"), 1)

    def test_a_c_plugin_opens_a_page(self):
        self.check_visit("visit_c")

    def test_a_cpp_plugin_opens_a_page(self):
        self.check_visit("visit_cpp")

    @unittest.skipUnless(WITH_RUST, "built without the Rust parts")
    def test_a_rust_plugin_opens_a_page(self):
        self.check_visit("visit_rust")

    def check_visit_through(self, name):
        """Let the C++ plugin call the command of another one."""
        command = name.replace("_", "-") + ".run"
        service = self.serve_plugins((name, {}), ("visit_cpp", {
            "url": self.server.url("/"), "through": command}))
        self.assert_visited(service, "visit-cpp")
        self.assert_stops(service)
        self.assertEqual(self.server.requests.count("/"), 1)

    def test_a_plugin_calls_the_command_of_a_c_plugin(self):
        self.check_visit_through("visit_c")

    @unittest.skipUnless(WITH_RUST, "built without the Rust parts")
    def test_a_plugin_calls_the_command_of_a_rust_plugin(self):
        self.check_visit_through("visit_rust")

    def test_stops_while_a_page_is_loading(self):
        service = self.serve_plugins(("visit_c", {"url": self.server.url("/held")}))
        self.assertTrue(self.server.held.wait(HANG_SECONDS))
        self.assertNotEqual(self.guests(), {})
        self.assert_stops(service)
        self.assertIn('"code":"shutting-down"', service.wait_for("[visit-c] visited: error"))

    def test_a_second_signal_ends_the_sessions_by_force(self):
        service = self.serve_plugins(("visit_c", {"url": self.server.url("/held")}))
        self.assertTrue(self.server.held.wait(HANG_SECONDS))
        engines = [pid for pid, name in self.guests().items()
                   if name == "alloy_guest_engine"]
        for pid in engines:  # Now no session can close by itself.
            os.kill(pid, signal.SIGSTOP)
        service.process.send_signal(signal.SIGTERM)
        service.wait_for("[visit-c] stopped")
        self.assert_stops(service)
        service.wait_for("t1000: ending the sessions by force")

    def test_says_why_a_plugin_does_not_work(self):
        for name, reason in (
                ("broken_version", "built for version 1 of the plugin interface"),
                ("broken_entry", "does not export t1000_plugin_entry"),
                ("broken_start", "start() failed: it is broken on purpose"),
                ("missing", "No such file")):
            with self.subTest(name):
                service = self.serve_plugins(("visit_c", {}), (name, {}))
                self.assert_refuses(service, 1, str(PLUGINS / f"{name}.so"), reason)

    def test_says_whether_it_blocks_advertisements(self):
        own = Path(T1000).resolve().parent / "lists"
        for settings, words in (
                ({}, f"ad blocking with the filter lists in {own}"),
                ({"enabled": False}, "no ad blocking: adblock.enabled is false")):
            with self.subTest(settings):
                service = self.serve("--config", self.write_config({"adblock": settings}))
                service.wait_for(words)
                service.wait_for(READY)
                self.assert_stops(service)
        lists = self.home / "lists"
        config = self.write_config({"adblock": {"lists": str(lists)}})
        self.assert_refuses(self.serve("--config", config), 2, "adblock.lists", str(lists),
                            "is not a directory")
        (lists / "lists/catalog").mkdir(parents=True)
        (lists / "lists/catalog/list_catalog.json").write_text("[]")
        service = self.serve("--config", config)
        service.wait_for(f"ad blocking with the filter lists in {lists}")
        service.wait_for(READY)
        self.assert_stops(service)

    def test_says_what_is_wrong_with_the_configuration(self):
        file = self.write_config({"sessions": {"maximum": 1}})
        self.assert_refuses(self.serve("--config", file), 2, file,
                            'unknown key "sessions.maximum"')
        self.assert_refuses(self.serve("--config", "missing.json"), 2, "missing.json")
        self.assert_refuses(self.serve("--port", "1"), 2, "unknown argument: --port")


if __name__ == "__main__":
    unittest.main()
