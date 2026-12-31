"""Separate test binary only. Never introduce fault switches into the product."""
from contextlib import contextmanager
from pathlib import Path
import os
import secrets
import select
import socket
import struct
import subprocess
import sys
import tempfile
import time

from measurement import summary
from host import binary, env, run, send, service
from test_ethernet import activate, activated, connect, port, receive, session


def verify_failure(options, command=b"BAT 8000", error=b"checkpoint commit failed"):
    name = "fail-" + secrets.token_hex(12)
    config = dict(NCU_BACKEND="service", NCU_SOCKET=name, NCU_TEST_GATE="fail", **options)
    with subprocess.Popen([binary], env={**env, **config}, stdout=subprocess.PIPE,
                          stderr=subprocess.PIPE) as proc:
        try:
            assert proc.stdout.readline() == b"Gateway started. \n"
            assert proc.stdout.readline() == b"SERVICE READY\n"
            with socket.socket(socket.AF_UNIX, socket.SOCK_SEQPACKET) as peer:
                peer.settimeout(4)
                peer.connect("\0" + name)
                peer.sendall(command)
                assert peer.recv(512) == b"", "success sent before failing fsync"
            assert proc.wait(timeout=4) == 1
            assert error in proc.stderr.read()
        finally:
            if proc.poll() is None:
                proc.kill()


def verify_shutdown(root, key, stage):
    """Hold file sync, pending directory sync or final directory sync until exit."""
    root.mkdir(mode=0o700)
    queue = root / "queue"
    options = dict(NCU_KEY_FILE=str(key), NCU_OUTBOX=str(queue))
    assert "depth=1 " in run("CAN A 123#0102\nSTATUS\n", **options)
    old = queue.read_bytes()
    name = "stop-" + secrets.token_hex(12)
    config = dict(NCU_BACKEND="service", NCU_SOCKET=name, NCU_STOP_MS="750",
                  NCU_TEST_GATE=str(root / "hold"), NCU_TEST_SYNC=str(stage), **options)
    with subprocess.Popen([binary], env={**env, **config}, stdout=subprocess.PIPE,
                          stderr=subprocess.PIPE) as proc:
        try:
            assert proc.stdout.readline() == b"Gateway started. \n"
            assert proc.stdout.readline() == b"SERVICE READY\n"
            with socket.socket(socket.AF_UNIX, socket.SOCK_SEQPACKET) as peer:
                peer.settimeout(3)
                peer.connect("\0" + name)
                peer.sendall(b"IGN 1")
                deadline = time.monotonic() + 3
                while not (root / "hold.entered").exists():
                    assert time.monotonic() < deadline and proc.poll() is None, stage
                    time.sleep(0.005)
                assert not select.select([peer], [], [], 0)[0]
                started = time.monotonic()
                proc.terminate()
                assert proc.wait(timeout=4) == 124
                elapsed = time.monotonic() - started
                assert elapsed >= 0.70, elapsed
                assert peer.recv(512) == b"", "uncommitted command acknowledged"
                print(f"sync_stage={stage} stop_ms={elapsed * 1000:.1f}")
        finally:
            if proc.poll() is None:
                proc.kill()
    pending = root / "queue.pending"
    assert pending.exists() == (stage == 2)
    assert (queue.read_bytes() == old) == (stage != 3)
    expected = 1 if stage == 1 else 2
    assert f"depth={expected} " in run("STATUS\n", **options)
    assert not pending.exists()
    assert f"depth={expected} " in run("STATUS\n", **options)


def can_frame(identifier, data):
    """Encode a classic SocketCAN frame with the actual payload length."""
    assert len(data) <= 8
    return struct.pack("=IB3x8s", identifier, len(data), data)


def verify_recorder(root, *, disk_failure=False):
    root.mkdir(mode=0o700)
    fault = {"NCU_TEST_GATE": "fail"} if disk_failure else {}
    with service(NCU_RECORD_DIR=str(root), NCU_TEST_CAPTURE="1", NCU_VCAN="1", **fault) as peer:
        deadline = time.monotonic() + 3
        while True:
            state = send(peer, "RECORDER")
            if "capture_online=1 gaps=1 reopens=1 open_errors=2 write_failed=0" in state:
                break
            assert time.monotonic() < deadline, state
            time.sleep(0.02)
        with socket.socket(socket.AF_CAN, socket.SOCK_RAW, socket.CAN_RAW) as source, \
             socket.socket(socket.AF_CAN, socket.SOCK_RAW, socket.CAN_RAW) as sink:
            source.bind(("vcan0",))
            sink.bind(("vcan1",))
            sink.settimeout(2)
            frame = can_frame(0x125, b"\xab\xcd")
            source.send(frame)
            assert sink.recv(16) == frame
        deadline = time.monotonic() + 3
        if disk_failure:
            while "write_failed=1" not in (state := send(peer, "RECORDER")):
                assert time.monotonic() < deadline, state
                time.sleep(0.02)
            assert "capture_online=1" in state and "written=0 " in state, state
            return
        while "written=2 " not in (state := send(peer, "RECORDER")):
            assert time.monotonic() < deadline, state
            time.sleep(0.02)
        assert "errors=1 " in state and "write_failed=0" in state
    assert (root / "ncu-can-0.csv").read_text().count(",ABCD\n") == 2


def verify_route_failure(root):
    root.mkdir(mode=0o700)
    path, state = root / "input", root / "active"
    opts = dict(NCU_ROUTES=str(path), NCU_ROUTE_STATE=str(state))
    path.write_text("VERSION 1\nBUS A a\n")
    with service(**opts) as peer:
        assert "version=1" in send(peer, "NETWORK")
    original = state.read_bytes()
    path.write_text("VERSION 2\nBUS A a\n")
    with service(NCU_TEST_GATE="fail", **opts) as peer:
        send(peer, "CONFIG RELOAD", "REJECTED")
        assert "version=1" in send(peer, "NETWORK")
        assert "route_reload=IO" in send(peer, "METRICS")
    assert state.read_bytes() == original
    with service(**opts) as peer:
        assert "version=1" in send(peer, "NETWORK")
    # Directory sync fails after rename. No success reply or continued service on the old version.
    verify_failure({**opts, "NCU_TEST_SYNC": "2"}, b"CONFIG RELOAD", b"route publication uncertain")
    with service(**opts) as peer:
        assert "version=2" in send(peer, "NETWORK")


@contextmanager
def frame_pair(folder, vcan):
    """Use the kernel CAN fixture in its namespace and the UDP adapter on ordinary hosts."""
    if vcan:
        with socket.socket(socket.AF_CAN, socket.SOCK_RAW, socket.CAN_RAW) as source, \
             socket.socket(socket.AF_CAN, socket.SOCK_RAW, socket.CAN_RAW) as sink:
            source.bind(("vcan0",))
            sink.bind(("vcan1",))
            yield source, sink, {}
        return
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as source, \
         socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as sink:
        policy = folder / "loopback.routes"
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as a, \
             socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as b:
            for sock in (a, b, source, sink):
                sock.bind(("127.0.0.1", 0))
            source.connect(a.getsockname())
            sink.connect(b.getsockname())
            policy.write_text(f"UDP A {a.getsockname()[1]} {source.getsockname()[1]} RAW\n"
                              f"UDP B {b.getsockname()[1]} {sink.getsockname()[1]} RAW\n"
                              "COLLECT A\nROUTE A 125 2 BODY B\nROUTE A 123 2 DRIVE B\n")
        yield source, sink, dict(NCU_ROUTES=str(policy))


def verify_frames(peer, source, sink, vcan):
    def pack(identifier, data):
        if vcan:
            return can_frame(identifier, data)
        return struct.pack("!HBB2s", identifier, 0, 2, data)

    sink.settimeout(1)
    latencies = []
    for batch in range(64):
        frames = [pack(0x125, (batch * 32 + i).to_bytes(2, "little"))
                  for i in range(32)]
        starts = []
        for frame in frames:
            starts.append(time.monotonic_ns())
            source.send(frame)
        for frame, start in zip(frames, starts):
            assert sink.recv(16) == frame
            latencies.append((time.monotonic_ns() - start) // 1000)
    # One collected input creates a second dirty generation while fsync is held.
    sample = pack(0x123, b"\x10\x0e")
    source.send(sample)
    assert sink.recv(16) == sample
    assert not select.select([peer], [], [], 0)[0]
    print("vcan" if vcan else "udp", "burst latency_us", summary(latencies))


def verify_stall(options, gate, vcan):
    diag = port()
    with frame_pair(gate.parent, vcan) as (source, sink, routes), \
         service(NCU_DOIP_PORT=diag, NCU_TEST_GATE=str(gate), NCU_LOG_DIR=str(gate.parent),
                 NCU_VCAN="1", **routes, **options) as peer:
        try:
            peer.sendall(b"IGN 1")
            limit = time.monotonic() + 2
            while not any(gate.parent.glob("queue.??????")):
                assert time.monotonic() < limit, "writer never reached temporary snapshot"
                time.sleep(0.005)
            assert not select.select([peer], [], [], 0.05)[0]
            with connect(diag) as slow:
                slow.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 1024)
                slow.sendall(activate)
                assert receive(slow) == activated
                slow.sendall(session * 2048 + session[:5])
                verify_frames(peer, source, sink, vcan)
                deadline = time.monotonic() + 5
                log = gate.parent / "modules.log"
                while not log.exists() or "module=storage " not in log.read_text():
                    assert time.monotonic() < deadline, "no storage timeout event during held fsync"
                    time.sleep(0.02)
                assert not select.select([peer], [], [], 0)[0], "premature OK"
        finally:
            gate.touch()
        assert peer.recv(512) == b"OK"
        metrics = send(peer, "METRICS")
        print(metrics, send(peer, "SCHED"), send(peer, "RESOURCES"))
        assert "storage_timeouts=1" in metrics, metrics
        for field in ("dispatches", "coalesced", "advance_peak_us", "post_peak_us"):
            assert f" {field}=" in metrics, metrics
        fields = dict(item.split("=", 1) for item in metrics.split()[1:])
        assert 1 <= int(fields["frame_batch_peak"]) <= 8, metrics
        assert 1 <= int(fields["frame_batches"]) <= 2049, metrics
        assert int(fields["routing_only"]) > 0, metrics
        assert "storage_peak=2" in metrics and "forwarded_copies=2049 " in metrics, metrics
        assert "kernel_lost=0" in metrics and "tunnel_invalid=0" in metrics, metrics
        status = send(peer, "STATUS").split()
        assert all(item in status for item in ("rx=2049", "tx=2049", "tx_fail=0")), status
    assert "depth=0 " not in run("STATUS\n", **options)


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as folder:
        root = Path(folder)
        key = root / "key"
        key.write_bytes(os.urandom(32))
        key.chmod(0o600)
        settings = dict(NCU_KEY_FILE=str(key), NCU_OUTBOX=str(root / "queue"))
        run("CAN A 123#0102\n", **settings)
        old = (root / "queue").read_bytes()
        startup = run("", 1, NCU_BACKEND="service", NCU_SOCKET="timer-" + secrets.token_hex(8),
                      NCU_TEST_TIMER="fail")
        assert "Gateway started." in startup and "READY" not in startup, startup
        verify_route_failure(root / "routes")
        verify_failure(settings)
        assert (root / "queue").read_bytes() == old
        for stage in (1, 2, 3):
            verify_shutdown(root / str(stage), key, stage)
        if "--vcan" in sys.argv:
            verify_recorder(root / "recorder")
            verify_recorder(root / "recorder-disk", disk_failure=True)
        verify_stall(settings, root / "release", "--vcan" in sys.argv)
