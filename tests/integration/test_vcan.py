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
