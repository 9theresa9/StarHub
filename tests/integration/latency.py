"""Measure local IPC timing independently of kernel CAN forwarding."""
import os
from pathlib import Path
import json
import sys
from measurement import summary
import tempfile
import time

from host import service, send

def receive_response(peer):
    """Asynchronous heartbeats can interleave with replies during a slow run."""
    while True:
        message = peer.recv(1024)
        if message != b"HEARTBEAT":
            return message


for persist in (False, True):
    with tempfile.TemporaryDirectory() as folder:
        key = Path(folder) / "key"
        key.write_bytes(os.urandom(32))
        key.chmod(0o600)
        opts = dict(NCU_KEY_FILE=str(key), NCU_OUTBOX=folder + "/queue") if persist else {}
        with service(**opts) as peer:
            send(peer, "LINK UP")
            send(peer, "LOGIN_OK")
            tx, done = [], []
            started = time.monotonic_ns()
            for seq in range(1, 501):
                start = time.monotonic_ns()
                peer.sendall(b"CAN A 123#0102")
                assert receive_response(peer) == b"TX B 123#0102"
                tx.append((time.monotonic_ns() - start) // 1000)
                assert receive_response(peer).startswith(f"UPLOAD seq={seq} ".encode())
                assert receive_response(peer) == b"OK"
                done.append((time.monotonic_ns() - start) // 1000)
                send(peer, f"ACK {seq}")
            elapsed = time.monotonic_ns() - started
            status = send(peer, "STATUS")
            assert all(field in status.split() for field in ("rx=500", "tx=500", "acked=500", "dropped=0")), status
            print(json.dumps(dict(binary=sys.argv[1], persist=persist, tx_us=summary(tx), complete_us=summary(done),
                                  transactions_s=len(done) * 1e9 / elapsed, status=status,
                                  resources=send(peer, "RESOURCES"), scheduler=send(peer, "SCHED"))))
