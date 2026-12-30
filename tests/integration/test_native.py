"""Whole-process tests for Linux scheduling, local IPC, NvM and Csm."""
import hashlib
import os
from pathlib import Path
import signal
import socket
import subprocess
import sys
import tempfile
import time
import unittest

from host import run, service, send

sys.argv.pop(1)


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

    def test_bus_off_requires_confirmation(self):
        result = run("BUS B OFF\nBUS B OFF\nTICK 500\nCAN A 123#100E\nROUTES\n"
                     "BUS B RESTARTED\nTICK 99\nBUSES\nBUS B OFF\nTICK 1\nBUSES\n"
                     "BUS B RESTARTED\nTICK 100\nBUSES\nCAN A 123#0102\n"
                     "UDS 1906E1000B01\nUDS 190201\nSTATUS\nSELFTEST\n")
        self.assertIn("ROUTES awake=1 DRIVE=0 BODY=0 ENERGY=0", result)
        self.assertIn("B=SETTLING off_a=0 off_b=1", result)
        self.assertIn("B=BUS_OFF off_a=0 off_b=2", result)
        self.assertIn("B=ONLINE off_a=0 off_b=2", result)
        self.assertNotIn("TX B 123#100E", result)
        self.assertIn("TX B 123#0102", result)
        self.assertIn("5906E1000B200101", result)
        self.assertIn("blocked=1 collected=2", result)
        self.assertIn("SELFTEST PASS", result)
        run("BUS C OFF\nBUS B UP\n", 2)

    def test_fault_journal_bounds(self):
        result = run("BUS A OFF\nBUS A RESTARTED\nTICK 100\n" * 18 + "TRACE\nHEALTH\n")
        events = [line for line in result.splitlines() if line.startswith("TRACE ")]
        self.assertEqual(len(events), 32)
        self.assertEqual(events[0], "TRACE ms=200 bit=512 active=1")
        self.assertEqual(events[-1], "TRACE ms=1800 bit=512 active=0")
        self.assertIn("trace_lost=4", result)
        self.assertIn("cycles=0 misses=0", result)

    def test_session_expiry(self):
        result = run("UDS 1003\nTICK 4900\nUDS 3E80\nTICK 4900\nUDS 22F186F1A0\n"
                     "TICK 5000\nUDS 22F186\nUDS 1083\nUDS 22F186\nUDS 1001\n"
                     "UDS 1002\nUDS 100100\nUDS 22F186FFFF\nUDS 22F1\n")
        self.assertEqual([s[4:] for s in result.splitlines() if s.startswith("UDS ")],
                         ["5003003201F4", "62F18603F1A000000000", "62F18601", "62F18603",
                          "5001003201F4", "7F1012", "7F1013", "7F2231", "7F2213"])
        run("", 1, NCU_ISOTP="1")
        run("", 1, NCU_ISOTP="bad")

    def test_async_fault_log(self):
        log = self.folder / "faults.log"
        log.write_bytes(b"x" * 65536)
        log.chmod(0o600)
        with service(NCU_LOG_DIR=str(self.folder)) as peer:
            send(peer, "GNSS 101 202")
            for value in (8000, 8100, 12000):
                send(peer, f"BAT {value}")
            self.assertIn("log_drops=0", send(peer, "HEALTH"))
        rows = log.read_text().splitlines()
        self.assertEqual(len(rows), 2)
        self.assertRegex(rows[0], r"^WARN ms=[0-9]+ bit=128 active=1$")
        self.assertRegex(rows[1], r"^INFO ms=[0-9]+ bit=128 active=0$")
        self.assertEqual(log.stat().st_mode & 0o077, 0)
        self.assertEqual((self.folder / "faults.log.1").stat().st_size, 65536)

    def test_log_errors_are_visible(self):
        log = self.folder / "faults.log"
        original = self.key.read_bytes()
        log.symlink_to(self.key)
        with service(NCU_LOG_DIR=str(self.folder)) as peer:
            send(peer, "BAT 8000")
            for _ in range(100):
                if "log_drops=1" in send(peer, "HEALTH"):
                    break
                time.sleep(0.01)
            else:
                self.fail("expected one log write error")
            self.assertIn("E1000821", send(peer, "UDS 190201"))
        self.assertEqual(original, self.key.read_bytes())

    def test_reactor_policy(self):
        cpu = min(os.sched_getaffinity(0))
        with service(NCU_CPU=str(cpu), include_process=True) as (peer, proc):
            self.assertEqual(os.sched_getaffinity(proc.pid), {cpu})
            self.assertIn(f"SCHED cpu={cpu} ", send(peer, "SCHED"))
        run("", 1, NCU_CPU="0")
        for invalid in [{"NCU_CPU": "1024"}, {"NCU_CPU": "-1"}, {"NCU_RR_PRIORITY": "100"}]:
            run("", 1, NCU_BACKEND="service", **invalid)

    def test_watchdog_progress_and_recovery(self):
        path = str(self.folder / "notify")
        with socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM) as observer:
            observer.bind(path)
            observer.settimeout(3)
            with service(include_process=True, NOTIFY_SOCKET=path, WATCHDOG_USEC="1500000") as (peer, proc):
                self.assertEqual(observer.recv(100), b"READY=1")
                self.assertEqual(observer.recv(100), b"WATCHDOG=1")
                send(peer, "BUS B OFF", "REJECTED")
                self.assertIn("peak_rss_kib=", send(peer, "RESOURCES"))
                proc.send_signal(signal.SIGSTOP)
                try:
                    time.sleep(0.45)
                finally:
                    proc.send_signal(signal.SIGCONT)
                self.assertEqual(observer.recv(100), b"WATCHDOG=1")
                health = send(peer, "HEALTH")
                self.assertIn("overdue=0", health)
                self.assertNotIn("misses=0", health)
                sched = dict(v.split("=") for v in send(peer, "SCHED").split()[1:])
                self.assertGreater(int(sched["skipped"]), 0)
                self.assertGreater(int(sched["peak_us"]), 250000)
                self.assertIn("E1000C20", send(peer, "UDS 190220"))
            self.assertEqual(observer.recv(100), b"STOPPING=1")
        run("", 1, NCU_BACKEND="service", WATCHDOG_USEC="100")

    def test_pending_checkpoint_recovery(self):
        pending = self.folder / "queue.pending"
        run("IGN 1\n", **self.paths)
        previous = self.data.read_bytes()
        run("BAT 8000\n", **self.paths)
        newer = self.data.read_bytes()
        self.data.rename(pending)
        self.data.write_bytes(previous)
        result = run("STATUS\nUDS 190220\n", **self.paths)
        self.assertIn("depth=2", result)
        self.assertIn("E1000820", result)
        self.assertEqual(self.data.read_bytes(), newer)
        self.assertFalse(pending.exists())
        for bad in [previous, newer[:-1], b"broken"]:
            pending.write_bytes(bad)
            run("", 1, **self.paths)
            self.assertEqual(self.data.read_bytes(), newer)
            self.assertEqual(pending.read_bytes(), bad)
        pending.write_bytes(newer)
        self.data.unlink()
        self.assertIn("depth=2", run("STATUS\n", **self.paths))
        self.assertFalse(pending.exists())

    def test_pending_invalid_diagnostics(self):
        options = dict(NCU_OUTBOX=str(self.data))
        run("IGN 1\n", **options)
        original = self.data.read_bytes()
        body = b"DM1 2\nx\n2\n"
        pending = self.folder / "queue.pending"
        pending.write_bytes(b"NCU0" + hashlib.blake2b(body, digest_size=32).digest() + body)
        run("", 1, **options)
        self.assertEqual(original, self.data.read_bytes())
        self.assertTrue(pending.exists())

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
        self.assertEqual(len(result.splitlines()[-1].split()[-1]), 6 + 12 * 8)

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
        invalid_records.extend([b"CMD1 0 10000 NONE\nDM1 0\n0\n",
                                b"CMD1 1 999 INVALID\nDM1 0\n0\n",
                                b"CMD1 1 10000 OK\x00BAD\nDM1 0\n0\n",
                                b"CMD1 1 10000 OK\n0\n"])
        for events in [event * 2, event.replace(b" 1 ", b" 256 ")]:
            invalid_records.append(f"DM1 {len(events)}\n".encode() + events + b"0\n")
        for record in invalid_records:
            invalid = block(record)
            self.data.write_bytes(invalid)
            run("", 1, NCU_OUTBOX=str(self.data))
            self.assertEqual(invalid, self.data.read_bytes())


if __name__ == "__main__":
    unittest.main(verbosity=2)
