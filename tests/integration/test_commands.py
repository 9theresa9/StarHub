"""Authenticated downlink policy, persistent command progress and OTA gate."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

from host import run, send, service
from session_contract import Commands, reply, wait_for
from test_cloud import endpoint, provision


class Business(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        folder = tempfile.TemporaryDirectory()
        cls.addClassCleanup(folder.cleanup)
        cls.root = Path(folder.name)
        provision(cls.root)

    def setUp(self):
        root = self.root
        key = root / "storage"
        key.write_bytes(os.urandom(32))
        key.chmod(0o600)
        self.outbox = root / self._testMethodName
        self.options = dict(NCU_TRANSPORT="https", NCU_CLOUD_HOST="127.0.0.1", NCU_DEVICE_ID="car01",
                            NCU_OUTBOX=str(self.outbox), NCU_KEY_FILE=str(key), NCU_TLS_CA=str(root / "ca.pem"),
                            NCU_TLS_CERT=str(root / "car01.pem"), NCU_TLS_KEY=str(root / "car01.key"))

    def check(self, responder, policy):
        port, _ = self.enterContext(endpoint(self.root, responder))
        return service(**self.options, NCU_CLOUD_PORT=port, NCU_COMMANDS=policy)

    def test_configuration(self):
        run("", 1, NCU_COMMANDS="read")
        run("", 1, NCU_BACKEND="service", NCU_COMMANDS="unknown", **self.options)
        run("", 1, NCU_BACKEND="service", NCU_COMMANDS="bench", NCU_VCAN="1", **self.options)

    def test_read(self):
        script = Commands("1 GET VEHICLE", "2 GET TRIP", "3 GET DTC", "4 GET CONFIG",
                          "5 GET OTA", "6 SET REPORT_MS 2000", "7 CONTROL FIND")
        with self.check(script, "read") as peer:
            script.expect("0 NONE")
            vehicle = script.expect("1 OK VEHICLE mode=0")
            self.assertNotIn("lat=", vehicle)
            script.expect("2 OK TRIP")
            script.expect("3 OK DTC")
            script.expect("4 OK CONFIG report_ms=10000")
            script.expect("5 OK OTA state=0")
            script.expect("6 DENIED")
            script.expect("7 DENIED")
            self.assertIn("report_ms=10000 virtual_find=0 denied=2", send(peer, "COMMANDS"))
            send(peer, "CMD 8 GET CONFIG", "REJECTED")

    def test_persistence(self):
        script = Commands("2 GET CONFIG", "1 SET REPORT_MS 999", "2 SET REPORT_MS 1500",
                          "2 SET REPORT_MS 8000", "3 GET CONFIG")
        with self.check(script, "manage") as peer:
            script.expect("0 NONE")
            script.expect("0 NONE")
            script.expect("1 INVALID")
            script.expect("2 OK CONFIG report_ms=1500")
            script.expect("2 OK CONFIG report_ms=1500")
            script.expect("3 OK CONFIG report_ms=1500")
            self.assertIn("rejected=2", send(peer, "COMM"))
        self.assertNotIn(b"report_ms", self.outbox.read_bytes())
        script = Commands("4 CONTROL FIND")
        with self.check(script, "manage") as peer:
            script.expect("3 OK CONFIG report_ms=1500")
            script.expect("4 DENIED")
            self.assertIn("last=4 report_ms=1500", send(peer, "COMMANDS"))
            send(peer, "IGN 1")
            self.assertIn(" POWER ", script.uploads.get(timeout=3))
            self.assertIn(" PERIODIC ", script.uploads.get(timeout=4))

    def test_wrong_nonce_and_invalid_envelope(self):
        messages = []

        def malformed(request):
            if " POLL " not in request:
                return reply(request)
            prefix, row = request.split(" POLL ")
            messages.append(row)
            if len(messages) == 1:
                return prefix + " CMD 1 GET VEHICLE\n"
            if len(messages) == 2:
                return prefix + " CMD 1 SET REPORT_MS 3000" + "\x00"
            if len(messages) == 3:
                return prefix.split()[0] + " car01 stale CMD 1 GET CONFIG"
            return prefix + " IDLE"

        with self.check(malformed, "manage") as peer:
            wait_for(peer, "rejected=3", "COMM")
            self.assertEqual(messages[:3], ["0 NONE"] * 3)
            self.assertIn("last=0 report_ms=10000", send(peer, "COMMANDS"))

    def test_safety_and_virtual_control(self):
        script = Commands("1 CONTROL FIND")
        with self.check(script, "bench") as peer:
            script.expect("0 NONE")
            script.expect("1 OK VIRTUAL_FIND")
            self.assertIn("virtual_find=1", send(peer, "COMMANDS"))
            send(peer, "IGN 1")
            self.assertIn("virtual_find=0", send(peer, "COMMANDS"))
            script.pending.put("2 SET REPORT_MS 2000")
            script.pending.put("3 CONTROL FIND")
            script.pending.put("4 OTA BEGIN")
            wait_for(peer, "last=4", "COMMANDS")
            self.assertIn("report_ms=10000 virtual_find=0 denied=3", send(peer, "COMMANDS"))

    def test_ota_requires_observed_stop(self):
        script = Commands("1 OTA BEGIN")
        with self.check(script, "manage") as peer:
            script.expect("0 NONE")
            script.expect("1 DENIED")
            send(peer, "CAN A 123#0000")
            script.pending.put("2 OTA BEGIN")
            script.pending.put("3 OTA CANCEL")
            script.expect("1 DENIED")
            # Polling takes one second per command. Keep speed fresh through cancellation.
            wait_for(peer, "last=2", "COMMANDS")
            send(peer, "CAN A 123#0000")
            script.expect("2 OK OTA state=1")
            script.expect("3 OK OTA state=0")
            self.assertIn("update=0 commits=0 aborts=1", send(peer, "STATUS"))

    def test_ota_aborts_when_speed_expires(self):
        script = Commands()
        with self.check(script, "manage") as peer:
            script.expect("0 NONE")
            send(peer, "CAN A 123#0000")
            script.pending.put("1 OTA BEGIN")
            wait_for(peer, "update=1")
            status = wait_for(peer, "update=0 commits=0 aborts=1")
            self.assertIn("speed=-1 ", status)
            script.pending.put("2 OTA BEGIN")
            wait_for(peer, "last=2", "COMMANDS")
            self.assertIn("denied=1", send(peer, "COMMANDS"))

    def test_signed_ota(self):
        def openssl(*args):
            return subprocess.check_output(["openssl", *args], cwd=self.root, timeout=5)
        openssl("genpkey", "-algorithm", "ED25519", "-out", "sign.pem")
        public = openssl("pkey", "-in", "sign.pem", "-pubout", "-outform", "DER")
        (self.root / "pub").write_bytes(public[-32:])
        image = self.root / "image"
        image.write_bytes(b"test firmware")
        openssl("pkeyutl", "-sign", "-rawin", "-inkey", "sign.pem", "-in", "image", "-out", "sig")
        self.options.update(NCU_IMAGE=str(image), NCU_SIGNATURE=str(self.root / "sig"),
                            NCU_OTA_PUBKEY=str(self.root / "pub"))
        script = Commands("1 OTA BEGIN", "2 OTA READY", "3 OTA OK", "4 OTA CANCEL")
        with self.check(script, "bench") as peer:
            script.expect("0 NONE")
            script.expect("1 OK OTA state=1")
            script.expect("2 OK OTA state=2")
            script.expect("3 DENIED")
            script.expect("4 OK OTA state=0")
            image.write_bytes(b"unverified")
            script.pending.put("5 OTA BEGIN")
            script.pending.put("6 OTA READY")
            wait_for(peer, "last=6", "COMMANDS")
            self.assertIn("update=0 commits=0 aborts=2", send(peer, "STATUS"))
            script.expect("4 OK OTA state=0")
            script.expect("5 OK OTA state=1")
            script.expect("6 FAILED OTA state=0")


if __name__ == "__main__":
    sys.argv.pop(1)
    unittest.main(verbosity=2)
