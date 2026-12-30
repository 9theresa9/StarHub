"""Integration smoke test. Run only in an isolated namespace with fresh vcan0/1."""
import os
from pathlib import Path
import socket
import struct
import subprocess
import sys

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
