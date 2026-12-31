"""Synthetic vehicle profile and power transitions via the public runtime."""
import csv
import os
import gzip
from pathlib import Path
import sys
import tempfile
import unittest

from host import run, send, service

fixtures = Path(__file__).resolve().parents[1] / "fixtures"
profile = fixtures / "passenger.signals"


class Product(unittest.TestCase):
    def test_ble_battery(self):
        self.assertIn("PERIPHERAL state=READY battery=53", run("PERIPHERAL SAMPLE 53\nPERIPHERAL\n", NCU_BLE="virtual"))
        self.assertIn("PERIPHERAL state=DISABLED", run("PERIPHERAL\nPERIPHERAL SAMPLE 1\n", 2))
        out = run("PERIPHERAL UP\nPERIPHERAL\nPERIPHERAL SAMPLE 15\nPERIPHERAL\n"
                  "PERIPHERAL SAMPLE 19\nPERIPHERAL\nPERIPHERAL SAMPLE 20\nPERIPHERAL\n"
                  "TICK 15000\nPERIPHERAL\nPERIPHERAL SAMPLE 90\nPERIPHERAL DOWN\nPERIPHERAL\nTICK 31000\nPERIPHERAL\n"
                  "IGN 1\nPERIPHERAL\n", NCU_BLE="virtual")
        for value in ("WAITING", "READY battery=15 low=1", "READY battery=19 low=1",
                      "READY battery=20 low=0", "STALE battery=-1", "SLEEP battery=-1"):
            self.assertIn("PERIPHERAL state=" + value, out)
        self.assertEqual(out.count("PERIPHERAL state=OFFLINE battery=-1"), 2)
        run("PERIPHERAL SAMPLE 101\n", 2, NCU_BLE="virtual")
        run("", 1, NCU_BLE="bluez", NCU_BLE_DEVICE="AA:BB:CC:DD:EE:FF")
        run("", 1, NCU_BACKEND="service", NCU_BLE="bluez", NCU_BLE_DEVICE="../../.")
        if os.getenv("STARHUB_TEST_BLE") == "0":
            run("", 1, NCU_BACKEND="service", NCU_BLE="bluez", NCU_BLE_DEVICE="AA:BB:CC:DD:EE:FF")
            return
        with service(NCU_BLE="bluez", NCU_BLE_DEVICE="AA:BB:CC:DD:EE:FF",
                     DBUS_SYSTEM_BUS_ADDRESS="unix:path=/nonexistent-ncu") as peer:
            send(peer, "PERIPHERAL SAMPLE 80", "REJECTED")
            self.assertIn("battery=-1", send(peer, "PERIPHERAL"))

    def test_transport_configuration(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            for value, name in enumerate(("storage", "gatt")):
                (root / name).write_bytes(bytes([value]) * 32)
                (root / name).chmod(0o600)
            base = dict(NCU_BACKEND="service", NCU_TRANSPORT="ble", NCU_BLE_DEVICE="AA:BB:CC:DD:EE:FF",
                        NCU_DEVICE_ID="car01", NCU_BLE_ENDPOINT="service000a/char000b",
                        NCU_BLE_KEY=str(root / "gatt"), NCU_KEY_FILE=str(root / "storage"),
                        NCU_OUTBOX=str(root / "queue"), DBUS_SYSTEM_BUS_ADDRESS="unix:path=/nonexistent-ncu")
            for override in (dict(NCU_BLE_ENDPOINT="../service000a/char000b"), dict(NCU_TRANSPORT="other"),
                             dict(NCU_CLOUD_HOST="localhost"), dict(NCU_BLE_KEY=base["NCU_KEY_FILE"]),
                             dict(NCU_BLE="virtual"), dict(NCU_LOCATION="2"), dict(NCU_CLOUD="mqtts"),
                             dict(NCU_LOCATION="1", NCU_CLOUD_LOCATION="1")):
                run("", 1, **{**base, **override})
            if os.getenv("STARHUB_TEST_BLE") == "0":
                run("", 1, **base)
                return
            with service(**base) as peer:
                self.assertIn("transport=ble", send(peer, "COMM"))
            (root / "gatt").chmod(0o644)
            run("", 1, **base)
        with service() as peer:
            self.assertEqual(send(peer, "COMM"), "COMM transport=disabled")

    def test_recording_precedes_filter_and_survives_sleep(self):
        with tempfile.TemporaryDirectory() as folder:
            out = run("CAN A 124#FF00\nCAN A 125#ABCD\nTICK 31000\nCAN A 123#0102\n"
                      "CAN B 321#\n", NCU_RECORD_DIR=folder)
            self.assertIn("captured=5 written=5 queue_lost=0 kernel_lost=0 errors=0", out)
            with (Path(folder) / "ncu-can-0.csv").open() as stream:
                rows = list(csv.DictReader(stream))
            self.assertEqual([r["direction"] for r in rows], ["RX", "RX", "TX", "RX", "RX"])
            self.assertEqual(rows[0]["data"], "FF00")
            self.assertEqual(rows[2]["channel"], "B")
            self.assertEqual(rows[-1]["time"], "31000")
            self.assertEqual(rows[-1]["length"], "0")

    def test_incident_window(self):
        with tempfile.TemporaryDirectory() as folder:
            options = dict(NCU_RECORD_DIR=folder, NCU_EVENTS="1",
                           NCU_EVENT_PRE_MS="100", NCU_EVENT_POST_MS="100")
            out = run("CAN A 555#00\nTICK 1\nCAN A 555#01\nTICK 100\nMARK\nCAN A 555#02\n"
                      "TICK 100\nIMU 0 0 4500\nSOS\nTICK 100\nCAN A 555#03\nTICK 1\nCAN A 555#04\n"
                      "MARK\n", **options)
            self.assertIn("triggers=4 clips=2 pre_evicted=0 event_errors=0", out)
            files = list(Path(folder).glob("*-manual-impact-sos.csv.gz"))
            self.assertEqual(len(files), 1)
            with gzip.open(files[0], "rt") as stream:
                self.assertEqual([r["data"] for r in csv.DictReader(stream)], ["01", "02", "03"])
            self.assertEqual(len(list(Path(folder).glob("*-manual-partial.csv.gz"))), 1)
            self.assertFalse(list(Path(folder).glob("*.part")))
            out = run("CAN A 555#10\nCAN A 555#11\nMARK\nTICK 100\n",
                      NCU_EVENT_FRAMES="1", **options)
            self.assertIn("pre_evicted=1 event_errors=0", out)
            self.assertEqual(len(list(Path(folder).glob("*-manual-partial.csv.gz"))), 2)
            run("MARK\n", 2, NCU_RECORD_DIR=folder)
            run("", 1, NCU_RECORD_DIR=folder, NCU_EVENT_PRE_MS="3")
            run("", 1, NCU_EVENTS="1")

    def test_archive_keeps_every_segment(self):
        with tempfile.TemporaryDirectory() as folder:
            options = dict(NCU_RECORD_DIR=folder, NCU_RECORD_FILES="0", NCU_RECORD_KIB="4")
            for _ in range(2):
                out = run("CAN A 555#01020304\n" * 10000, **options)
                self.assertIn("captured=10000 written=10000 queue_lost=0", out)
            parts = list(Path(folder).glob("ncu-archive-*.csv"))
            self.assertEqual(sum(len(part.read_text().splitlines()) - 1 for part in parts), 20000)

    def test_recording_retention_and_paths(self):
        with tempfile.TemporaryDirectory() as folder:
            options = dict(NCU_RECORD_DIR=folder, NCU_RECORD_FILES="3", NCU_RECORD_KIB="4")
            out = run("CAN A 124#0102030405060708\n" * 500 + "CAN B 222#BB\n", **options)
            self.assertIn("captured=501 written=501", out)
            parts = list(Path(folder).glob("ncu-can-*.csv"))
            self.assertEqual(len(parts), 3)
            self.assertTrue(all(p.stat().st_size <= 4096 for p in parts))
            run("CAN A 231#01\n", **options)
            self.assertTrue((Path(folder) / "ncu-can-1.csv").read_text().endswith(",BB\n"))
            target = Path(folder) / "ncu-can-0.csv"
            target.unlink()
            target.symlink_to(profile)
            run("", 1, **options)
            run("", 1, NCU_RECORD_FILES="2")

    def test_mobile_session_and_retry(self):
        script = ("CELL NO_SIM\nCELL\nCELL LOCKED\nCELL\nCELL SEARCH\nCELL\n"
                  "CELL LTE 10\nCELL\nCELL LTE 24\nCELL\nCELL LTE 25\nCELL\n"
                  "CELL FAIL\nTICK 999\nCELL\nTICK 1\nCELL UP\nLOGIN_OK\n"
                  "CAN A 123#0102\nCELL NR 10\nCELL\nCELL DOWN\nCELL NR 45\n"
                  "TICK 1000\nCELL UP\nLOGIN_OK\nACK 1\nCELL\nSTATUS\nTICK 30000\nCELL\n")
        out = run(script, NCU_MODEM="virtual")
        for state in ("NO_SIM", "LOCKED", "SEARCHING", "DIALING", "BACKOFF", "SLEEP"):
            self.assertIn("state=" + state, out)
        self.assertEqual(out.count("state=WEAK"), 2)
        self.assertIn("state=DEGRADED rat=5G", out)
        self.assertIn("state=ONLINE rat=5G quality=45 attempts=3 failures=2", out)
        self.assertEqual(out.count("UPLOAD seq=1 "), 2)
        self.assertIn("depth=0", out)
        run("LINK UP\n", 2, NCU_MODEM="virtual")
        run("CELL UP\n", 2)
        run("", 1, NCU_MODEM="networkmanager")

    def test_missing_modem_does_not_block_controller(self):
        with service(NCU_MODEM="networkmanager", NCU_MODEM_IFACE="testmissing0",
                     NCU_MODEM_UUID="12345678-1234-1234-1234-123456789abc") as peer:
            self.assertIn("state=UNAVAILABLE", send(peer, "CELL"))
            send(peer, "CELL LTE 70", "REJECTED")
            self.assertIn("SELFTEST PASS", send(peer, "SELFTEST"))

    def test_matrix(self):
        out = run("SIGNAL Motion.Speed\nCAN A 321#100EFFF6\nSIGNAL Motion.Temperature\n"
                  "SIGNAL Motion.Speed\nCAN A 322#500102\nSTATUS\nTICK 500\nSIGNAL Motion.Speed\n"
                  "STATUS\nCAN A 321#FFFF0000\nSIGNAL Motion.Speed\nCAN A 123#0102\nSTATUS\n",
                  NCU_SIGNALS=str(profile))
        self.assertIn("quality=MISSING value=0", out)
        self.assertIn("Temperature quality=VALID value=-15", out)
        self.assertIn("Speed quality=VALID value=36", out)
        self.assertIn("speed=3600 soc=80 charge=2", out)
        self.assertIn("Speed quality=STALE value=0", out)
        self.assertIn("speed=-1 soc=80 charge=2", out)
        self.assertIn("Speed quality=INVALID value=0", out)
        self.assertIn("unmatched=1", out)
        self.assertNotIn("TX B", out)

    def test_invalid_matrix(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "bad"
            data = profile.read_text()
            lines = data.splitlines()
            path.write_text("NCU1 5\n" + "\n".join(line.rsplit(" ", 1)[0] for line in lines[1:]))
            run("", 1, NCU_SIGNALS=str(path))
            for old, new in [("NCU2 5", "NCU2 4"), ("speed 0", "speed 2"), ("23 16", "7 16"),
                             ("0 16", "0 33"), ("charge", "soc"), ("801 4", "801 1")]:
                path.write_text(data.replace(old, new))
                run("", 1, NCU_SIGNALS=str(path))

    def test_voltage_and_wake(self):
        out = run("ACC 1\nTICK 31000\nPOWER\nBAT 8500\nTICK 1999\nPOWER\nTICK 1\nPOWER\n"
                  "BAT 9700\nTICK 8000\nPOWER\nBAT 12000\nTICK 5000\nPOWER\nACC 0\n"
                  "WAKE_TIMER 35000\nTICK 30000\nTICK 5000\nPOWER\nTICK 30000\nWAKE CELL\nPOWER\n")
        self.assertIn("mode=0 acc=1 protected=0 source=ACC", out)
        self.assertEqual(out.count("mode=2 acc=1 protected=1"), 2)
        self.assertIn("source=RESTORE", out)
        self.assertIn("source=TIMER sleeps=2 wakes=2", out)
        self.assertIn("source=CELL sleeps=3 wakes=3", out)
        run("BAT 8000\nTICK 2000\nWAKE CAN\n", 2)
        self.assertIn("mode=0", run("SOS\nBAT 8000\nTICK 5000\nPOWER\n"))

    def test_trip_and_offline_events(self):
        with tempfile.TemporaryDirectory() as tmp:
            options = {"NCU_OUTBOX": str(Path(tmp) / "nvm")}
            out = run("IGN 1\nCAN A 123#E02E\nTICK 1000\nTICK 500\nCAN A 123#0000\n"
                      "TICK 1000\nIGN 0\nTRIP\n", **options)
            self.assertIn("drive_ms=1500 idle_ms=1000 max_speed=12000 overspeeds=1", out)
            data = run("LINK UP\nLOGIN_OK\nACK 1\nACK 2\nACK 3\nACK 4\nACK 5\nSTATUS\n", **options)
            self.assertEqual(data.count(" OVERSPEED "), 1)
            self.assertIn(" TRIP_END ", data)
            self.assertIn("duration_ms=2500", data)
            self.assertIn("depth=0", data)


if __name__ == "__main__":
    unittest.main(argv=[sys.argv[0]])
