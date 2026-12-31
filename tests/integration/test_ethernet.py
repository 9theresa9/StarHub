"""Exercise both loopback TCP transports with an independent wire encoder."""
import binascii
import hashlib
import hmac
import os
from pathlib import Path
import socket
import struct
import sys
import tempfile
import unittest

from host import run, send, service


def port():
    with socket.socket() as sock:
        sock.bind(("127.0.0.1", 0))
        return str(sock.getsockname()[1])


def connect(number):
    return socket.create_connection(("127.0.0.1", int(number)), timeout=4)


def read(sock, length):
    result = bytearray()
    while len(result) < length:
        part = sock.recv(length - len(result))
        assert part, "truncated response"
        result.extend(part)
    return bytes(result)


def receive(sock):
    head = read(sock, 8)
    size = int.from_bytes(head[4:], "big")
    assert size <= 512
    return head + read(sock, size)


def some(method, size, response=False):
    return struct.pack(">HHII4B", 0x5100, method, size + 8, 0x34560002,
                       1, 1, 0x80 if response else 0, 0)


def hello(sock):
    sock.sendall(some(1, 0))
    reply = receive(sock)
    assert reply[:16] == some(1, 16, True)
    return reply[16:]


def protect(data_id, counter, data):
    body = bytes([counter]) + data
    crc = binascii.crc_hqx(body + struct.pack("<H", data_id), 0xffff)
    return struct.pack("<H", crc) + body


def tag(key, nonce, data_id, frame):
    data = struct.pack(">H", data_id) + nonce + frame
    return hmac.new(key, data, hashlib.sha512).digest()[:32]


def request(key, nonce, counter, fresh, bad_crc=False, data_id=0x5101):
    block = bytearray(protect(data_id, counter, bytes([1])))
    if bad_crc:
        block[0] ^= 1
    frame = some(2, 44) + block + struct.pack(">Q", fresh)
    return frame + tag(key, nonce, data_id, frame)


def snapshot(sock, key, nonce, counter, fresh, data_id=0x5102):
    frame = receive(sock)
    assert frame[:16] == some(2, 53, True)
    assert frame[-32:] == tag(key, nonce, data_id, frame[:-32])
    assert frame[-40:-32] == struct.pack(">Q", fresh)
    data = frame[19:29]
    assert frame[16:29] == protect(data_id, counter, data)
    return struct.unpack(">HBBHI", data)


def doip(kind, data):
    body = bytes.fromhex(data)
    return struct.pack(">BBHI", 2, 0xfd, kind, len(body)) + body


find_service = bytes.fromhex(
    "ffff8100 00000024 00000001 01010200 c0000000 00000010 "
    "00000000 5100ffff ff000003 ffffffff 00000000")


def check_offer(data, ip, number, sequence=1):
    expected = bytes.fromhex("ffff8100 00000030") + struct.pack(">I", sequence)
    expected += bytes.fromhex("01010200 c0000000 00000010 01000010 51000001 01000003 "
                              "00000000 0000000c 00090400")
    expected += socket.inet_aton(ip) + struct.pack(">HH", 6, int(number))
    assert data == expected, data.hex()


activate = doip(5, "0e00 00 00000000")
activated = doip(6, "0e00 1000 10 00000000")
ack = doip(0x8002, "1000 0e00 00")
session = doip(0x8001, "0e00 1000 22f186")


class Ethernet(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.file = Path(tmp.name) / "key"
        self.key = os.urandom(32)
        self.file.write_bytes(self.key)
        self.file.chmod(0o600)
        self.port = port()
        self.options = dict(NCU_SOMEIP_PORT=self.port, NCU_SECOC_KEY_FILE=str(self.file))

    def test_configuration(self):
        with service() as peer:
            self.assertIn("someip=0 doip=0 key_version=0", send(peer, "ETH"))
            send(peer, "KEY RELOAD", "REJECTED")
        run("", 1, **self.options)
        for config in [dict(NCU_DOIP_PORT="1"), dict(NCU_DOIP_PORT="65536"),
                       dict(NCU_DOIP_PORT="1234x"), dict(NCU_SOMEIP_PORT=self.port),
                       dict(NCU_SECOC_KEY_FILE=str(self.file)), dict(**self.options, NCU_DOIP_PORT=self.port),
                       dict(**self.options, NCU_OUTBOX=str(self.file.parent / "queue"), NCU_KEY_FILE=str(self.file))]:
            run("", 1, NCU_BACKEND="service", **config)
        self.file.chmod(0o644)
        run("", 1, NCU_BACKEND="service", **self.options)
        self.file.chmod(0o600)
        self.file.write_bytes(bytes(32))
        run("", 1, NCU_BACKEND="service", **self.options)

    def test_discovery_and_vlan_configuration(self):
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as probe:
            probe.bind(("127.0.0.1", 0))
            sd = probe.getsockname()[1]
        run("", 1, NCU_BACKEND="service", NCU_SD_PORT=str(sd))
        for invalid in [{"NCU_VLAN_ID": "42"}, {"NCU_VLAN_IFACE": "lo"},
                        {"NCU_VLAN_IFACE": "lo", "NCU_VLAN_ID": "42"},
                        {"NCU_VLAN_IFACE": "bad", "NCU_VLAN_ID": "4095"}]:
            run("", 1, NCU_BACKEND="service", **self.options, **invalid)
        with service(**self.options, NCU_SD_PORT=str(sd)) as peer, socket.socket(
                socket.AF_INET, socket.SOCK_DGRAM) as probe:
            probe.settimeout(2)
            probe.connect(("127.0.0.1", sd))
            probe.send(find_service + b"x")
            probe.send(find_service[:28] + b"xx" + find_service[30:])
            for sequence in [1, 2]:
                probe.send(find_service)
                check_offer(probe.recv(128), "127.0.0.1", self.port, sequence)
            self.assertIn("offers=2 sd_drops=2", send(peer, "ETH"))

    def test_loopback_subscription(self):
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as probe:
            probe.bind(("127.0.0.1", 0))
            sd = str(probe.getsockname()[1])
        run("", 1, NCU_BACKEND="service", NCU_SD_TTL_SEC="1", **self.options)
        options = dict(self.options, NCU_SD_PORT=sd, NCU_SD_EVENTGROUP="2", NCU_SD_TTL_SEC="3")
        run("", 1, NCU_BACKEND="service", NCU_SD_EVENT="32769", NCU_SD_HEARTBEAT_MS="99", **options)
        run("", 1, NCU_BACKEND="service", **options)
        run("", 1, NCU_BACKEND="service", NCU_SD_EVENT="100", **options)
        with service(**options, NCU_SD_EVENT="32769") as peer, socket.socket(
                socket.AF_INET, socket.SOCK_DGRAM) as probe:
            probe.connect(("127.0.0.1", int(sd)))
            probe.settimeout(3)
            query = bytes.fromhex("ffff8100 00000030 00000001 01010200 c0000000 00000010 "
                                  "06000010 51000001 01000003 00030002 0000000c 00090400 7f000001 0011")
            endpoint = struct.pack(">H", probe.getsockname()[1])
            probe.send(query + b"\x00\x01")
            probe.send(query + endpoint)
            self.assertEqual(probe.recv(128), bytes.fromhex(
                "ffff8100 00000024 00000001 01010200 c0000000 00000010 "
                "07000000 51000001 01000003 00030002 00000000"))
            self.assertEqual(probe.recv(128), bytes.fromhex("51008001 00000008 00000001 01010200"))
            self.assertIn("sd_drops=1 subscribed=1", send(peer, "ETH"))
            stop = bytearray(query + endpoint)
            stop[11], stop[35] = 2, 0
            probe.send(stop)
            probe.send(find_service)
            check_offer(probe.recv(128), "127.0.0.1", self.port, 2)
            self.assertIn("subscribed=0", send(peer, "ETH"))

    def test_pipeline_and_recovery(self):
        with service(**self.options) as peer:
            with connect(self.port) as sock:
                nonce = hello(sock)
                batch = b"".join(request(self.key, nonce, i % 256, i + 1) for i in range(512))
                sock.sendall(batch)
                for i in range(512):
                    snapshot(sock, self.key, nonce, i % 256, i + 1)
                sock.sendall(bytes.fromhex("51000002ffffffff"))
                self.assertEqual(sock.recv(1), b"")
            with connect(self.port) as sock:
                other = hello(sock)
                self.assertNotEqual(other, nonce)
                sock.sendall(batch[:60] + request(self.key, other, 0, 1))
                snapshot(sock, self.key, other, 0, 1)
                stats = send(peer, "ETH")
                self.assertIn("served=513 invalid=0 auth=1", stats)
                self.assertIn("someip_oversize=1", stats)
                self.assertNotIn("someip_batches=0", stats)

    def test_authenticated_snapshot(self):
        with service(**self.options) as peer, connect(self.port) as sock:
            nonce = hello(sock)
            send(peer, "IGN 1")
            for frame in ["123#100E", "126#5000", "127#02"]:
                send(peer, "CAN A " + frame)
            first = request(self.key, nonce, 0, 1)
            sock.sendall(first)
            self.assertEqual(snapshot(sock, self.key, nonce, 0, 1)[:3], (3600, 80, 2))
            altered = bytearray(first)
            altered[8] ^= 1
            sock.sendall(first + altered + request(self.key, nonce, 1, 2, True)
                         + request(self.key, nonce, 0, 2) + request(self.key, nonce, 5, 2)
                         + request(self.key, nonce, 2, 2))
            snapshot(sock, self.key, nonce, 1, 2)
            status = send(peer, "ETH")
            self.assertIn("served=2 invalid=0 auth=1 replay=1 crc=1 repeat=1 sequence=1 gaps=1", status)

    def test_counter_wrap_and_idle_disconnect(self):
        with service(**self.options) as peer, connect(self.port) as sock:
            nonce = hello(sock)
            for i in range(65):
                sock.sendall(request(self.key, nonce, (4 * i) % 256, i + 1))
                snapshot(sock, self.key, nonce, i, i + 1)
            self.assertIn("gaps=64", send(peer, "ETH"))
            sock.settimeout(8)
            self.assertEqual(sock.recv(1), b"")

    def test_protection_ids(self):
        options = dict(self.options, NCU_REQUEST_DATA_ID="22001")
        run("", 1, NCU_BACKEND="service", **options)
        run("", 1, NCU_BACKEND="service", NCU_RESPONSE_DATA_ID="22001", **options)
        with service(NCU_RESPONSE_DATA_ID="22002", **options) as peer, connect(self.port) as sock:
            nonce = hello(sock)
            sock.sendall(request(self.key, nonce, 0, 1) + request(self.key, nonce, 0, 1, data_id=22001))
            snapshot(sock, self.key, nonce, 0, 1, data_id=22002)
            self.assertIn("served=1 invalid=0 auth=1", send(peer, "ETH"))

    def test_rotation_and_restart(self):
        with service(**self.options) as peer:
            with connect(self.port) as sock:
                nonce = hello(sock)
                send(peer, "KEY RELOAD", "REJECTED")
                self.file.write_bytes(b"partial")
                send(peer, "KEY RELOAD", "REJECTED")
                sock.sendall(request(self.key, nonce, 0, 1))
                snapshot(sock, self.key, nonce, 0, 1)
                new = os.urandom(32)
                self.file.write_bytes(new)
                send(peer, "KEY RELOAD")
                self.assertEqual(sock.recv(1), b"")
            with connect(self.port) as sock:
                nonce = hello(sock)
                valid = request(new, nonce, 0, 1)
                sock.sendall(request(self.key, nonce, 0, 1) + valid)
                snapshot(sock, new, nonce, 0, 1)
                self.assertIn("key_version=2 served=2 invalid=0 auth=1", send(peer, "ETH"))
        with service(**self.options) as peer, connect(self.port) as sock:
            challenge = hello(sock)
            self.assertNotEqual(challenge, nonce)
            sock.sendall(valid + request(new, challenge, 0, 1))
            snapshot(sock, new, challenge, 0, 1)
            self.assertIn("served=1 invalid=0 auth=1", send(peer, "ETH"))

    def test_configurable_addresses(self):
        run("", 1, NCU_BACKEND="service", NCU_DOIP_ENTITY="4100")
        run("", 1, NCU_BACKEND="service", NCU_DOIP_PORT=self.port, NCU_DOIP_TESTER="4096")
        with service(NCU_DOIP_PORT=self.port, NCU_DOIP_TESTER="3600", NCU_DOIP_ENTITY="4100"):
            with connect(self.port) as sock:
                sock.sendall(doip(5, "0e10 00 00000000") + doip(0x8001, "0e10 1004 22f186"))
                self.assertEqual(receive(sock), doip(6, "0e10 1004 10 00000000"))
                self.assertEqual(receive(sock), doip(0x8002, "1004 0e10 00"))
                self.assertEqual(receive(sock), doip(0x8001, "1004 0e10 62f18601"))
        with service(**self.options, NCU_SOMEIP_SERVICE="20993"):
            with connect(self.port) as sock:
                sock.sendall(bytes.fromhex("5201") + some(1, 0)[2:])
                self.assertEqual(receive(sock)[:16], bytes.fromhex("5201") + some(1, 16, True)[2:])

    def test_doip_isolation_and_framing(self):
        with service(NCU_DOIP_PORT=self.port) as peer:
            with connect(self.port) as sock:
                sock.sendall(session + doip(5, "0e01 00 00000000"))
                self.assertEqual(receive(sock), doip(0x8003, "1000 0e00 02"))
                self.assertEqual(receive(sock), doip(6, "0e01 1000 00 00000000"))
                sock.sendall(activate[:6])
                sock.settimeout(0.15)
                with self.assertRaises(socket.timeout):
                    sock.recv(1)
                sock.settimeout(4)
                sock.sendall(activate[6:] + doip(0x8001, "0e00 1001 22f186"))
                self.assertEqual(receive(sock), activated)
                self.assertEqual(receive(sock), doip(0x8003, "1000 0e00 03"))
                for pdu, reply in [("1003", "5003003201f4"), ("22f186", "62f18603"),
                                   ("2ef18601", "7f2e11"), ("1902ff", "590221")]:
                    sock.sendall(doip(0x8001, "0e00 1000 " + pdu))
                    self.assertEqual(receive(sock), ack)
                    self.assertEqual(receive(sock), doip(0x8001, "1000 0e00 " + reply))
                self.assertIn("62F18601", send(peer, "UDS 22F186"))
            with connect(self.port) as sock:
                sock.sendall(session + activate + session)
                self.assertEqual(receive(sock), doip(0x8003, "1000 0e00 02"))
                self.assertEqual(receive(sock), activated)
                self.assertEqual(receive(sock), ack)
                self.assertEqual(receive(sock), doip(0x8001, "1000 0e00 62f18601"))
                sock.sendall(bytes.fromhex("02fd8001ffffffff"))
                self.assertEqual(sock.recv(1), b"")


if __name__ == "__main__":
    unittest.main(argv=[sys.argv[0]])
