"""Bounded mixed load on three local interfaces. Check content and recovery."""
from concurrent.futures import ThreadPoolExecutor
import os
from pathlib import Path
import socket
import sys
import tempfile
from time import monotonic

from host import send, service
from test_ethernet import (ack, activate, activated, connect, doip, hello,
                           port, receive, request, session, snapshot)


def diagnostic():
    count = 0
    with connect(diag) as sock:
        sock.sendall(activate)
        assert receive(sock) == activated
        reply = doip(0x8001, "1000 0e00 62f18601")
        while monotonic() < end:
            sock.sendall(session * 16)
            for _ in range(16):
                assert receive(sock) == ack
                assert receive(sock) == reply
                count += 1
    return count


def authenticate():
    count = 0
    while monotonic() < end:
        with connect(some) as sock:
            nonce = hello(sock)
            # 周期性断开连接并重新握手，跨越发送与接收计数器回绕点。
            for start in range(0, 1024, 32):
                sock.sendall(b"".join(request(key, nonce, i % 256, i + 1)
                                       for i in range(start, start + 32)))
                for i in range(start, start + 32):
                    snapshot(sock, key, nonce, i % 256, i + 1)
                    count += 1
    return count


def resources():
    row = send(peer, "RESOURCES")
    assert all(f" {key}=" in row for key in ("peak_rss_kib", "rss_kib", "threads", "open_fds", "cpu_us")), row
    print(row, flush=True)


def inject():
    count = 0
    next_sample = monotonic() + 5
    while monotonic() < end:
        if monotonic() >= next_sample:
            resources()
            next_sample += 5
        assert "TX B 125#FF00" in send(peer, "CAN A 125#FF00")
        count += 1
    return count


duration = int(sys.argv[2])
if not 5 <= duration <= 600:
    raise ValueError("duration must be in [5, 600] seconds")
some, diag = port(), port()
while diag == some:
    diag = port()
with tempfile.TemporaryDirectory() as tmp:
    secret = Path(tmp) / "key"
    key = os.urandom(32)
    secret.write_bytes(key)
    secret.chmod(0o600)
    with service(NCU_SOMEIP_PORT=some, NCU_DOIP_PORT=diag, NCU_SECOC_KEY_FILE=str(secret)) as peer:
        send(peer, "IGN 1")
        # 制造未读响应和半帧断开，随后验证同一个服务实例能继续处理全部接口。
        with connect(diag) as slow:
            slow.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 1024)
            slow.sendall(activate + session * 1024 + session[:5])
            assert "HEALTH" in send(peer, "HEALTH")
        resources()
        end = monotonic() + duration
        with ThreadPoolExecutor(max_workers=3) as workers:
            tasks = [workers.submit(fn) for fn in (inject, diagnostic, authenticate)]
            can, uds, secured = (t.result() for t in tasks)
        assert min(can, uds, secured) > 0
        stats = send(peer, "ETH")
        assert f"served={secured} invalid=0 auth=0 replay=0" in stats, stats
        state = send(peer, "STATUS")
        assert f"rx={can} " in state and f"tx={can} tx_fail=0" in state, state
        print(f"Soak seconds={duration} can={can} doip={uds} someip={secured}")
        resources()
        for query in ["SCHED", "HEALTH", "METRICS", "ETH"]:
            print(send(peer, query))
