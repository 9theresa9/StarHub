"""合成台架模型及回归判据的离线单测，不启动网关。"""
from pathlib import Path
import sys
import unittest
from unittest.mock import Mock, patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "integration"))
from fault_bench import exchange, live, plan, verify
from frame_fixture import encode_frame


class FaultBench(unittest.TestCase):
	def test_repeatable(self):
		"""@brief 固定种子必须复现相同的实际帧序列，丢帧与乱序分开计数。"""
		load, stats = plan(100, 42, 10, 20, 32, 65)
		self.assertEqual((load, stats), plan(100, 42, 10, 20, 32, 65))
		self.assertNotEqual(load, plan(100, 43, 10, 20, 32, 65)[0])
		self.assertEqual(stats, dict(dropped=10, swapped_pairs=9, disconnects=1, bursts=3))
		ids = [int.from_bytes(data, "little") for _, data in load]
		self.assertEqual(len(set(ids)), 90)
		self.assertEqual(sum(a > b for a, b in zip(ids, ids[1:])), 9)

	def test_disabled_and_boundaries(self):
		"""@brief 支持单帧、无故障和奇数尾帧，拒绝空负载与过度积压。"""
		load, stats = plan(5, 0, 0, 0, 1, 0)
		self.assertEqual(load, [(0x125, bytes([i, 0])) for i in range(5)])
		self.assertEqual(stats, dict(dropped=0, swapped_pairs=0, disconnects=0, bursts=5))
		self.assertEqual(plan(5, 0, 0, 100, 64, 128)[0], [load[i] for i in (1, 0, 3, 2, 4)])
		self.assertEqual(len(plan(1, 0, 99, 100, 1, 1)[0]), 1)
		for index, value in ((0, 0), (0, 65536), (2, -1), (2, 100), (3, 101),
							 (4, 0), (4, 65), (5, -1), (5, 129)):
			args = [100, 0, 10, 10, 32, 65]
			args[index] = value
			with self.subTest(index=index, value=value), self.assertRaises(ValueError):
				plan(*args)

	def test_batch_timing(self):
		"""@brief 验证两种帧封装及分批时间配对，尾批不能丢帧。"""
		load = [(0x125, bytes([i, 0])) for i in range(3)]
		for vcan in (False, True):
			packets = [encode_frame(vcan, *item) for item in load]
			can = (0x125).to_bytes(4, sys.byteorder) + bytes.fromhex("020000000100000000000000")
			self.assertEqual(packets[1], can if vcan else bytes.fromhex("012500020100"))
			source, sink = Mock(), Mock()
			source.send.side_effect = len
			sink.recv.side_effect = packets
			times = [0, 1000, 3000, 5000, 6000, 8000]
			with patch("fault_bench.time.monotonic_ns", side_effect=times):
				self.assertEqual(exchange(source, sink, load, 2, vcan), [3, 4, 2])

	def test_delivery_errors(self):
		"""@brief 错序、重复、超时及短写均不能被当成成功样本。"""
		load = plan(2, 1, 0, 0, 2, 0)[0]
		first, last = [encode_frame(False, *item) for item in load]
		source, sink = Mock(), Mock()
		source.send.side_effect = len
		for replies in ([last, first], [first, first]):
			sink.recv.side_effect = replies
			with self.assertRaises(AssertionError):
				exchange(source, sink, load, 2, False)
		sink.recv.side_effect = TimeoutError
		with self.assertRaises(TimeoutError):
			exchange(source, sink, load, 2, False)
		source.send.side_effect = None
		source.send.return_value = 0
		with self.assertRaises(OSError):
			exchange(source, sink, load, 2, False)

	def test_recovery(self):
		"""@brief 核对断网期间的满队列及恢复后的逐条确认，禁止只检查最终深度。"""
		output = ("CELL state=DEGRADED\nCELL state=WEAK\n"
				  "STATUS session=0 rx=75 tx=75 tx_fail=0 depth=64 dropped=1 acked=0 uploads=0 collected=65\n"
				  "CELL state=ONLINE\n"
				  "STATUS session=2 rx=76 tx=76 tx_fail=0 depth=0 dropped=1 acked=64 uploads=64 collected=65")
		result = verify(output, 75, 65)
		self.assertEqual((result["outbox_peak"], result["outbox_dropped"]), (64, 1))
		for key in ("ONLINE", "WEAK", "session=2", "depth=64", "tx=75", "acked=64", "dropped=1", "depth=0"):
			with self.subTest(key=key), self.assertRaises(AssertionError):
				verify(output.replace(key, key + "1"), 75, 65)

	def test_live_report(self):
		"""@brief 以无故障对照验证探针不参与分位数，UDP 不虚报内核计数。"""
		load = plan(1, 0, 0, 0, 1, 0)[0]
		status = "tx_fail=0 depth=0 dropped=0 acked=0 uploads=0 collected=0"
		metrics = ("METRICS kernel_lost=0 forwarded_copies=2 forward_peak_us=1 frame_batch_peak=1 "
				   "reply_peak=2 reply_failures=0 storage_peak=0 log_peak=0 tunnel_invalid=0")
		host = Mock()
		host.send.side_effect = ["STATUS rx=1 tx=1 " + status, "STATUS rx=2 tx=2 " + status, metrics]
		source, sink = Mock(), Mock()
		source.send.side_effect = len
		sink.recv.side_effect = [bytes.fromhex("012500020000"), bytes.fromhex("01250002ffff")]
		with patch.dict(sys.modules, host=host), patch("fault_bench.select.select", return_value=([], [], [])), \
				patch("fault_bench.time.monotonic_ns", side_effect=[0, 1000, 5000, 6000, 7000, 99000]):
			report = live(Mock(), source, sink, load, [], [], 1, False)
		self.assertEqual(report["forwarding_us"], dict(count=1, p50=4, p95=4, p99=4, maximum=4))
		self.assertIsNone(report["metrics"]["kernel_lost"])
		self.assertIsNone(report["recovered"])


if __name__ == "__main__":
	unittest.main()
