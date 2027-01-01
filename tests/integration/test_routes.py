"""Exercise the gateway through the original replay entry point."""
from pathlib import Path
import fcntl
import sys
import time
import tempfile
import unittest

from host import run, send, service

sys.argv.pop(1)
fixtures = Path(__file__).resolve().parents[1] / "fixtures"
options = dict(NCU_SIGNALS=str(fixtures / "passenger.signals"),
               NCU_ROUTES=str(fixtures / "central.routes"))


class Routing(unittest.TestCase):
    def test_sleep_revokes_speed_until_new_sample(self):
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / "policy"
            path.write_text("BUS A a\nCOLLECT A\nNM A 500 1 10 30 10\n")
            cfg = dict(NCU_ROUTES=str(path), NCU_SIGNALS=options["NCU_SIGNALS"])
            start = "LINK UP\nLOGIN_OK\nCAN A 321#0000FFF6\n"
            for wake in ("NM A REQUEST", "CAN A 500#0200000000000000"):
                result = run(start + "NM A RELEASE\nTICK 30\nSIGNAL Motion.Speed\nTICK 10\n"
                             "STATUS\nOTA BEGIN\n" + wake + "\nSIGNAL Motion.Speed\nOTA BEGIN\nSTATUS\n"
                             "CAN A 321#0000FFF6\nOTA BEGIN\nSTATUS\n", 2, **cfg)
                self.assertIn("quality=OFFLINE", result)
                self.assertIn("quality=MISSING", result)
                states = [line for line in result.splitlines() if line.startswith("STATUS ")]
                self.assertEqual(len(states), 3)
                for state in states[:2]:
                    self.assertIn(" speed=-1 ", state)
                    self.assertIn(" update=0 ", state)
                self.assertIn(" update=1 ", states[2])
            result = run(start + "OTA BEGIN\nNM A RELEASE\nTICK 30\nSTATUS\n", **cfg)
            self.assertIn("update=0 commits=0 aborts=1", result)

    def test_minimum_after_late_period(self):
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / "policy"
            path.write_text("BUS A a\nBUS B b\nROUTE A 100 1 BODY B MIN=10 EVERY=10 TTL=50\n")
            result = run("CAN A 100#01\nTICK 19\nTICK 1\nCAN A 100#02\nTICK 8\nNETWORK\n"
                         "TICK 1\nNETWORK\nTICK 1\nNETWORK\n", NCU_ROUTES=str(path))
            rows = [line.split() for line in result.splitlines() if line.startswith("NETWORK ")]
            self.assertEqual(len(rows), 3)
            for row, count in zip(rows, (1, 2, 2)):
                self.assertIn(f"periodic={count}", row)
            self.assertEqual(result.count("TX B 100#02"), 1)

    def test_nm_idle_cost(self):
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / "policy"
            path.write_text("BUS A a\nBUS B b\nNM A 500 1 100 300 100\n"
                            "ROUTE A 100 1 BODY B EVERY=10 TTL=50\n")
            result = run("CAN A 100#01\nNETWORK\n" + "CAN A 101#01\n" * 100 + "NETWORK\n",
                         NCU_ROUTES=str(path))
            rows = [line.split("scans=")[1] for line in result.splitlines() if line.startswith("NETWORK ")]
            self.assertEqual(len(rows), 2)
            self.assertEqual(rows[0], rows[1])

    def test_named_whitelist(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "policy"
            dbc = Path(directory) / "vehicle.dbc"
            dbc.write_bytes((fixtures / "whitelist.dbc").read_bytes())
            table = (fixtures / "whitelist.routes").read_text()
            path.write_text(table)
            cfg = dict(NCU_SIGNALS=str(dbc), NCU_ROUTES=str(path))
            result = run("CAN A 321#100EFFF6\nSIGNAL Motion.Speed\nCAN A 322#01\nSTATUS\n", **cfg)
            self.assertEqual(result.count("TX "), 1)
            self.assertIn("TX B 331#100EFFF6", result)
            self.assertIn("Motion.Speed quality=VALID value=36", result)
            with service(**cfg) as peer:
                update = table.replace("VERSION 1", "VERSION 2").replace("331", "332")
                path.write_text(update.replace("@Motion", "@Missing"))
                send(peer, "CONFIG RELOAD", "REJECTED")
                self.assertIn("TX B 331#", send(peer, "CAN A 321#100EFFF6"))
                path.write_text(update)
                send(peer, "CONFIG RELOAD")
                self.assertIn("TX B 332#", send(peer, "CAN A 321#100EFFF6"))
            path.write_text(table)
            with service(**cfg) as peer:
                self.assertIn("version=2", send(peer, "NETWORK"))
            dbc.write_text(dbc.read_text().replace("801", "805"))
            run("", 1, NCU_BACKEND="service", **cfg)

    def test_named_multibus_reload(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            policy = root / "routes"
            second = root / "second.dbc"
            source = 'BO_ 804 Motion: 1 N\n SG_ Speed : 0|8@1+ (1,0) [0|0] "" N\n'
            second.write_text(source)
            table = ("VERSION 1\nBUS A a\nBUS B b\nBUS C c\nCOLLECT A\nCOLLECT C\n"
                     "ROUTE A @Motion DRIVE B TO=331\nROUTE C @Motion DRIVE B TO=332\n")
            policy.write_text(table)
            cfg = dict(NCU_ROUTES=str(policy), NCU_SIGNALS_A=str(fixtures / "whitelist.dbc"),
                       NCU_SIGNALS_C=str(second), NCU_ROUTE_STATE=str(root / "active"))
            with service(**cfg) as peer:
                self.assertIn("TX B 331#100EFFF6", send(peer, "CAN A 321#100EFFF6"))
                self.assertIn("TX B 332#07", send(peer, "CAN C 324#07"))
                self.assertIn("quality=VALID value=7", send(peer, "SIGNAL C:Motion.Speed"))
                update = table.replace("VERSION 1", "VERSION 2").replace("332", "333")
                # Energy 只存在于 A 的目录，不能用于 C 的规则。
                policy.write_text(update.replace("C @Motion", "C @Energy"))
                send(peer, "CONFIG RELOAD", "REJECTED")
                self.assertIn("TX B 332#07", send(peer, "CAN C 324#07"))
                policy.write_text(update)
                send(peer, "CONFIG RELOAD")
                self.assertIn("TX B 333#07", send(peer, "CAN C 324#07"))
                self.assertIn("TX B 331#100EFFF6", send(peer, "CAN A 321#100EFFF6"))
                self.assertNotIn("TX ", send(peer, "CAN C 321#100EFFF6"))
            policy.write_text(table)
            # 只改变 C 的 DLC，矩阵仍合法，但不能沿用旧映射的活动快照。
            second.write_text(source.replace("Motion: 1", "Motion: 2"))
            replay = {key: value for key, value in cfg.items() if key != "NCU_ROUTE_STATE"}
            self.assertIn("TX B 332#0700", run("CAN C 324#0700\n", **replay))
            run("", 1, NCU_BACKEND="service", **cfg)
            second.write_text(source)
            with service(**cfg) as peer:
                self.assertIn("version=2", send(peer, "NETWORK"))
                self.assertIn("TX B 333#07", send(peer, "CAN C 324#07"))

    def test_catalog_and_collection_permissions(self):
        with tempfile.TemporaryDirectory() as directory:
            policy = Path(directory) / "policy"
            dbc = Path(directory) / "empty.dbc"
            dbc.write_text("BO_ 801 Empty: 0 N\nBO_ 802 Unused: 1 N\n")
            table = "BUS A a\nBUS B b\nROUTE A @Empty BODY B\n"
            policy.write_text(table)
            cfg = dict(NCU_ROUTES=str(policy))
            self.assertIn("TX B 321#", run("CAN A 321#\n", NCU_SIGNALS=str(dbc), **cfg))
            run("", 1, NCU_SIGNALS_A=str(dbc), **cfg)
            policy.write_text(table + "COLLECT A\n")
            result = run("CAN A 321#\nCAN A 322#01\nSTATUS\n", NCU_SIGNALS_A=str(dbc), **cfg)
            self.assertIn("TX B 321#", result)
            self.assertIn("collected=0", result)
            self.assertIn("unmatched=1", result)

    def test_reload(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "routes"
            table = "VERSION 1\nBUS A x\nBUS B y\nROUTE A 321 2 DRIVE B TO=331\n"
            path.write_text(table)
            with service(NCU_ROUTES=str(path)) as peer:
                self.assertIn("TX B 331#0102", send(peer, "CAN A 321#0102"))
                for candidate in (table, table.replace("VERSION 1", "VERSION 2").replace("B y", "B z"),
                                  "VERSION 2\ninvalid"):
                    path.write_text(candidate)
                    send(peer, "CONFIG RELOAD", "REJECTED")
                    self.assertIn("version=1", send(peer, "NETWORK"))
                    reason = "INVALID" if "invalid" in candidate else "INCOMPATIBLE"
                    self.assertIn("route_reload=" + reason, send(peer, "METRICS"))
                path.write_text(table.replace("VERSION 1", "VERSION 2").replace("331", "332"))
                send(peer, "CONFIG RELOAD")
                self.assertIn("version=2", send(peer, "NETWORK"))
                self.assertIn("TX B 332#0102", send(peer, "CAN A 321#0102"))
                self.assertIn("route_reload=APPLIED", send(peer, "METRICS"))
                path.write_text(table)
                send(peer, "CONFIG RELOAD", "REJECTED")
                self.assertIn("TX B 332#0102", send(peer, "CAN A 321#0102"))

            with service(NCU_ROUTES=str(path)) as peer:
                self.assertIn("version=2", send(peer, "NETWORK"))
                self.assertIn("TX B 332#", send(peer, "CAN A 321#0102"))
            path.write_text("broken")
            with service(NCU_ROUTES=str(path)) as peer:
                self.assertIn("version=2", send(peer, "NETWORK"))
                send(peer, "CONFIG RELOAD", "REJECTED")

    def test_reload_retries_reacquire_lock(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "legacy"
            path.write_text("BUS A a\n")
            with service(NCU_ROUTES=str(path)) as peer, Path(str(path) + ".active.lock").open("a") as lock:
                fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
                path.write_text("VERSION 1\nBUS A a\n")
                for _ in range(2):
                    send(peer, "CONFIG RELOAD", "REJECTED")
                    self.assertIn("route_reload=IO", send(peer, "METRICS"))
                    self.assertFalse(Path(str(path) + ".active").exists())
                fcntl.flock(lock, fcntl.LOCK_UN)
                send(peer, "CONFIG RELOAD")
                self.assertIn("version=1", send(peer, "NETWORK"))

    def test_snapshot_exclusivity_and_corruption(self):
        with tempfile.TemporaryDirectory() as folder:
            path, state = Path(folder) / "input", Path(folder) / "last"
            path.write_text("VERSION 7\nBUS A x\n")
            opts = dict(NCU_ROUTES=str(path), NCU_ROUTE_STATE=str(state))
            with service(**opts) as peer:
                self.assertIn("version=7", send(peer, "NETWORK"))
                run("", 1, NCU_BACKEND="service", **opts)
            self.assertEqual(state.stat().st_mode & 0o777, 0o600)
            original = state.read_bytes()
            state.write_bytes(original.replace(b"VERSION 7", b"VERSION 6"))
            run("", 1, NCU_BACKEND="service", **opts)
            self.assertNotEqual(original, state.read_bytes())
            run("", 1, NCU_BACKEND="service", NCU_ROUTES=str(path), NCU_ROUTE_STATE=str(path))

    def test_bus_faults(self):
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / "policy"
            buses = "ABCDEFGH"
            path.write_text("".join(f"BUS {bus} x{bus}\n" for bus in buses))
            cfg = dict(NCU_ROUTES=str(path), NCU_OUTBOX=str(Path(folder) / "queue"))
            script = "".join(f"BUS {bus} OFF\n" for bus in buses)
            active = run(script + "UDS 190201\nUDS 22F1A0\n" +
                         "BUS H RESTARTED\nTICK 99\nDTC\nTICK 1\nDTC\n", **cfg)
            for code in (10, 11, *range(13, 19)):
                self.assertIn(f"E100{code:02X}21", active)
            self.assertIn("62F1A00003F600", active)
            self.assertIn("active=259584 history=259584", active)
            self.assertIn("active=128512 history=259584", active)
            after = run("DTC\nUDS 1906E1001201\nCLEAR\nDTC\n", **cfg)
            self.assertIn("active=0 history=259584", after)
            self.assertIn("E1001220", after)
            self.assertIn("active=0 history=0", after)

    def test_heartbeat_fault(self):
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / "policy"
            path.write_text("BUS A x\nNM A 500 1 10 30 10\n")
            output = run("TX DOWN\nDTC\nTX UP\nTICK 10\nBUSES\nDTC\nSTATUS\n", NCU_ROUTES=str(path))
            self.assertIn("sent_A=1 errors_A=1", output)
            self.assertIn("DTC active=8 history=8", output)
            self.assertIn("DTC active=0 history=8", output)
            self.assertIn("rx=0", output)

    def test_offline_samples(self):
        result = run("CAN A 321#0000FFF6\nBUS A OFF\nSIGNAL Motion.Speed\nSTATUS\n"
                     "BUS A RESTARTED\nTICK 100\nSIGNAL Motion.Speed\nCAN A 321#100EFFF6\n"
                     "SIGNAL Motion.Speed\n", **options)
        self.assertIn("quality=OFFLINE", result)
        self.assertIn("speed=-1", result)
        self.assertIn("quality=MISSING", result)
        self.assertIn("quality=VALID value=36", result)

    def test_multibus_signals(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            routes = root / "policy"
            routes.write_text("BUS A x\nBUS H y\nCOLLECT A\nCOLLECT H\n")
            raw = root / "raw"
            raw.write_text("NCU2 1\n801 4 Motion.Speed 0 8 0 0 1 0 0 255 -1 500 raw 0\n")
            cfg = dict(NCU_ROUTES=str(routes), NCU_SIGNALS_A=options["NCU_SIGNALS"], NCU_SIGNALS_H=str(raw))
            result = run("CAN A 321#100EFFF6\nCAN H 321#07000000\nSIGNAL A:Motion.Speed\n"
                         "SIGNAL H:Motion.Speed\nBUS H OFF\nSTATUS\nUDS 190201\nBUS H RESTARTED\n"
                         "TICK 100\nDTC\n", **cfg)
            self.assertIn("quality=VALID value=36", result)
            self.assertIn("quality=VALID value=7", result)
            self.assertIn("speed=3600", result)
            self.assertIn("E1001221", result)
            self.assertIn("DTC active=0 history=131072", result)
            run("SIGNAL Motion.Speed\n", 2, **cfg)
            run("", 1, **{**cfg, "NCU_SIGNALS_H": options["NCU_SIGNALS"]})
            run("", 1, NCU_ROUTES=str(routes), NCU_SIGNALS_A=options["NCU_SIGNALS"])

    def test_ota_interlock(self):
        login = "LINK UP\nLOGIN_OK\n"
        run(login + "CAN A 123#100E\nOTA BEGIN\n", 2)
        for loss in ("CAN A 123#100E", "BUS A OFF", "TICK 2000"):
            result = run(login + "CAN A 123#0000\nOTA BEGIN\nOTA READY\n" + loss + "\nOTA OK\nSTATUS\n", 2)
            self.assertIn("commits=0 aborts=1", result)

    def test_periodic_fault_and_timer(self):
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / "policy"
            path.write_text("BUS A x\nBUS B y\nROUTE A 100 1 BODY B EVERY=10 TTL=500\n")
            result = run("CAN A 100#01\nTX DOWN\nTICK 10\nBUSES\nDTC\nTX UP\nTICK 10\nDTC\nSTATUS\n",
                         NCU_ROUTES=str(path))
            self.assertIn("sent_B=1 errors_B=1", result)
            self.assertIn("DTC active=8 history=8", result)
            self.assertIn("DTC active=0 history=8", result)
            self.assertIn("tx=1 tx_fail=0", result)
            with service(NCU_ROUTES=str(path), NCU_TICK_MS="50") as peer:
                send(peer, "CAN A 100#01")
                time.sleep(0.15)
                status = send(peer, "NETWORK").splitlines()[-1]
                fields = dict(item.split("=") for item in status.split()[1:])
                self.assertGreater(int(fields["periodic"]), 5, status)
                self.assertIn("missed", fields)
                self.assertIn("late_peak_ms", fields)

    def test_independent_paths(self):
        output = run("CAN A 321#100EFFF6\nSIGNAL Motion.Speed\nBUS B OFF\n"
                     "CAN A 321#100EFFF6\nCAN B 125#1020\nCAN A 322#500102\n"
                     "CAN C 555#00\nBUSES\nSTATUS\nSELFTEST\n", **options)
        self.assertIn("quality=VALID value=36", output)
        self.assertEqual(output.count("TX B 321#"), 1)
        self.assertEqual(output.count("TX C 321#"), 2)
        self.assertNotIn("TX A", output)
        self.assertIn("observed=1 decode_errors=0", output)
        self.assertIn("unmatched=1", output)
        self.assertIn("blocked=1 collected=3", output)
        self.assertIn("sent_B=1 errors_B=0 inhibited_B=1", output)
        self.assertIn("SELFTEST PASS", output)

    def test_decode_failure_does_not_grant_or_revoke_forwarding(self):
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / "rules"
            path.write_text("BUS A x\nBUS B y\nCOLLECT A\nROUTE A 321 2 DRIVE B\n")
            config = {**options, "NCU_ROUTES": str(path)}
            result = run("CAN A 321#0000\nCAN A 321#100EFFF6\nSTATUS\n", **config)
            self.assertIn("TX B 321#0000", result)
            self.assertIn("bad_length=1 tx=1", result)
            self.assertIn("collected=1", result)
            self.assertIn("decode_errors=1", result)
            path.write_text("BUS A x\nBUS B y\nROUTE A 321 4 DRIVE B\n")
            result = run("CAN A 321#100EFFF6\nSTATUS\n", **config)
            self.assertIn("tx=1 tx_fail=0 blocked=0 collected=0", result)
            path.write_text("BUS A x\nBUS B y\n")
            self.assertNotIn("TX ", run("CAN A 123#0102\n", **config))
            path.write_text("BUS A x\nROUTE A 123 2 DRIVE A\n")
            run("", 1, **config)


if __name__ == "__main__":
    unittest.main()
