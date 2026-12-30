"""Interactive client for the local NCU bench. One line per request."""
import os
import socket
import sys

with socket.socket(socket.AF_UNIX, socket.SOCK_SEQPACKET) as peer:
    peer.connect("\0" + os.getenv("NCU_SOCKET", "ncu-tbox"))
    for line in sys.stdin:
        data = line.strip().encode()
        if not data or data.startswith(b"#"):
            continue
        peer.sendall(data)
        while True:
            reply = peer.recv(4096)
            if not reply:
                sys.exit("service disconnected")
            print(reply.decode(), flush=True)
            if reply in (b"OK", b"REJECTED"):
                break
