"""Whole-process tests for Linux scheduling, local IPC, NvM and Csm."""
import contextlib
import hashlib
import os
from pathlib import Path
import secrets
import socket
import subprocess
import sys
import tempfile
import time
import unittest

binary = sys.argv.pop(1)
env = {k: v for k, v in os.environ.items() if not k.startswith("NCU_")}


def run(script, expected=0, **options):
    result = subprocess.run([binary], input=script, text=True, capture_output=True,
                            env={**env, **options}, timeout=5)
    assert result.returncode == expected, (result.stderr, result.stdout)
    assert "runtime error:" not in result.stderr
    return result.stdout


@contextlib.contextmanager
def service(**options):
    name = "ncu-" + secrets.token_hex(10)
    with subprocess.Popen([binary], env={**env, **options, "NCU_BACKEND": "service", "NCU_SOCKET": name},
                          stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True) as proc:
        try:
            assert proc.stdout.readline() == "Gateway started. \n"
            assert proc.stdout.readline() == "SERVICE READY\n"
            with socket.socket(socket.AF_UNIX, socket.SOCK_SEQPACKET) as peer:
                peer.settimeout(4)
                peer.connect("\0" + name)
                yield peer
        finally:
            proc.terminate()
            out, err = proc.communicate(timeout=4)
            assert proc.returncode == 0 and "STATUS " in out and not err, (out, err)


def send(peer, text, expected="OK"):
    peer.sendall(text.encode())
    lines = []
    while True:
        message = peer.recv(4096).decode()
        assert message, "unexpected disconnect"
        if message in ("OK", "REJECTED"):
            assert message == expected, (text, message, lines)
            return "\n".join(lines)
        lines.append(message)


class Native(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.folder = Path(directory.name)
        self.key = self.folder / "key"
        self.key.write_bytes(os.urandom(32))
        self.key.chmod(0o600)
        self.data = self.folder / "queue"
        self.paths = dict(NCU_KEY_FILE=str(self.key), NCU_OUTBOX=str(self.data))

    def test_startup(self):
        self.assertEqual(run(""), "Gateway started. \n")
        self.assertEqual(run("", NCU_BACKEND="replay"), "Gateway started. \n")
        for options in [{"NCU_BACKEND": ""}, {"NCU_OUTBOX": ""},
                        {"NCU_BACKEND": "service", "NCU_SOCKET": ""}]:
            self.assertEqual(run("", 1, **options), "Gateway started. \n")

    def test_explicit_ota_options_disable_simulation(self):
        script = "LINK UP\nLOGIN_OK\nOTA BEGIN\nOTA READY\nSTATUS\n"
        self.assertIn("update=2", run(script))
        for option in ["NCU_IMAGE", "NCU_OTA_PUBKEY", "NCU_SIGNATURE"]:
            result = run(script, 2, **{option: ""})
            self.assertIn("OTA VERIFY_FAILED", result)
            self.assertIn("update=0", result)

    def test_key_size(self):
        for size in [0, 31, 33]:
            self.key.write_bytes(os.urandom(size))
            run("IGN 1\n", 1, **self.paths)
            self.assertFalse(self.data.exists())
        self.key.write_bytes(os.urandom(32))
        run("IGN 1\n", **self.paths)
        self.assertEqual(self.data.read_bytes()[:4], b"NCU1")

    def test_mono_timer_and_retry(self):
        with service() as peer:
            send(peer, "TICK 100", "REJECTED")
            send(peer, "X" * 200, "REJECTED")
            self.assertIn("LOGIN", send(peer, "LINK UP"))
            send(peer, "LOGIN_OK")
            events = send(peer, "CAN A 123#0102")
            self.assertIn("TX B 123#0102", events)
            self.assertIn("UPLOAD seq=1 retry=0", events)
            self.assertIn("UPLOAD seq=1 retry=1", peer.recv(4096).decode())
            self.assertIn("speed=-1", send(peer, "STATUS"))
            send(peer, "ACK 1")
            send(peer, "ACK 1", "REJECTED")
            self.assertIn("depth=0", send(peer, "STATUS"))

    def test_encrypted_restart(self):
        with service(**self.paths) as peer:
            send(peer, "GNSS 101 202")
            run("", 1, **self.paths)
        block = self.data.read_bytes()
        self.assertEqual(block[:4], b"NCU1")
        self.assertNotIn(b"POSITION", block)
        self.assertEqual(self.data.stat().st_mode & 0o077, 0)
        with service(**self.paths) as peer:
            send(peer, "LINK UP")
            self.assertIn("lat=101 lon=202", send(peer, "LOGIN_OK"))
            send(peer, "ACK 1")
        self.assertIn("depth=0", run("STATUS\n", **self.paths))

    def test_key_required_and_permissions(self):
        run("", 1, NCU_BACKEND="service", NCU_OUTBOX=str(self.data))
        self.key.chmod(0o644)
        run("", 1, **self.paths)
        self.assertFalse(self.data.exists())

    def test_bad_key_and_tampering(self):
        run("IGN 1\n", **self.paths)
        block = self.data.read_bytes()
        old_key = self.key.read_bytes()
        self.key.write_bytes(os.urandom(32))
        run("", 1, **self.paths)
        self.assertEqual(block, self.data.read_bytes())
        self.key.write_bytes(old_key)
        corrupted = block[:-1] + bytes([block[-1] ^ 1])
        self.data.write_bytes(corrupted)
        run("", 1, **self.paths)
        self.assertEqual(corrupted, self.data.read_bytes())

    def test_nmea(self):
        line = "NMEA $GNRMC,123519,A,4807.038,N,01131.000,E,022.4,084.4,081026,003.1,W*76"
        result = run("LINK UP\nLOGIN_OK\n" + line + "\nSTATUS\n")
        self.assertIn("lat=481173000 lon=115166667", result)
        self.assertIn("gps=0", run(line[:-2] + "00\nSTATUS\n", 2))

    def test_charge_and_voltage(self):
        result = run("CAN A 127#02\nSTATUS\nTICK 5000\nUDS 22F1A0\nCAN A 127#03\nUDS 22F1A1\n")
        self.assertIn("charge=2", result)
        self.assertIn("UDS 62F1A000000100", result)
        self.assertIn("UDS 62F1A100000100", result)
        self.assertIn("aborts=1", run("LINK UP\nLOGIN_OK\nOTA BEGIN\nBAT 8000\nSTATUS\n"))
        self.assertIn("UDS 7E00", run("UDS 3E00\n"))

    def test_ota_fail_closed(self):
        with service() as peer:
            send(peer, "LINK UP")
            send(peer, "LOGIN_OK")
            send(peer, "OTA BEGIN")
            self.assertIn("VERIFY_FAILED", send(peer, "OTA READY", "REJECTED"))
            self.assertIn("aborts=1", send(peer, "STATUS"))

    def test_ota_signature(self):
        def openssl(*args):
            return subprocess.check_output(["openssl", *args], cwd=self.folder, timeout=5)
        openssl("genpkey", "-algorithm", "ED25519", "-out", "private.pem")
        public = openssl("pkey", "-in", "private.pem", "-pubout", "-outform", "DER")
        (self.folder / "public").write_bytes(public[-32:])
        image = self.folder / "image"
        image.write_bytes(b"offline fixture")
        openssl("pkeyutl", "-sign", "-rawin", "-inkey", "private.pem", "-in", "image", "-out", "sig")
        with service(NCU_IMAGE=str(image), NCU_OTA_PUBKEY=str(self.folder / "public"),
                     NCU_SIGNATURE=str(self.folder / "sig")) as peer:
            for cmd in ("LINK UP", "LOGIN_OK", "OTA BEGIN", "OTA READY", "OTA OK"):
                send(peer, cmd)
            self.assertIn("commits=1", send(peer, "STATUS"))
            image.write_bytes(b"modified fixture")
            send(peer, "OTA BEGIN")
            send(peer, "OTA READY", "REJECTED")
            self.assertIn("aborts=1", send(peer, "STATUS"))

    def test_route_groups(self):
        result = run("ROUTE ENERGY OFF\nCAN A 126#5000\nCAN A 127#02\nCAN A 123#0000\n"
                     "CAN A 126#50\nROUTES\nSTATUS\nSELFTEST\nROUTE ENERGY ON\nCAN A 127#01\n")
        self.assertIn("ROUTES awake=1 DRIVE=1 BODY=1 ENERGY=0", result)
        self.assertNotIn("TX B 126", result)
        self.assertNotIn("TX B 127#02", result)
        self.assertEqual(result.count("TX B 127#01"), 1)
        self.assertIn("bad_length=1 tx=1 tx_fail=0 blocked=2 collected=3", result)
        self.assertIn("soc=80 charge=2", result)
        self.assertIn("SELFTEST PASS", result)
        self.assertIn("DRIVE=1 BODY=1 ENERGY=1", run("ROUTE X ON\nROUTE DRIVE YES\nROUTES\n", 2))

    def test_group_sleep_and_wake(self):
        result = run("ROUTE BODY OFF\nTICK 30000\nROUTES\nCAN A 126#5001\nSTATUS\n"
                     "IGN 1\nROUTES\nCAN A 125#0000\nCAN A 126#5001\nSTATUS\n")
        self.assertIn("awake=0 DRIVE=0 BODY=0 ENERGY=0", result)
        self.assertIn("blocked=1 collected=0", result)
        self.assertIn("awake=1 DRIVE=1 BODY=0 ENERGY=1", result)
        self.assertEqual(result.count("TX B 126#5001"), 1)
        self.assertIn("blocked=2 collected=1", result)

    def test_blocked_route_preserves_tx_fault(self):
        result = run("TX DOWN\nCAN A 125#AABB\nTX UP\nROUTE BODY OFF\nCAN A 125#1122\n"
                     "UDS 190201\nROUTE BODY ON\nCAN A 125#0000\nUDS 190201\nUDS 190220\n")
        self.assertEqual([s for s in result.splitlines() if s.startswith("UDS ")],
                         ["UDS 590221E1000421", "UDS 590221", "UDS 590221E1000420"])

    def test_snapshot_edge_and_recovery(self):
        result = run("CAN A 123#100E\nCAN A 126#5001\nTICK 42\nBAT 8000\n"
                     "TICK 10\nBAT 8100\nCLEAR\nUDS 1904E1000801\nUDS 1906E1000801\n"
                     "BAT 12000\nUDS 1903\nBAT 8200\nUDS 1906E10008FF\n"
                     "UDS 1904E10008FF\nBAT 12000\nCLEAR\nUDS 1903\nUDS 190220\n")
        self.assertIn("5904E10008210105F1B0000000000000002AF1B100F1B21F40F1B30E10F1B450", result)
        self.assertIn("5906E10008210101", result)
        self.assertIn("5903E1000801", result)
        self.assertIn("5906E10008210102", result)
        self.assertIn("5904E10008210105F1B00000000000000034F1B100F1B22008", result)
        self.assertTrue(result.endswith("UDS 5903\nUDS 590221\n"))

    def test_occurrence_saturates(self):
        cycle = "TX DOWN\nCAN A 125#0102\nTX UP\nCAN A 125#0102\n"
        result = run(cycle * 260 + "UDS 1906E1000401\nSELFTEST\n")
        self.assertIn("UDS 5906E100042001FF\n", result)
        self.assertIn("SELFTEST PASS", result)

    def test_read_dtc_filters(self):
        result = run("BAT 8000\nCAN A 123#FFFF\nUDS 190101\nUDS 190201\nUDS 190240\n"
                     "UDS 190100\nUDS 190A\nUDS 198201\nUDS 3E80\n")
        self.assertIn("590121010002", result)
        self.assertIn("590221E1000121E1000821", result)
        self.assertIn("UDS 590221\nUDS 590121010000", result)
        self.assertEqual(result.count("UDS "), 5)
        self.assertEqual(len(result.splitlines()[-1].split()[-1]), 6 + 9 * 8)

    def test_read_dtc_invalid(self):
        requests = ["19", "1902", "190300", "1904FFFFFF01", "1906E1000402", "197E",
                    "1982", "3E", "3E01", "3E0000"]
        result = run("".join(f"UDS {request}\n" for request in requests))
        self.assertEqual([row[4:] for row in result.splitlines()[1:]],
                         ["7F1913", "7F1913", "7F1913", "7F1931", "7F1931", "7F1912",
                          "7F1913", "7F3E13", "7F3E12", "7F3E13"])

    def test_encrypted_dtc_history(self):
        with service(**self.paths) as peer:
            send(peer, "TX DOWN")
            send(peer, "CAN A 125#0000")
            self.assertIn("E1000421", send(peer, "UDS 190201"))
        with service(**self.paths) as peer:
            self.assertEqual(send(peer, "UDS 190201"), "UDS 590221")
            self.assertEqual(send(peer, "UDS 190220"), "UDS 590221E1000420")
            self.assertIn("F1B2", send(peer, "UDS 1904E1000401"))
            send(peer, "CLEAR")
        self.assertIn("DTC active=0 history=0", run("DTC\n", **self.paths))

    def test_legacy_checkpoint_and_invalid_dtc(self):
        def block(body):
            return b"NCU0" + hashlib.blake2b(body, digest_size=32).digest() + body
        self.data.write_bytes(block(b"7\nVEHICLE ms=0\n"))
        result = run("LINK UP\nLOGIN_OK\nACK 7\nCAN A 123#0000\n", NCU_OUTBOX=str(self.data))
        self.assertIn("UPLOAD seq=7 ", result)
        self.assertIn("UPLOAD seq=8 ", result)
        self.assertTrue(self.data.read_bytes()[36:].startswith(b"DM1 "))
        event = f"{0xE10004} 1 42 0 12000 -1 -1\n".encode()
        invalid_records = [b"DM1 3000\n0\n", b"DM1 2\nx\n0\n", b"DM1 0\n"]
        for events in [event * 2, event.replace(b" 1 ", b" 256 ")]:
            invalid_records.append(f"DM1 {len(events)}\n".encode() + events + b"0\n")
        for record in invalid_records:
            invalid = block(record)
            self.data.write_bytes(invalid)
            run("", 1, NCU_OUTBOX=str(self.data))
            self.assertEqual(invalid, self.data.read_bytes())


if __name__ == "__main__":
    unittest.main(verbosity=2)
