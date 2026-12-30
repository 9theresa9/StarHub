"""Integration smoke test. Run only in an isolated namespace with fresh vcan0/1."""
import os
from pathlib import Path
import socket
import struct
import subprocess
import sys
import time

from host import service, send

for name in ("vcan0", "vcan1"):
    if not (Path("/sys/devices/virtual/net") / name).is_dir():
        sys.exit(f"Missing virtual interface {name}")
env = {k: v for k, v in os.environ.items() if not k.startswith("NCU_")}
env["NCU_BACKEND"] = "vcan"
with socket.socket(socket.AF_CAN, socket.SOCK_RAW, socket.CAN_RAW) as source, \
     socket.socket(socket.AF_CAN, socket.SOCK_RAW, socket.CAN_RAW) as sink:
    source.bind(("vcan0",))
    sink.bind(("vcan1",))
    sink.settimeout(1.0)
    proc = subprocess.Popen([sys.argv[1]], env=env, stdout=subprocess.PIPE, text=True)
    try:
        if proc.stdout.readline() != "Gateway started. \n" or proc.stdout.readline() != "VCAN READY\n":
            sys.exit("Virtual CAN backend did not start")
        for can_id in (0x124, 0x123, 0x125):
            source.send(struct.pack("=IB3x8s", can_id, 2, b"\x01\x02"))
        for expected in (0x123, 0x125):
            can_id, length, data = struct.unpack("=IB3x8s", sink.recv(16))
            assert (can_id, length, data[:length]) == (expected, 2, b"\x01\x02")
        sink.settimeout(0.2)
        try:
            sink.recv(16)
            raise AssertionError("Unexpected extra transmission")
        except TimeoutError:
            pass
    finally:
        proc.terminate()
        try:
            out = proc.communicate(timeout=3)[0]
        except subprocess.TimeoutExpired:
            proc.kill()
            proc.wait()
            raise
    assert proc.returncode == 0, proc.returncode
    assert all(token in out.split() for token in ("rx=3", "unmatched=1", "tx=2", "collected=1")), out
    print(out.strip())

def wait_for(peer, expected):
    for _ in range(100):
        row = send(peer, "BUSES")
        if expected in row:
            return
        time.sleep(0.01)
    raise AssertionError((expected, row))


def can_send(bus, identifier, data):
    bus.send(struct.pack("=IB3x8s", identifier, len(data), data))


def diagnostic(peer, request, expected):
    peer.send(bytes.fromhex(request))
    reply = peer.recv(512)
    assert reply == bytes.fromhex(expected), (request, reply.hex(), expected)


with socket.socket(socket.AF_CAN, socket.SOCK_RAW, socket.CAN_RAW) as source, \
     socket.socket(socket.AF_CAN, socket.SOCK_RAW, socket.CAN_RAW) as sink, \
     socket.socket(socket.AF_CAN, socket.SOCK_DGRAM, socket.CAN_ISOTP) as tp, \
     service(NCU_VCAN="1", NCU_ISOTP="1") as peer:
    source.bind(("vcan0",))
    sink.bind(("vcan1",))
    tp.bind(("vcan0", 0x7E8, 0x7E0))
    tp.settimeout(2)
    sink.settimeout(0.5)
    diagnostic(tp, "1003", "5003003201F4")
    assert send(peer, "UDS 22F186") == "UDS 62F18601"
    diagnostic(tp, "22F186F189F1A0F1A1", "62F18603F1894E43552D484F53542D302E31F1A000000000F1A100000000")
    diagnostic(tp, "190A", "590A21" + "".join(f"E100{i:02x}00" for i in range(1, 13)))
    diagnostic(tp, "22FFFF", "7F2231")
    assert "rx=0 " in send(peer, "STATUS")
    for bus, name in [(sink, "B"), (source, "A")]:
        can_send(bus, 0x20000040, bytes(8))
        wait_for(peer, name + "=BUS_OFF")
        can_send(source, 0x123, b"\x10\x0e")
        try:
            raise AssertionError(sink.recv(16))
        except TimeoutError:
            pass
        can_send(bus, 0x20000100, bytes(8))
        wait_for(peer, name + "=ONLINE")
        can_send(source, 0x125, b"\x01\x02")
        assert sink.recv(16) == struct.pack("=IB3x8s", 0x125, 2, b"\x01\x02")
    diagnostic(tp, "22F186", "62F18601")
    diagnostic(tp, "190220", "590221E1000A20E1000B20")
    assert "blocked=2 collected=1" in send(peer, "STATUS")
    assert "tp_errors=0" in send(peer, "HEALTH")
    print("ISO-TP multi-frame request/reply, channel isolation and A/B Bus-Off passed")

# 独立旁路记录仪不依赖转发使能或路由白名单。
import csv
import gzip
import tempfile

with tempfile.TemporaryDirectory() as directory:
    with service(NCU_RECORD_DIR=directory, NCU_EVENTS="1") as peer, \
         socket.socket(socket.AF_CAN, socket.SOCK_RAW, socket.CAN_RAW) as a, \
         socket.socket(socket.AF_CAN, socket.SOCK_RAW, socket.CAN_RAW) as b:
        a.bind(("vcan0",))
        b.bind(("vcan1",))
        a.setsockopt(socket.SOL_CAN_RAW, socket.CAN_RAW_FD_FRAMES, 1)
        for index in range(256):
            can_send(a, 0x456, index.to_bytes(2, "little"))
        can_send(b, 0x80000000 | 0x18ff1234, b"extended")
        b.send(struct.pack("=IB3x8s", 0x40000700, 8, b""))
        can_send(b, 0x20000040, bytes(8))
        a.send(struct.pack("=IBB2x64s", 0x444, 64, 1, bytes(range(64))))
        for _ in range(200):
            counters = send(peer, "RECORDER")
            if "written=260 " in counters:
                break
            time.sleep(0.01)
        assert "captured=260 written=260 queue_lost=0 kernel_lost=0 errors=0" in counters, counters
        send(peer, "MARK")
    with (Path(directory) / "ncu-can-0.csv").open() as stream:
        rows = list(csv.DictReader(stream))
    with gzip.open(next(Path(directory).glob("*-manual-partial.csv.gz")), "rt") as stream:
        assert list(csv.DictReader(stream)) == rows
    assert len(rows) == 260 and all(int(r["time"]) > 0 for r in rows)
    assert [int.from_bytes(bytes.fromhex(r["data"]), "little") for r in rows
            if r["id"] == "00000456"] == list(range(256))
    assert any(r["channel"] == "vcan1" and r["extended"] == "1" and r["id"] == "18FF1234" for r in rows)
    assert any(r["kind"] == "RTR" and r["dlc"] == "8" and not r["data"] for r in rows)
    assert any(r["kind"] == "ERR" and r["id"] == "00000040" for r in rows)
    assert any(r["kind"] == "FD" and r["dlc"] == "15" and bytes.fromhex(r["data"]) == bytes(range(64))
               for r in rows)
    print("Recorder checked all 260 frames on vcan0/vcan1 including FD, EFF, RTR and ERR")

# 验证与网关并行时仍能看到被诊断协议栈消费的帧、转发回环以及休眠后的原始流量。
with tempfile.TemporaryDirectory() as directory:
    with service(NCU_RECORD_DIR=directory, NCU_VCAN="1", NCU_ISOTP="1") as peer, \
         socket.socket(socket.AF_CAN, socket.SOCK_RAW, socket.CAN_RAW) as source, \
         socket.socket(socket.AF_CAN, socket.SOCK_DGRAM, socket.CAN_ISOTP) as tp:
        source.bind(("vcan0",))
        tp.bind(("vcan0", 0x7E8, 0x7E0))
        tp.settimeout(2)
        diagnostic(tp, "3E00", "7E00")
        can_send(source, 0x125, bytes.fromhex("ABCD"))
        for _ in range(100):
            if "written=4 " in send(peer, "RECORDER"):
                break
            time.sleep(0.01)
        send(peer, "BAT 8000")
        for _ in range(200):
            if "mode=2 " in send(peer, "POWER"):
                break
            time.sleep(0.02)
        else:
            raise AssertionError("Power protection did not enter sleep")
        for offset in range(0, 4096, 32):
            for i in range(offset, offset + 32):
                can_send(source, 0x125, i.to_bytes(2, "little"))
            time.sleep(0.002)
        for _ in range(200):
            stats = send(peer, "RECORDER")
            if "written=4100 " in stats:
                break
            time.sleep(0.01)
        assert "captured=4100 written=4100 queue_lost=0 kernel_lost=0 errors=0" in stats, stats
    with (Path(directory) / "ncu-can-0.csv").open() as stream:
        rows = list(csv.DictReader(stream))
    assert [r["id"] for r in rows[:2]] == ["000007E0", "000007E8"]
    assert [(r["channel"], r["data"]) for r in rows[2:4]] == [("vcan0", "ABCD"), ("vcan1", "ABCD")]
    assert all(r["channel"] == "vcan0" for r in rows[4:])
    assert [int.from_bytes(bytes.fromhex(r["data"]), "little") for r in rows[4:]] == list(range(4096))
    print("Recorder checked ISO-TP, gateway TX loopback and all 4096 frames during application sleep")
