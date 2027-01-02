# SPDX-FileCopyrightText: 2026 Alex Indigo
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Exercise an installed release as a normal user, with only a local test page."""
import argparse
import http.server
import json
import os
from pathlib import Path
import queue
import re
import signal
import subprocess
import threading
import time


def run(command):
    done = subprocess.run(command, text=True, capture_output=True, timeout=150)
    print("$", *map(str, command), "\n", done.stdout, done.stderr,
          f"[exit {done.returncode}]", flush=True)
    return done


def required_tools(recording):
    """Check tools used by this trial, without freezing future releases' inventory."""
    return {"session_open", "session_close", "tab_open", "page_act"} | (
        {"recording_start", "recording_stop"} if recording else set())


def remaining(deadline):
    left = deadline - time.monotonic()
    if left <= 0:
        raise TimeoutError("release trial response deadline")
    return left


def validate_check(code, report, recording, negative=False):
    if negative:
        assert code == 1 and report["ok"] is False and report["failure"], report
        return
    assert code == 0 and report["ok"] is True and report["failure"] is None, report
    assert report["protection"]["filesystem"] == "data-writes-denied", report
    assert report["navigation"]["title"] == "Release package trial", report
    if recording != "any":
        assert report["recording"]["on"] == (recording == "on"), report


class Page(http.server.BaseHTTPRequestHandler):
    def do_GET(self):
        body = (b"<!doctype html><title>Release package trial</title><h1>Release package trial</h1>"
                b"<button onclick=\"said.textContent='Ordered'\">Order</button><p id=said>Tea</p>"
                b"<script>setInterval(()=>document.body.style.background="
                b"`rgb(${Math.random()*255},90,150)`,100)</script>")
        self.send_response(200)
        self.send_header("Content-Type", "text/html")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def log_message(self, *args):
        pass


class Service:
    def __init__(self, program, output):
        self.process = subprocess.Popen([program, "serve"], text=True,
                                        stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        self.lines = queue.Queue()
        self.log = (output / "service.log").open("w", encoding="utf-8")
        self.reader = threading.Thread(target=self.read, daemon=True)
        self.reader.start()

    def read(self):
        for line in self.process.stdout:
            self.log.write(line)
            self.log.flush()
            self.lines.put(line)
        self.lines.put(None)

    def ready(self):
        deadline = time.monotonic() + 90
        while True:
            line = self.lines.get(timeout=remaining(deadline))
            if line is None:
                raise AssertionError("T1000 ended before it was ready")
            if line.startswith("t1000 is ready"):
                return

    def close(self):
        if self.process.poll() is None:
            self.process.send_signal(signal.SIGTERM)
        assert self.process.wait(60) == 0
        self.reader.join(10)
        assert not self.reader.is_alive()
        self.log.close()


class Agent:
    def __init__(self, program):
        self.process = subprocess.Popen([program], text=True, stdin=subprocess.PIPE,
                                        stdout=subprocess.PIPE)
        self.answers = queue.Queue()
        self.number = 0
        threading.Thread(target=self.read, daemon=True).start()
        self.ask("initialize", protocolVersion="2025-06-18", capabilities={},
                 clientInfo={"name": "release-trial", "version": "1"})
        self.process.stdin.write('{"jsonrpc":"2.0","method":"notifications/initialized"}\n')
        self.process.stdin.flush()

    def read(self):
        for line in self.process.stdout:
            self.answers.put(json.loads(line))
        self.answers.put({"error": "stdio ended"})

    def ask(self, method, **params):
        self.number += 1
        self.process.stdin.write(json.dumps(
            {"jsonrpc": "2.0", "id": self.number, "method": method, "params": params}) + "\n")
        self.process.stdin.flush()
        deadline = time.monotonic() + 120
        while True:
            answer = self.answers.get(timeout=remaining(deadline))
            assert "error" not in answer, answer
            if answer.get("id") == self.number:
                return answer["result"]

    def call(self, which, /, **arguments):
        result = self.ask("tools/call", name=which, arguments=arguments)
        assert not result.get("isError"), result
        text = "\n".join(part["text"] for part in result["content"] if part["type"] == "text")
        print(which, text, flush=True)
        return text

    def close(self):
        self.process.stdin.close()
        assert self.process.wait(30) == 0


def playable(film):
    probe = run(["ffprobe", "-v", "error", "-count_frames", "-select_streams", "v:0",
                 "-show_entries", "stream=codec_name,nb_read_frames", "-of", "json", str(film)])
    assert probe.returncode == 0
    stream = json.loads(probe.stdout)["streams"][0]
    assert stream["codec_name"] == "vp9" and int(stream["nb_read_frames"]) > 0, stream
    assert run(["ffmpeg", "-v", "error", "-i", str(film), "-f", "null", "-"]).returncode == 0


def observe_package_profiles(service_pid, output):
    """Elevate only the procfs observer, not the browser or MCP agent."""
    observed = run(["sudo", "env", f"TMPDIR={os.environ['TMPDIR']}", "python3", "-B",
                    str(Path(__file__).with_name("release_profiles.py")),
                    "--service-pid", str(service_pid), "--output", str(output / "profiles.json")])
    assert observed.returncode == 0, "live package profile observation failed"


def mcp_trial(program, stdio, output, url, recording, package_profiles=False):
    service = Service(program, output)
    agent = None
    try:
        service.ready()
        agent = Agent(stdio)
        tools = agent.ask("tools/list")["tools"]
        assert required_tools(recording) <= {tool["name"] for tool in tools}
        print("tools/list:", len(tools), "tools; required tools present", flush=True)
        session = json.loads(agent.call("session_open", name="Release package"))["session"]
        page = agent.call("tab_open", session=session, url=url, read=True)
        assert "Release package trial" in page
        if package_profiles:
            observe_package_profiles(service.process.pid, output)
        tab = re.search(r"t-[0-9a-f]{32}", page)[0]
        ref = re.search(r'button "Order" \[ref=(\w+)\]', page)[1]
        if recording:
            agent.call("recording_start", session=session)
        assert "Ordered" in agent.call("page_act", tab=tab, ref=ref, action="press", read=True)
        if recording:
            ended = json.loads(agent.call("recording_stop", session=session))
            assert ended["video"] and not ended.get("problems"), ended
            films = sorted((output / "data/t1000/recordings").rglob("*.webm"))
            assert films, ended
            playable(films[-1])
        agent.call("session_close", session=session)
    finally:
        try:
            if agent:
                agent.close()
        finally:
            service.close()


def smoke(program, stdio, output, recording, negative, package_profiles=False):
    assert os.getuid() != 0, "Run the browser as a normal user"
    output.mkdir(parents=True, exist_ok=True)
    for name in ("config", "data", "run", "tmp"):
        (output / name).mkdir(mode=0o700, exist_ok=True)
    os.environ.update(XDG_CONFIG_HOME=str(output / "config"), XDG_DATA_HOME=str(output / "data"),
                      XDG_RUNTIME_DIR=str(output / "run"), TMPDIR=str(output / "tmp"))
    pages = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Page)
    threading.Thread(target=pages.serve_forever, daemon=True).start()
    try:
        url = f"http://localhost:{pages.server_port}/"
        checked = run([program, "check", "--json", "--timeout", "60", "--url", url])
        report = json.loads(checked.stdout)
        (output / "check.json").write_text(json.dumps(report, indent=2) + "\n")
        validate_check(checked.returncode, report, recording, negative)
        if not negative:
            mcp_trial(program, stdio, output, url, report["recording"]["on"], package_profiles)
        print("PASS: expected failure without the AppArmor profile" if negative else
              "PASS: protected page, MCP stdio, interaction and optional recording", flush=True)
    finally:
        pages.shutdown()
        pages.server_close()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--program", default="t1000")
    parser.add_argument("--stdio", default="t1000-mcp-stdio")
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--recording", choices=("on", "off", "any"), default="any")
    parser.add_argument("--expect-check-failure", action="store_true")
    parser.add_argument("--package-profiles", action="store_true",
                        help="observe the live installed DEB's three AppArmor labels")
    given = parser.parse_args()
    if given.package_profiles and given.expect_check_failure:
        parser.error("--package-profiles requires a successful live session")
    smoke(given.program, given.stdio, given.output.resolve(), given.recording,
          given.expect_check_failure, given.package_profiles)


if __name__ == "__main__":
    main()
