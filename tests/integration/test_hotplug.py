"""Two concurrent vcan producers with one kernel device removed and recreated by the namespace harness."""
import concurrent.futures
import json
from pathlib import Path
import socket
import struct
import tempfile
import time

from host import service, send
from measurement import summary


def connect(name):
    sock = socket.socket(socket.AF_CAN, socket.SOCK_RAW, socket.CAN_RAW)
    sock.settimeout(3)
    sock.bind((name,))
    return sock


def packet(identifier, sequence):
    return struct.pack("=IB3xQ", identifier, 8, sequence)


def wait_metric(peer, field):
    end = time.monotonic() + 8
    while time.monotonic() < end:
        metrics = send(peer, "METRICS")
        if field in metrics:
            return
        time.sleep(0.02)
    raise AssertionError((field, metrics))


def burst(source, identifier, start):
    sent = {}
    for sequence in range(start, start + 32):
        frame = packet(identifier, sequence)
        sent[frame] = time.monotonic_ns()
        source.send(frame)
    return sent


with tempfile.TemporaryDirectory() as folder:
    policy = Path(folder) / "multi.routes"
    policy.write_text("BUS A vcan0\nBUS B vcan1\nBUS C vcan2\n"
                      "ROUTE A 301 8 BODY C\nROUTE B 302 8 BODY C\n")
    with service(NCU_ROUTES=str(policy), NCU_VCAN="1", NCU_TICK_MS="10") as peer, \
            connect("vcan0") as first, connect("vcan2") as sink:
        with connect("vcan1") as original:
            original.send(packet(0x302, 0))
            assert sink.recv(16) == packet(0x302, 0)
        Path("/run/starhub/ready").touch()
        wait_metric(peer, "rx_paused_B=1")
        assert "usable_B=0" in send(peer, "BUSES")
        first.send(packet(0x301, 0))
        assert sink.recv(16) == packet(0x301, 0)
        Path("/run/starhub/isolated").touch()
        wait_metric(peer, "reopens_B=1")
        assert "usable_B=1" in send(peer, "BUSES")
        latencies = []
        start = time.monotonic_ns()
        with connect("vcan1") as second, concurrent.futures.ThreadPoolExecutor(max_workers=2) as pool:
            for base in range(1, 4097, 32):
                a = pool.submit(burst, first, 0x301, base)
                b = pool.submit(burst, second, 0x302, base)
                expected = a.result() | b.result()
                for _ in range(64):
                    frame = sink.recv(16)
                    latencies.append((time.monotonic_ns() - expected.pop(frame)) // 1000)
                assert not expected
        elapsed = time.monotonic_ns() - start
        metrics = send(peer, "METRICS")
        assert "kernel_lost=0 " in metrics and "rx_recovered_B=1" in metrics, metrics
        state = send(peer, "STATUS")
        assert "rx=8194 " in state and "tx=8194 tx_fail=0 " in state, state
        print(json.dumps(dict(workload="dual-vcan", frames_s=len(latencies) * 1e9 / elapsed,
                              latency_us=summary(latencies), metrics=metrics, status=state)))
