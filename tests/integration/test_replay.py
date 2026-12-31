"""Public host interface checks, synthetic data only."""
import os
import select
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

BINARY = sys.argv.pop(1)
SPEED = "CAN A 123#0102\n"
LOGIN = "LINK UP\nLOGIN_OK\n"


def replay(text, code=0, **extras):
    env = {k: v for k, v in os.environ.items() if not k.startswith("NCU_")}
    proc = subprocess.run([BINARY], text=True, input=text, capture_output=True,
                          env={**env, **extras}, timeout=5)
    assert proc.returncode == code, (proc.returncode, proc.stderr, proc.stdout[-300:])
    assert "runtime error:" not in proc.stderr, proc.stderr
    assert proc.stdout.startswith("Gateway started. \n")
    return proc.stdout


def status(output):
    row = [s for s in output.splitlines() if s.startswith("STATUS ")][-1]
    return {k: int(v) for k, v in (f.split("=") for f in row.split()[1:])}


class TestReplay(unittest.TestCase):
    def check(self, text, **expected):
        values = status(replay(text + "STATUS\n"))
        for key, value in expected.items():
            self.assertEqual(values[key], value, key)

    def test_input_boundaries(self):
        valid = "STATUS".ljust(127)
        self.assertEqual(replay(valid + "\n" + valid).count("STATUS "), 2)
        self.assertEqual(replay(valid + "x\nSTATUS\n", 2).count("STATUS "), 1)
        self.assertNotIn("STATUS ", replay("STATUS\x00garbage", 2))
        self.assertIn("TX B 123#0102", replay("\tCAN  A\t123#0102\r\n"))
        self.assertIn("UDS 62F18601", replay("UDS 22f186"))

    def test_pipe_batches_and_partial_lines(self):
        prefix = "#\n" * 4095
        self.assertEqual(replay(prefix + "STATUS\nSTATUS").count("STATUS "), 2)
        self.assertEqual(replay("x" * 20000 + "\nSTATUS\n", 2).count("STATUS "), 1)
        env = {k: v for k, v in os.environ.items() if not k.startswith("NCU_")}
        with subprocess.Popen([BINARY], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                              stderr=subprocess.PIPE, env=env, bufsize=0) as child:
            try:
                self.assertEqual(child.stdout.readline(), b"Gateway started. \n")
                child.stdin.write(b"STATUS\nSTA")
                self.assertTrue(select.select([child.stdout], [], [], 3)[0])
                self.assertTrue(child.stdout.readline().startswith(b"STATUS "))
                out, err = child.communicate(b"TUS", timeout=3)
                self.assertTrue(out.startswith(b"STATUS "))
                self.assertEqual((child.returncode, err), (0, b""))
            finally:
                if child.poll() is None:
                    child.kill()

    def test_allow(self):
        out = replay(SPEED + "CAN A 125#FF00\n" + LOGIN + "ACK 1\nSTATUS")
        self.assertEqual(out.count("TX B 123#0102\n"), 1)
        self.assertEqual(out.count("TX B 125#FF00\n"), 1)
        self.assertIn("speed=513", out)
        self.assertEqual(status(out)["collected"], 1)
        self.assertEqual(status(out)["depth"], 0)

    def test_routing_and_product_order(self):
        frames = "CAN A 125#FF00\nCAN B 123#0102\nCAN A 124#0102\n"
        bad = "CAN A 125#0203 extra\nCAN A 125#0203\0\nCAN A\nCAN AA 125#0000\n"
        out = replay(frames * 512 + bad + LOGIN + SPEED + "TICK 3000\nACK 1\n"
                     "CAN\tA\v125#abcd\f\r\nSTATUS", 2)
        rows = out.splitlines()[1:-1]
        self.assertEqual(rows[:512], ["TX B 125#FF00"] * 512)
        self.assertEqual(rows[512:514], ["LOGIN", "TX B 123#0102"])
        self.assertTrue(rows[514].startswith("UPLOAD seq=1 retry=0 "))
        self.assertTrue(rows[515].startswith("UPLOAD seq=1 retry=1 "))
        self.assertEqual(rows[516:], ["TX B 125#ABCD"])
        state = status(out)
        self.assertEqual((state["rx"], state["tx"], state["collected"]), (1538, 514, 1))
        self.assertEqual((state["acked"], state["depth"], state["timeouts"]), (1, 0, 1))

    def test_deny(self):
        self.check("CAN A 124#0102\nCAN B 123#0102\nCAN A 123#AA\nCAN A FFF#00\n",
                   rejected=2, unmatched=1, bad_length=1, rx=4, tx=0, depth=0)

    def test_offline_and_wrap(self):
        text = SPEED * 65 + "STATUS\n"
        self.check(text, tx=65, depth=64, dropped=1, faults=16)
        text += LOGIN + "ACK 1\n" + SPEED + "".join(f"ACK {n}\n" for n in range(2, 66))
        self.check(text, tx=66, depth=0, dropped=1, acked=65, faults=0, history=16)

    def test_independent_tx(self):
        self.check("TX DOWN\n" + SPEED + "TX UP\n" + SPEED,
                   collected=2, depth=2, tx=1, tx_fail=1, faults=0, history=8)

    def test_reconnect(self):
        out = replay(LOGIN + SPEED + "TICK 3000\nLINK DOWN\n" + LOGIN + "ACK 1\nSTATUS")
        self.assertEqual(out.count("UPLOAD seq=1 "), 3)
        self.assertEqual(out.count("TX B"), 1)
        self.assertEqual(status(out)["depth"], 0)

    def test_timeout_limit(self):
        self.check(LOGIN + SPEED + "TICK 3000\n" * 4, timeouts=4, uploads=4,
                   session=1, depth=1, acked=0)

    def test_bad_ack(self):
        result = replay(LOGIN + SPEED + "ACK 2\nACK 1\nACK 1\nSTATUS", 2)
        self.assertEqual(status(result)["acked"], 1)

    def test_gnss_and_fence(self):
        out = replay(LOGIN + "FENCE -20 -10 20 10\nGNSS 0 0\nACK 1\nGNSS 30 0\nACK 2\n"
                     "ACK 3\nGNSS 0 0\nACK 4\nACK 5\nTICK 10000\nSTATUS")
        self.assertIn(" EXIT ", out)
        self.assertIn(" ENTER ", out)
        self.assertEqual(status(out)["gps"], 0)
        self.assertEqual(status(out)["faults"], 4)

    def test_trip(self):
        out = replay("IGN 1\nCAN A 123#100E\nTICK 5000\nIGN 0\nTRIP\nSTATUS")
        self.assertIn("TRIP id=1 ms=5000 meters=20 ", out)
        self.assertEqual(status(out)["speed"], -1)

    def test_park_sleep_wake(self):
        self.check(LOGIN + "TICK 30000\n", mode=2, session=0)
        self.check("TICK 30000\nIGN 1\n" + LOGIN, mode=1, session=2)

    def test_alarm(self):
        out = replay(LOGIN + "CAN A 126#6401\nACK 1\nCAN A 126#6401\nACK 2\n"
                     "CAN A 126#6500\nCAN A 123#FFFF\nSTATUS")
        self.assertEqual(out.count(" ALARM "), 1)
        self.assertIn(" BATTERY ", out)
        self.assertEqual(status(out)["invalid"], 2)
        self.assertEqual(status(out)["soc"], -1)

    def test_periodic(self):
        out = replay(LOGIN + "IGN 1\nACK 1\nTICK 15000\nSTATUS")
        self.assertIn("HEARTBEAT", out)
        self.assertIn(" PERIODIC ", out)

    def test_local_services(self):
        out = replay(LOGIN + "IMU 0 0 4000\nIMU 0 0 4000\nACK 1\nSOS\nUDS 22F189\n"
                     "SELFTEST\nDTC\nREMOTE UNLOCK\nSTATUS")
        for expected in [" IMPACT ", " SOS ", "SELFTEST PASS", "UDS 62F1894E43552D484F53542D302E31", "DTC active=0"]:
            self.assertIn(expected, out)
        self.assertEqual(status(out)["denied"], 1)
        self.assertNotIn("TX B", out)

    def test_sos_full(self):
        self.check(SPEED * 64 + "SOS\nTICK 31000\n", depth=64, dropped=1, sos=1, mode=0)
        self.check("TICK 30000\nSOS\nSOS_CLEAR\nTICK 30000\n", sos=0, mode=2)

    def test_ota(self):
        begin = LOGIN + "OTA BEGIN\n"
        self.check(begin + "OTA READY\nOTA OK\n", commits=1, update=0)
        self.check(begin + "LINK DOWN\n", aborts=1, update=0)
        self.check(begin + "OTA READY\nTICK 30000\n", aborts=1, update=0)
        self.check(begin + "IGN 1\n", aborts=1, update=0)
        self.check(begin + "SOS\n", aborts=1, update=0)
        replay("OTA BEGIN\n", 2)
        replay(begin + "OTA OK\n", 2)

    def test_diagnostics(self):
        out = replay("UDS 22f189\nUDS 22FFFF\nUDS 22AA\nUDS 14000000\n")
        self.assertIn("UDS 62F189" + b"NCU-HOST-0.1".hex().upper(), out)
        for response in ["7F2231", "7F2213", "7F1411"]:
            self.assertIn("UDS " + response, out)

    def test_persistence(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "records"
            env = {"NCU_OUTBOX": str(path)}
            replay(SPEED * 2 + LOGIN + "ACK 1\n", **env)
            out = replay(LOGIN + "ACK 2\n" + SPEED + "STATUS", **env)
            self.assertNotIn("UPLOAD seq=1 ", out)
            self.assertIn("UPLOAD seq=2 ", out)
            self.assertIn("UPLOAD seq=3 ", out)
            data = bytearray(path.read_bytes())
            data[22] ^= 1
            path.write_bytes(data)
            replay(LOGIN, 1, **env)
            self.assertEqual(path.read_bytes(), data)
            path.write_bytes(b"short")
            replay(LOGIN, 1, **env)
            replay(SPEED, 1, NCU_OUTBOX=str(path / "bad"))

    def test_malformed(self):
        lines = ["GNSS 900000001 0", "CAN A 123#AB1", "CAN A 123#xx", "CAN A 123#" + "00"*9,
                 "TICK -1", "TICK 18446744073709551615", "STATUS extra", "IMU 123",
                 "FENCE 20 0 10 12", "DID", "X"*128 + SPEED.strip(), "SOS\0"]
        for line in lines:
            out = replay(line + "\nSTATUS\n", 2)
            self.assertEqual(status(out)["depth"], 0, line)
        replay("", 1, NCU_BACKEND="other")


if __name__ == "__main__":
    unittest.main(verbosity=2)
