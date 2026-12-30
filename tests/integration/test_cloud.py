"""Real TLS on loopback only. Every credential lives in a temporary directory."""
import contextlib
import http.server
import os
from pathlib import Path
import queue
import shutil
import socket
import ssl
import subprocess
import sys
import tempfile
import threading
import time
import unittest

from host import run, send, service

sys.argv.pop(1)


def wait_for(peer, text, command="STATUS", timeout=7):
    until = time.monotonic() + timeout
    while time.monotonic() < until:
        row = send(peer, command)
        if text in row:
            return row
        time.sleep(0.03)
    raise AssertionError((text, row))


def reply(request):
    version, device, nonce, kind, *rest = request.split()
    assert version == "NCU1" and device == "car01" and len(nonce) == 32
    response = {"LOGIN": "LOGIN_OK", "HEARTBEAT": "PONG"}.get(kind)
    if kind == "UPLOAD":
        response = "ACK " + rest[0]
    return f"{version} {device} {nonce} {response}"


@contextlib.contextmanager
def endpoint(folder, responder=reply):
    inbox = queue.Queue()

    class Handler(http.server.BaseHTTPRequestHandler):
        def log_message(self, *args):
            pass

        def do_POST(self):
            assert self.path == "/v1/devices/car01/events"
            assert self.headers.get_content_type() == "text/plain"
            assert self.connection.getpeercert()["subject"][0][0] == ("commonName", "car01")
            message = self.rfile.read(int(self.headers["Content-Length"])).decode()
            inbox.put(message)
            answer = responder(message).encode()
            self.send_response(200)
            self.send_header("Content-Length", str(len(answer)))
            self.end_headers()
            self.wfile.write(answer)

    context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    context.minimum_version = ssl.TLSVersion.TLSv1_2
    context.load_cert_chain(folder / "server.pem", folder / "server.key")
    context.load_verify_locations(folder / "ca.pem")
    context.verify_mode = ssl.CERT_REQUIRED
    with http.server.ThreadingHTTPServer(("127.0.0.1", 0), Handler) as server:
        server.socket = context.wrap_socket(server.socket, server_side=True)
        thread = threading.Thread(target=server.serve_forever, daemon=True)
        thread.start()
        try:
            yield str(server.server_port), inbox
        finally:
            server.shutdown()
            thread.join(timeout=2)


class Cloud(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        directory = tempfile.TemporaryDirectory()
        cls.addClassCleanup(directory.cleanup)
        cls.folder = Path(directory.name)

        def openssl(*args):
            subprocess.run(["openssl", *args], cwd=cls.folder, check=True, capture_output=True, timeout=10)

        keygen = ["-newkey", "ec", "-pkeyopt", "ec_paramgen_curve:prime256v1", "-nodes"]
        openssl("req", "-x509", *keygen, "-days", "2", "-subj", "/CN=Test CA",
                "-keyout", "ca.key", "-out", "ca.pem", "-addext", "basicConstraints=critical,CA:TRUE")
        for name in ["server", "car01", "car02"]:
            openssl("req", "-new", *keygen, "-subj", "/CN=" + name,
                    "-keyout", name + ".key", "-out", name + ".csr")
            extensions = ("subjectAltName=IP:127.0.0.1\nextendedKeyUsage=serverAuth\n"
                          if name == "server" else "extendedKeyUsage=clientAuth\n")
            (cls.folder / "ext").write_text(extensions)
            openssl("x509", "-req", "-days", "2", "-in", name + ".csr", "-CA", "ca.pem",
                    "-CAkey", "ca.key", "-CAcreateserial", "-extfile", "ext", "-out", name + ".pem")
            (cls.folder / (name + ".key")).chmod(0o600)

    def setUp(self):
        folder = self.folder
        key = folder / "outbox.key"
        key.write_bytes(os.urandom(32))
        key.chmod(0o600)
        self.outbox = folder / self._testMethodName
        self.options = dict(NCU_CLOUD="https", NCU_CLOUD_HOST="127.0.0.1", NCU_DEVICE_ID="car01",
                            NCU_TLS_CA=str(folder / "ca.pem"), NCU_TLS_CERT=str(folder / "car01.pem"),
                            NCU_TLS_KEY=str(folder / "car01.key"), NCU_OUTBOX=str(self.outbox),
                            NCU_KEY_FILE=str(key))

    def test_config_and_identity(self):
        run("", 1, **self.options)
        unsafe = self.folder / "unsafe.key"
        shutil.copyfile(self.folder / "car01.key", unsafe)
        unsafe.chmod(0o644)
        for override in [dict(NCU_CLOUD="http"), dict(NCU_DEVICE_ID="car02"), dict(NCU_DEVICE_ID="#"),
                         dict(NCU_CLOUD_HOST="x/path"), dict(NCU_CLOUD_PORT="65536"),
                         dict(NCU_CLOUD_LOCATION="yes"), dict(NCU_TLS_KEY=str(unsafe)),
                         dict(NCU_TLS_KEY=str(self.folder / "car02.key")), dict(NCU_OUTBOX="")]:
            run("", 1, NCU_BACKEND="service", **{**self.options, **override})
        run("", 1, NCU_BACKEND="service", NCU_TLS_KEY=str(unsafe))
        self.assertFalse(self.outbox.exists())

    def test_https_ack_privacy_and_session(self):
        with endpoint(self.folder) as (port, inbox):
            self.options["NCU_CLOUD_PORT"] = port
            with service(**self.options) as peer:
                wait_for(peer, "session=2")
                self.assertTrue(inbox.get(timeout=2).endswith(" LOGIN"))
                for fake in ["ACK 1", "LOGIN_OK", "LINK DOWN"]:
                    send(peer, fake, "REJECTED")
                self.assertNotIn("UPLOAD", send(peer, "GNSS 101 202"))
                message = inbox.get(timeout=2)
                self.assertIn(" UPLOAD 1 0 POSITION ", message)
                self.assertNotIn("lat=", message)
                self.assertNotIn("lon=", message)
                self.assertIn("depth=0", wait_for(peer, "acked=1"))
                self.assertIn("confirmed=2", send(peer, "CLOUD"))
            block = self.outbox.read_bytes()
            self.assertEqual(block[:4], b"NCU1")
            self.assertNotIn(b"POSITION", block)
            other = {**self.options, "NCU_DEVICE_ID": "car02", "NCU_TLS_CERT": str(self.folder / "car02.pem"),
                     "NCU_TLS_KEY": str(self.folder / "car02.key")}
            run("", 1, NCU_BACKEND="service", **other)
            self.assertEqual(block, self.outbox.read_bytes())

    def test_reconnect_and_heartbeat(self):
        received = []

        def respond(message):
            received.append(message)
            if len(received) == 1:
                return "LOGIN_OK"
            return reply(message)

        with endpoint(self.folder, respond) as (port, inbox):
            with service(**self.options, NCU_CLOUD_PORT=port) as peer:
                send(peer, "BAT 12000")
                wait_for(peer, "failures=1", "CLOUD")
                self.assertIn("depth=1", send(peer, "STATUS"))
                wait_for(peer, "acked=1")
                self.assertIn("confirmed=3", wait_for(peer, "confirmed=3", "CLOUD", timeout=20))
                self.assertEqual([inbox.get(timeout=1).split()[3] for _ in range(4)],
                                 ["LOGIN", "LOGIN", "UPLOAD", "HEARTBEAT"])
                self.assertEqual(len(set(x.split()[2] for x in received)), 4)

    def test_mqtt_unreachable(self):
        with socket.socket() as reservation:
            reservation.bind(("127.0.0.1", 0))
            self.options.update(NCU_CLOUD="mqtts", NCU_CLOUD_PORT=str(reservation.getsockname()[1]))
            with service(**self.options) as peer:
                send(peer, "BAT 12000")
                wait_for(peer, "failures=1", "CLOUD")
                status = send(peer, "STATUS")
                self.assertIn("depth=1", status)
                self.assertIn("acked=0", status)
                self.assertIn("SELFTEST PASS", send(peer, "SELFTEST"))

    def test_stale_reply_and_retry(self):
        old = []

        def stale(message):
            if " UPLOAD " in message:
                old.append(reply(message))
                if len(old) == 1:
                    return old[0].replace("ACK 1", "ACK 2")
                if len(old) == 2:
                    return old[0]
            return reply(message)

        with endpoint(self.folder, stale) as (port, inbox):
            with service(**self.options, NCU_CLOUD_PORT=port) as peer:
                wait_for(peer, "session=2")
                send(peer, "CAN A 123#0102")
                wait_for(peer, "rejected=2", "CLOUD")
                self.assertIn("depth=1", send(peer, "STATUS"))
                self.assertIn("timeouts=2", wait_for(peer, "acked=1"))
                self.assertEqual(len(set(old)), 3)
                self.assertEqual(inbox.qsize(), 4)

    def test_tls_failure_and_encrypted_restart(self):
        with endpoint(self.folder) as (port, inbox):
            self.options.update(NCU_CLOUD_PORT=port, NCU_CLOUD_LOCATION="1")
            with service(**{**self.options, "NCU_CLOUD_HOST": "localhost"}) as peer:
                send(peer, "GNSS 101 202")
                wait_for(peer, "failures=1", "CLOUD")
                self.assertIn("depth=1", send(peer, "STATUS"))
                self.assertTrue(inbox.empty())
            self.assertNotIn(b"lat=101", self.outbox.read_bytes())
            with service(**self.options) as peer:
                wait_for(peer, "acked=1")
                self.assertTrue(inbox.get(timeout=2).endswith(" LOGIN"))
                self.assertIn("lat=101 lon=202", inbox.get(timeout=2))

    def test_mqtt_application_ack(self):
        with socket.socket() as reservation:
            reservation.bind(("127.0.0.1", 0))
            port = str(reservation.getsockname()[1])
        config = self.folder / "mosquitto.conf"
        config.write_text(f"listener {port} 127.0.0.1\nallow_anonymous true\nrequire_certificate true\n"
                          f"cafile {self.folder}/ca.pem\ncertfile {self.folder}/server.pem\n"
                          f"keyfile {self.folder}/server.key\n")
        args = ["-h", "127.0.0.1", "-p", port, "-q", "1", "--cafile", str(self.folder / "ca.pem"),
                "--cert", str(self.folder / "car02.pem"), "--key", str(self.folder / "car02.key")]
        topic = "ncu/v1/car01/"
        with contextlib.ExitStack() as stack:
            def start(command):
                child = subprocess.Popen(command, stdout=subprocess.PIPE, text=True)
                stack.enter_context(child)
                stack.callback(child.terminate)
                return child

            broker = start(["mosquitto", "-c", str(config)])
            for _ in range(100):
                self.assertIsNone(broker.poll())
                with socket.socket() as probe:
                    if probe.connect_ex(("127.0.0.1", int(port))) == 0:
                        break
                time.sleep(0.02)
            sub = start(["mosquitto_sub", *args, "-t", topic + "events", "-W", "12"])
            time.sleep(0.3)

            def publish(text):
                subprocess.run(["mosquitto_pub", *args, "-t", topic + "ack", "-m", text],
                               timeout=3, check=True)

            self.options.update(NCU_CLOUD="mqtts", NCU_CLOUD_PORT=port)
            with service(**self.options) as peer:
                login = sub.stdout.readline().strip()
                self.assertTrue(login.endswith(" LOGIN"), login)
                publish(reply(login))
                wait_for(peer, "session=2")
                send(peer, "BAT 12400")
                request = sub.stdout.readline().strip()
                self.assertIn(" UPLOAD 1 0 SUPPLY ", request)
                publish(reply(login))
                self.assertIn("depth=1", send(peer, "STATUS"))
                publish(reply(request))
                self.assertIn("depth=0", wait_for(peer, "acked=1"))
                self.assertIn("transport=mqtts", send(peer, "CLOUD"))


if __name__ == "__main__":
    unittest.main(verbosity=2)
