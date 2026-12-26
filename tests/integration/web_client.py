# SPDX-FileCopyrightText: 2026 Alex Indigo
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Carries messages over a WebSocket, with nothing but the standard library."""
import base64
import hashlib
import json
import os
import socket
import struct
from urllib.parse import urlsplit

TEXT, BINARY, CLOSE, PING, PONG = 1, 2, 8, 9, 10


class Refused(Exception):
    """T1000 did not open the WebSocket."""

    def __init__(self, status, body):
        super().__init__(f"{status}: {body}")
        self.status = status


class WebSocket:
    def __init__(self, url, timeout, **headers):
        address = urlsplit(url)
        self.close_code = None
        self.pictures = []
        self.socket = socket.create_connection((address.hostname, address.port), timeout)
        self.stream = self.socket.makefile("rb")
        key = base64.b64encode(os.urandom(16)).decode()
        lines = {"Host": address.netloc, "Upgrade": "websocket", "Connection": "Upgrade",
                 "Sec-WebSocket-Key": key, "Sec-WebSocket-Version": "13", **headers}
        request = f"GET {address.path} HTTP/1.1\r\n" + "".join(
            f"{name}: {value}\r\n" for name, value in lines.items() if value) + "\r\n"
        self.socket.sendall(request.encode())
        status, answer = self.read_answer()
        if status != 101:
            body = self.stream.read(int(answer.get("content-length", 0))).decode()
            self.close()
            raise Refused(status, body)
        proof = hashlib.sha1(f"{key}258EAFA5-E914-47DA-95CA-C5AB0DC85B11".encode())
        if answer["sec-websocket-accept"] != base64.b64encode(proof.digest()).decode():
            raise ValueError("a wrong answer to the key")

    def read_answer(self):
        status = int(self.stream.readline().split()[1])
        headers = {}
        while line := self.stream.readline().decode().strip():
            name, _, value = line.partition(":")
            headers[name.lower()] = value.strip()
        return status, headers

    def send(self, text):
        self.send_frame(TEXT, text.encode())

    def send_frame(self, kind, data):
        mask = os.urandom(4)
        if len(data) < 126:
            size = struct.pack(">B", 0x80 | len(data))
        elif len(data) < 65536:
            size = struct.pack(">BH", 0x80 | 126, len(data))
        else:
            size = struct.pack(">BQ", 0x80 | 127, len(data))
        masked = bytes(byte ^ mask[i % 4] for i, byte in enumerate(data))
        self.socket.sendall(bytes([0x80 | kind]) + size + mask + masked)

    def receive(self):
        while True:
            kind, data = self.read_frame()
            if kind == TEXT:
                return data.decode()
            if kind == BINARY:
                (size,) = struct.unpack(">I", data[:4])
                self.pictures.append(data[4 + size:])
                about = json.loads(data[4:4 + size])
                return json.dumps({"method": "picture", "params": about})
            if kind == PING:
                self.send_frame(PONG, data)
            if kind == CLOSE:
                self.close_code = struct.unpack(">H", data[:2])[0] if data else None
                raise ConnectionError("T1000 has closed the connection")

    def read_frame(self):
        first, size = self.read(2)
        if not first & 0x80 or size & 0x80:
            raise ValueError("not a whole frame without a mask")
        if size == 126:
            (size,) = struct.unpack(">H", self.read(2))
        elif size == 127:
            (size,) = struct.unpack(">Q", self.read(8))
        return first & 15, self.read(size)

    def read(self, size):
        data = self.stream.read(size)
        if len(data) < size:
            raise ConnectionError("T1000 has closed the connection")
        return data

    def take_picture(self, about):
        """As LocalSocket does it."""
        picture = self.pictures.pop(0)
        if len(picture) != about["size"]:
            raise ValueError("a wrong size")
        return picture

    def close(self):
        self.stream.close()
        self.socket.close()
