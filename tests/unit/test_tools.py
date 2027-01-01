"""Offline tests for the Linux monitor reader and measurement reports."""
import array
import fcntl
import json
import re
import os
from pathlib import Path
import socket
import sys
import unittest
from unittest.mock import Mock

ROOT = Path(__file__).resolve().parents[2]
sys.path[:0] = [str(ROOT / "tools"), str(ROOT / "tests/integration")]
import monitor
import observability
from measurement import summary


SAMPLE = [
    "STATUS ms=100 rx=3 tx=1 tx_fail=0 blocked=0 rejected=0 unmatched=1 observed=1 bad_length=0 "
    "collected=1 decode_errors=0 depth=1 queued=2 dropped=0 uploads=3 acked=1 timeouts=1",
    "BUSES A=ONLINE H=ONLINE sent_A=0 errors_A=0 inhibited_A=0 usable_A=1 "
    "sent_H=1 errors_H=0 inhibited_H=0 usable_H=1",
    "OUTBOX capacity=64 peak=2 in_flight=1 retries=1",
    "DTC_LIST 590221",
]
METRICS = "METRICS kernel_lost=3 forwarded_copies=1 reply_peak=5 storage_peak=2 log_peak=1"


class Export(unittest.TestCase):
    def check_prometheus(self, text):
        """@brief 独立检查生成的文本子集，含转义、声明顺序、类型与样本唯一性。"""
        self.assertTrue(text.endswith("\n"))
        self.assertNotIn("\r", text)
        lines = iter(text.splitlines())
        names, samples = set(), set()
        label = r'[a-z_][a-z0-9_]*="(?:[^"\\]|\\["\\n])*"'
        for line in lines:
            if line.startswith("# HELP"):
                help_line = re.fullmatch(r"# HELP (starhub_[a-z0-9_]+) (?:[^\\]|\\[\\n])+", line)
                self.assertIsNotNone(help_line)
                name = help_line[1]
                self.assertNotIn(name, names)
                names.add(name)
                kind = "counter" if name.endswith("_total") else "gauge"
                self.assertEqual(next(lines), f"# TYPE {name} {kind}")
                continue
            sample = re.fullmatch(rf'({name})(\{{{label}(?:,{label})*\}})? [0-9]+', line)
            self.assertIsNotNone(sample, line)
            self.assertNotIn(sample.groups(), samples)
            samples.add(sample.groups())
        self.assertEqual(names, {family for family, _ in samples})

    def test_empty(self):
        """@brief 无通道和故障时仍输出合法 JSON，回放不填造平台数据。"""
        row = observability.snapshot([SAMPLE[0], "BUSES", *SAMPLE[2:]])
        result = json.loads(observability.render(row, "json"))
        self.assertEqual(result["buses"], {})
        self.assertEqual(result["dtc"]["codes"], [])
        self.assertIsNone(result["platform"])
        text = observability.render(row, "prometheus")
        self.check_prometheus(text)
        self.assertIn("starhub_dtc_count 0\n", text)
        self.assertNotIn("starhub_dtc_status", text)
        self.assertNotIn("starhub_platform_", text)

    def test_labels_and_dtc(self):
        """@brief 多通道和多个故障共用指标族，保留前导零并转义特殊字符。"""
        rows = [*SAMPLE[:-1], "DTC_LIST 590221E100012100002020", METRICS]
        row = observability.snapshot(rows, service=True)
        row["buses"]["H"]["state"] = '测"试\\\n'
        document = observability.render(row, "json")
        self.assertEqual(json.loads(document), row)
        self.assertEqual(document, observability.render(row, "json"))
        self.assertEqual(row["frames"]["dropped"], 1)
        self.assertEqual(row["platform"]["kernel_lost"], 3)
        self.assertEqual(row["dtc"]["codes"][0], dict(code="000020", status=32, active=False, history=True))
        text = observability.render(row, "prometheus")
        self.check_prometheus(text)
        self.assertIn(r'starhub_bus_state{bus="H",state="测\"试\\\n"} 1', text)
        self.assertIn('starhub_dtc_active{code="E10001"} 1', text)
        self.assertIn('starhub_dtc_history{code="000020"} 1', text)
        self.assertIn('starhub_outbox_peak 2', text)

    def test_invalid(self):
        """@brief 缺行、损坏的诊断记录、非法计数和重复快照必须失败。"""
        for pdu in ("", "7F1913", "5902211", "590221E1000100", "590221E1000102",
                    "590221E1000121E1000120"):
            with self.assertRaises(ValueError):
                observability.diagnostics(pdu)
        for rows in ([], SAMPLE * 2, SAMPLE[:-1], [SAMPLE[0] + " tx=1", *SAMPLE[1:]],
                     [SAMPLE[0].replace("rx=3", "rx=2"), *SAMPLE[1:]],
                     [SAMPLE[0].replace("rx=3", "rx=NaN"), *SAMPLE[1:]],
                     [*SAMPLE[:2], SAMPLE[2].replace("peak=2", "peak=0"), SAMPLE[3]]):
            with self.assertRaises(ValueError):
                observability.snapshot(rows)
        with self.assertRaises(ValueError):
            observability.snapshot(SAMPLE, service=True)

    def test_packet_boundaries(self):
        """@brief 同一请求允许穿插异步事件，拒绝缺少确认、截断和拒绝响应。"""
        peer = Mock(spec=socket.socket)
        packets = ["HEARTBEAT", *SAMPLE, METRICS, "OK"]
        peer.recvmsg.side_effect = [(line.encode(), [], 0, None) for line in packets]
        self.assertEqual(monitor.observe(peer)["frames"]["tx"], 1)
        peer.sendall.assert_called_once_with(b"OBSERVE")
        for packet, flags in ((b"REJECTED", 0), (b"STATUS", socket.MSG_TRUNC),
                              (b"OK", socket.MSG_CTRUNC), (b"", 0), (b"HEARTBEAT", 0)):
            peer.recvmsg.side_effect = None
            peer.recvmsg.return_value = packet, [], flags, None
            with self.subTest(packet=packet), self.assertRaises(RuntimeError):
                monitor.observe(peer)


class Peer:
    def __init__(self, fd):
        self.fd = fd

    def sendall(self, data):
        if data != b"MONITOR":
            raise ValueError(data)

    def recvmsg(self, *_):
        self.received = os.dup(self.fd)
        body = array.array("i", [self.received]).tobytes()
        return b"MONITOR 1", [(socket.SOL_SOCKET, socket.SCM_RIGHTS, body)], 0, None

    def recv(self, _):
        return b"OK"


class Tools(unittest.TestCase):
    def test_rank(self):
        self.assertEqual(summary(range(100, 0, -1)), dict(count=100, p50=50, p95=95, p99=99, maximum=100))
        self.assertEqual(summary([9])["p99"], 9)
        for values in ([], [1, -1]):
            with self.assertRaises(ValueError):
                summary(values)

    def test_inconsistent(self):
        page = [2, 1, 0, 7, 1, 1, 1, 1, 1, 1, 1, 0]
        for index, value, error in ((0, 3, RuntimeError), (1, 2, ValueError), (3, 8, ValueError)):
            row = page.copy()
            row[index] = value
            with self.assertRaises(error):
                monitor.snapshot(monitor.LAYOUT.pack(*row))

    def test_no_acknowledgement(self):
        fd = os.memfd_create("test")
        self.addCleanup(os.close, fd)
        peer = Peer(fd)
        peer.recv = lambda _: b"HEARTBEAT"
        with self.assertRaisesRegex(RuntimeError, "budget exceeded"):
            monitor.attach(peer)
        with self.assertRaises(OSError):
            os.fstat(peer.received)

    def test_permissions_and_cleanup(self):
        fd = os.memfd_create("test", os.MFD_ALLOW_SEALING)
        self.addCleanup(os.close, fd)
        os.write(fd, monitor.LAYOUT.pack(4, 1, 42, 7, 1, 1, 1, 1, 1, 1, 1, 0))
        reader = os.open(f"/proc/self/fd/{fd}", os.O_RDONLY)
        self.addCleanup(os.close, reader)
        unsealed = Peer(reader)
        with self.assertRaises(RuntimeError):
            monitor.attach(unsealed)
        with self.assertRaises(OSError):
            os.fstat(unsealed.received)
        seals = fcntl.F_SEAL_SHRINK | fcntl.F_SEAL_GROW | fcntl.F_SEAL_SEAL | 0x10
        fcntl.fcntl(fd, fcntl.F_ADD_SEALS, seals)
        with self.assertRaises(RuntimeError):
            monitor.attach(Peer(fd))
        peer = Peer(reader)
        with monitor.attach(peer) as view:
            self.assertEqual(monitor.snapshot(view)["ms"], 42)
            with self.assertRaises(TypeError):
                view[0] = 0
            with self.assertRaises(OSError):
                os.fstat(peer.received)


if __name__ == "__main__":
    unittest.main()
