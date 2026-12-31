"""Round-trip NCU recordings and exercise a local public-key-only SFTP endpoint."""
import gzip
import io
from pathlib import Path
import socket
import stat
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor
import unittest

import can
import paramiko

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
from can_logs import export, HEADER
from fetch_recording import fetch


class Server(paramiko.ServerInterface):
    def __init__(self, key):
        self.key = key

    def check_auth_publickey(self, username, key):
        if username == "reader" and key == self.key:
            return paramiko.AUTH_SUCCESSFUL
        return paramiko.AUTH_FAILED

    def check_channel_request(self, kind, chanid):
        return paramiko.OPEN_SUCCEEDED if kind == "session" else paramiko.OPEN_FAILED_ADMINISTRATIVELY_PROHIBITED


class Files(paramiko.SFTPServerInterface):
    data = gzip.compress((HEADER + "\n").encode())

    def lstat(self, path):
        attr = paramiko.SFTPAttributes()
        attr.st_mode = stat.S_IFLNK if "link" in path else stat.S_IFREG
        attr.st_size = len(self.data) + int("short" in path)
        return attr

    def open(self, path, flags, attr):
        handle = paramiko.SFTPHandle()
        handle.readfile = io.BytesIO(self.data)
        return handle


class Logs(unittest.TestCase):
    def test_roundtrip(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            original = root / "raw.csv"
            original.write_text(HEADER + "\n"
                "1760000000000000000,realtime_ns,5,vcan1,RX,18FF1234,1,FD,15,64,7," + bytes(range(64)).hex() + "\n"
                "1760000000100000000,realtime_ns,6,vcan0,TX,00000123,0,RTR,8,8,0,\n"
                "1760000000200000000,realtime_ns,5,vcan1,RX,00000040,0,ERR,8,8,0,0000000000000000\n")
            packed = root / "raw.csv.gz"
            export(original, packed)
            self.assertEqual(gzip.decompress(packed.read_bytes()), original.read_bytes())
            for ext in (".asc", ".blf", ".mf4"):
                destination = root / ("test" + ext)
                export(packed, destination)
                with can.LogReader(destination) as reader:
                    fd, rtr, error = list(reader)
                self.assertTrue(fd.is_extended_id and fd.is_fd and fd.bitrate_switch and fd.error_state_indicator)
                self.assertEqual((fd.channel, fd.arbitration_id, fd.data), (0, 0x18FF1234, bytes(range(64))))
                self.assertTrue(rtr.is_remote_frame and not rtr.is_rx)
                self.assertEqual((rtr.channel, rtr.dlc), (1, 8))
                self.assertTrue(error.is_error_frame)
                self.assertAlmostEqual(error.timestamp - fd.timestamp, 0.2, places=5)
                if ext != ".asc":
                    self.assertEqual(error.arbitration_id, 0x40)
                with self.assertRaises(FileExistsError):
                    export(original, destination)
            original.write_text(original.read_text() + "10,virtual_ms,0,A,RX,00000123,0,CAN,1,1,0,88\n")
            with self.assertRaises(ValueError):
                export(original, root / "mixed.blf")
            self.assertFalse((root / "mixed.blf").exists())
            export(original, root / "bench.blf", "virtual_ms")
            with can.BLFReader(root / "bench.blf") as reader:
                self.assertEqual([m.data for m in reader], [b"\x88"])

    def test_download(self):
        server_key, client_key = (paramiko.RSAKey.generate(2048) for _ in range(2))
        with tempfile.TemporaryDirectory() as folder, socket.socket() as listener:
            root = Path(folder)
            host = "127.0.0.1"
            listener.bind((host, 0))
            listener.listen()
            port = listener.getsockname()[1]
            known, private = root / "known", root / "private"
            client_key.write_private_key_file(str(private))
            filename = "ncu-event-123-1-impact.csv.gz"

            listener.settimeout(5)

            def serve(reject_host):
                conn, _ = listener.accept()
                with paramiko.Transport(conn) as transport:
                    transport.add_server_key(server_key)
                    transport.set_subsystem_handler("sftp", paramiko.SFTPServer, Files)
                    try:
                        transport.start_server(server=Server(client_key))
                    except (ConnectionResetError, EOFError):
                        # The client closes the handshake on an untrusted server key.
                        if not reject_host:
                            raise
                        return
                    transport.join(timeout=10)
                    self.assertFalse(transport.is_alive())

            def attempt(directory, expected):
                output = root / (directory + ".csv.gz")
                with ThreadPoolExecutor(max_workers=1) as worker:
                    server = worker.submit(serve, directory == "unknown")
                    try:
                        fetch(host, port, "reader", private, known, f"/{directory}/{filename}", output)
                    finally:
                        server.result(timeout=3)
                        self.assertEqual(output.exists(), expected)

            known.write_text("")
            with self.assertRaises(paramiko.SSHException):
                attempt("unknown", False)
            known.write_text(f"[{host}]:{port} ssh-rsa {server_key.get_base64()}\n")
            with self.assertRaises(ValueError):
                attempt("link", False)
            with self.assertRaises(EOFError):
                attempt("short", False)
            attempt("good", True)
            self.assertEqual((root / "good.csv.gz").read_bytes(), Files.data)
            self.assertEqual((root / "good.csv.gz").stat().st_mode & 0o777, 0o600)
            with self.assertRaises(ValueError):
                fetch(host, port, "reader", private, known, "/../" + filename, root / "bad")


if __name__ == "__main__":
    unittest.main()
