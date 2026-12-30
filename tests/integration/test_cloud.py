"""Real TLS on loopback only. Every credential lives in a temporary directory."""
import contextlib
from datetime import datetime, timedelta, timezone
import http.server
import os
from pathlib import Path
import queue
import shutil
import signal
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
def endpoint(folder, responder=reply, serials=None):
    inbox = queue.Queue()

    class Handler(http.server.BaseHTTPRequestHandler):
        def log_message(self, *args):
            pass

        def do_POST(self):
            assert self.path == "/v1/devices/car01/events"
            assert self.headers.get_content_type() == "text/plain"
            assert self.connection.getpeercert()["subject"][0][0] == ("commonName", "car01")
            if serials is not None:
                serials.append(self.connection.getpeercert()["serialNumber"])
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
        openssl("req", "-x509", *keygen, "-days", "365", "-subj", "/CN=Test CA",
                "-keyout", "ca.key", "-out", "ca.pem", "-addext", "basicConstraints=critical,CA:TRUE")
        for name in ["server", "car01", "car02", "renewed"]:
            cn = "car01" if name == "renewed" else name
            days = "90" if name == "renewed" else "2"
            openssl("req", "-new", *keygen, "-subj", "/CN=" + cn,
                    "-keyout", name + ".key", "-out", name + ".csr")
            extensions = ("subjectAltName=IP:127.0.0.1\nextendedKeyUsage=serverAuth\n"
                          if name == "server" else "extendedKeyUsage=clientAuth\n")
            (cls.folder / "ext").write_text(extensions)
            openssl("x509", "-req", "-days", days, "-in", name + ".csr", "-CA", "ca.pem",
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
                         dict(NCU_CLOUD_LOCATION="yes"), dict(NCU_TLS_RELOAD_SEC="4"),
                         dict(NCU_TLS_RELOAD_SEC="x"), dict(NCU_TLS_KEY=str(unsafe)),
                         dict(NCU_TLS_KEY=str(self.folder / "car02.key")), dict(NCU_OUTBOX="")]:
            run("", 1, NCU_BACKEND="service", **{**self.options, **override})
        run("", 1, NCU_BACKEND="service", NCU_TLS_KEY=str(unsafe))
        self.assertFalse(self.outbox.exists())

    def install(self, identity, *, certificate_only=False):
        for suffix, env in [("pem", "NCU_TLS_CERT"), ("key", "NCU_TLS_KEY")]:
            path = self.folder / (self._testMethodName + "." + suffix)
            tmp = path.with_suffix("." + suffix + ".new")
            shutil.copy(self.folder / (identity + "." + suffix), tmp)
            os.replace(tmp, path)
            self.options[env] = str(path)
            if certificate_only:
                break

    def test_certificate_reload(self):
        serials = []
        self.install("car01")
        with endpoint(self.folder, serials=serials) as (port, inbox):
            with service(**self.options, NCU_CLOUD_PORT=port, include_process=True) as (peer, proc):
                wait_for(peer, "session=2")
                self.assertIn("state=EXPIRING", send(peer, "CERT"))
                send(peer, "CERT RELOAD")
                wait_for(peer, "reload=unchanged", "CERT")
                self.install("renewed", certificate_only=True)
                send(peer, "CERT RELOAD")
                wait_for(peer, "reload=invalid", "CERT")
                send(peer, "BAT 12000")
                wait_for(peer, "acked=1")
                self.assertEqual(serials[0], serials[1])
                self.install("renewed")
                proc.send_signal(signal.SIGHUP)
                status = wait_for(peer, "reload=applied", "CERT")
                self.assertIn("state=VALID", status)
                self.assertIn("generation=2", status)
                self.assertIn("failures=1", status)
                send(peer, "BAT 12500")
                wait_for(peer, "acked=2")
                self.assertEqual(len(serials), 4)
                self.assertNotEqual(serials[0], serials[2])
                self.assertEqual(serials[2], serials[3])
                self.assertEqual([inbox.get(timeout=1).split()[3] for _ in range(4)],
                                 ["LOGIN", "UPLOAD", "LOGIN", "UPLOAD"])

    def test_certificate_login_rollback(self):
        serials = []
        probing, resume = threading.Event(), threading.Event()

        def reject_candidate(message):
            if len(serials) == 2:
                probing.set()
                resume.wait(timeout=1)
                return "DENIED"
            return reply(message)

        self.install("car01")
        with endpoint(self.folder, reject_candidate, serials) as (port, inbox):
            with service(**self.options, NCU_CLOUD_PORT=port) as peer:
                wait_for(peer, "session=2")
                self.install("renewed")
                send(peer, "CERT RELOAD")
                self.assertTrue(probing.wait(timeout=3))
                try:
                    self.assertIn("reload=probing", send(peer, "CERT"))
                    send(peer, "CERT RELOAD", "REJECTED")
                    send(peer, "BAT 11900")
                    self.assertIn("depth=1", send(peer, "STATUS"))
                finally:
                    resume.set()
                status = wait_for(peer, "reload=rolled_back", "CERT")
                self.assertIn("generation=1", status)
                self.assertIn("depth=0", wait_for(peer, "acked=1"))
                self.assertNotEqual(serials[0], serials[1])
                self.assertEqual(serials[2:], [serials[0], serials[0]])
                self.assertEqual([inbox.get(timeout=1).split()[3] for _ in range(4)],
                                 ["LOGIN", "LOGIN", "LOGIN", "UPLOAD"])

    def test_expiry_stops_upload_until_replaced(self):
        self.install("car01")
        now = datetime.now(timezone.utc)
        (self.folder / "issued").touch()
        (self.folder / "serial").write_text("01234567\n")
        (self.folder / "issuer.cnf").write_text(
            "[ca]\ndefault_ca=test\n[test]\ndatabase=issued\nserial=serial\nnew_certs_dir=.\n"
            "private_key=ca.key\ncertificate=ca.pem\ndefault_md=sha256\npolicy=names\n"
            "x509_extensions=client\n[names]\ncommonName=supplied\n[client]\nextendedKeyUsage=clientAuth\n")
        subprocess.run(["openssl", "ca", "-batch", "-notext", "-config", "issuer.cnf", "-in", "car01.csr",
                        "-startdate", (now - timedelta(minutes=1)).strftime("%y%m%d%H%M%SZ"),
                        "-enddate", (now + timedelta(seconds=8)).strftime("%y%m%d%H%M%SZ"),
                        "-out", self.options["NCU_TLS_CERT"]], check=True, cwd=self.folder, timeout=5,
                       capture_output=True)
        with endpoint(self.folder) as (port, inbox):
            with service(**self.options, NCU_CLOUD_PORT=port, NCU_TLS_RELOAD_SEC="0") as peer:
                wait_for(peer, "session=2")
                wait_for(peer, "state=INVALID", "CERT", timeout=11)
                wait_for(peer, "session=0")
                send(peer, "BAT 12000")
                self.assertIn("depth=1", send(peer, "STATUS"))
                self.assertEqual(inbox.qsize(), 1)
                self.install("renewed")
                send(peer, "CERT RELOAD")
                wait_for(peer, "generation=2", "CERT")
                self.assertIn("depth=0", wait_for(peer, "acked=1"))

    def test_automatic_renewal(self):
        self.install("car01")
        with endpoint(self.folder) as (port, inbox):
            with service(**self.options, NCU_CLOUD_PORT=port, NCU_TLS_RELOAD_SEC="5") as peer:
                wait_for(peer, "session=2")
                self.install("renewed")
                wait_for(peer, "generation=2", "CERT", timeout=9)
                self.assertEqual(inbox.qsize(), 2)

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
        self.install("car01")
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
                self.install("renewed")
                send(peer, "CERT RELOAD")
                renewal = sub.stdout.readline().strip()
                self.assertTrue(renewal.endswith(" LOGIN"), renewal)
                publish(reply(renewal))
                self.assertIn("state=VALID", wait_for(peer, "generation=2", "CERT"))


if __name__ == "__main__":
    unittest.main(verbosity=2)
