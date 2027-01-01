# SPDX-FileCopyrightText: 2026 Alex Indigo
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Shared real HTTP MCP client for integration tests, independent of api_test."""
import json
import urllib.request

from check_test import HANG_SECONDS


class McpAgent:
    """An agent as people have one: it calls tools over MCP."""

    def __init__(self, access):
        self.access = access
        self.headers = {}
        self.last_id = 0
        answer = self.send("initialize", protocolVersion="2025-06-18", capabilities={},
                           clientInfo={"name": "claude", "version": "1"})
        self.initialized = answer
        self.headers["MCP-Protocol-Version"] = answer["protocolVersion"]
        self.send("notifications/initialized", is_call=False)

    def send(self, method, is_call=True, **params):
        message = {"jsonrpc": "2.0", "method": method, "params": params}
        if is_call:
            self.last_id += 1
            message["id"] = self.last_id
        request = urllib.request.Request(self.access["url"], json.dumps(message).encode(), {
            "Authorization": f"Bearer {self.access['token']}", "Content-Type": "application/json",
            "Accept": "application/json, text/event-stream", **self.headers})
        with urllib.request.urlopen(request, timeout=HANG_SECONDS) as answer:
            if "Mcp-Session-Id" in answer.headers:
                self.headers["Mcp-Session-Id"] = answer.headers["Mcp-Session-Id"]
            if not is_call:
                return None
            lines = answer.read().decode().splitlines()
        # Either the answer itself, or a stream of events with it.
        texts = [line.removeprefix("data:") for line in lines if line.startswith("data:")]
        for text in texts or ["".join(lines)]:
            told = json.loads(text) if text.strip() else {}
            if told.get("id") == message["id"]:
                return told["result"]
        raise AssertionError(f"no answer in {lines}")

    def call(self, tool, **arguments):
        """What the agent gets to read, and whether that is an error."""
        result = self.send("tools/call", name=tool, arguments=arguments)
        text = "\n".join(part["text"] for part in result["content"] if part["type"] == "text")
        return text, result.get("isError", False)

    def result(self, tool, **arguments):
        text, is_error = self.call(tool, **arguments)
        if is_error:
            raise AssertionError(text)
        return json.loads(text)
