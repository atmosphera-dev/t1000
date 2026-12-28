# SPDX-FileCopyrightText: 2026 Alex Indigo
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Goes to sites with certificates of their own, with real guests.

For the variables see serve_test.py. Some tests need names that lead to an address
of this machine in the local network, see docs/DEVELOPMENT.md. Without them they are
skipped, but not in CI.
"""
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import hashlib
import ipaddress
import os
import socket
import ssl
import subprocess
import threading
import unittest

from api_test import ApiTestCase, T1000Error

HOME = "nas.home"
PUBLIC = "bank.t1000-test.com"
PINNED = "t1000-test.app"  # Browsers insist on HTTPS for all of .app.
LOCAL = [ipaddress.ip_network(text) for text in ("10.0.0.0/8", "172.16.0.0/12",
                                                 "192.168.0.0/16")]


def local_address(name):
    """Where |name| leads, if that is this machine by its address in the local network."""
    try:
        address = socket.gethostbyname(name)
        with socket.socket() as probe:
            probe.bind((address, 0))  # Only possible with an address of its own.
    except OSError:
        return None
    return address if any(ipaddress.ip_address(address) in one for one in LOCAL) else None


def make_certificate(folder, name, start="20250101000000Z", end="20450101000000Z"):
    """A self-signed certificate for |name|: the file, with its key, and its fingerprint."""
    folder.mkdir()
    kind = "IP" if name[0].isdigit() else "DNS"
    (folder / "index.txt").touch()
    (folder / "ca.cnf").write_text(f"""
[ca]
default_ca = own
[own]
database = {folder}/index.txt
new_certs_dir = {folder}
rand_serial = yes
default_md = sha256
policy = policy
x509_extensions = extensions
[policy]
commonName = supplied
[extensions]
subjectAltName = {kind}:{name}
[req]
distinguished_name = req_name
[req_name]
""")

    def openssl(*arguments):
        subprocess.run(["openssl", *arguments], check=True, capture_output=True,
                       cwd=folder)

    openssl("req", "-new", "-config", "ca.cnf", "-newkey", "rsa:2048", "-nodes", "-keyout",
            "key.pem", "-subj", f"/CN={name}", "-out", "request.pem")
    openssl("ca", "-batch", "-config", "ca.cnf", "-selfsign", "-keyfile", "key.pem", "-in",
            "request.pem", "-startdate", start, "-enddate", end, "-notext", "-out",
            "certificate.pem")
    certificate = (folder / "certificate.pem").read_text()
    file = folder / "both.pem"
    file.write_text(certificate + (folder / "key.pem").read_text())
    return file, hashlib.sha256(ssl.PEM_cert_to_DER_cert(certificate)).hexdigest()


class Page(BaseHTTPRequestHandler):
    def setup(self):
        self.request.do_handshake()
        super().setup()

    def do_GET(self):
        body = self.server.pages.get(self.path, "<!doctype html><title>Secret site</title>"
                                                "<h1>Inside</h1>").encode()
        self.send_response(200)
        self.send_header("Content-Type", "text/html")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def log_message(self, *_):
        pass


class SecureServer(ThreadingHTTPServer):
    """An HTTPS server at every address of this machine."""
    daemon_threads = True
    address_family = socket.AF_INET6

    def __init__(self, certificate):
        super().__init__(("::", 0), Page)
        self.pages = {}
        self.context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        self.show(certificate)
        # The handshake belongs to the thread of the connection.
        self.socket = self.context.wrap_socket(self.socket, server_side=True,
                                               do_handshake_on_connect=False)

    def server_bind(self):
        self.socket.setsockopt(socket.IPPROTO_IPV6, socket.IPV6_V6ONLY, 0)
        super().server_bind()

    def show(self, certificate):
        """Shows this certificate to those who connect from now on."""
        self.context.load_cert_chain(certificate)

    def handle_error(self, *_):
        pass  # Browsers hang up on a certificate that they do not trust.

    def url(self, host, path="/"):
        return f"https://{host}:{self.server_port}{path}"


class CertificatesTest(ApiTestCase):
    def setUp(self):
        super().setUp()
        self.made = 0

    def certificate(self, name, **dates):
        self.made += 1
        return make_certificate(self.home / f"certificate-{self.made}", name, **dates)

    def secure_server(self, certificate):
        server = SecureServer(certificate)
        threading.Thread(target=server.serve_forever, daemon=True).start()
        self.addCleanup(server.server_close)
        self.addCleanup(server.shutdown)
        return server

    def start(self, **config):
        self.service = self.serve_api(**config)
        self.client = self.connect()
        self.client.call("events.subscribe", prefixes=["certificate."])
        self.session, self.tab = self.open_tab(self.client)

    def go(self, url):
        return self.client.call("tab.goto", tab=self.tab, url=url)

    def refusal(self, url):
        """The error of a site that stays closed."""
        with self.assertRaises(T1000Error) as raised:
            self.go(url)
        self.assertEqual(raised.exception.code, "certificate-refused", raised.exception)
        return raised.exception

    def accept(self, refused):
        """Accepts what |refused| tells of, and nothing else."""
        site = {key: refused.details[key]
                for key in ("scheme", "host", "port", "address", "fingerprint")}
        answer = self.client.call("certificate.accept", session=self.session, **site)
        self.assertEqual(answer["accepted"], site)

    def accepted_at(self, host):
        """The next event about an accept at |host|. A name can have two addresses."""
        while True:
            event = self.client.next_event()
            self.assertEqual(event["name"], "certificate.accepted")
            if event["data"]["host"] == host:
                return event

    def tab_now(self):
        return self.client.call("session.list")["sessions"][0]["tabs"][0]

    def needs(self, name):
        address = local_address(name)
        if address is None:
            message = f"{name} does not lead to this machine in the local network"
            if os.environ.get("CI"):
                self.fail(message)
            self.skipTest(message)
        return address

    def test_opens_development_servers_on_this_machine(self):
        file, fingerprint = self.certificate("localhost")
        server = self.secure_server(file)
        self.start()
        for host in ("localhost", "app.localhost", "127.0.0.1", "[::1]"):
            with self.subTest(host):
                answer = self.go(server.url(host))
                self.assertEqual((answer["status"], answer["title"]), (200, "Secret site"))
                self.assertEqual(self.tab_now()["certificate"], "accepted")
                event = self.accepted_at(host)
                self.assertEqual(event["data"]["fingerprint"], fingerprint)
                self.assertIn(event["data"]["address"], ("127.0.0.1", "::1"))
        self.assertEqual(self.go(self.server.url("/"))["status"], 200)
        self.assertNotIn("certificate", self.tab_now())
        self.assert_stops(self.service)

    def test_opens_a_home_site_in_the_local_network(self):
        address = self.needs(HOME)
        file, _ = self.certificate(HOME)
        server = self.secure_server(file)
        self.start()
        self.assertEqual(self.go(server.url(HOME))["title"], "Secret site")
        self.assertEqual(self.tab_now()["certificate_by"], {"rule": "*.home"})
        self.assertEqual(self.client.next_event()["data"]["address"], address)

    def test_a_public_name_at_a_local_address_stays_closed_until_a_call(self):
        address = self.needs(PUBLIC)
        file, fingerprint = self.certificate(PUBLIC)
        server = self.secure_server(file)
        self.start()
        refused = self.refusal(server.url(PUBLIC))
        self.assertEqual(refused.details, {
            "scheme": "https", "host": PUBLIC, "port": server.server_port, "address": address,
            "fingerprint": fingerprint, "problems": ["unknown-issuer"], "can_accept": True,
            "public_name_at_local_address": True, "status": -202})
        self.assertIn("Take care", str(refused))
        self.assertNotIn("Inside", self.client.call("page.read", tab=self.tab)["text"])

        self.accept(refused)
        self.assertEqual(self.client.call("tab.reload", tab=self.tab)["title"], "Secret site")
        self.assertEqual(self.go(server.url(PUBLIC, "/more"))["title"], "Secret site")
        self.assertEqual(self.tab_now()["certificate_by"]["by_kind"], "agent")

        # What was accepted says nothing about another port.
        other_file, other = self.certificate(PUBLIC)
        second = self.secure_server(other_file)
        self.assertEqual(self.refusal(second.url(PUBLIC)).details["fingerprint"], other)

    def test_another_certificate_at_the_same_place_is_refused(self):
        file, fingerprint = self.certificate("localhost")
        server = self.secure_server(file)
        self.start(certificates={"defaults": False})
        refused = self.refusal(server.url("localhost"))
        self.assertFalse(refused.details["public_name_at_local_address"])
        self.accept(refused)
        try:
            answer = self.go(server.url("localhost"))
        except T1000Error as at_its_other_address:  # It has two.
            self.accept(at_its_other_address)
            answer = self.go(server.url("localhost"))
        self.assertEqual(answer["title"], "Secret site")
        other_file, other = self.certificate("localhost")
        server.show(other_file)
        # Each answer of this server ends its connection, so the next one is new.
        refused = self.refusal(server.url("localhost", "/again"))
        self.assertEqual(refused.details["fingerprint"], other)
        self.assertIn("Another certificate", str(refused))
        self.assert_fails("unknown-certificate", self.client.call, "certificate.accept",
                          session=self.session, host="localhost", port=1,
                          address="127.0.0.1", fingerprint=other)

    def test_a_rule_can_name_the_certificate(self):
        file, fingerprint = self.certificate("localhost")
        server = self.secure_server(file)
        self.start(certificates={"accept": [
            {"name": "localhost", "addresses": "this-machine", "fingerprint": fingerprint}]})
        self.assertEqual(self.go(server.url("localhost"))["title"], "Secret site")
        other_file, _ = self.certificate("localhost")
        self.refusal(self.secure_server(other_file).url("localhost"))

    def test_says_what_is_wrong_with_a_certificate(self):
        self.start(certificates={"defaults": False})
        expired, _ = self.certificate("localhost", start="20200101000000Z",
                                      end="20210101000000Z")
        details = self.refusal(self.secure_server(expired).url("localhost")).details
        # Chromium does not look at the dates if it does not know the issuer.
        self.assertEqual(details["problems"], ["unknown-issuer"])
        other, _ = self.certificate("other.example")
        details = self.refusal(self.secure_server(other).url("localhost")).details
        self.assertEqual(details["problems"], ["unknown-issuer", "other-name"])

    def test_nobody_accepts_what_the_browser_forbids(self):
        address = self.needs(PINNED)
        file, fingerprint = self.certificate(PINNED)
        server = self.secure_server(file)
        self.start(certificates={"accept": [{"name": PINNED, "addresses": "any"}]})
        refused = self.refusal(server.url(PINNED))
        self.assertFalse(refused.details["can_accept"])
        self.assert_fails("cannot-accept", self.client.call, "certificate.accept",
                          session=self.session, host=PINNED, port=server.server_port,
                          address=address, fingerprint=fingerprint)

    def test_a_page_loads_without_what_was_refused(self):
        file, fingerprint = self.certificate("localhost")
        server = self.secure_server(file)
        self.start()
        # 127.0.0.2 is this machine, too, but no rule has that name.
        images = "".join(f"<img src='{server.url(host, f'/{i}')}'>"
                         for i, host in enumerate(["127.0.0.2", "localhost", "127.0.0.2"]))
        self.server.pages["/mixed"] = f"<!doctype html><title>Mixed</title>{images}"
        self.assertEqual(self.go(self.server.url("/mixed"))["title"], "Mixed")
        told = {}
        while len(told) < 2:
            event = self.client.next_event()
            told[event["name"]] = event["data"]
        self.assertEqual(told["certificate.accepted"]["host"], "localhost")
        self.assertEqual(told["certificate.refused"]["host"], "127.0.0.2")
        self.assertEqual(told["certificate.refused"]["for"], "resource")
        refused = self.tab_now()["refused_certificates"]
        self.assertEqual([(one["host"], one["fingerprint"]) for one in refused],
                         [("127.0.0.2", fingerprint)])

    def test_the_tools_for_testing_never_wait_for_a_certificate(self):
        file, _ = self.certificate("localhost")
        server = self.secure_server(file)
        server.pages["/mixed"] = ("<!doctype html><title>Mixed</title>"
                                  f"<img src='{server.url('127.0.0.2')}'>")
        self.start()

        def use_tools():
            script = self.client.call("page.run", tab=self.tab, script="document.title")
            self.client.call("console.read", tab=self.tab)
            requests = self.client.call("network.list", tab=self.tab)
            return script["value"], requests

        self.go(self.server.url("/"))
        use_tools()
        self.go(server.url("localhost", "/mixed"))
        title, requests = use_tools()
        self.assertEqual(title, "Mixed")
        self.assertIn("127.0.0.2", str(requests))
        self.refusal(server.url("127.0.0.2"))
        use_tools()
        self.assertEqual(self.go(server.url("localhost"))["title"], "Secret site")
        self.assertEqual(use_tools()[0], "Secret site")


if __name__ == "__main__":
    unittest.main()
