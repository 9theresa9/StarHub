"""Process and socket helpers shared by Linux host integration tests."""
import contextlib
import os
import secrets
import socket
import subprocess
import sys

binary = sys.argv[1]
env = {k: v for k, v in os.environ.items() if not k.startswith(("NCU_", "WATCHDOG_", "NOTIFY_SOCKET"))}


def run(script, expected=0, **options):
    result = subprocess.run([binary], input=script, text=True, capture_output=True,
                            env={**env, **options}, timeout=5)
    assert result.returncode == expected, (result.stderr, result.stdout)
    assert "runtime error:" not in result.stderr
    return result.stdout


@contextlib.contextmanager
def service(*, include_process=False, **options):
    name = "ncu-" + secrets.token_hex(10)
    with subprocess.Popen([binary], env={**env, **options, "NCU_BACKEND": "service", "NCU_SOCKET": name},
                          stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True) as proc:
        try:
            assert proc.stdout.readline() == "Gateway started. \n"
            assert proc.stdout.readline() == "SERVICE READY\n"
            with socket.socket(socket.AF_UNIX, socket.SOCK_SEQPACKET) as peer:
                peer.settimeout(4)
                peer.connect("\0" + name)
                yield (peer, proc) if include_process else peer
        finally:
            proc.terminate()
            out, err = proc.communicate(timeout=4)
            assert proc.returncode == 0 and "STATUS " in out and not err, (out, err)


def send(peer, text, expected="OK"):
    peer.sendall(text.encode())
    lines = []
    while True:
        message = peer.recv(4096).decode()
        assert message, "unexpected disconnect"
        if message in ("OK", "REJECTED"):
            assert message == expected, (text, message, lines)
            return "\n".join(lines)
        lines.append(message)
