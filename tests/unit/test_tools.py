"""Offline tests for the Linux monitor reader and measurement reports."""
import array
import fcntl
import os
from pathlib import Path
import socket
import sys
import unittest

ROOT = Path(__file__).resolve().parents[2]
sys.path[:0] = [str(ROOT / "tools"), str(ROOT / "tests/integration")]
import monitor
from measurement import summary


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
