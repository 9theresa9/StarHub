"""Integration smoke test. Run only in an isolated namespace with fresh vcan0/1/2."""
import os
from pathlib import Path
import socket
import struct
import subprocess
import sys
import time

from host import service, send

for name in ("vcan0", "vcan1", "vcan2"):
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
    diagnostic(tp, "190A", "590A21" + "".join(f"E100{i:02x}00" for i in range(1, 19)))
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


fixtures = Path(__file__).resolve().parents[1] / "fixtures"
with service(NCU_VCAN="1", NCU_ROUTES=str(fixtures / "central.routes"),
             NCU_SIGNALS=str(fixtures / "passenger.signals")) as peer, \
     socket.socket(socket.AF_CAN, socket.SOCK_RAW, socket.CAN_RAW) as a, \
     socket.socket(socket.AF_CAN, socket.SOCK_RAW, socket.CAN_RAW) as b, \
     socket.socket(socket.AF_CAN, socket.SOCK_RAW, socket.CAN_RAW) as c:
    for bus, name in [(a, "vcan2"), (b, "vcan0"), (c, "vcan1")]:
        bus.bind((name,))
        bus.settimeout(1)
    motion = bytes.fromhex("100EFFF6")
    can_send(a, 0x321, motion)
    for bus in (b, c):
        assert bus.recv(16) == struct.pack("=IB3x8s", 0x321, 4, motion)
    assert "quality=VALID value=36" in send(peer, "SIGNAL Motion.Speed")
    can_send(b, 0x125, b"AB")
    assert a.recv(16) == struct.pack("=IB3x8s", 0x125, 2, b"AB")
    can_send(c, 0x126, b"CD")
    assert b.recv(16) == struct.pack("=IB3x8s", 0x126, 2, b"CD")
    time.sleep(0.05)
    assert "rx=3 " in send(peer, "STATUS")
    assert "forwarded_copies=4 " in send(peer, "METRICS")
    print("Three remapped channels, independent DBC and no self-reception passed")


# 使用独立线格式检查 64 字节 BRS 帧双向封装，错误事件号不得消耗会话号。
with tempfile.TemporaryDirectory() as folder, \
     socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as peer_udp, \
     socket.socket(socket.AF_CAN, socket.SOCK_RAW, socket.CAN_RAW) as bus_fd:
    policy = Path(folder) / "fd.routes"
    policy.write_text("BUS A vcan0 FD\nUDP D 35201 35202 SOMEIP 5202 8102\n"
                      "ROUTE A 323 64 BODY D IN=BRS\nROUTE D 324 64 BODY A IN=BRS\n")
    peer_udp.bind(("127.0.0.1", 35202))
    peer_udp.settimeout(2)
    bus_fd.setsockopt(socket.SOL_CAN_RAW, socket.CAN_RAW_FD_FRAMES, 1)
    bus_fd.bind(("vcan0",))
    bus_fd.settimeout(2)
    with service(NCU_VCAN="1", NCU_ROUTES=str(policy)) as peer:
        payload = bytes(range(64))
        bus_fd.send(struct.pack("=IBB2x64s", 0x323, 64, 1, payload))
        header = struct.pack(">HHII4B", 0x5202, 0x8102, 76, 1, 1, 1, 2, 0)
        assert peer_udp.recv(128) == header + struct.pack(">HBB", 0x323, 2, 64) + payload
        response = header + struct.pack(">HBB", 0x324, 2, 64) + payload
        peer_udp.sendto(response[:3] + b"\x03" + response[4:], ("127.0.0.1", 35201))
        peer_udp.sendto(response, ("127.0.0.1", 35201))
        ident, length, flags, body = struct.unpack("=IBB2x64s", bus_fd.recv(72))
        assert (ident, length, flags & 1, body) == (0x324, 64, 1, payload)
        assert "tunnel_invalid=1 " in send(peer, "METRICS")
        assert "rx=2 " in send(peer, "STATUS")


def exact(sock, size):
    data = bytearray()
    while len(data) < size:
        chunk = sock.recv(size - len(data))
        assert chunk, "unexpected diagnostic disconnect"
        data.extend(chunk)
    return bytes(data)


def packet(kind, payload):
    return struct.pack("!HHI", 0x02fd, kind, len(payload)) + payload


with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as udp, \
     socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as raw, \
     socket.socket(socket.AF_CAN, socket.SOCK_RAW, socket.CAN_RAW) as source, \
     socket.socket(socket.AF_CAN, socket.SOCK_RAW, socket.CAN_RAW) as sink, \
     socket.socket(socket.AF_CAN, socket.SOCK_DGRAM, socket.CAN_ISOTP) as ecu:
    udp.bind(("127.0.0.1", 35002))
    raw.bind(("127.0.0.1", 35005))
    for sock in (source, sink, ecu, raw, udp):
        sock.settimeout(2)
    for sock, name in ((source, "vcan0"), (sink, "vcan1")):
        sock.setsockopt(socket.SOL_CAN_RAW, socket.CAN_RAW_FD_FRAMES, 1)
        sock.bind((name,))
    ecu.bind(("vcan0", 0x700, 0x708))
    with tempfile.TemporaryDirectory() as state_dir, service(
            NCU_VCAN="1", NCU_ROUTES=str(fixtures / "gateway.routes"),
            NCU_ROUTE_STATE=str(Path(state_dir) / "active")) as peer:
        assert "B=ACTIVE" in send(peer, "NETWORK")
        payload = bytes(range(64))
        source.send(struct.pack("=IBB2x64s", 0x323, 64, 1, payload))
        for _ in range(10):
            received = sink.recv(72)
            if len(received) == 72:
                break
        ident, length, flags, body = struct.unpack("=IBB2x64s", received)
        assert (ident, length, flags & 1, body) == (0x323, 64, 1, payload)
        can_send(source, 0x321, motion)
        notice = udp.recv(128)
        assert notice == bytes.fromhex("5101800100000010000000010101020003310004") + motion, notice.hex()
        message = bytes.fromhex("510180010000000e000000010101020003300002f00a")
        udp.sendto(message, ("127.0.0.1", 35001))
        assert source.recv(72) == struct.pack("=IB3x8s", 0x330, 1, b"\xaf")
        udp.sendto(message, ("127.0.0.1", 35001))
        raw.sendto(bytes.fromhex("0332000105"), ("127.0.0.1", 35004))
        assert source.recv(72) == struct.pack("=IB3x8s", 0x332, 1, b"\x05")
        with socket.create_connection(("127.0.0.1", 35003), timeout=4) as tester:
            activate = packet(5, bytes.fromhex("0e000000000000"))
            tester.sendall(activate[:4])
            tester.sendall(activate[4:])
            assert exact(tester, 17) == packet(6, bytes.fromhex("0e0010011000000000"))
            request = packet(0x8001, bytes.fromhex("0e00100122f190"))
            tester.sendall(request)
            assert exact(tester, 13) == packet(0x8002, bytes.fromhex("10010e0000"))
            assert ecu.recv(64) == bytes.fromhex("22f190")
            pdu = bytes.fromhex("62f190") + b"BENCH123456789012"
            ecu.send(pdu)
            assert exact(tester, len(pdu) + 12) == packet(0x8001, bytes.fromhex("10010e00") + pdu)
            tester.sendall(request)
            assert ecu.recv(64) == bytes.fromhex("22f190")
            assert exact(tester, 13) == packet(0x8002, bytes.fromhex("10010e0000"))
            assert tester.recv(1) == b""
        metrics = send(peer, "METRICS")
        assert "diag_timeouts=1" in metrics and "tunnel_invalid=1" in metrics, metrics
        assert "threads=" in send(peer, "RESOURCES")
        assert "load_permille_A=" in metrics and "observed_tai_ns=" in metrics, metrics


# 保持两个请求同时在途，以相反顺序应答。跨 ECU 目标必须拒绝。
with tempfile.TemporaryDirectory() as directory, \
     socket.socket(socket.AF_CAN, socket.SOCK_DGRAM, socket.CAN_ISOTP) as left, \
     socket.socket(socket.AF_CAN, socket.SOCK_DGRAM, socket.CAN_ISOTP) as right, \
     socket.socket(socket.AF_CAN, socket.SOCK_DGRAM, socket.CAN_ISOTP) as extra:
    extra.bind(("vcan0", 0x710, 0x718))
    extra.settimeout(2)
    policy = Path(directory) / "dual.routes"
    policy.write_text("BUS A vcan0\nBUS B vcan1\nDIAG A 1001 700 708 35101\nTARGET A 1003 710 718 35101\nDIAG B 1002 700 708 35102\n")
    for ecu, channel in ((left, "vcan0"), (right, "vcan1")):
        ecu.bind((channel, 0x700, 0x708))
        ecu.settimeout(2)
    with service(NCU_VCAN="1", NCU_ROUTES=str(policy)) as peer, \
         socket.create_connection(("127.0.0.1", 35101), timeout=3) as first, \
         socket.create_connection(("127.0.0.1", 35102), timeout=3) as second:
        for client, addr in ((first, "1001"), (second, "1002")):
            client.sendall(packet(5, bytes.fromhex("0e000000000000")))
            assert exact(client, 17) == packet(6, bytes.fromhex("0e00" + addr + "1000000000"))
        first.sendall(packet(0x8001, bytes.fromhex("0e00100222f190")))
        assert exact(first, 13) == packet(0x8003, bytes.fromhex("10010e0003"))
        for client, ecu, addr, did in ((first, left, "1001", "f190"), (second, right, "1002", "f186")):
            client.sendall(packet(0x8001, bytes.fromhex("0e00" + addr + "22" + did)))
            assert exact(client, 13) == packet(0x8002, bytes.fromhex(addr + "0e0000"))
            assert ecu.recv(64) == bytes.fromhex("22" + did)
        for client, ecu, addr, data in ((second, right, "1002", "62f18603"), (first, left, "1001", "62f190aa")):
            ecu.send(bytes.fromhex(data))
            assert exact(client, 16) == packet(0x8001, bytes.fromhex(addr + "0e00" + data))
        first.sendall(packet(0x8001, bytes.fromhex("0e00100322f190")))
        assert exact(first, 13) == packet(0x8002, bytes.fromhex("10030e0000"))
        assert extra.recv(64) == bytes.fromhex("22f190")
        extra.send(bytes.fromhex("62f190bb"))
        assert exact(first, 16) == packet(0x8001, bytes.fromhex("10030e0062f190bb"))
        metrics = send(peer, "METRICS")
        for port in (35101, 35102):
            assert f"diag_timeouts_{port}=0" in metrics, metrics


# 无 A 通道的独立车型验证本地诊断绑定，原始路由不能旁收诊断数据。
with tempfile.TemporaryDirectory() as directory:
    policy = Path(directory) / "isotp.routes"
    policy.write_text("BUS H vcan2\nCOLLECT H\nISOTP H 710 718\n")
    with service(NCU_VCAN="1", NCU_ISOTP="1", NCU_ROUTES=str(policy)) as peer, \
         socket.socket(socket.AF_CAN, socket.SOCK_DGRAM, socket.CAN_ISOTP) as tester:
        tester.bind(("vcan2", 0x718, 0x710))
        tester.settimeout(2)
        diagnostic(tester, "22F186", "62F18601")
        assert "rx=0 " in send(peer, "STATUS")
