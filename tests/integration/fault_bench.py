"""合成故障回归。先以相同序列验证离线回放，再通过 UDP 回环或隔离 vCAN 计时。"""
import argparse
import json
from pathlib import Path
import random
import select
import sys
import tempfile
import time

from frame_fixture import encode_frame, frame_pair
from measurement import summary

CAPACITY = 64  # NvM::capacity，变化时须同步核对溢出策略。
DISCONNECT = ["CELL LTE 45", "CELL UP", "LOGIN_OK", "CELL LTE 10", "CELL", "CELL DOWN", "CELL"]
PROBE = (0x125, b"\xff\xff")


def plan(frames, seed, drop_percent, reorder_percent, burst, offline_frames):
	"""@brief 生成一次有限输入，两个后端共用，保留 0xffff 用于末尾探针。
	@param[in] frames 主负载帧数，序号从零开始
	@param[in] seed 仅影响本次抽样的随机种子
	@param[in] drop_percent 入口前移除的帧百分比
	@param[in] reorder_percent 剩余帧中不相交相邻对的交换百分比
	@param[in] burst 每批最多在途帧数
	@param[in] offline_frames 断网时另发的采集帧数，零关闭蜂窝故障
	@return 实际发送的主负载及注入计数
	"""
	if not (1 <= frames <= 65535 and 1 <= burst <= 64 and 0 <= offline_frames <= 128
			and 0 <= drop_percent < 100 and 0 <= reorder_percent <= 100):
		raise ValueError("invalid frame count, burst, outage or percentage")
	rng = random.Random(seed)
	dropped = set(rng.sample(range(frames), frames * drop_percent // 100))
	load = [(0x125, i.to_bytes(2, "little")) for i in range(frames) if i not in dropped]
	pairs = len(load) // 2
	swaps = pairs * reorder_percent // 100
	for pair in rng.sample(range(pairs), swaps):
		i = pair * 2
		load[i], load[i + 1] = load[i + 1], load[i]
	return load, dict(dropped=len(dropped), swapped_pairs=swaps, disconnects=int(offline_frames > 0),
					  bursts=(len(load) + burst - 1) // burst)


def fields(output, prefix):
	"""@brief 从台架多行响应提取指定类型的快照，保留出现顺序。"""
	return [dict(token.split("=", 1) for token in line.split()[1:])
			for line in output.splitlines() if line.startswith(prefix + " ")]


def verify(output, count, offline):
	"""@brief 校验断网期间本地转发、离线积压和恢复后的逐条确认。
	@param[in] output 含两个 STATUS 及可选的蜂窝状态响应
	@param[in] count 主负载与采集帧总数，不含末尾探针
	@param[in] offline 断网期间的采集帧数
	@return 实际观测的转发、队列和恢复结果
	"""
	before, after = fields(output, "STATUS")
	states = [row["state"] for row in fields(output, "CELL")]
	if states != (["DEGRADED", "WEAK", "ONLINE"] if offline else []):
		raise AssertionError(("cell transitions", states))
	if offline and (before["session"], after["session"]) != ("0", "2"):
		raise AssertionError(("session did not reconnect", before, after))
	peak = min(offline, CAPACITY)
	for row, sent, depth, acked in ((before, count, peak, 0), (after, count + 1, 0, peak)):
		expected = dict(rx=sent, tx=sent, tx_fail=0, depth=depth, dropped=offline - peak,
						acked=acked, uploads=acked, collected=offline)
		for key, value in expected.items():
			if int(row[key]) != value:
				raise AssertionError((key, value, row))
	return dict(rx=int(after["rx"]), tx=int(after["tx"]), tx_fail=int(after["tx_fail"]),
				outbox_peak=int(before["depth"]), outbox_dropped=int(after["dropped"]),
				acked=int(after["acked"]), final_depth=int(after["depth"]), cell_states=states,
				recovered=True if offline else None)


def exchange(source, sink, frames, burst, vcan):
	"""@brief 每批先发后收，按实际注入顺序逐字节比对，超时或错帧立即失败。
	@param[in] source, sink 由 frame_pair 持有的端口
	@param[in] frames 预期原样转发的帧序列
	@param[in] burst 最大在途帧数
	@param[in] vcan 为真时使用 Linux 经典 CAN 封装
	@return 从发送调用前到接收返回的单调时钟差，单位微秒
	"""
	samples = []
	for offset in range(0, len(frames), burst):
		packets = [encode_frame(vcan, *frame) for frame in frames[offset:offset + burst]]
		starts = []
		for packet in packets:
			starts.append(time.monotonic_ns())
			if source.send(packet) != len(packet):
				raise OSError("short frame write")
		for packet, start in zip(packets, starts):
			try:
				actual = sink.recv(128)
			except TimeoutError as exc:
				raise TimeoutError(f"after {len(samples)} deliveries, waiting for {packet.hex()}") from exc
			elapsed = time.monotonic_ns() - start
			if actual != packet:
				raise AssertionError(("forwarding mismatch", len(samples), packet.hex(), actual.hex()))
			samples.append(elapsed // 1000)
	return samples


def replay(load, probes, recovery):
	"""@brief 在虚拟时钟下核对逐帧 TX、离线队列和断网重拨，不计墙钟延迟。"""
	from host import run

	frames = load + probes
	text = [f"{identifier:03X}#{data.hex().upper()}" for identifier, data in frames + [PROBE]]
	commands = DISCONNECT.copy() if probes else []
	commands.extend("CAN A " + item for item in text[:-1])
	commands.append("STATUS")
	if probes:
		commands.extend(["CELL LTE 45", "TICK 1000", *recovery])
	commands.extend(["CAN A " + text[-1], "STATUS"])
	output = run("\n".join(commands) + "\n", NCU_MODEM="virtual")
	actual = [line for line in output.splitlines() if line.startswith("TX ")]
	if actual != ["TX B " + item for item in text]:
		raise AssertionError("unexpected replay order, count or payload")
	return verify(output, len(frames), len(probes))


def live(peer, source, sink, load, probes, recovery, burst, vcan):
	"""@brief 在虚拟总线上实测转发，恢复等待和探针不纳入主负载分位数。
	@return 与回放同口径的状态、端口指标及端到端延迟
	"""
	from host import send

	source.settimeout(3)
	sink.settimeout(3)
	rows = [send(peer, cmd) for cmd in DISCONNECT] if probes else []
	start = time.monotonic_ns()
	samples = exchange(source, sink, load, burst, vcan)
	duration = time.monotonic_ns() - start
	exchange(source, sink, probes, burst, vcan)
	rows.append(send(peer, "STATUS"))
	if probes:
		send(peer, "CELL LTE 45")
		deadline = time.monotonic() + 4
		while "state=DIALING " not in send(peer, "CELL"):
			if time.monotonic() >= deadline:
				raise TimeoutError("modem did not redial")
			time.sleep(0.02)
		rows.extend(send(peer, cmd) for cmd in recovery)
	exchange(source, sink, [PROBE], 1, vcan)
	rows.append(send(peer, "STATUS"))
	result = verify("\n".join(rows), len(load) + len(probes), len(probes))
	metrics, = fields(send(peer, "METRICS"), "METRICS")
	keys = ("kernel_lost", "forwarded_copies", "forward_peak_us", "frame_batch_peak",
			"reply_peak", "reply_failures", "storage_peak", "log_peak", "tunnel_invalid")
	counters = {key: int(metrics[key]) for key in keys}
	if (counters["forwarded_copies"] != result["tx"] or not 1 <= counters["frame_batch_peak"] <= 8
			or not 1 <= counters["reply_peak"] <= 64 or not 0 <= counters["storage_peak"] <= 2
			or any(counters[key] for key in ("kernel_lost", "reply_failures", "tunnel_invalid"))
			or select.select([sink], [], [], 0.02)[0]):
		raise AssertionError(("unexpected delivery or queue counters", counters))
	if not vcan:
		# UDP 适配器没有读取 SO_RXQ_OVFL，不能把缺失观测报告成零丢帧。
		counters["kernel_lost"] = None
	result.update(metrics=counters, forwarding_us=summary(samples), frames_s=round(len(load) * 1e9 / duration))
	return result


def main():
	"""@brief 仅显式调用时运行，标准输出保留一份 JSON，回归失败返回非零。"""
	parser = argparse.ArgumentParser(description=__doc__)
	parser.add_argument("binary", help="tbox executable")
	parser.add_argument("--vcan", action="store_true")
	parser.add_argument("--seed", type=int, default=729)
	parser.add_argument("--frames", type=int, default=2048)
	parser.add_argument("--drop-percent", type=int, default=10)
	parser.add_argument("--reorder-percent", type=int, default=25)
	parser.add_argument("--burst", type=int, default=32)
	parser.add_argument("--offline-frames", type=int, default=65)
	args = parser.parse_args()
	if sys.argv[1] != args.binary:
		parser.error("place the tbox executable before options")
	from host import service

	options = vars(args).copy()
	del options["binary"], options["vcan"]
	report = dict(schema=1, synthetic=True, backend="vcan" if args.vcan else "udp_loopback",
				  config=options, passed=False)
	try:
		load, report["injected"] = plan(**options)
		probes = [(0x123, (i + 1).to_bytes(2, "little")) for i in range(args.offline_frames)]
		recovery = ["CELL UP", "LOGIN_OK", "CELL"]
		recovery.extend(f"ACK {i + 1}" for i in range(min(CAPACITY, len(probes))))
		report["replay"] = replay(load, probes, recovery)
		with tempfile.TemporaryDirectory() as folder, \
				frame_pair(Path(folder), args.vcan) as (source, sink, routes), \
				service(NCU_VCAN="1", NCU_MODEM="virtual", **routes) as peer:
			report["live"] = live(peer, source, sink, load, probes, recovery, args.burst, args.vcan)
		report["passed"] = True
		if report["live"]["forwarding_us"]["p99"] > 50000:
			print("::warning::Synthetic forwarding P99 exceeded 50 ms", file=sys.stderr)
	except Exception as exc:
		report["error"] = f"{type(exc).__name__}: {str(exc)[:512]}"
		raise
	finally:
		print(json.dumps(report, sort_keys=True))


if __name__ == "__main__":
	main()
